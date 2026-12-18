#include "elixir_runtime/startup_trace.h"
#include "arm64/internal.h"
#include "arm64/opensl.h"
#include "abi/sysv_abi.h"

#include <windows.h>
#include <algorithm>
#include <cstring>
#include <new>
#include <sstream>

namespace elixir::arm64 {
extern "C" RegisterService arm_register_service(const char*, std::size_t);
namespace {
constexpr unsigned kService = 0xe11;
constexpr Word kStackSize = 4u << 20;
constexpr Word kTlsBytes = 1u << 20;
constexpr Word kStaticTls = 65536;
std::atomic<Machine*> active{};
std::mutex init_mutex;
constexpr std::uint32_t kRet = 0xd65f03c0;
alignas(16) const std::uint32_t tlsdesc[]{0xf9400400, kRet};
alignas(16) const std::uint32_t weak_tlsdesc[]{0xf9400400, 0xd53bd041, 0xcb010000, kRet};

std::string At(const Machine& m, Word address) {
  std::ostringstream text;
  if (m.image && m.image->Contains(address)) text << m.image->soname() << "+0x" << std::hex << address - m.image->load_bias();
  else text << "unmapped guest location";
  return text.str();
}

constexpr Word kStackArgumentBytes = sizeof(CallFrame::overflow) - 2 * sizeof(Word);

__declspec(noinline) void CopyStackWords(Word* output, Word sp, Word available) {
  const auto* input = reinterpret_cast<const void*>(sp);
  if (available >= kStackArgumentBytes) {
    std::memcpy(output, input, kStackArgumentBytes);
  } else {
    auto* bytes = reinterpret_cast<unsigned char*>(output);
    if (available) std::memcpy(bytes, input, available);
    std::memset(bytes + available, 0, kStackArgumentBytes - available);
  }
}

bool ReadStackArguments(CallFrame& frame, Word sp, Word available) {
  __try {
    static auto* volatile copy = &CopyStackWords;
    copy(frame.overflow + 2, sp, available);
    return true;
  } __except (GetExceptionCode() == EXCEPTION_ACCESS_VIOLATION || GetExceptionCode() == EXCEPTION_IN_PAGE_ERROR
                 ? EXCEPTION_EXECUTE_HANDLER : EXCEPTION_CONTINUE_SEARCH) {
    return false;
  }
}

struct Hook {
  const char* name;
  unsigned argument;
};
constexpr Hook callback_args[]{
    {"__system_property_read_callback", 2}, {"__system_property_foreach", 1}, {"qsort_r", 4},
    {"pthread_create", 3}, {"pthread_key_create", 2}, {"pthread_once", 2}, {"__cxa_atexit", 1},
    {"__cxa_thread_atexit_impl", 1}, {"atexit", 1}, {"bsearch", 5}, {"qsort", 4},
    {"ALooper_addFd", 5}, {"AChoreographer_postFrameCallback", 2},
    {"AChoreographer_postFrameCallback64", 2}, {"AChoreographer_postFrameCallbackDelayed", 2},
    {"AChoreographer_postFrameCallbackDelayed64", 2}, {"AChoreographer_postVsyncCallback", 2},
    {"AChoreographer_registerRefreshRateCallback", 2}, {"AChoreographer_unregisterRefreshRateCallback", 2},
};
constexpr Hook va_args[]{
    {"vsnprintf", 4}, {"vsprintf", 3}, {"__vsprintf_chk", 5}, {"__vsnprintf_chk", 6},
    {"vfscanf", 3}, {"vsscanf", 3}, {"vfprintf", 3}, {"vprintf", 2}, {"vasprintf", 3}, {"__android_log_vprint", 4}
};
}

thread_local GuestStack Machine::stack{};

GuestStack::GuestStack() {
  memory = static_cast<unsigned char*>(VirtualAlloc(nullptr, kStackSize + kTlsBytes + 65536,
                                                    MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE));
  if (!memory) return;
  DWORD old = 0;
  VirtualProtect(memory, 65536, PAGE_NOACCESS, &old);
  base = reinterpret_cast<Word>(memory + 65536);
  cursor = end = base + kStackSize;
}

GuestStack::~GuestStack() {
  if (memory) VirtualFree(memory, 0, MEM_RELEASE);
}

Machine::Machine(Lookup lookup) : api(lookup) {
  for (auto& stub : stubs) stub = {0xd4000001u | (kService << 5), kRet};
}

void Machine::Report(const std::string& error) {
  if (api.log) api.log(error.c_str());
}

void* Machine::Host(const char* lib, const char* name) {
  if (!api.symbol) return nullptr;
  if (lib && *lib) {
    if (auto* entry = api.symbol(api.context, lib, name)) return entry;
  }
  for (const auto& dependency : image->needed()) {
    if (auto* entry = api.symbol(api.context, dependency.c_str(), name)) return entry;
  }
  return nullptr;
}

Word Machine::Import(std::string_view name, void* address, unsigned index) {
  std::lock_guard lock(mutex);
  const GateKey key{name, address, index};
  if (auto it = gate_ids.find(key); it != gate_ids.end()) return reinterpret_cast<Word>(&stubs[it->second]);
  const unsigned next = stub_count.load(std::memory_order_relaxed);
  if (next >= kSlots) return 0;
  auto& gate = gates[next];
  gate.name = name;
  gate.kind = ClassifyGate(name);
  gate.fn = address;
  if (address && gate.kind == GateKind::kHost && api.symbol) {
    auto handler = arm_register_service(gate.name.data(), gate.name.size());
    if (handler && address == api.symbol(api.context, "libc.so", gate.name.c_str())) gate.registers = handler;
  }
  gate.index = index;
  for (const auto& hook : callback_args) if (name == hook.name) gate.callback = hook.argument;
  for (const auto& hook : va_args) if (name == hook.name) gate.va_list = hook.argument;
  gate_ids.emplace(GateKey{gate.name, address, index}, next);
  stub_count.store(next + 1, std::memory_order_release);
  return reinterpret_cast<Word>(&stubs[next]);
}

bool Machine::Open(const std::filesystem::path& library, std::string& error) {
  trace::Scope mapping("elf.map_and_parse");
  image = elf::Image::Open(library, &error);
  mapping.End();
  trace::Scope dependencies("elf.dependencies");
  if (!image) return false;
  if (image->tls().alignment > kStaticTls || image->tls().skew >= kStaticTls ||
      image->tls().size > kTlsBytes - kStaticTls * 2 - image->tls().skew) {
    error = "ARM64 TLS template exceeds the supported layout";
    return false;
  }
  for (const auto& name : image->needed()) {
    if (!api.library || !api.library(api.context, name.c_str())) {
      error = "ARM64 dependency not found: " + name;
      return false;
    }
  }
  gate_ids.reserve(std::min<std::size_t>(kSlots, image->imports().size() + 256));
  const auto guard = Host("libc.so", "__stack_chk_guard");
  if (guard) std::memcpy(&canary, guard, sizeof(canary));
  if (api.symbol) key_lookup = api.symbol(api.context, "libc.so", "pthread_getspecific");
  if (key_lookup) {
    const auto entry = Import("pthread_getspecific", key_lookup);
    if (entry) key_return = entry + sizeof(std::uint32_t);
  }
  elf::LinkOptions link;
  link.tp_offset = kStaticTls + image->tls().skew;
  link.tlsdesc_resolver = reinterpret_cast<Word>(tlsdesc);
  link.tlsdesc_weak_resolver = reinterpret_cast<Word>(weak_tlsdesc);
  link.resolve = [&](const elf::Symbol& symbol) -> elf::Resolution {
    auto* host = Host(symbol.library.c_str(), symbol.name.c_str());
    if (!host || symbol.tls()) return {};
    if (symbol.type == 1) return {reinterpret_cast<Word>(host)};
    return {Import(symbol.name, host)};
  };
  link.invoke_resolver = [&](Word entry) {
    Registers regs;
    regs.pc = entry;
    return Call(regs, error) ? regs.x[0] : Word{};
  };
  dependencies.End();
  trace::Scope relocation("elf.relocation");
  if (!image->Relocate(link, &error)) return false;
  relocation.End();
  Report("ARM64 linked " + std::to_string(image->imports().size()) + " imports from " +
         std::to_string(image->needed().size()) + " dependencies");
  std::size_t count = 0;
  trace::Scope constructors("elf.constructors");
  for (const auto address : image->constructors()) {
    if (!address || address == UINT64_MAX) continue;
    Registers regs;
    regs.pc = address;
    if (!Call(regs, error)) {
      error = "ARM64 constructor " + std::to_string(count) + " at " + At(*this, address) + ": " + error;
      return false;
    }
    ++count;
  }
  Report("ARM64 completed " + std::to_string(count) + " constructors");
  return true;
}

bool Machine::Call(Registers& regs, std::string& error, const Word* extra, unsigned count) {
  if (stopping.load(std::memory_order_acquire)) {
    error = "ARM64 guest stopped";
    return false;
  }
  if (!image->Executable(regs.pc)) {
    error = "ARM64 invalid entry " + At(*this, regs.pc);
    return false;
  }
  auto& s = stack;
  if (!s.memory || s.depth >= 64 || s.cursor < s.base + 16384 || s.cursor > s.end || count > 32) {
    error = "ARM64 guest stack unavailable";
    return false;
  }
  if (!s.tp) {
    s.tp = s.end + kStaticTls;
    auto* slots = reinterpret_cast<Word*>(s.tp);
    slots[0] = s.tp;
    slots[5] = canary;
    auto* block = reinterpret_cast<void*>(s.tp + kStaticTls + image->tls().skew);
    if (image->tls().size && !image->CopyTls(block, image->tls().size)) {
      error = "ARM64 thread-local storage unavailable";
      return false;
    }
  }
  const auto saved = s.cursor;
  regs.tpidr = s.tp;
  regs.sp = (saved - 0x200) & ~Word{15};
  if (count) std::memcpy(reinterpret_cast<void*>(regs.sp), extra, count * sizeof(Word));
  ++s.depth;
  s.cursor = regs.sp;
  const bool ok = cpu::Invoke(regs, Service, this, error, TryRegisterCall);
  s.cursor = saved;
  --s.depth;
  return ok;
}

bool Machine::TryRegisterCall(void* context, std::uint32_t id, Registers& regs) noexcept {
  auto& self = *static_cast<Machine*>(context);
  if (id != kService || (regs.sp & 15) || regs.sp < 65536 || self.stopping.load(std::memory_order_relaxed)) return false;
  if (self.key_return && regs.pc == self.key_return) {
    regs.x[0] = reinterpret_cast<Word>(
        abi::CallGuest<void*(std::int32_t)>(self.key_lookup, static_cast<std::int32_t>(regs.x[0])));
  } else {
    const auto delta = regs.pc - 4 - reinterpret_cast<Word>(self.stubs.data());
    const auto idx = delta / sizeof(self.stubs[0]);
    if (delta % sizeof(self.stubs[0]) || idx >= self.stub_count.load(std::memory_order_acquire)) return false;
    const auto& gate = self.gates[idx];
    if (!gate.registers) return false;
    gate.registers(gate.fn, regs.x.data());
  }
  regs.pc = regs.x[30];
  return true;
}

bool Machine::Service(void* context, std::uint32_t id, Registers& regs, std::string& error) {
  auto& self = *static_cast<Machine*>(context);
  if (self.stopping.load(std::memory_order_relaxed)) return false;
  if (id == 0) return self.Syscall(regs, error);
  const auto delta = regs.pc - 4 - reinterpret_cast<Word>(self.stubs.data());
  const auto idx = delta / sizeof(self.stubs[0]);
  if (id != kService || delta % sizeof(self.stubs[0]) ||
      idx >= self.stub_count.load(std::memory_order_acquire)) {
    error = "unknown ARM64 service";
    return false;
  }
  const auto& gate = self.gates[idx];
  Word available = 0;
  if (regs.sp >= stack.base && regs.sp <= stack.end) {
    available = stack.end - regs.sp;
    stack.cursor = regs.sp;
  } else {
    MEMORY_BASIC_INFORMATION page{};
    if (!VirtualQuery(reinterpret_cast<void*>(regs.sp), &page, sizeof(page)) || page.State != MEM_COMMIT ||
        (page.Protect & (PAGE_GUARD | PAGE_NOACCESS)) || !(page.Protect & (PAGE_READWRITE | PAGE_WRITECOPY))) {
      error = "invalid ARM64 stack calling " + gate.name;
      return false;
    }
    available = reinterpret_cast<Word>(page.BaseAddress) + page.RegionSize - regs.sp;
    static std::once_flag first_stack;
    std::call_once(first_stack, [&] { self.Report("ARM64 guest switched to a separate stack during " + gate.name); });
  }
  if (regs.sp & 15) {
    error = "misaligned ARM64 stack calling " + gate.name;
    return false;
  }
  CallFrame frame;
  std::memcpy(frame.gp, regs.x.data(), sizeof(frame.gp));
  std::memcpy(frame.fp, regs.v.data(), sizeof(frame.fp));
  frame.overflow[0] = regs.x[6];
  frame.overflow[1] = regs.x[7];
  if (!ReadStackArguments(frame, regs.sp, available)) {
    error = "unreadable ARM64 stack calling " + gate.name;
    return false;
  }
  if (!self.Dispatch(gate, regs, frame, error)) {
    error += " in " + gate.name + " from " + At(self, regs.x[30]);
    return false;
  }
  regs.x[0] = frame.gp[0];
  regs.x[1] = frame.gp[1];
  std::memcpy(regs.v.data(), frame.fp, 32);
  return true;
}

void* Machine::Callback(Word address, bool jni, unsigned arity) {
  if (!address || (address & 3) || arity > 40 || !image || !image->Executable(address)) return nullptr;
  std::lock_guard lock(mutex);
  const auto entries = callbacks.equal_range(address);
  for (auto it = entries.first; it != entries.second; ++it) {
    const auto& entry = it->second;
    if (entry.jni == jni && entry.arity == arity) return entry.proc;
  }
  const auto it = callbacks.emplace(address, CallbackInfo{this, jni, arity, jni && Export("JNI_OnLoad") == address});
  auto& entry = it->second;
  entry.proc = HostEntry(address, Reverse, &entry);
  if (!entry.proc) {
    callbacks.erase(it);
    return nullptr;
  }
  guest_callbacks.emplace(reinterpret_cast<Word>(entry.proc), address);
  return entry.proc;
}

void Machine::Reverse(void* opaque, Word address, CallFrame& frame, const Word* overflow) {
  auto& entry = *static_cast<CallbackInfo*>(opaque);
  auto& self = *entry.machine;
  if (self.stopping.load(std::memory_order_acquire)) {
    frame.gp[0] = 0;
    return;
  }
  Registers regs;
  regs.pc = address;
  std::memcpy(regs.x.data(), frame.gp, sizeof(frame.gp));
  std::memcpy(regs.v.data(), frame.fp, sizeof(frame.fp));
  if (entry.jni && frame.gp[0]) regs.x[0] = self.Env(reinterpret_cast<void*>(frame.gp[0]), entry.java_vm);
  if (entry.arity > 6) regs.x[6] = overflow[0];
  if (entry.arity > 7) regs.x[7] = overflow[1];
  std::string error;
  if (!self.Call(regs, error, overflow + 2, entry.arity > 8 ? entry.arity - 8 : 0)) {
    if (!self.stopping.exchange(true)) {
      self.Report("ARM64 callback at " + At(self, address) + ": " + error);
      if (self.api.failed) self.api.failed();
    }
    frame.gp[0] = 0;
    frame.gp[1] = 0;
    std::memset(frame.fp, 0, 32);
    return;
  }
  frame.gp[0] = regs.x[0];
  frame.gp[1] = regs.x[1];
  std::memcpy(frame.fp, regs.v.data(), 32);
}

void* Load(const std::filesystem::path& file, Lookup lookup, std::string& error) {
  std::lock_guard lock(init_mutex);
  if (active.load(std::memory_order_acquire)) {
    error = "An ARM64 application is already loaded in this process";
    return nullptr;
  }
  auto machine = std::make_unique<Machine>(lookup);
  auto* result = machine.release();
  active.store(result, std::memory_order_release);
  if (!result->Open(file, error)) {
    result->stopping.store(true);
    cpu::StopAll();
    ReleaseOpenSl(*result);
    return nullptr;
  }
  return result;
}

bool Owns(void* handle) noexcept {
  return handle && handle == active.load(std::memory_order_acquire);
}

void* Entry(void* handle, const char* name) {
  if (!Owns(handle) || !name || static_cast<Machine*>(handle)->stopping.load()) return nullptr;
  auto& self = *static_cast<Machine*>(handle);
  const bool java = !std::strncmp(name, "Java_", 5) || !std::strcmp(name, "JNI_OnLoad");
  return self.Callback(self.Export(name), java);
}

void Stop() noexcept {
  if (auto* machine = active.load(std::memory_order_acquire)) {
    machine->stopping.store(true, std::memory_order_release);
    cpu::StopAll();
  }
}
}
