// Copyright 2026 Elixir Project Authors
// Licensed under the Apache License, Version 2.0
#include "bionic/guest_program.h"

#include <atomic>
#include <cstdint>

#include <mcpelauncher/linker.h>

#include "bionic/memory.h"

namespace elixir::bionic {
namespace {

enum class Allocator : int { kNotSeen, kNone, kRegistered, kIncomplete };

std::atomic<bool> g_expecting{false};
std::atomic<Allocator> g_allocator{Allocator::kNotSeen};

void* OwnSymbol(void* handle, const char* name) {
  void* address = linker::dlsym(handle, name);
  if (address == nullptr) return nullptr;
  Dl_info info{};
  if (linker::dladdr(address, &info) == 0) return nullptr;
  return reinterpret_cast<std::uintptr_t>(info.dli_fbase) == linker::get_library_base(handle) ? address : nullptr;
}

void BeforeConstructors(void* handle) {
  if (!g_expecting.exchange(false, std::memory_order_acq_rel)) return;
  ProgramAllocator allocator;
  allocator.allocate = reinterpret_cast<abi::SysvFn<void*(std::size_t)>>(OwnSymbol(handle, "malloc"));
  allocator.allocate_zeroed =
      reinterpret_cast<abi::SysvFn<void*(std::size_t, std::size_t)>>(OwnSymbol(handle, "calloc"));
  allocator.resize = reinterpret_cast<abi::SysvFn<void*(void*, std::size_t)>>(OwnSymbol(handle, "realloc"));
  allocator.release = reinterpret_cast<abi::SysvFn<void(void*)>>(OwnSymbol(handle, "free"));
  const int defined = (allocator.allocate != nullptr) + (allocator.allocate_zeroed != nullptr) +
                      (allocator.resize != nullptr) + (allocator.release != nullptr);
  if (defined == 0) {
    g_allocator.store(Allocator::kNone, std::memory_order_release);
  } else if (defined == 4 && SetProgramAllocator(allocator)) {
    g_allocator.store(Allocator::kRegistered, std::memory_order_release);
  } else {
    g_allocator.store(Allocator::kIncomplete, std::memory_order_release);
  }
}

}

bool LoadGuestProgram(const std::string& path, GuestProgram* program, std::string* error) {
  *program = GuestProgram{};
  g_allocator.store(Allocator::kNotSeen, std::memory_order_release);
  g_expecting.store(true, std::memory_order_release);
  linker::set_before_constructors(&BeforeConstructors);
  void* handle = linker::dlopen(path.c_str(), RTLD_NOW);
  linker::set_before_constructors(nullptr);
  g_expecting.store(false, std::memory_order_release);
  if (handle == nullptr) {
    const char* reason = linker::dlerror();
    *error = reason != nullptr ? reason : "no reason given";
    return false;
  }
  if (g_allocator.load(std::memory_order_acquire) == Allocator::kIncomplete) {
    *error = "the program brings part of an allocator: malloc, calloc, realloc and free must come together";
    return false;
  }
  program->handle = handle;
  program->brings_allocator = g_allocator.load(std::memory_order_acquire) == Allocator::kRegistered;
  program->main = reinterpret_cast<abi::SysvFn<int(int, char**, char**)>>(linker::dlsym(handle, "main"));
  if (program->main == nullptr) {
    *error = "the program exports no main";
    return false;
  }
  return true;
}

}
