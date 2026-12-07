// Copyright 2026 Elixir Project Authors
// Licensed under the Apache License, Version 2.0
#ifndef ELIXIR_MAC_HOST_EXPORTS_H_
#define ELIXIR_MAC_HOST_EXPORTS_H_

#include <cstddef>
#include <cstdint>
#include <string>
#include <unordered_map>

namespace elixir::mac {

inline constexpr char kHostLibraryName[] = "librosemaryhost.so";
inline constexpr char kSetThreadSelfName[] = "rosemary_host_set_thread_self";
inline constexpr char kTakeLinkName[] = "rosemary_host_take_link";
inline constexpr std::size_t kLongestLinkBytes = 16 * 1024;
inline constexpr std::size_t kMostWaitingLinks = 8;

bool OfferLink(std::string link);
bool LinksAreTaken() noexcept;
std::size_t LinksDelivered() noexcept;
std::size_t TakeLink(char* buffer, std::size_t size);
void DropWaitingLinks();

bool SetThreadIdentity(void* identity) noexcept;
void* ThreadIdentity() noexcept;

void UseMacFloatingPointDefaults() noexcept;
std::uint16_t X87Control() noexcept;

void RegisterHostExports(std::unordered_map<std::string, void*>& exports);

}

#endif
