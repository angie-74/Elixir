# Copyright 2026 Elixir Project Authors
# Licensed under the Apache License, Version 2.0
"""Writes src/mac/generated/sdl_sysv_thunks.inc from SDL 3's own function list.

Usage: python tools/gen_sdl_thunks.py <SDL source tree>

Every function SDL exports is listed in src/dynapi/SDL_dynapi_procs.h. A function
is passed on as it is when its arguments mean the same to a program built for
Linux and to SDL built for Windows. The others are left out and named in
sdl_thunk_report.txt with the reason: a callback (the two sides call functions
differently), long and wchar_t (different sizes), a variable argument list.
"""
import io
import os
import re
import sys

HANDWRITTEN = {
    "SDL_AddEventWatch",
    "SDL_RemoveEventWatch",
    "SDL_OpenAudioDeviceStream",
    "SDL_OpenAudioDevice",
    "SDL_OpenURL",
    "SDL_SetAudioStreamGetCallback",
    "SDL_SetAudioStreamPutCallback",
    "SDL_PutAudioStreamDataNoCopy",
    "SDL_RunOnMainThread",
    "SDL_SetWindowHitTest",
    "SDL_ShowOpenFileDialog",
    "SDL_ShowSaveFileDialog",
    "SDL_ShowOpenFolderDialog",
    "SDL_SetTrayEntryCallback",
    "SDL_AttachVirtualJoystick",
    "SDL_SetTLS",
    "SDL_GetTLS",
    "SDL_GL_LoadLibrary",
    "SDL_Vulkan_LoadLibrary",
    "SDL_Vulkan_CreateSurface",
    "SDL_Vulkan_DestroySurface",
    "SDL_DestroyWindow",
    "SDL_GetWindowPixelDensity",
    "SDL_GetWindowSizeInPixels",
    "SDL_GetWindowSize",
    "SDL_SetWindowSize",
    "SDL_SetWindowMinimumSize",
    "SDL_PollEvent",
    "SDL_WaitEvent",
    "SDL_WaitEventTimeout",
    "SDL_PeepEvents",
    "SDL_GetMouseState",
    "SDL_GetGlobalMouseState",
    "SDL_WarpMouseInWindow",
    "SDL_WarpMouseGlobal",
    "SDL_SetWindowMouseRect",
    "SDL_GetWindowMouseRect",
    "SDL_SetTextInputArea",
}

REFUSED = {
    "SDL_GL_GetProcAddress": "returns functions of Windows' OpenGL, which a Linux program cannot call",
    "SDL_EGL_GetProcAddress": "returns functions of the host's EGL, which a Linux program cannot call",
    "SDL_LoadFunction": "returns a function of a Windows library",
    "SDL_LoadObject": "loads a Windows library",
    "SDL_Vulkan_GetVkGetInstanceProcAddr": "returns a function of Windows' Vulkan loader",
    "SDL_GetGDKTaskQueue": "Windows only",
    "SDL_GetGDKDefaultUser": "Windows only",
}


def read(path):
    with io.open(path, "r", encoding="utf-8") as handle:
        return handle.read()


def callback_names(include_dir):
    names = set()
    structs = set()
    for name in sorted(os.listdir(include_dir)):
        if not name.endswith(".h"):
            continue
        text = read(os.path.join(include_dir, name))
        names.update(re.findall(r"typedef\s+[^;{}]*?\(\s*SDLCALL\s*\*\s*(\w+)\s*\)", text))
        for match in re.finditer(r"typedef\s+struct\s+(\w+)\s*\{(.*?)\}\s*(\w+)\s*;", text, re.S):
            if "SDLCALL" in match.group(2) or "(*" in match.group(2):
                structs.add(match.group(3))
    return names, structs


