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
std::size_t RegisterSdlExports(std::unordered_map<std::string, void*>& exports);

}

#endif
