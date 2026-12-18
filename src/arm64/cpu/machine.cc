#include "arm64/cpu/machine.h"
#include "elixir_runtime/startup_trace.h"

#include <windows.h>
#include <intrin.h>
#include <atomic>
#include <chrono>
#include <cstdio>
#include <cstring>
#include <exception>
#include <type_traits>

namespace elixir::arm64::cpu {
namespace {
using u64 = std::uint64_t;
using Vec = std::array<u64, 2>;
constexpr std::uint32_t kReturn = 0xd4000001u | (0xffffu << 5);
static_assert(offsetof(Registers, v) == 256 && offsetof(Registers, sp) == 768 &&
              offsetof(Registers, pc) == 776 && offsetof(Registers, pstate) == 800 && sizeof(Registers) == 816);

struct Invocation {
  Service service;
  LeafService leaf;
  void* context;
  std::string& error;
};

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

template<class T>
int Cas(u64 address, const void* expected, const void* data) {
  T before, after;
  std::memcpy(&before, expected, sizeof(T));
  std::memcpy(&after, data, sizeof(T));
  bool changed = false;
  return Replace(address, after, before, changed) ? int(changed) : -1;
}

template<class T>
bool Get(u64 address, void* out) {
  T value;
  if (!Read(address, value)) return false;
  std::memcpy(out, &value, sizeof(T));
  return true;
}

template<class T>
bool Put(u64 address, const void* data) {
  T value;
  std::memcpy(&value, data, sizeof(T));
  return Write(address, value);
}
}

extern "C" bool arm_read(u64 address, void* out, unsigned bytes) {
  switch (bytes) {
    case 1: return Get<std::uint8_t>(address, out);
    case 2: return Get<std::uint16_t>(address, out);
    case 4: return Get<std::uint32_t>(address, out);
    case 8: return Get<u64>(address, out);
    case 16: return Get<Vec>(address, out);
    default: return false;
  }
}

extern "C" bool arm_write(u64 address, const void* data, unsigned bytes) {
  switch (bytes) {
    case 1: return Put<std::uint8_t>(address, data);
    case 2: return Put<std::uint16_t>(address, data);
    case 4: return Put<std::uint32_t>(address, data);
    case 8: return Put<u64>(address, data);
    case 16: return Put<Vec>(address, data);
    default: return false;
  }
}

extern "C" int arm_cas(u64 address, const void* expected, const void* data, unsigned bytes) {
  switch (bytes) {
    case 1: return Cas<std::uint8_t>(address, expected, data);
    case 2: return Cas<std::uint16_t>(address, expected, data);
    case 4: return Cas<std::uint32_t>(address, expected, data);
    case 8: return Cas<u64>(address, expected, data);
    case 16: return Cas<Vec>(address, expected, data);
    default: return -1;
  }
}

template<class T>
bool GuardedTransfer(void* out, const void* in) {
  __try {
    static auto* volatile copy = &Transfer<T>;
    copy(out, in);
    return true;
  } __except (MemoryFilter(GetExceptionCode())) {
    return false;
  }
}

#define FIXED_TRANSFER(BYTES, T) \
  extern "C" bool arm_read_##BYTES(u64 address, void* out) { \
    return address >= 65536 && GuardedTransfer<T>(out, reinterpret_cast<const void*>(address)); \
  } \
  extern "C" bool arm_write_##BYTES(u64 address, const void* input) { \
    return address >= 65536 && GuardedTransfer<T>(reinterpret_cast<void*>(address), input); \
  }
FIXED_TRANSFER(1, std::uint8_t)
FIXED_TRANSFER(2, std::uint16_t)
FIXED_TRANSFER(4, std::uint32_t)
FIXED_TRANSFER(8, u64)
FIXED_TRANSFER(16, Vec)
#undef FIXED_TRANSFER

template<class T>
__declspec(noinline) u64 FetchValue(u64 address) {
  T value;
  std::memcpy(&value, reinterpret_cast<const void*>(address), sizeof(T));
  return value;
}

template<class T>
u64 Fetch(u64 address) {
  if (address < 65536) return UINT64_MAX;
  __try {
    static auto* volatile load = &FetchValue<T>;
    return load(address);
  } __except (MemoryFilter(GetExceptionCode())) {
    return UINT64_MAX;
  }
}

extern "C" u64 arm_fetch_1(u64 address) { return Fetch<std::uint8_t>(address); }
extern "C" u64 arm_fetch_2(u64 address) { return Fetch<std::uint16_t>(address); }
extern "C" u64 arm_fetch_4(u64 address) { return Fetch<std::uint32_t>(address); }

struct RunArgs {
  void* cpu;
  std::uintptr_t block;
  const void* slots;
  std::uint64_t ret;
  std::uint64_t epoch;
  std::uint64_t generation;
  unsigned budget;
  unsigned fault_offset;
  std::uint64_t fault_address;
};