def reason_to_skip(name, result, params, callbacks, structs):
    if name in REFUSED:
        return REFUSED[name]
    text = result + " " + params
    words = set(re.findall(r"\w+", text))
    hit = sorted(words & callbacks)
    if hit:
        return "callback " + ", ".join(hit)
    hit = sorted(words & structs)
    if hit:
        return "structure of callbacks " + ", ".join(hit)
    if "SDLCALL" in text or "(*" in text:
        return "callback"
    if "SDL_FunctionPointer" in words:
        return "function pointer"
    if "va_list" in words:
        return "variable argument list"
    if "wchar_t" in words:
        return "wchar_t has another size"
    if re.search(r"\blong\b(?!\s+long)", re.sub(r"\blong\s+long\b", "", text)):
        return "long has another size"
    if "..." in params:
        return "variable arguments"
    return None


def main():
    if len(sys.argv) != 2:
        print(__doc__)
        return 2
    sdl = sys.argv[1]
    root = os.path.normpath(os.path.join(os.path.dirname(os.path.abspath(__file__)), ".."))
    out_dir = os.path.join(root, "src", "mac", "generated")
    os.makedirs(out_dir, exist_ok=True)
    callbacks, structs = callback_names(os.path.join(sdl, "include", "SDL3"))
    procs = read(os.path.join(sdl, "src", "dynapi", "SDL_dynapi_procs.h"))
    version = re.search(r"SDL_MAJOR_VERSION\s+(\d+).*?SDL_MINOR_VERSION\s+(\d+).*?SDL_MICRO_VERSION\s+(\d+)",
                        read(os.path.join(sdl, "include", "SDL3", "SDL_version.h")), re.S)
    passed = []
    skipped = []
    by_hand = []
    for line in procs.splitlines():
        match = re.match(r"SDL_DYNAPI_PROC\((.*)\)\s*$", line)
        if not match:
            continue
        parts = split_arguments(match.group(1))
        if len(parts) != 5:
            raise SystemExit("cannot read: " + line)
        result, name, params, args, ret = parts
        if name in HANDWRITTEN:
            by_hand.append(name)
            continue
        reason = reason_to_skip(name, result, params, callbacks, structs)
        if reason:
            skipped.append((name, reason))
            continue
        passed.append("ELIXIR_SDL_THUNK(%s,%s,%s,%s,%s)" % (result, name, params, args, ret))
    missing = sorted(HANDWRITTEN - set(by_hand))
    if missing:
        raise SystemExit("not in SDL's list: " + ", ".join(missing))
    header = "// Copyright 2026 Elixir Project Authors\n// Licensed under the Apache License, Version 2.0\n"
    with io.open(os.path.join(out_dir, "sdl_sysv_thunks.inc"), "w", encoding="utf-8", newline="\n") as handle:
        handle.write(header)
        handle.write("\n".join(passed))
        handle.write("\n")
    with io.open(os.path.join(out_dir, "sdl_thunk_report.txt"), "w", encoding="utf-8", newline="\n") as handle:
        handle.write("SDL %s.%s.%s: %d functions passed on, %d written by hand, %d left out\n\n" %
                     (version.group(1), version.group(2), version.group(3), len(passed), len(by_hand), len(skipped)))
        handle.write("Written by hand (src/mac/sdl_bridge.cc):\n")
        for name in sorted(by_hand):
            handle.write("  %s\n" % name)
        handle.write("\nLeft out:\n")
        for name, reason in sorted(skipped):
            handle.write("  %s: %s\n" % (name, reason))
    print("passed on %d, by hand %d, left out %d" % (len(passed), len(by_hand), len(skipped)))
    return 0


def split_arguments(text):
    parts = []
    depth = 0
    current = []
    for char in text:
        if char == "(":
            depth += 1
        elif char == ")":
            depth -= 1
        if char == "," and depth == 0:
            parts.append("".join(current).strip())
            current = []
        else:
            current.append(char)
    parts.append("".join(current).strip())
    return parts


if __name__ == "__main__":
    sys.exit(main())
