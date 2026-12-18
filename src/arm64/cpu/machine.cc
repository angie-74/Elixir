#include "arm64/cpu/machine.h"

#include <windows.h>
#include <intrin.h>
#include <atomic>
#include <condition_variable>
#include <chrono>
#include <cstdio>
#include <cstring>
#include <memory>
#include <mutex>
#include <stdexcept>
#include <type_traits>

#include <dynarmic/interface/A64/a64.h>
#include <dynarmic/interface/A64/config.h>
#include <dynarmic/interface/exclusive_monitor.h>

namespace elixir::arm64::cpu {
namespace {
namespace a64 = Dynarmic::A64;
using u64 = std::uint64_t;
using Vec = a64::Vector;
using Reason = Dynarmic::HaltReason;
constexpr std::size_t kContexts = 8;
constexpr std::uint32_t kReturn = 0xd4000001u | (0xffffu << 5);
constexpr auto kExit = Reason::UserDefined1;
constexpr auto kCancel = Reason::UserDefined2;

int MemoryFilter(DWORD code) {
  return code == EXCEPTION_ACCESS_VIOLATION || code == EXCEPTION_IN_PAGE_ERROR
             ? EXCEPTION_EXECUTE_HANDLER : EXCEPTION_CONTINUE_SEARCH;
}

template<class T> __declspec(noinline) void Transfer(void* out, const void* in) {
  std::memcpy(out, in, sizeof(T));
}

template<class T> bool Read(u64 addr, T& out) {
  if (addr < 65536) return false;
  __try {
    static auto* volatile copy = &Transfer<T>;
    copy(&out, reinterpret_cast<const void*>(addr));
    return true;
  } __except (MemoryFilter(GetExceptionCode())) {
    return false;
  }
}

template<class T> bool Write(u64 addr, const T& data) {
  if (addr < 65536) return false;
  __try {
    static auto* volatile copy = &Transfer<T>;
    copy(reinterpret_cast<void*>(addr), &data);
    return true;
  } __except (MemoryFilter(GetExceptionCode())) {
    return false;
  }
}

template<class T> __declspec(noinline) bool Compare(u64 addr, T data, T expected) {
  bool result = false;
  if constexpr (std::is_same_v<T, Vec>) {
    alignas(16) long long pair[2] = {static_cast<long long>(expected[0]), static_cast<long long>(expected[1])};
    result = _InterlockedCompareExchange128(reinterpret_cast<volatile long long*>(addr),
        static_cast<long long>(data[1]), static_cast<long long>(data[0]), pair) != 0;
  } else {
    std::atomic_ref<T> cell(*reinterpret_cast<T*>(addr));
    result = cell.compare_exchange_strong(expected, data);
  }
  return result;
}

template<class T> bool Replace(u64 addr, T data, T expected, bool& result) {
  if (addr < 65536 || addr % sizeof(T) != 0) return false;
  __try {
    static auto* volatile perform = &Compare<T>;
    result = perform(addr, data, expected);
    return true;
  } __except (MemoryFilter(GetExceptionCode())) {
    return false;
  }
}

struct Core : a64::UserCallbacks {
  std::unique_ptr<a64::Jit> jit;
  u64 tpidr = 0;
  enum class Stop { None, Svc, Fault, Undefined, Rejected };
  Stop stop{};
  u64 detail = 0;
  unsigned reason = 0;
  bool leased = false;

  Core(Dynarmic::ExclusiveMonitor& monitor, std::size_t index) {
    a64::UserConfig config;
    config.callbacks = this;
    config.processor_id = index;
    config.global_monitor = &monitor;
    config.tpidr_el0 = &tpidr;
    config.code_cache_size = 16u << 20;
    config.cntfrq_el0 = 1000000000;
    config.enable_cycle_counting = true;
    config.wall_clock_cntpct = true;
    config.check_halt_on_memory_access = true;
    jit = std::make_unique<a64::Jit>(config);
  }

  void Halt(Stop why, u64 value, unsigned code = 0) {
    if (stop == Stop::None) {
      stop = why;
      detail = value;
      reason = code;
    }
    jit->HaltExecution(why == Stop::Fault ? Reason::MemoryAbort : kExit);
  }

