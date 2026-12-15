#include "android/gles_dispatch.h"
#include "android/gl_programs.h"

namespace {
using namespace elixir::android::gles;

#define MANUAL(name)
#define ENTRY(name, core, ...) struct Id_##name { static constexpr auto value = #name; };
#include "android/gles_entries.inc"
#undef ENTRY
#undef MANUAL

const Entry entries[] = {
#define MANUAL(name) {#name, true, reinterpret_cast<void*>(&elixir_android_##name)},
#define ENTRY(name, core, ...) {#name, core, reinterpret_cast<void*>(&Forward<Id_##name, __VA_ARGS__>::Call)},
#include "android/gles_entries.inc"
#undef ENTRY
#undef MANUAL
};
}

namespace elixir::android {

void* FindGlesEntryPoint(const char* name) noexcept {
  if (name) {
    if (auto* thunk = gles::ProgramThunk(name)) return thunk;
  }
  return gles::Lookup(entries, name);
}

void RegisterGlesExports(bionic::ExportTable& table) {
  for (const auto& entry : entries) {
    if (!entry.core) continue;
    auto* proc = gles::ProgramThunk(entry.name);
    if (!proc) proc = entry.thunk;
    table.Add(kLibGlesV2, entry.name, proc);
    table.Add(kLibGlesV3, entry.name, proc);
  }
}
}
