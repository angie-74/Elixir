#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <string>

namespace elixir::arm64::cpu {

struct Registers {
  std::array<std::uint64_t, 31> x{};
  std::array<std::array<std::uint64_t, 2>, 32> v{};
  std::uint64_t sp = 0;
  std::uint64_t pc = 0;
  std::uint64_t tpidr = 0;
  std::uint32_t fpcr = 0;
  std::uint32_t fpsr = 0;
  std::uint32_t pstate = 0;
};

using Service = bool (*)(void* context, std::uint32_t immediate, Registers& regs, std::string& error);
bool Invoke(Registers& regs, Service service, void* context, std::string& error);
void StopAll() noexcept;
void Invalidate(std::uint64_t address, std::size_t bytes);
void ReleaseThread() noexcept;

}
