// Copyright 2026 Elixir Project Authors
// Licensed under the Apache License, Version 2.0
#ifndef ELIXIR_MAC_HOST_EXPORTS_H_
#define ELIXIR_MAC_HOST_EXPORTS_H_

#include <cstdint>
#include <string>
#include <unordered_map>

namespace elixir::mac {

inline constexpr char kHostLibraryName[] = "librosemaryhost.so";
inline constexpr char kSetThreadSelfName[] = "rosemary_host_set_thread_self";

bool SetThreadIdentity(void* identity) noexcept;
void* ThreadIdentity() noexcept;

void UseMacFloatingPointDefaults() noexcept;
std::uint16_t X87Control() noexcept;

void RegisterHostExports(std::unordered_map<std::string, void*>& exports);

}

#endif
