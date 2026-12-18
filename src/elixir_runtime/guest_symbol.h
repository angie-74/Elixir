#pragma once

#include <mcpelauncher/linker.h>

#if defined(ELIXIR_HAS_ARM64)
#include "arm64/runtime.h"
#include "elixir_runtime/guest_environment.h"
#include "elixir_runtime/host_log.h"
#endif

namespace elixir::runtime {
inline void* GuestSymbol(void* handle, const char* name) {
#if defined(ELIXIR_HAS_ARM64)
  if (arm64::Owns(handle)) return arm64::Entry(handle, name);
#endif
  return linker::dlsym(handle, name);
}

#if defined(ELIXIR_HAS_ARM64)
inline arm64::Lookup Arm64Imports() {
  arm64::Lookup result;
  result.library = [](void*, const char* lib) { return IsSyntheticLibrary(lib); };
  result.symbol = [](void*, const char* lib, const char* name) -> void* {
    if (!IsSyntheticLibrary(lib)) return nullptr;
    const auto& exports = SyntheticLibraryExports();
    const auto it = exports.find(lib);
    if (it == exports.end() || !it->second.count(name)) return nullptr;
    auto handle = linker::dlopen(lib, RTLD_NOW | RTLD_NOLOAD);
    return handle ? linker::dlsym(handle, name) : nullptr;
  };
  result.log = [](const char* line) { Log(line); };
  return result;
}
#endif
}
