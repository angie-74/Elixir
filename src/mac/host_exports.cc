// Copyright 2026 Elixir Project Authors
// Licensed under the Apache License, Version 2.0
#include "mac/host_exports.h"

#include <windows.h>

#include <intrin.h>

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <deque>
#include <mutex>
#include <utility>

#include "abi/sysv_abi.h"

namespace elixir::mac {
namespace {

constexpr unsigned long kIdentityOffset = offsetof(NT_TIB, ExceptionList);
static_assert(kIdentityOffset == 0, "macOS code reads its thread identity at %gs:0");

constexpr std::uint16_t kMacX87Control = 0x037F;

ELIXIR_SYSV int HostSetThreadSelf(void* self) {
  if (!SetThreadIdentity(self)) return 0;
  UseMacFloatingPointDefaults();
  return 1;
}

struct Links {
  std::mutex mutex;
  std::deque<std::string> waiting;
};

Links& WaitingLinks() {
  static Links* links = new Links();
  return *links;
}

std::atomic<bool> g_links_taken{false};
std::atomic<std::size_t> g_links_delivered{0};
std::atomic<bool> g_link_waits{false};

void Wipe(std::string* link) {
  if (!link->empty()) SecureZeroMemory(link->data(), link->size());
  link->clear();
}

ELIXIR_SYSV std::size_t HostTakeLink(char* buffer, std::size_t size) { return TakeLink(buffer, size); }

}

bool OfferLink(std::string link) {
  if (link.empty() || link.size() > kLongestLinkBytes) {
    Wipe(&link);
    return false;
  }
  Links& links = WaitingLinks();
  std::lock_guard<std::mutex> lock(links.mutex);
  if (links.waiting.size() >= kMostWaitingLinks) {
    Wipe(&link);
    return false;
  }
  links.waiting.push_back(std::move(link));
  g_link_waits.store(true, std::memory_order_release);
  return true;
}

bool LinksAreTaken() noexcept { return g_links_taken.load(std::memory_order_acquire); }

std::size_t LinksDelivered() noexcept { return g_links_delivered.load(std::memory_order_acquire); }

std::size_t TakeLink(char* buffer, std::size_t size) {
  g_links_taken.store(true, std::memory_order_release);
  if (!g_link_waits.load(std::memory_order_acquire)) return 0;
  Links& links = WaitingLinks();
  std::lock_guard<std::mutex> lock(links.mutex);
  if (links.waiting.empty()) {
    g_link_waits.store(false, std::memory_order_release);
    return 0;
  }
  std::string& next = links.waiting.front();
  const std::size_t length = next.size();
  if (buffer == nullptr || size < length) return length;
  std::memcpy(buffer, next.data(), length);
  Wipe(&next);
  links.waiting.pop_front();
  g_links_delivered.fetch_add(1, std::memory_order_acq_rel);
  if (links.waiting.empty()) g_link_waits.store(false, std::memory_order_release);
  return length;
}

void DropWaitingLinks() {
  Links& links = WaitingLinks();
  std::lock_guard<std::mutex> lock(links.mutex);
  for (std::string& link : links.waiting) Wipe(&link);
  links.waiting.clear();
  g_link_waits.store(false, std::memory_order_release);
}

void UseMacFloatingPointDefaults() noexcept {
  std::uint16_t control = kMacX87Control;
  __asm__ __volatile__("fldcw %0" : : "m"(control));
}

std::uint16_t X87Control() noexcept {
  std::uint16_t control = 0;
  __asm__ __volatile__("fnstcw %0" : "=m"(control));
  return control;
}

bool SetThreadIdentity(void* identity) noexcept {
  auto* block = reinterpret_cast<NT_TIB*>(NtCurrentTeb());
  block->ExceptionList = static_cast<EXCEPTION_REGISTRATION_RECORD*>(identity);
  return __readgsqword(kIdentityOffset) == reinterpret_cast<unsigned long long>(identity);
}

void* ThreadIdentity() noexcept { return reinterpret_cast<void*>(__readgsqword(kIdentityOffset)); }

void RegisterHostExports(std::unordered_map<std::string, void*>& exports) {
  exports[kSetThreadSelfName] = reinterpret_cast<void*>(&HostSetThreadSelf);
  exports[kTakeLinkName] = reinterpret_cast<void*>(&HostTakeLink);
}

}
