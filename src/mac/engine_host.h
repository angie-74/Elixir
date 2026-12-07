// Copyright 2026 Elixir Project Authors
// Licensed under the Apache License, Version 2.0
#ifndef ELIXIR_MAC_ENGINE_HOST_H_
#define ELIXIR_MAC_ENGINE_HOST_H_

#include <cstdint>
#include <filesystem>
#include <string>
#include <utility>
#include <vector>

#include "bionic/vfs.h"

namespace elixir::mac {

inline constexpr int kEngineExitUsage = 64;
inline constexpr int kEngineExitMissing = 66;
inline constexpr int kEngineExitHost = 70;
inline constexpr int kEngineExitLoad = 71;

struct EngineHost {
  std::filesystem::path engine;
  std::filesystem::path guest_runtime;
  std::filesystem::path scratch;
  std::filesystem::path web_data;
  std::vector<bionic::vfs::Mount> mounts;
  std::vector<std::pair<std::string, std::string>> environment;
  std::vector<std::string> arguments;
  bool park_windows = false;

  void (*log_sink)(int priority, const char* tag, const char* message) = nullptr;
  void (*log_flush)() = nullptr;
  void (*describe_code)(std::uintptr_t address, char* text, std::size_t size) = nullptr;
  void (*report_fault)(void* pointers, const char* reason) = nullptr;
  void (*stage)(const char* name, const std::string& detail) = nullptr;
  void (*note)(const std::string& line) = nullptr;
};

inline constexpr std::size_t kEngineStackBytes = 32u * 1024 * 1024;

int RunEngine(const EngineHost& host, std::string* error);
int RunEngineOnItsOwnThread(const EngineHost& host, std::string* error);

}

#endif
