// Copyright 2026 Elixir Project Authors
// Licensed under the Apache License, Version 2.0
#ifndef ELIXIR_BIONIC_GUEST_PROGRAM_H_
#define ELIXIR_BIONIC_GUEST_PROGRAM_H_

#include <string>

#include "abi/sysv_abi.h"

namespace elixir::bionic {

struct GuestProgram {
  void* handle = nullptr;
  abi::SysvFn<int(int, char**, char**)> main = nullptr;
  bool brings_allocator = false;
};

bool LoadGuestProgram(const std::string& path, GuestProgram* program, std::string* error);

}

#endif
