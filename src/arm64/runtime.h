#pragma once

#include <cstdint>
#include <filesystem>
#include <string>

namespace elixir::arm64 {

struct Lookup {
  void* context = nullptr;
  void* (*symbol)(void*, const char*, const char*) = nullptr;
  bool (*library)(void*, const char*) = nullptr;
  void (*log)(const char*) = nullptr;
  void (*failed)() = nullptr;
};

void* Load(const std::filesystem::path& file, Lookup lookup, std::string& error);
void* Entry(void* handle, const char* name);
bool Owns(void* handle) noexcept;
void Stop() noexcept;
}
