#pragma once

#include <cstddef>
#include <cstdint>

namespace elixir::arm64 {

struct alignas(16) CallFrame {
  std::uint64_t gp[6];
  std::uint64_t fp[8][2];
  std::uint64_t overflow[32];
};

using EntryHandler = void (*)(void* context, std::uint64_t address, CallFrame& frame, const std::uint64_t* stack);
void* HostEntry(std::uint64_t address, EntryHandler handler, void* context);
void CallHost(void* target, CallFrame& frame);
}
