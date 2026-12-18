# Android architectures on Windows

Elixir runs on x64 Windows. Choose the Roblox package under **Settings → Installation → Architecture**.

| Choice | Android ABI | How it runs |
|---|---|---|
| **x86_64** (default) | x86_64 | Runs directly on an x64 CPU. Recommended for everyday use. |
| **ARM** (experimental) | arm64-v8a | Elixir translates 64-bit ARM code to x64 inside the game client using Dynarmic. Expect longer startup and extra memory use. |

## Switching

1. Close every Roblox window. Let pending installations or updates finish.
2. Change **Architecture**. The choice applies immediately. If the selected build is missing, choose **Install or update** or choose a signed APK package containing the selected engine.
3. Start Roblox normally. Return to **x86_64** at any time after you close the game.

Elixir verifies the APK signatures, version and engine architecture. A split installation needs the matching base and architecture split from the same release. The ARM split is named `split_config.arm64_v8a.apk`. The 32-bit `armeabi-v7a` build is unsupported.

Both installations can coexist. The active architecture selects the installed release, download list, update preference, and rollback record. Each installation keeps its own libraries and assets. Both choices use the same Elixir profile and existing account folders. Additional windows keep their existing per-instance data folders.

## Files

For a normal installation the data root is `%LOCALAPPDATA%\Elixir`. A portable setup uses the launcher's `data` folder.

| Use | Location relative to the data root |
|---|---|
| x86_64 APK files | `apps\com.roblox.client\<version>` |
| ARM64 APK files | `apps\com.roblox.client\arm64-v8a\<version>` |
| Internal app storage | `data\com.roblox.client` |
| External app storage | `sdcard\Android\data\com.roblox.client` |
| Expansion files | `sdcard\Android\obb\com.roblox.client` |

The Android layer creates app-specific files, cache, code cache, no-backup, expansion and custom folders when the app asks for them. It supports `File.mkdir()`, `mkdirs()` and file type queries. Folder requests use the virtual filesystem and honor the read-only installation mount. The paths are based on [Android app-specific storage](https://developer.android.com/training/data-storage/app-specific). Elixir supports signed Roblox packages. It does not provide a general Android sandbox.

## Translation

The existing Android runtime already supplies Android libraries, a JNI implementation, input, audio and graphics. [Dynarmic](https://github.com/lioncash/dynarmic/tree/a41c380246d3d9f9874f0f792d234dc0cc17c180) recompiles the ARM64 instructions inside that process. [QEMU user mode](https://www.qemu.org/docs/master/user/index.html) targets a different host environment and would require further operating-system integration. See [Android ABIs](https://developer.android.com/ndk/guides/abis) and the [Arm procedure call standard](https://github.com/ARM-software/abi-aa/blob/main/aapcs64/aapcs64.rst).

The ELF loader maps ARM64 shared objects as data and handles Android packed relocations, static TLS, imports and initialization. Native entry points and callbacks translate integer and vector arguments between AAPCS64 and Elixir's SysV interfaces. This includes nested calls, graphics function lookup, JNI objects and OpenSL callbacks. The translator schedules guest threads across a bounded pool of JIT contexts. Some instructions, system calls, dynamic dependencies, signal contexts and uncommon ABI combinations are unsupported. Use x86_64 if a particular Roblox version or experience has trouble with ARM.

## Building and testing

ARM64 translation is included by default. Pass `-DELIXIR_ARM64=OFF` at CMake configure time to build only the x86_64 path. For a local build cache, set `ELIXIR_DYNARMIC_SOURCE_DIR` and `ELIXIR_BOOST_INCLUDE_DIR` to the pinned source and headers described in `cmake/ElixirDynarmic.cmake`. The game client links the translator statically. No separate emulator installation is needed.

Run `tests/windows/arm64/elf_fixture_build.ps1 -Output <fixture-folder> -Ndk <NDK-folder>` to generate the NDK test libraries. Configure with `ELIXIR_GRAPHICS_CHECKS=ON` and `ELIXIR_ARM64_TEST_DIR=<fixture-folder>`, then build the ARM64 CPU, ELF, runtime, OpenSL and Android file check targets. Run them as separate processes. The fixtures exercise real ARM instructions, relocations, callbacks, JNI, threading, file operations and audio. They contain no proprietary app code.
