// Copyright 2026 Elixir Project Authors
// Licensed under the Apache License, Version 2.0
#ifndef ELIXIR_MAC_WEBKIT_BRIDGE_H_
#define ELIXIR_MAC_WEBKIT_BRIDGE_H_

#include <cstddef>
#include <filesystem>
#include <string>
#include <unordered_map>

namespace elixir::mac {

inline constexpr const char* kWebKitLibraryName = "libwebkitgtk-6.0.so.4";
inline constexpr const char* kWebViewPlaceName = "rosemary_host_place_web_view";

void SetWebKitDataFolder(const std::filesystem::path& folder);
void SetWebKitNote(void (*note)(const std::string& line));
std::size_t RegisterWebKitExports(std::unordered_map<std::string, void*>& exports);

}

#endif
