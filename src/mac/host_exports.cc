// Copyright 2026 Elixir Project Authors
// Licensed under the Apache License, Version 2.0
#include "mac/host_exports.h"

#include <windows.h>

#include <intrin.h>

#include <cstddef>
#include <cstdint>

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
}

}
