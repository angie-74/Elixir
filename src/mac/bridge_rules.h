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

}

#endif
