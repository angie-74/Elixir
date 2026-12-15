#include "android/gl_programs.h"

#include "android/egl_cache.h"
#include "android/gles_dispatch.h"

#include <bcrypt.h>

#include <array>
#include <cstdlib>
#include <memory>
#include <mutex>
#include <string>
#include <unordered_map>
#include <vector>

namespace elixir::android::gles {
namespace {

constexpr unsigned kCompileStatus = 0x8b81;
constexpr unsigned kLinkStatus = 0x8b82;
constexpr unsigned kVertex = 0x8b31;
constexpr unsigned kFragment = 0x8b30;
constexpr int kMaxBinary = 4 * 1024 * 1024;
constexpr int kMaxSource = 512 * 1024;
constexpr std::size_t kMaxObjects = 4096;
using Key = std::array<unsigned char, 32>;
std::atomic<unsigned> hits{};

bool Enabled() {
  static const bool enabled = [] {
    const char* value = std::getenv("ELIXIR_GL_PROGRAM_CACHE");
    return value && std::strcmp(value, "1") == 0;
  }();
  return enabled;
}

template <typename Fn>
Fn Host(const char* name) {
  return reinterpret_cast<Fn>(Resolve(name));
}

enum class Stage { Source, Compiling, Ready };

struct Context {
  std::unordered_map<unsigned, Stage> shaders;
  std::unordered_map<unsigned, Key> programs;
  int format = 0;
  std::string identity;
  bool checked = false;

  bool Supported() {
    if (checked) return format != 0;
    checked = true;
    const auto get = Host<const char* (*)(unsigned)>("glGetString");
    const auto query = Host<void (*)(unsigned, int*)>("glGetIntegerv");
    if (!get || !query || !Resolve("glGetProgramBinary") || !Resolve("glProgramBinary") ||
        !Resolve("glGetAttachedShaders") || !Resolve("glGetShaderSource") ||
        !Resolve("glGetShaderiv") || !Resolve("glGetProgramiv")) return false;
    const char* version = get(0x1f02);
    if (!version || std::strncmp(version, "OpenGL ES 3.", 12)) return false;
    int count = 0;
    query(0x87fe, &count);
    if (count != 1) return false;
    identity = "elixir-es3-v1";
    for (const auto id : {0x1f00u, 0x1f01u, 0x1f02u, 0x8b8cu}) {
      const auto value = get(id);
      if (!value) return false;
      identity += '\0';
      identity += value;
    }
    int result = 0;
    query(0x87ff, &result);
    identity.append(reinterpret_cast<const char*>(&result), sizeof(result));
    format = result;
    return format != 0;
  }

  bool Signature(unsigned program, Key& key) {
    if (!Supported()) return false;
    unsigned attached[3]{};
    int count = 0;
    Host<void (*)(unsigned, int, int*, unsigned*)>("glGetAttachedShaders")(program, 3, &count, attached);
    if (count != 2) return false;
    const auto query = Host<void (*)(unsigned, unsigned, int*)>("glGetShaderiv");
    const auto source = Host<void (*)(unsigned, int, int*, char*)>("glGetShaderSource");
    std::string bytes = identity;
    bool vertex = false, fragment = false;
    for (int i = 0; i < count; ++i) {
      const auto shader = attached[i];
      const auto item = shaders.find(shader);
      if (item == shaders.end() || item->second != Stage::Ready) return false;
      int type = 0, size = 0;
      query(shader, 0x8b4f, &type);
      if (type == kVertex) vertex = true;
      else if (type == kFragment) fragment = true;
      else return false;
      query(shader, 0x8b88, &size);
      if (size < 2 || size > kMaxSource) return false;
      bytes.append(reinterpret_cast<const char*>(&type), sizeof(type));
      bytes.append(reinterpret_cast<const char*>(&size), sizeof(size));
      const auto offset = bytes.size();
      bytes.resize(offset + size);
      int length = 0;
      source(shader, size, &length, bytes.data() + offset);
      if (length != size - 1) return false;
    }
    return vertex && fragment &&
           BCRYPT_SUCCESS(BCryptHash(BCRYPT_SHA256_ALG_HANDLE, nullptr, 0,
                          reinterpret_cast<unsigned char*>(bytes.data()), static_cast<ULONG>(bytes.size()),
                          key.data(), static_cast<ULONG>(key.size())));
  }

