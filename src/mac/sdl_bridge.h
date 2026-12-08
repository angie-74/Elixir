// Copyright 2026 Elixir Project Authors
// Licensed under the Apache License, Version 2.0
#ifndef ELIXIR_MAC_SDL_BRIDGE_H_
#define ELIXIR_MAC_SDL_BRIDGE_H_

#include <cstddef>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

namespace elixir::mac {

inline constexpr const char* kSdlLibraryName = "libSDL3.so.0";

void PrepareHostSdl();

void SetPreferredAudioDevices(const std::string& playback_name, const std::string& recording_name,
                              bool recording_allowed);
void ParkWindowsOffScreen();

struct WindowScaleHooks {
  void (*surface_made)(void* window, void* hwnd, void* surface) = nullptr;
  void (*surface_gone)(void* surface) = nullptr;
  void (*window_gone)(void* window) = nullptr;
  void (*scale_wanted)(void* window, float scale, float stretch) = nullptr;
  float (*scale_in_effect)(void* window) = nullptr;
  float (*stretch_in_effect)(void* window) = nullptr;
};
void SetWindowScaleHooks(const WindowScaleHooks& hooks);
void SetWindowRenderScale(float scale, float stretch = 1.0f);
float WindowRenderScale();
float WindowRenderStretch();
float WindowScaleInEffect(void* window);
float WindowStretchInEffect(void* window);
void SetSdlNote(void (*note)(const std::string& line));
void* WindowHandle(void* window);
void* FirstWindowHandle();
void WakeEventLoop();
std::size_t RegisterSdlExports(std::unordered_map<std::string, void*>& exports);

}

#endif
