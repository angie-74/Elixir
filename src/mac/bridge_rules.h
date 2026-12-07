// Copyright 2026 Elixir Project Authors
// Licensed under the Apache License, Version 2.0
#ifndef ELIXIR_MAC_BRIDGE_RULES_H_
#define ELIXIR_MAC_BRIDGE_RULES_H_

#include <cstddef>
#include <string>
#include <string_view>
#include <vector>

namespace elixir::mac {

bool IsWebAddress(std::string_view text);

inline constexpr std::size_t kNoAudioDevice = static_cast<std::size_t>(-1);
std::size_t PickAudioDevice(const std::vector<std::string>& names, std::string_view wanted);

struct SecurePage {
  std::string host;
  bool roblox = false;
};
bool IsSecurePage(std::string_view uri, SecurePage* page = nullptr);
bool PageMayLoad(std::string_view uri, bool own_page_pending);
bool FrameMayLoad(std::string_view uri);
bool PageMayUseHandlers(std::string_view source, bool own_page);
std::string PageForLog(std::string_view uri);
bool IsHandlerName(std::string_view name);
std::string MessageHandlerScript(const std::vector<std::string>& names);

float SidewaysForGuest(float real, float stretch);
float SidewaysForWindows(float guest, float stretch);
float SidewaysForGuest(float real, float window_left, float stretch);
float SidewaysForWindows(float guest, float window_left, float stretch);

}

#endif
