#include "arm64/cpu/machine.h"

#include <windows.h>
#include <array>
#include <atomic>
#include <chrono>
#include <cstring>
#include <string>
#include <thread>
#include <vector>
#include <gtest/gtest.h>

namespace elixir::arm64::cpu {
namespace {

using Word = std::uint64_t;
constexpr std::uint32_t add[] = {0x8b010000, 0xd65f03c0};
constexpr std::uint32_t service_code[] = {0x8b010000, 0x1e212800, 0xd53bd042, 0xd4000221, 0xd65f03c0};
constexpr std::uint32_t atomic_add[] = {0xc85f7c01, 0x91000421, 0xc8027c01, 0x35ffffa2, 0xd65f03c0};
constexpr std::uint32_t spin[] = {0x14000000};

struct Frame {
  alignas(16) char stack[8192];
  Registers regs;

  explicit Frame(const std::uint32_t* entry) {
    regs.sp = reinterpret_cast<Word>(stack + sizeof(stack));
    regs.pc = reinterpret_cast<Word>(entry);
  }
};

Word Bits(float number) {
  Word raw = 0;
  std::memcpy(&raw, &number, sizeof(number));
  return raw;
}

bool ServiceAndReenter(void* context, std::uint32_t n, Registers& regs, std::string& error) {
  EXPECT_EQ(n, 17u);
  EXPECT_EQ(regs.pc, reinterpret_cast<Word>(&service_code[4]));
  EXPECT_EQ(regs.x[0], 42u);
  EXPECT_EQ(regs.x[2], regs.tpidr);
  EXPECT_EQ(regs.tpidr, reinterpret_cast<Word>(context));
  EXPECT_EQ(regs.v[0][0], Bits(3.75f));
  Registers nested{};
  nested.pc = reinterpret_cast<Word>(add);
  nested.sp = regs.sp - 128;
  nested.x[0] = 7;
  nested.x[1] = 15;
  if (!Invoke(nested, nullptr, nullptr, error)) return false;
  regs.x[0] += nested.x[0];
  return true;
}

TEST(Arm64Cpu, VirtualCounterAdvancesAcrossProcessorHints) {
  static constexpr std::uint32_t code[] = {0xd53be040, 0xd503203f, 0xd53be041, 0xd65f03c0};
  Frame frame(code);
  std::string error;
  ASSERT_TRUE(Invoke(frame.regs, nullptr, nullptr, error)) << error;
  EXPECT_NE(frame.regs.x[0], 0u);
  EXPECT_GE(frame.regs.x[1], frame.regs.x[0]);
}

TEST(Arm64Cpu, LeafServicePreservesStateAndFallsBackForOtherCalls) {
  static constexpr std::uint32_t code[] = {0xd4000021, 0x91000400, 0xd4000041, 0xd65f03c0};
  Frame frame(code);
  frame.regs.x[0] = 12;
  frame.regs.x[19] = 35;
  frame.regs.v[17] = {77, 88};
  frame.regs.tpidr = 18;
  const Word sp = frame.regs.sp;
  auto leaf = [](void* opaque, std::uint32_t id, Registers& regs) noexcept {
    if (id != 1 || regs.pc != reinterpret_cast<Word>(code + 1) || regs.sp != *static_cast<const Word*>(opaque)) return false;
    regs.x[0] *= 2;
    return true;
  };
  auto general = [](void*, std::uint32_t id, Registers& r, std::string&) {
    if (id != 2 || r.x[0] != 25) return false;
    r.x[0] += 5;
    return true;
  };
  std::string error;
  ASSERT_TRUE(Invoke(frame.regs, general, &frame.regs.sp, error, leaf)) << error;
  EXPECT_EQ(frame.regs.x[0], 30u);
  EXPECT_EQ(frame.regs.x[19], 35u);
  EXPECT_EQ(frame.regs.v[17][1], 88u);
  EXPECT_EQ(frame.regs.tpidr, 18u);
  EXPECT_EQ(frame.regs.sp, sp);
  frame.regs.pc = reinterpret_cast<Word>(code);
  EXPECT_FALSE(Invoke(frame.regs, nullptr, nullptr, error));
  EXPECT_NE(error.find("Unhandled ARM64 SVC 1"), error.npos);
}

TEST(Arm64Cpu, GprsFloatTlsAndNestedServiceReturn) {
  Frame frame(service_code);
  auto& r = frame.regs;
  r.x[0] = 21;
  r.x[1] = 21;
  r.v[0][0] = Bits(1.25f);
  r.v[1][0] = Bits(2.5f);
  r.x[19] = 0x75526965;
  r.v[8] = {0x0abc, 0x1234};
  r.tpidr = reinterpret_cast<Word>(frame.stack);
  const auto initial_sp = r.sp;
  std::string error;
  ASSERT_TRUE(Invoke(r, ServiceAndReenter, frame.stack, error)) << error;
  EXPECT_EQ(r.x[0], 64u);
  EXPECT_EQ(r.x[19], 0x75526965u);
  EXPECT_EQ(r.v[8][1], 0x1234u);
  EXPECT_EQ(r.tpidr, reinterpret_cast<Word>(frame.stack));
  EXPECT_EQ(r.sp, initial_sp);
}

TEST(Arm64Cpu, ReportsErrorsAndSupportsRepeatedCalls) {
  constexpr std::uint32_t undefined[] = {0};
  constexpr std::uint32_t load[] = {0xf9400000, 0xd65f03c0};
  std::string error;
  Frame frame(undefined);
  Invalidate(frame.regs.pc, sizeof(undefined));
  EXPECT_FALSE(Invoke(frame.regs, nullptr, nullptr, error));
  EXPECT_FALSE(error.empty());
  Frame bad_read(load);
  Invalidate(bad_read.regs.pc, sizeof(load));
  EXPECT_FALSE(Invoke(bad_read.regs, nullptr, nullptr, error));
  EXPECT_NE(error.find("memory error"), error.npos);
  bad_read.regs.pc = reinterpret_cast<Word>(load);
  bad_read.regs.x[0] = 0x00007ffffffff000ULL;
  EXPECT_FALSE(Invoke(bad_read.regs, nullptr, nullptr, error));
  EXPECT_NE(error.find("memory error"), error.npos);
  frame.regs.pc = reinterpret_cast<Word>(add);
  frame.regs.sp += 1;
  EXPECT_FALSE(Invoke(frame.regs, nullptr, nullptr, error));
  frame.regs.sp -= 1;
  ASSERT_TRUE(Invoke(frame.regs, nullptr, nullptr, error)) << error;
  EXPECT_TRUE(error.empty());
}

TEST(Arm64Cpu, MemoryFaultPreservesPrecisePcAndWriteback) {
  auto* pages = static_cast<unsigned char*>(VirtualAlloc(nullptr, 8192, MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE));
  ASSERT_NE(pages, nullptr);
  DWORD previous = 0;
  ASSERT_TRUE(VirtualProtect(pages + 4096, 4096, PAGE_NOACCESS, &previous));
  const auto address = reinterpret_cast<Word>(pages + 4092);
  std::array<std::uint32_t, 66> code{};
  const auto entry = reinterpret_cast<Word>(code.data());
  for (unsigned count : {0, 1, 7, 31, 63}) {
    for (unsigned op : {0xf8408401u, 0xf8008401u}) {
      code.fill(0x91000463);
      code[count] = op;
      code[count + 1] = 0xd65f03c0;
      Invalidate(entry, sizeof(code));
      Frame frame(code.data());
      frame.regs.x[0] = address;
      frame.regs.x[1] = 0x0123456789abcdefull;
      std::string error;
      EXPECT_FALSE(Invoke(frame.regs, nullptr, nullptr, error));
      EXPECT_NE(error.find("memory error"), error.npos);
      EXPECT_EQ(frame.regs.pc, entry + count * 4);
      EXPECT_EQ(frame.regs.x[0], address);
      EXPECT_EQ(frame.regs.x[1], 0x0123456789abcdefull);
      EXPECT_EQ(frame.regs.x[3], count);
    }
  }
  Invalidate(entry, sizeof(code));
  EXPECT_TRUE(VirtualFree(pages, 0, MEM_RELEASE));
}

TEST(Arm64Cpu, ConditionalFallthroughCommitsOnlyExecutedInstructions) {
  static constexpr std::uint32_t code[] = {0xb4000060, 0xf9400022, 0x91000442, 0xd65f03c0};
  Word data = 101;
  std::string error;
  for (unsigned n = 0; n < 200; ++n) {
    Frame frame(code);
    frame.regs.x[0] = n & 1;
    frame.regs.x[1] = (n & 1) ? reinterpret_cast<Word>(&data) : 0;
    ASSERT_TRUE(Invoke(frame.regs, nullptr, nullptr, error)) << error;
    EXPECT_EQ(frame.regs.x[2], (n & 1) ? 102u : 0u);
  }
}

TEST(Arm64Cpu, DirectStoreRespectsExclusiveReservation) {
  static constexpr std::uint32_t code[] = {0xc85f7c01, 0xf9000003, 0xc8027c01, 0xd65f03c0};
  Word data = 25;
  Frame frame(code);
  frame.regs.x[0] = reinterpret_cast<Word>(&data);
  frame.regs.x[3] = 25;
  std::string error;
  ASSERT_TRUE(Invoke(frame.regs, nullptr, nullptr, error)) << error;
  EXPECT_EQ(frame.regs.x[2], 1u);
  EXPECT_EQ(data, 25u);
}

TEST(Arm64Cpu, ExceptionClearsExclusiveReservation) {
  static constexpr std::uint32_t instructions[] = {0xc85f7c01, 0xd4000021, 0xc8027c01, 0xd65f03c0};
  Word data = 42;
  Frame frame(instructions);
  frame.regs.x[0] = reinterpret_cast<Word>(&data);
  auto leaf = [](void*, std::uint32_t id, Registers&) noexcept { return id == 1; };
  std::string error;
  ASSERT_TRUE(Invoke(frame.regs, nullptr, nullptr, error, leaf)) << error;
  EXPECT_EQ(frame.regs.x[2], 1u);
  EXPECT_EQ(data, 42u);
}

TEST(Arm64Cpu, DirectCodeAndHelperBlocksAgreeOnPcAndRegisterWidths) {
  static constexpr std::uint32_t instructions[] = {
      0xd28000a0, 0x52800001, 0x0b000021, 0xf1000400, 0x54ffffc1,
      0x10000002, 0x910003e3, 0x2a0103e4, 0xd65f03c0};
  Frame frame(instructions);
  frame.regs.x[4] = ~Word{};
  std::string error;
  ASSERT_TRUE(Invoke(frame.regs, nullptr, nullptr, error)) << error;
  EXPECT_EQ(frame.regs.x[0], 0u);
  EXPECT_EQ(frame.regs.x[1], 15u);
  EXPECT_EQ(frame.regs.x[2], reinterpret_cast<Word>(instructions + 5));
  EXPECT_EQ(frame.regs.x[3], frame.regs.sp);
  EXPECT_EQ(frame.regs.x[4], 15u);
}

TEST(Arm64Cpu, HotLoopTracksBranchFlagsAcrossDispatchBudgets) {
  static constexpr std::uint32_t code[] = {0x91000421, 0xf1000400, 0x54ffffc1, 0xd65f03c0};
  for (Word n : {1, 31, 32, 33, 64, 1025}) {
    Frame frame(code);
    frame.regs.x[0] = n;
    std::string error;
    ASSERT_TRUE(Invoke(frame.regs, nullptr, nullptr, error)) << error;
    EXPECT_EQ(frame.regs.x[0], 0u);
    EXPECT_EQ(frame.regs.x[1], n);
    EXPECT_EQ(frame.regs.pstate & 0xf0000000u, 0x60000000u);
  }
}

TEST(Arm64Cpu, InvalidatesModifiedCodeAndReleasesCallbacks) {
  std::uint32_t instructions[] = {0x91000400, 0xd65f03c0};
  Frame frame(instructions);
  std::string error;
  const auto entry = frame.regs.pc;
  Invalidate(entry, sizeof(instructions));
  ASSERT_TRUE(Invoke(frame.regs, nullptr, nullptr, error)) << error;
  EXPECT_EQ(frame.regs.x[0], 1u);
  instructions[0] = 0x91000800;
  Invalidate(entry, sizeof(instructions));
  frame.regs.pc = entry;
  ASSERT_TRUE(Invoke(frame.regs, nullptr, nullptr, error)) << error;
  EXPECT_EQ(frame.regs.x[0], 3u);
  Invalidate(entry, sizeof(instructions));
  ReleaseThread();
}

TEST(Arm64Cpu, ExclusiveLoadStoreSurvivesOversubscription) {
  constexpr unsigned workers = 24;
  constexpr unsigned iterations = 256;
  alignas(16) Word count = 0;
  std::atomic<bool> go{};
  std::atomic<unsigned> failed{};
  std::vector<std::thread> threads;
  for (unsigned i = 0; i < workers; ++i) {
    threads.emplace_back([&, i] {
      Frame frame(atomic_add);
      auto& r = frame.regs;
      std::string error;
      r.tpidr = i + 1;
      while (!go) std::this_thread::yield();
      for (unsigned k = 0; k < iterations; ++k) {
        r.pc = reinterpret_cast<Word>(atomic_add);
        r.x[0] = reinterpret_cast<Word>(&count);
        if (!Invoke(r, nullptr, nullptr, error) || r.tpidr != i + 1) {
          ++failed;
          break;
        }
      }
      ReleaseThread();
    });
  }
  go = true;
  for (auto& thread : threads) thread.join();
  EXPECT_EQ(failed.load(), 0u);
  EXPECT_EQ(count, workers * iterations);
}

TEST(Arm64Cpu, CancelsActiveLoopAndStartsAgain) {
  std::atomic<bool> started{};
  std::atomic<bool> done{};
  bool result = false;
  std::string error;
  std::thread worker([&] {
    Frame frame(spin);
    started = true;
    result = Invoke(frame.regs, nullptr, nullptr, error);
    done = true;
  });
  while (!started) std::this_thread::yield();
  for (unsigned n = 0; n < 50; ++n) Invalidate(reinterpret_cast<Word>(spin), sizeof(spin));
  for (unsigned n = 0; !done && n < 200; ++n) {
    std::this_thread::sleep_for(std::chrono::milliseconds(1));
    StopAll();
  }
  worker.join();
  EXPECT_FALSE(result);
  EXPECT_NE(error.find("cancelled"), error.npos);
  Frame next(add);
  ASSERT_TRUE(Invoke(next.regs, nullptr, nullptr, error)) << error;
}
}
}
