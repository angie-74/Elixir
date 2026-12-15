#pragma once

#include <algorithm>
#include <atomic>
#include <cstring>
#include <utility>
#include "android/android_internal.h"

namespace elixir::android {
HWND ResolveEglWindow(void* handle) noexcept;
}

namespace elixir::android::gles {
void* Resolve(const char* name) noexcept;
void Missing(const char* name) noexcept;

struct Entry {
  const char* name;
  bool core;
  void* thunk;
};

template <size_t N>
void* Lookup(const Entry (&table)[N], const char* name) noexcept {
  if (!name) return nullptr;
  auto it = std::lower_bound(table, table + N, name, [](const Entry& entry, const char* wanted) {
    return std::strcmp(entry.name, wanted) < 0;
  });
  if (it == table + N || std::strcmp(it->name, name) != 0) return nullptr;
  return it->core || Resolve(name) ? it->thunk : nullptr;
}

template <typename Name, typename Result, typename... Args>
struct Forward {
  using Host = Result (*)(Args...);
  static ELIXIR_SYSV Result Call(Args... args) noexcept {
    static std::atomic<Host> cached{};
    auto real = cached.load(std::memory_order_relaxed);
    if (!real) {
      real = reinterpret_cast<Host>(Resolve(Name::value));
      if (!real) {
        Missing(Name::value);
        return Result();
      }
      cached.store(real, std::memory_order_relaxed);
    }
    return real(args...);
  }
};
}
