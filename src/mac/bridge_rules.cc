// Copyright 2026 Elixir Project Authors
// Licensed under the Apache License, Version 2.0
#include "mac/bridge_rules.h"

namespace elixir::mac {

bool IsWebAddress(std::string_view text) {
  constexpr std::size_t kLongest = 2048;
  const auto starts = [text](std::string_view scheme) {
    if (text.size() <= scheme.size()) return false;
    for (std::size_t i = 0; i < scheme.size(); ++i) {
      const char c = text[i] >= 'A' && text[i] <= 'Z' ? static_cast<char>(text[i] + 32) : text[i];
      if (c != scheme[i]) return false;
    }
    return true;
  };
  if (text.size() > kLongest || (!starts("https://") && !starts("http://"))) return false;
  for (const char c : text) {
    const unsigned char byte = static_cast<unsigned char>(c);
    if (byte <= 0x20 || byte == 0x7F || c == '"' || c == '<' || c == '>' || c == '|' || c == '^' || c == '`' ||
        c == '\\') {
      return false;
    }
  }
  const std::size_t host = text.find("://") + 3;
  const char first = text[host];
  return (first >= 'a' && first <= 'z') || (first >= 'A' && first <= 'Z') || (first >= '0' && first <= '9');
}

std::size_t PickAudioDevice(const std::vector<std::string>& names, std::string_view wanted) {
  if (wanted.empty()) return kNoAudioDevice;
  for (std::size_t i = 0; i < names.size(); ++i) {
    if (names[i] == wanted) return i;
  }
  const auto same = [](std::string_view a, std::string_view b) {
    if (a.size() != b.size()) return false;
    for (std::size_t i = 0; i < a.size(); ++i) {
      const char x = a[i] >= 'A' && a[i] <= 'Z' ? static_cast<char>(a[i] + 32) : a[i];
      const char y = b[i] >= 'A' && b[i] <= 'Z' ? static_cast<char>(b[i] + 32) : b[i];
      if (x != y) return false;
    }
    return true;
  };
  for (std::size_t i = 0; i < names.size(); ++i) {
    if (same(names[i], wanted)) return i;
  }
  return kNoAudioDevice;
}

}
