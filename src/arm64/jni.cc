#include "arm64/internal.h"

#include <jni.h>
#include <algorithm>
#include <cstring>
#include <vector>
#include "arm64/varargs.h"

namespace elixir::arm64 {
namespace {
constexpr unsigned EnvIndex(std::size_t offset) { return static_cast<unsigned>(offset / sizeof(void*)); }

unsigned NativeArity(const char* signature) {
  if (!signature || *signature != '(') return 6;
  unsigned words = 2;
  for (const char* p = signature + 1; *p && *p != ')'; ++p) {
    bool array = false;
    while (*p == '[') {
      ++p;
      array = true;
    }
    if (!*p) break;
    if (array || (*p != 'F' && *p != 'D')) ++words;
    if (*p == 'L') {
      while (*p && *p != ';') ++p;
      if (!*p) break;
    }
  }
  return words;
}

int VariadicSlot(unsigned slot) {
  if (slot == EnvIndex(offsetof(JNINativeInterface_, NewObjectV))) return 3;
  if ((slot >= 35 && slot <= 62 && (slot - 35) % 3 == 0) ||
      (slot >= 115 && slot <= 142 && (slot - 115) % 3 == 0)) return 3;
  if (slot >= 65 && slot <= 92 && (slot - 65) % 3 == 0) return 4;
  return 0;
}
}

Word Machine::Env(void* value, bool vm) {
  if (!value) return 0;
  auto& s = stack;
  if (!vm && s.env == value && s.guest_env) return reinterpret_cast<Word>(&s.guest_env);
  std::lock_guard lock(mutex);
  auto& slots = vm ? vm_slots : env_slots;
  if (slots.empty()) {
    const auto table = *static_cast<void***>(value);
    slots.resize((vm ? sizeof(JNIInvokeInterface_) : sizeof(JNINativeInterface_)) / sizeof(void*));
    for (unsigned i = 0; i < slots.size(); ++i) {
      if (table[i]) slots[i] = Import(vm ? "JavaVM" : "JNIEnv", table[i], i);
    }
  }
  if (vm) {
    if (vm_guest) return vm_host == value ? reinterpret_cast<Word>(&vm_guest) : 0;
    vm_host = value;
    vm_guest = reinterpret_cast<Word>(slots.data());
    return reinterpret_cast<Word>(&vm_guest);
  }
  s.env = value;
  s.guest_env = reinterpret_cast<Word>(slots.data());
  return reinterpret_cast<Word>(&s.guest_env);
}

bool Machine::Jni(const Gate& gate, CallFrame& frame, std::string& error) {
  const bool vm = gate.name == "JavaVM";
  auto& a = frame.gp;
  a[0] = reinterpret_cast<Word>(vm ? vm_host : stack.env);
  if (!a[0]) {
    error = "JNI call without a bound thread";
    return false;
  }
  const auto index = gate.index;
  std::vector<JNINativeMethod> methods;
  if (!vm && index == EnvIndex(offsetof(JNINativeInterface_, RegisterNatives))) {
    auto* table = reinterpret_cast<JNINativeMethod*>(a[2]);
    const auto count = static_cast<int>(a[3]);
    if (count < 0 || count > 4096 || (!table && count)) {
      error = "invalid JNI registration";
      return false;
    }
    methods.reserve(count);
    for (int i = 0; i < count; ++i) {
      const auto& method = table[i];
      auto* proc = Callback(reinterpret_cast<Word>(method.fnPtr), true, NativeArity(method.signature));
      if (!proc) {
        error = "invalid JNI native entry";
        return false;
      }
      methods.push_back({method.name, method.signature, proc});
    }
    a[2] = reinterpret_cast<Word>(methods.data());
  }
  VaBridge va;
  if (const auto slot = vm ? 0 : VariadicSlot(index)) {
    if (!va.Convert(a[slot])) {
      error = "invalid JNI argument list";
      return false;
    }
  }
  const bool gets_env = vm && (index == 4 || index == 6 || index == 7);
  const bool gets_vm = !vm && index == EnvIndex(offsetof(JNINativeInterface_, GetJavaVM));
  void** out = (gets_env || gets_vm) ? reinterpret_cast<void**>(a[1]) : nullptr;
  CallHost(gate.fn, frame);
  if (out && static_cast<int>(a[0]) == JNI_OK && *out) *out = reinterpret_cast<void*>(Env(*out, gets_vm));
  if (vm && index == 5 && !a[0]) {
    stack.env = nullptr;
    stack.guest_env = 0;
  }
  return true;
}
}