  bool Restore(unsigned program) {
    auto it = programs.find(program);
    if (it == programs.end()) return false;
    if (it->second != Key{} || !Signature(program, it->second)) {
      programs.erase(it);
      return false;
    }
    const auto key = it->second;
    const auto length = ReadProgram(key.data(), sizeof(key), nullptr, 0);
    if (length <= 0 || length > kMaxBinary) return false;
    std::vector<char> bytes(length);
    if (ReadProgram(key.data(), sizeof(key), bytes.data(), length) != length) return false;
    Host<void (*)(unsigned, unsigned, const void*, int)>("glProgramBinary")(program, format, bytes.data(), length);
    int ok = 0;
    Host<void (*)(unsigned, unsigned, int*)>("glGetProgramiv")(program, kLinkStatus, &ok);
    if (ok) {
      programs.erase(program);
      hits.fetch_add(1, std::memory_order_relaxed);
    }
    return ok != 0;
  }

  void Remember(unsigned program, int linked) {
    const auto item = programs.extract(program);
    if (!linked || item.empty() || item.mapped() == Key{}) return;
    const auto& key = item.mapped();
    int size = 0;
    Host<void (*)(unsigned, unsigned, int*)>("glGetProgramiv")(program, 0x8741, &size);
    if (size <= 0 || size > kMaxBinary) return;
    std::vector<char> binary(size);
    int actual = 0;
    unsigned encoding = 0;
    Host<void (*)(unsigned, int, int*, unsigned*, void*)>("glGetProgramBinary")(
        program, size, &actual, &encoding, binary.data());
    if (actual <= 0 || actual > size || encoding != static_cast<unsigned>(format)) return;
    StoreProgram(key.data(), sizeof(key), binary.data(), actual);
  }
};

std::mutex mutex;
std::unordered_map<void*, std::shared_ptr<Context>> contexts;

std::shared_ptr<Context> Current() {
  static const auto current = Host<void* (*)()>("eglGetCurrentContext");
  if (!current) return {};
  const auto context = current();
  std::lock_guard lock(mutex);
  const auto it = contexts.find(context);
  return it == contexts.end() ? nullptr : it->second;
}

#define MANUAL(name)
#define ENTRY(name, core, ...) struct Id_##name { static constexpr auto value = #name; };
#include "android/gles_entries.inc"
#undef ENTRY
#undef MANUAL

ELIXIR_SYSV unsigned Create() noexcept {
  const auto program = Forward<Id_glCreateProgram, unsigned>::Call();
  if (program) try {
    if (auto ctx = Current(); ctx && ctx->programs.size() < kMaxObjects) ctx->programs[program] = Key{};
  } catch (...) {}
  return program;
}

ELIXIR_SYSV void Source(unsigned shader, int count, const void* strings, const void* lengths) noexcept {
  Forward<Id_glShaderSource, void, unsigned, int, const void*, const void*>::Call(shader, count, strings, lengths);
  if (auto ctx = Current()) {
    ctx->shaders.erase(shader);
    if (strings && count > 0 && ctx->shaders.size() < kMaxObjects) try {
      ctx->shaders.emplace(shader, Stage::Source);
    } catch (...) {}
  }
}

ELIXIR_SYSV void Compile(unsigned shader) noexcept {
  Forward<Id_glCompileShader, void, unsigned>::Call(shader);
  if (auto ctx = Current()) {
    auto it = ctx->shaders.find(shader);
    if (it != ctx->shaders.end()) it->second = Stage::Compiling;
  }
}

ELIXIR_SYSV void ShaderStatus(unsigned shader, unsigned id, void* output) noexcept {
  Forward<Id_glGetShaderiv, void, unsigned, unsigned, void*>::Call(shader, id, output);
  if (id != kCompileStatus || !output) return;
  if (auto ctx = Current()) {
    auto it = ctx->shaders.find(shader);
    if (it != ctx->shaders.end() && it->second == Stage::Compiling && *static_cast<int*>(output))
      it->second = Stage::Ready;
  }
}

ELIXIR_SYSV void ShaderBinary(int count, const void* shaders, unsigned type, const void* binary, int size) noexcept {
  if (auto ctx = Current()) ctx->shaders.clear();
  Forward<Id_glShaderBinary, void, int, const void*, unsigned, const void*, int>::Call(count, shaders, type, binary, size);
}

ELIXIR_SYSV void DeleteShader(unsigned shader) noexcept {
  if (auto ctx = Current()) ctx->shaders.erase(shader);
  Forward<Id_glDeleteShader, void, unsigned>::Call(shader);
}

ELIXIR_SYSV void Link(unsigned program) noexcept {
  if (auto ctx = Current()) try {
    if (ctx->Restore(program)) return;
  } catch (...) {
    ctx->programs.erase(program);
  }
  Forward<Id_glLinkProgram, void, unsigned>::Call(program);
}

ELIXIR_SYSV void Status(unsigned program, unsigned id, void* output) noexcept {
  Forward<Id_glGetProgramiv, void, unsigned, unsigned, void*>::Call(program, id, output);
  if (id == kLinkStatus && output) try {
    if (auto ctx = Current()) ctx->Remember(program, *static_cast<int*>(output));
  } catch (...) {}
}

template <typename Name, typename... Args>
ELIXIR_SYSV void Exclude(unsigned program, Args... args) noexcept {
  if (auto ctx = Current()) ctx->programs.erase(program);
  Forward<Name, void, unsigned, Args...>::Call(program, args...);
}

}

unsigned ProgramCacheHits() noexcept { return hits.load(std::memory_order_relaxed); }

void RegisterProgramContext(void* context, void* shared) noexcept try {
  if (!Enabled() || !context || !ProgramCacheAvailable()) return;
  std::lock_guard lock(mutex);
  contexts.erase(context);
  if (shared) contexts.erase(shared);
  else if (contexts.size() < 32) contexts.emplace(context, std::make_shared<Context>());
} catch (...) {}

void ForgetProgramContext(void* context) noexcept {
  std::lock_guard lock(mutex);
  contexts.erase(context);
}

void ClearProgramContexts() noexcept {
  std::lock_guard lock(mutex);
  contexts.clear();
}

void* ProgramThunk(const char* name) noexcept {
  if (!name || !Enabled()) return nullptr;
  static const Entry overrides[] = {
      {"glBindAttribLocation", true, reinterpret_cast<void*>(&Exclude<Id_glBindAttribLocation, unsigned, const void*>)},
      {"glBindFragDataLocationEXT", false, reinterpret_cast<void*>(&Exclude<Id_glBindFragDataLocationEXT, unsigned, const void*>)},
      {"glBindFragDataLocationIndexedEXT", false, reinterpret_cast<void*>(&Exclude<Id_glBindFragDataLocationIndexedEXT, unsigned, unsigned, const void*>)},
      {"glCompileShader", true, reinterpret_cast<void*>(&Compile)},
      {"glCreateProgram", true, reinterpret_cast<void*>(&Create)},
      {"glDeleteProgram", true, reinterpret_cast<void*>(&Exclude<Id_glDeleteProgram>)},
      {"glDeleteShader", true, reinterpret_cast<void*>(&DeleteShader)},
      {"glGetProgramiv", true, reinterpret_cast<void*>(&Status)},
      {"glGetShaderiv", true, reinterpret_cast<void*>(&ShaderStatus)},
      {"glLinkProgram", true, reinterpret_cast<void*>(&Link)},
      {"glProgramBinary", true, reinterpret_cast<void*>(&Exclude<Id_glProgramBinary, unsigned, const void*, int>)},
      {"glProgramBinaryOES", false, reinterpret_cast<void*>(&Exclude<Id_glProgramBinaryOES, unsigned, const void*, int>)},
      {"glProgramParameteri", true, reinterpret_cast<void*>(&Exclude<Id_glProgramParameteri, unsigned, int>)},
      {"glProgramParameteriEXT", false, reinterpret_cast<void*>(&Exclude<Id_glProgramParameteriEXT, unsigned, int>)},
      {"glShaderBinary", true, reinterpret_cast<void*>(&ShaderBinary)},
      {"glShaderSource", true, reinterpret_cast<void*>(&Source)},
      {"glTransformFeedbackVaryings", true, reinterpret_cast<void*>(&Exclude<Id_glTransformFeedbackVaryings, int, const void*, unsigned>)},
  };
  return Lookup(overrides, name);
}

}