static_assert(offsetof(RunArgs, fault_offset) == 52 && offsetof(RunArgs, fault_address) == 56 && sizeof(RunArgs) == 64);

static int DispatchFault(EXCEPTION_POINTERS* info, std::uintptr_t entry, RunArgs* args,
                         std::size_t size) noexcept {
  const auto& record = *info->ExceptionRecord;
  const auto& context = *info->ContextRecord;
  if ((record.ExceptionCode != EXCEPTION_ACCESS_VIOLATION && record.ExceptionCode != EXCEPTION_IN_PAGE_ERROR) ||
      record.NumberParameters < 2 || record.ExceptionInformation[0] > 1 ||
      context.Rip - entry >= size || context.Rbx != reinterpret_cast<std::uintptr_t>(args->cpu))
    return EXCEPTION_CONTINUE_SEARCH;
  if (context.Rip - entry < 256 || (context.Rdx >> 32) > 252 || (context.Rdx >> 32 & 3) != 0)
    return EXCEPTION_CONTINUE_SEARCH;
  args->fault_offset = static_cast<unsigned>(context.Rdx >> 32);
  args->fault_address = context.Rax;
  return EXCEPTION_EXECUTE_HANDLER;
}

extern "C" __declspec(noinline) bool arm_dispatch(std::uintptr_t entry, RunArgs* args, std::size_t size) {
  __try {
    reinterpret_cast<void (*)(RunArgs*)>(entry)(args);
    return true;
  } __except (DispatchFault(GetExceptionInformation(), entry, args, size)) {
    return false;
  }
}

extern "C" u64 arm_clock() {
  return static_cast<u64>(std::chrono::duration_cast<std::chrono::nanoseconds>(
      std::chrono::steady_clock::now().time_since_epoch()).count());
}

extern "C" bool arm_leaf(Invocation* call, unsigned immediate, Registers* regs) noexcept {
  return call->leaf && call->leaf(call->context, immediate, *regs);
}

extern "C" bool arm_service(Invocation* call, unsigned immediate, Registers* regs) noexcept {
  try {
    trace::Scope host_service("arm.host", 1500);
    if (!call->service) {
      call->error = "Unhandled ARM64 SVC " + std::to_string(immediate);
      return false;
    }
    if (call->service(call->context, immediate, *regs, call->error)) return true;
    if (call->error.empty()) call->error = "ARM64 service rejected";
  } catch (const std::exception& e) {
    call->error = e.what();
  } catch (...) {
    call->error = "ARM64 service failed";
  }
  return false;
}

extern "C" bool arm_tracing() { return trace::Enabled(); }

extern "C" void arm_metrics(u64 blocks, u64 compiled, u64 compile_us, u64 lock_us, u64 bytes) {
  trace::Counter("jit.entries", blocks);
  trace::Counter("jit.compiled", compiled);
  trace::Counter("jit.compile_us", compile_us);
  trace::Counter("jit.lock_us", lock_us);
  trace::Counter("jit.bytes", bytes);
}

extern "C" unsigned arm_run(Registers*, Invocation*, u64, u64*);
extern "C" void arm_stop();
extern "C" void arm_invalidate(u64, std::size_t);
extern "C" void arm_release();
extern "C" bool arm_cache_stats(u64* values);

bool Invoke(Registers& regs, Service service, void* context, std::string& error, LeafService leaf) {
  error.clear();
  if (!regs.pc || (regs.pc % 4) || (regs.sp % 16)) {
    error = "Invalid ARM64 entry point or stack alignment";
    return false;
  }
  Invocation call{service, leaf, context, error};
  u64 detail = 0;
  regs.x[30] = reinterpret_cast<u64>(&kReturn);
  trace::Scope translated("arm.invoke", 2500);
  const auto status = arm_run(&regs, &call, regs.x[30], &detail);
  if (!status) return true;
  if (error.empty()) {
    char text[192];
    std::snprintf(text, sizeof(text), "ARM64 %s at 0x%llx (pc=0x%llx)",
                  status == 2 ? "memory error" : status == 3 ? "unsupported instruction" :
                  status == 4 ? "invocation cancelled" : "translation failed", detail, regs.pc);
    error = text;
  }
  return false;
}

std::string CacheReport() {
  u64 values[5]{};
  if (!arm_cache_stats(values)) return {};
  char text[224];
  std::snprintf(text, sizeof(text), "ARM64 translation cache: %llu MiB used, %llu committed, %llu limit; "
                                    "%llu resets for capacity, %llu for modified code",
                values[0] >> 20, values[1] >> 20, values[2] >> 20, values[3], values[4]);
  return text;
}

void StopAll() noexcept { arm_stop(); }
void Invalidate(u64 address, std::size_t bytes) { if (bytes) arm_invalidate(address, bytes); }
void ReleaseThread() noexcept { arm_release(); }
}
