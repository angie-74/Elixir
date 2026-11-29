// Copyright 2026 Elixir Project Authors
// Licensed under the Apache License, Version 2.0
#ifndef ELIXIR_GRAPHICS_SKY_NAMES_H_
#define ELIXIR_GRAPHICS_SKY_NAMES_H_

#include <array>
#include <string_view>

namespace elixir {

inline constexpr std::array<std::string_view, 13> kSkyNames = {"clear",  "clouds",   "sunset",    "rain", "storm",
                                                              "snow",   "aurora",   "stars",     "galaxy",
                                                              "sakura", "lanterns", "synthwave", "bloodmoon"};

constexpr bool IsKnownSkyName(std::string_view name) {
  for (const std::string_view known : kSkyNames) {
    if (known == name) return true;
  }
  return false;
}

}

#endif