  std::optional<std::uint32_t> MemoryReadCode(u64 addr) override {
    std::uint32_t word;
    if (addr % 4 || !Read(addr, word)) return std::nullopt;
    return word;
  }

  template<class T> T Load(u64 addr) {
    T result{};
    if (!Read(addr, result)) Halt(Stop::Fault, addr);
    return result;
  }
  template<class T> void Store(u64 addr, T data) {
    if (!Write(addr, data)) Halt(Stop::Fault, addr);
  }
  template<class T> bool Exclusive(u64 addr, T data, T expected) {
    bool result = false;
    if (!Replace(addr, data, expected, result)) Halt(Stop::Fault, addr);
    return result;
  }

#define ARM64_MEMORY(N, T) \
  T MemoryRead##N(u64 addr) override { return Load<T>(addr); } \
  void MemoryWrite##N(u64 addr, T data) override { Store(addr, data); } \
  bool MemoryWriteExclusive##N(u64 addr, T data, T old) override { return Exclusive(addr, data, old); }
  ARM64_MEMORY(8, std::uint8_t)
  ARM64_MEMORY(16, std::uint16_t)
  ARM64_MEMORY(32, std::uint32_t)
  ARM64_MEMORY(64, std::uint64_t)
  ARM64_MEMORY(128, Vec)
#undef ARM64_MEMORY

  void InterpreterFallback(u64 pc, std::size_t) override { Halt(Stop::Rejected, pc, MemoryReadCode(pc).value_or(0)); }
  void ExceptionRaised(u64 pc, a64::Exception exception) override { Halt(Stop::Undefined, pc, unsigned(exception)); }
  void CallSVC(std::uint32_t n) override { Halt(Stop::Svc, n); }
  void AddTicks(u64) override {}
  u64 GetTicksRemaining() override { return 65536; }
  u64 GetCNTPCT() override {
    return static_cast<u64>(std::chrono::duration_cast<std::chrono::nanoseconds>(
        std::chrono::steady_clock::now().time_since_epoch()).count());
  }

  void Install(const Registers& r) {
    tpidr = r.tpidr;
    jit->SetRegisters(r.x);
    jit->SetVectors(r.v);
    jit->SetSP(r.sp);
    jit->SetPC(r.pc);
    jit->SetFpcr(r.fpcr);
    jit->SetFpsr(r.fpsr);
    jit->SetPstate(r.pstate);
    jit->ClearExclusiveState();
  }

