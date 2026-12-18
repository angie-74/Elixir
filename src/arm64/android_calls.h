#pragma once

#include <string_view>
#include "arm64/bridge.h"
#include "arm64/cpu/machine.h"

namespace elixir::arm64 {

using Resolver = void* (*)(void*, const char*, const char*);
bool Syscall(cpu::Registers& regs, Resolver symbol, void* context, std::string& error, bool libc = false);
bool AndroidCall(std::string_view name, void* host, CallFrame& frame, cpu::Registers& regs, std::string& error);

}
