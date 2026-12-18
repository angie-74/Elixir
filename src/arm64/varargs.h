#pragma once

#include <windows.h>
#include <algorithm>
#include <cstring>
#include "abi/sysv_va_list.h"
#include "arm64/bridge.h"

namespace elixir::arm64 {
struct ArmVaList {
  const std::uint64_t* stack;
  const unsigned char* general;
  const unsigned char* vector;
  std::int32_t gr;
  std::int32_t vr;
};

struct VaBridge {
  CallFrame storage{};
  abi::SysvVaList args{};

  bool Convert(std::uint64_t& value) {
    if (!value) return false;
    ArmVaList arm{};
    std::memcpy(&arm, reinterpret_cast<const void*>(value), sizeof(arm));
    if (arm.gr < -64 || arm.vr < -128 || (arm.gr < 0 && arm.gr % 8) || (arm.vr < 0 && arm.vr % 16)) return false;
    const unsigned words = arm.gr < 0 ? static_cast<unsigned>(-arm.gr / 8) : 0;
    const unsigned vectors = arm.vr < 0 ? static_cast<unsigned>(-arm.vr / 16) : 0;
    if ((words && !arm.general) || (vectors && !arm.vector)) return false;
    const auto in_regs = std::min(words, 6u);
    args.gp_offset = (6 - in_regs) * 8;
    args.fp_offset = 48 + (8 - vectors) * 16;
    args.reg_save_area = &storage;
    if (words) std::memcpy(storage.gp + 6 - in_regs, arm.general + arm.gr, in_regs * 8);
    if (vectors) std::memcpy(storage.fp + 8 - vectors, arm.vector + arm.vr, vectors * 16);
    if (words > in_regs) {
      const auto spill = words - in_regs;
      std::memcpy(storage.overflow, arm.general - spill * 8, spill * 8);
      if (arm.stack) {
        MEMORY_BASIC_INFORMATION region{};
        if (!VirtualQuery(arm.stack, &region, sizeof(region)) || region.State != MEM_COMMIT ||
            (region.Protect & (PAGE_GUARD | PAGE_NOACCESS))) return false;
        const auto available = reinterpret_cast<std::uintptr_t>(region.BaseAddress) + region.RegionSize -
                               reinterpret_cast<std::uintptr_t>(arm.stack);
        const auto space = sizeof(storage.overflow) - spill * 8;
        std::memcpy(storage.overflow + spill, arm.stack, std::min(available, space));
      }
      args.overflow_arg_area = storage.overflow;
    } else {
      args.overflow_arg_area = const_cast<std::uint64_t*>(arm.stack);
    }
    value = reinterpret_cast<std::uint64_t>(&args);
    return true;
  }
};
}
