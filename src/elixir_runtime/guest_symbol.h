#pragma once

#include <mcpelauncher/linker.h>

namespace elixir::runtime {
inline void* GuestSymbol(void* handle, const char* name) {
  return linker::dlsym(handle, name);
}
}
