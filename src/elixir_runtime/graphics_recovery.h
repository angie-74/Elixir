#pragma once

#include <filesystem>
#include <fstream>
#include <string>
#include <string_view>

namespace elixir::runtime {

inline bool LoggedGraphicsExhaustion(std::string_view tail) {
  constexpr std::string_view fatal = "RBXCRASH: OutOfMemoryGraphics";
  while (!tail.empty()) {
    const auto end = tail.find('\n');
    auto line = tail.substr(0, end);
    if (line.find("/Roblox] ") != line.npos) {
      line.remove_prefix(line.find("/Roblox] ") + 9);
      const auto channel = line.find("[LOGCHANNELS + 1] ");
      if (channel < 96) line.remove_prefix(channel + std::string_view("[LOGCHANNELS + 1] ").size());
      if (line.substr(0, fatal.size()) == fatal &&
          (line.size() == fatal.size() || line[fatal.size()] == ' ' || line[fatal.size()] == '\r')) return true;
    }
    if (end == tail.npos) break;
    tail.remove_prefix(end + 1);
  }
  return false;
}

inline bool RecoverGraphicsMemory(const std::filesystem::path& logs, std::string_view decoder) {
  if (decoder != "auto") return false;
  std::ifstream input(logs / L"latest.log", std::ios::binary | std::ios::ate);
  if (!input) return false;
  const std::streamoff size = input.tellg();
  if (size <= 0) return false;
  constexpr std::streamoff limit = 64 * 1024;
  const auto length = size > limit ? limit : size;
  std::string tail(static_cast<std::size_t>(length), '\0');
  input.seekg(size - length);
  return input.read(tail.data(), length) && LoggedGraphicsExhaustion(tail);
}

}
