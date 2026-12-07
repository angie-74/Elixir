// Copyright 2026 Elixir Project Authors
// Licensed under the Apache License, Version 2.0
#ifndef ELIXIR_PLATFORM_WINDOWS_UNIX_MODE_H_
#define ELIXIR_PLATFORM_WINDOWS_UNIX_MODE_H_

#include <windows.h>

#include <cstdint>
#include <string>

namespace elixir::platform {

enum class UnixFileKind { kFile, kDirectory };

bool WriteUnixMode(HANDLE handle, std::uint32_t permissions, UnixFileKind kind) noexcept;
bool WriteUnixModeByName(const std::wstring& path, std::uint32_t permissions, UnixFileKind kind) noexcept;
bool ReadUnixModeByName(const std::wstring& path, std::uint32_t* permissions) noexcept;

}

#endif
