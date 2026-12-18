#include "arm64/internal.h"

#include <algorithm>
#include <array>
#include <cstring>
#include <utility>

#include "arm64/varargs.h"
#include "arm64/opensl.h"
#if defined(ELIXIR_ARM_VULKAN)
#include "arm64/graphics_callbacks.h"
#endif
#include "arm64/android_calls.h"

namespace elixir::arm64 {
namespace {
struct Jump {
  Word gp[12];
  Word stack;
  Word fp[8];
};

struct LibraryInfo {
  Word base;
  const char* name;
  const void* phdr;
  std::uint16_t count;
};

struct LibraryAddress {
  const char* name;
  Word base;
  const char* symbol;
  Word address;
};

thread_local std::string dl_error;
thread_local bool dl_invalid = false;

bool IsData(std::string_view name) {
  return name == "__stack_chk_guard" || name == "__sF" || name == "environ" ||
         name == "stdin" || name == "stdout" || name == "stderr" ||
         name.substr(0, 16) == "AMEDIAFORMAT_KEY" || name.substr(0, 7) == "SL_IID_";
}
}

Word Machine::LookupGuest(const char* lib, const char* name) {
  if (!name || !*name) return 0;
  if (!lib || !*lib || image->soname() == lib) {
    if (auto guest = image->Find(name)) return guest;
  }
  auto* host = lib && *lib ? api.symbol(api.context, lib, name) : Host("", name);
  if (!host) return 0;
  if (IsData(name)) return reinterpret_cast<Word>(host);
  return Import(name, host);
}

bool Machine::Loader(const Gate& gate, CallFrame& frame, std::string& error) {
  auto& a = frame.gp;
  auto& name = gate.name;
  if (name == "dlerror") {
    a[0] = dl_invalid ? reinterpret_cast<Word>(dl_error.c_str()) : 0;
    dl_invalid = false;
    return true;
  }
  if (name == "dl_iterate_phdr") {
    const auto* header = reinterpret_cast<const std::uint8_t*>(image->load_bias());
    if (!image->Contains(image->load_bias(), 64)) {
      error = "ELF header is not mapped";
      return false;
    }
    Word offset{};
    std::uint16_t count{};
    std::memcpy(&offset, header + 32, sizeof(offset));
    std::memcpy(&count, header + 56, sizeof(count));
    LibraryInfo info{image->load_bias(), image->soname().c_str(), header + offset, count};
    Registers nested;
    nested.pc = a[0];
    nested.x[0] = reinterpret_cast<Word>(&info);
    nested.x[1] = sizeof(info);
    nested.x[2] = a[1];
    if (!Call(nested, error)) return false;
    a[0] = nested.x[0];
    return true;
  }
  std::lock_guard lock(mutex);
  if (name == "dladdr") {
    auto* out = reinterpret_cast<LibraryAddress*>(a[1]);
    if (out && image->Contains(a[0])) {
      *out = {image->soname().c_str(), image->load_bias(), nullptr, 0};
      a[0] = 1;
    } else {
      a[0] = 0;
    }
    return true;
  }
  if (name == "dlopen" || name == "android_dlopen_ext") {
    std::string lib = a[0] ? reinterpret_cast<const char*>(a[0]) : image->soname();
    const auto slash = lib.find_last_of('/');
    if (slash != lib.npos) lib.erase(0, slash + 1);
    if (lib != image->soname() && !api.library(api.context, lib.c_str())) {
      dl_invalid = true;
      dl_error = "Android library unavailable: " + lib;
      a[0] = 0;
      return true;
    }
    auto& ref = libraries[lib];
    if (!ref) ref = std::make_unique<std::string>(lib);
    a[0] = reinterpret_cast<Word>(ref.get());
    library_keys.emplace(a[0], lib);
    return true;
  }
  const auto found = library_keys.find(a[0]);
  if (name == "dlclose") {
    a[0] = found != library_keys.end() ? 0 : Word(-1);
    return true;
  }
  if (name == "dlsym" || name == "dlvsym") {
    const auto* symbol = reinterpret_cast<const char*>(a[1]);
    const bool known = !a[0] || a[0] == Word(-1) || found != library_keys.end();
    a[0] = known ? LookupGuest(found != library_keys.end() ? found->second.c_str() : nullptr, symbol) : 0;
    if (!a[0]) {
      dl_invalid = true;
      dl_error = "Android symbol unavailable";
    }
    return true;
  }
  error = "unsupported Android loader call";
  return false;
}

bool Machine::Syscall(Registers& regs, std::string& error) {
  return elixir::arm64::Syscall(regs, api.symbol, api.context, error);
}

GateKind Machine::ClassifyGate(std::string_view name) noexcept {
  if (name == "JNIEnv" || name == "JavaVM") return GateKind::kJni;
#if defined(ELIXIR_ARM_VULKAN)
  if (name.substr(0, 8) == "vkCreate") return GateKind::kGraphics;
#endif
  if (name.substr(0, 2) == "sl" || name.substr(0, 7) == "OpenSL.") return GateKind::kAudio;
  if (name == "dlopen" || name == "dladdr" || name == "dlsym" || name == "dlclose" || name == "dlerror" ||
      name == "dl_iterate_phdr" || name == "dlvsym" || name == "android_dlopen_ext") return GateKind::kLoader;
  if (name == "setjmp" || name == "_setjmp" || name == "sigsetjmp") return GateKind::kSave;
  if (name == "longjmp" || name == "_longjmp" || name == "siglongjmp") return GateKind::kRestore;
  if (name == "__tls_get_addr") return GateKind::kTls;
  if (name == "__register_atfork" || name == "pthread_atfork") return GateKind::kAtFork;
  if (name == "signal" || name == "bsd_signal" || name == "sigaction" || name == "sigaction64") return GateKind::kSignal;
  if (name == "eglGetProcAddress" || name == "vkGetDeviceProcAddr" || name == "vkGetInstanceProcAddr")
    return GateKind::kProcedure;
  if (name == "syscall") return GateKind::kSyscall;
  if (name == "sscanf" || name == "fscanf") return GateKind::kScan;
  return GateKind::kHost;
}

bool Machine::Dispatch(const Gate& gate, Registers& regs, CallFrame& frame, std::string& error) {
  auto& a = frame.gp;
  const auto& name = gate.name;
#if defined(ELIXIR_ARM_VULKAN)
  if (gate.kind == GateKind::kGraphics && GraphicsCall(*this, gate, frame, error)) return error.empty();
#endif
  if (gate.kind == GateKind::kAudio && OpenSl(*this, gate, frame, error)) return error.empty();
  if (gate.kind == GateKind::kJni) return Jni(gate, frame, error);
  if (gate.kind == GateKind::kLoader) return Loader(gate, frame, error);
  if (gate.kind == GateKind::kSave) {
    auto& jump = *reinterpret_cast<Jump*>(a[0]);
    std::copy_n(regs.x.begin() + 19, 12, jump.gp);
    jump.stack = regs.sp;
    for (unsigned i = 0; i < 8; ++i) jump.fp[i] = regs.v[8 + i][0];
    a[0] = 0;
    return true;
  }
  if (gate.kind == GateKind::kRestore) {
    const auto& jump = *reinterpret_cast<const Jump*>(a[0]);
    if (jump.stack < stack.base || jump.stack >= stack.end || !image->Executable(jump.gp[11])) {
      error = "invalid ARM64 jump target";
      return false;
    }
    std::copy_n(jump.gp, 12, regs.x.begin() + 19);
    regs.sp = jump.stack;
    for (unsigned i = 0; i < 8; ++i) regs.v[8 + i][0] = jump.fp[i];
    a[0] = a[1] ? a[1] : 1;
    return true;
  }
  if (gate.kind == GateKind::kTls) {
    auto* pair = reinterpret_cast<Word*>(a[0]);
    if (!pair || pair[0] != 1 || pair[1] >= image->tls().size) {
      error = "unknown TLS module or offset";
      return false;
    }
    a[0] = stack.tp + 65536 + image->tls().skew + pair[1];
    return true;
  }
  if (gate.callback) {
    auto& value = a[gate.callback - 1];
    if (value) {
      auto* callback = Callback(value);
      if (!callback) {
        error = "unrecognized callback address";
        return false;
      }
      value = reinterpret_cast<Word>(callback);
    }
  }
  if (gate.kind == GateKind::kAtFork) {
    for (int i = 0; i < 3; ++i) {
      if (!a[i]) continue;
      auto* proc = Callback(a[i]);
      if (!proc) {
        error = "invalid atfork handler";
        return false;
      }
      a[i] = reinterpret_cast<Word>(proc);
    }
  }
  if (gate.kind == GateKind::kSignal) {
    struct Action {
      int flags;
      int padding;
      Word handler;
      Word mask;
      Word restorer;
    };
    const bool simple = name == "signal" || name == "bsd_signal";
    Action action{};
    auto* old = simple ? nullptr : reinterpret_cast<Action*>(a[2]);
    if (simple) action.handler = a[1];
    else if (a[1]) {
      std::memcpy(&action, reinterpret_cast<const void*>(a[1]), sizeof(action));
      a[1] = reinterpret_cast<Word>(&action);
    }
    if (action.handler > 1) {
      const int sig = static_cast<int>(a[0]);
      const bool synchronous = sig == 4 || sig == 5 || sig == 7 || sig == 8 || sig == 11;
      if (synchronous || (action.flags & 4) || action.restorer) {
        auto* address = Host("libc.so", "__errno");
        if (address) *reinterpret_cast<abi::SysvFn<int*()>>(address)() = 95;
        a[0] = Word(-1);
        return true;
      }
      auto* proc = Callback(action.handler, false, 1);
      if (!proc) {
        error = "invalid signal handler";
        return false;
      }
      action.handler = reinterpret_cast<Word>(proc);
      if (simple) a[1] = action.handler;
    }
    CallHost(gate.fn, frame);
    Word* previous = simple ? &a[0] : old && !a[0] ? &old->handler : nullptr;
    if (previous && *previous > 1 && *previous != Word(-1)) {
      std::lock_guard lock(mutex);
      const auto found = guest_callbacks.find(*previous);
      if (found != guest_callbacks.end()) *previous = found->second;
    }
    return true;
  }
  if (a[0] && a[0] == reinterpret_cast<Word>(&stack.guest_env)) a[0] = reinterpret_cast<Word>(stack.env);
  if (gate.va_list) {
    VaBridge va;
    if (!va.Convert(a[gate.va_list - 1])) {
      error = "invalid Android argument list";
      return false;
    }
    CallHost(gate.fn, frame);
    return true;
  }
  if (gate.kind == GateKind::kSyscall) {
    if (!elixir::arm64::Syscall(regs, api.symbol, api.context, error, true)) return false;
    a[0] = regs.x[0];
    return true;
  }
  if (gate.kind == GateKind::kScan) {
    auto* vf = Host("libc.so", name == "sscanf" ? "vsscanf" : "vfscanf");
    if (!vf) {
      error = "formatted input service unavailable";
      return false;
    }
    abi::SysvVaList args{0, abi::kSysvFpSaveEnd, reinterpret_cast<void*>(regs.sp), regs.x.data() + 2};
    using Scan = abi::SysvFn<int(const void*, const char*, abi::SysvVaList*)>;
    a[0] = reinterpret_cast<Scan>(vf)(reinterpret_cast<const void*>(a[0]), reinterpret_cast<const char*>(a[1]), &args);
    return true;
  }
  if (gate.kind == GateKind::kProcedure) {
    const auto* proc_name = reinterpret_cast<const char*>(a[name == "eglGetProcAddress" ? 0 : 1]);
    CallHost(gate.fn, frame);
    if (a[0]) a[0] = proc_name ? Import(proc_name, reinterpret_cast<void*>(a[0])) : 0;
    return true;
  }
  if (AndroidCall(name, gate.fn, frame, regs, error)) return error.empty();
  CallHost(gate.fn, frame);
  return true;
}
}