  void Capture(Registers& r) {
    r.x = jit->GetRegisters();
    r.v = jit->GetVectors();
    r.sp = jit->GetSP();
    r.pc = jit->GetPC();
    r.tpidr = tpidr;
    r.fpcr = jit->GetFpcr();
    r.fpsr = jit->GetFpsr();
    r.pstate = jit->GetPstate();
  }

};

struct Waiter {
  std::condition_variable ready;
  std::size_t slot = kContexts;
  Waiter* next = nullptr;
};

struct Registry {
  Dynarmic::ExclusiveMonitor monitor{kContexts};
  std::mutex lock;
  std::array<std::unique_ptr<Core>, kContexts> engines{};
  Waiter* first = nullptr;
  Waiter* last = nullptr;
  std::atomic<u64> epoch{};
};

Registry& Global() {
  static Registry* registry = new Registry;
  return *registry;
}

struct Thread {
  std::size_t preferred = 0;
  std::size_t depth = 0;
  u64 epoch = 0;
};

thread_local Thread local;

class Slice {
 public:
  Slice() {
    std::unique_lock lock(registry.lock);
    auto& engines = registry.engines;
    index = local.preferred;
    if (engines[index] && engines[index]->leased) {
      index = 0;
      while (index < kContexts && engines[index] && engines[index]->leased) ++index;
    }
    if (index == kContexts) {
      Waiter waiting;
      if (registry.last) registry.last->next = &waiting;
      else registry.first = &waiting;
      registry.last = &waiting;
      waiting.ready.wait(lock, [&] { return waiting.slot < kContexts; });
      index = waiting.slot;
    } else {
      if (!engines[index]) engines[index] = std::make_unique<Core>(registry.monitor, index);
      engines[index]->leased = true;
    }
    local.preferred = index;
  }
  Slice(const Slice&) = delete;
  Slice& operator=(const Slice&) = delete;
  ~Slice() {
    registry.monitor.ClearProcessor(index);
    std::lock_guard lock(registry.lock);
    if (auto* waiting = registry.first) {
      registry.first = waiting->next;
      if (!registry.first) registry.last = nullptr;
      waiting->slot = index;
      waiting->ready.notify_one();
    } else {
      registry.engines[index]->leased = false;
    }
  }
  Core& engine() { return *registry.engines[index]; }
 private:
  Registry& registry = Global();
  std::size_t index{};
};

bool Run(Registers& regs, Service service, void* context, std::string& error) {
  auto& registry = Global();
  if (!local.depth) local.epoch = registry.epoch.load();
  struct Guard {
    Guard() { ++local.depth; }
    ~Guard() { --local.depth; }
  } guard;
  regs.x[30] = reinterpret_cast<u64>(&kReturn);
  for (;;) {
    std::uint32_t immediate = 0;
    {
      Slice slice;
      auto& core = slice.engine();
      core.stop = Core::Stop::None;
      core.Install(regs);
      core.jit->ClearHalt(kCancel | kExit | Reason::MemoryAbort);
      if (local.epoch != registry.epoch.load()) {
        error = "ARM64 invocation cancelled";
        return false;
      }
      const auto halt = core.jit->Run();
      core.Capture(regs);
      if (local.epoch != registry.epoch.load() || (halt & kCancel) != Reason{}) {
        error = "ARM64 invocation cancelled";
        return false;
      }
      if (core.stop == Core::Stop::None && (halt == Reason{} || (halt & Reason::CacheInvalidation) != Reason{})) continue;
      if (core.stop == Core::Stop::Undefined && core.reason == unsigned(a64::Exception::Yield)) {
        regs.pc = core.detail + 4;
        SwitchToThread();
        continue;
      }
      if (core.stop == Core::Stop::Rejected && (core.reason & 0xffffffe0u) == 0xd53be040u) {
        const auto index = core.reason & 31u;
        if (index != 31) regs.x[index] = core.GetCNTPCT();
        regs.pc = core.detail + 4;
        continue;
      }
      if (core.stop != Core::Stop::Svc) {
        char text[192];
        std::snprintf(text, sizeof(text), "ARM64 %s at 0x%llx (pc=0x%llx, code=%u)",
            core.stop == Core::Stop::Fault ? "memory error" :
            core.stop == Core::Stop::Rejected ? "unsupported instruction" :
            core.stop == Core::Stop::Undefined ? "exception" : "unexpected halt",
            core.detail, regs.pc, core.reason);
        error = text;
        return false;
      }
      immediate = static_cast<std::uint32_t>(core.detail);
    }
    if (immediate == 0xffff && regs.pc == reinterpret_cast<u64>(&kReturn) + 4) return true;
    if (!service) {
      error = "Unhandled ARM64 SVC " + std::to_string(immediate);
      return false;
    }
    if (!service(context, immediate, regs, error)) {
      if (error.empty()) error = "ARM64 service rejected";
      return false;
    }
  }
}
}

bool Invoke(Registers& regs, Service service, void* context, std::string& error) {
  error.clear();
  if (!regs.pc || (regs.pc % 4) || (regs.sp % 16)) {
    error = "Invalid ARM64 entry point or stack alignment";
    return false;
  }
  try {
    return Run(regs, service, context, error);
  } catch (const std::exception& ex) {
    error = std::string("ARM64 translator: ") + ex.what();
    return false;
  }
}

void StopAll() noexcept {
  auto& registry = Global();
  std::lock_guard lock(registry.lock);
  ++registry.epoch;
  for (const auto& engine : registry.engines) if (engine && engine->leased) engine->jit->HaltExecution(kCancel);
}

void Invalidate(u64 address, std::size_t bytes) {
  if (!bytes) return;
  auto& registry = Global();
  std::lock_guard lock(registry.lock);
  for (const auto& engine : registry.engines) if (engine) engine->jit->InvalidateCacheRange(address, bytes);
}

void ReleaseThread() noexcept {
  if (!local.depth) local = {};
}

}
