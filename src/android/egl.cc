#include "android/gles_dispatch.h"
#include "android/egl_cache.h"
#include "android/egl_driver.h"
#include "graphics/bundled_drivers.h"
#include "android/gl_programs.h"

#include <cstdlib>
#include <filesystem>
#include <mutex>
#include <string>
#include <string_view>
#include <unordered_set>

namespace {
using namespace elixir::android;
using namespace elixir::android::gles;

constexpr int kNone = 0x3038;
constexpr int kExtensions = 0x3055;
constexpr int kSuccess = 0x3000;
constexpr int kContextLost = 0x300e;
constexpr int kSwapIntervalAngle = 0x322f;
thread_local int last_error = kSuccess;
std::atomic<EglPresentHook> present_hook{};
std::atomic<std::uint64_t> egl_frames{};

bool Extension(const char* list, std::string_view name) {
  if (!list) return false;
  std::string_view rest(list);
  while (!rest.empty()) {
    const auto space = rest.find(' ');
    if (rest.substr(0, space) == name) return true;
    if (space == rest.npos) break;
    rest.remove_prefix(space + 1);
  }
  return false;
}

struct Driver {
  HMODULE egl = nullptr;
  HMODULE gl = nullptr;
  using GetProc = void* (*)(const char*);
  GetProc lookup = nullptr;
  void* display = nullptr;
  const char* backend = "none";
  std::mutex mutex;
  bool initialized = false;
  bool immediate = false;
  bool initial_interval = false;
  unsigned (*swap_interval)(void*, int) = nullptr;

  unsigned SetInterval(void* target, int interval) const {
    return swap_interval && swap_interval(target, immediate ? 0 : interval);
  }

  void* Proc(const char* name) const {
    const auto module = name[0] == 'e' ? egl : gl;
    if (!module) return nullptr;
    if (const auto direct = GetProcAddress(module, name)) return reinterpret_cast<void*>(direct);
    return lookup ? lookup(name) : nullptr;
  }

  template <typename T>
  T Fn(const char* name) const { return reinterpret_cast<T>(Proc(name)); }

  int Error() const {
    const auto get = Fn<int (*)()>("eglGetError");
    return get ? get() : kSuccess;
  }

  bool Select(void* candidate, const char* label) {
    const auto initialize = Fn<unsigned (*)(void*, int*, int*)>("eglInitialize");
    const auto terminate = Fn<unsigned (*)(void*)>("eglTerminate");
    const auto choose = Fn<unsigned (*)(void*, const int*, void**, int, int*)>("eglChooseConfig");
    const auto create = Fn<void* (*)(void*, void*, void*, const int*)>("eglCreateContext");
    const auto destroy = Fn<unsigned (*)(void*, void*)>("eglDestroyContext");
    if (!candidate || !initialize || !terminate || !choose || !create || !destroy ||
        !initialize(candidate, nullptr, nullptr)) {
      Log(kLogWarn, "EGL %s initialization failed (0x%x)", label, Error());
      return false;
    }
    int count = 0;
    void* config = nullptr;
    const int attrs[] = {0x3033, 4, 0x3040, 0x40, kNone};
    const int ctx[] = {0x3098, 3, kNone};
    void* probe = choose(candidate, attrs, &config, 1, &count) && count ? create(candidate, config, nullptr, ctx) : nullptr;
    if (!probe) Log(kLogWarn, "EGL %s cannot create an ES 3 window context (0x%x)", label, Error());
    if (probe) {
      immediate = std::string_view(label) == "angle-vulkan";
      swap_interval = Fn<unsigned (*)(void*, int)>("eglSwapInterval");
      const auto query = Fn<const char* (*)(void*, int)>("eglQueryString");
      initial_interval = immediate && Extension(query(candidate, kExtensions), "EGL_ANGLE_create_surface_swap_interval");
      destroy(candidate, probe);
    }
    terminate(candidate);
    if (!probe) return false;
    display = candidate;
    backend = label;
    Log(kLogInfo, "EGL selected %s", backend);
    return true;
  }

  bool Load(const wchar_t* directory, std::string_view mode) {
    if (!directory || !*directory) return false;
    const std::filesystem::path dir(directory);
    if (!dir.is_absolute() || dir.native().rfind(L"\\\\", 0) == 0) return false;
    constexpr auto flags = LOAD_LIBRARY_SEARCH_DLL_LOAD_DIR | LOAD_LIBRARY_SEARCH_SYSTEM32;
    gl = LoadLibraryExW((dir / L"libGLESv2.dll").c_str(), nullptr, flags);
    if (gl) egl = LoadLibraryExW((dir / L"libEGL.dll").c_str(), nullptr, flags);
    if (egl) lookup = reinterpret_cast<GetProc>(GetProcAddress(egl, "eglGetProcAddress"));
    if (egl && gl && lookup && Proc("eglQueryString") && Proc("glGetString")) {
      if (mode == "native") {
        const auto get = Fn<void* (*)(void*)>("eglGetDisplay");
        if (get && Select(get(nullptr), "native")) return true;
      } else if (auto get = Fn<void* (*)(unsigned, void*, const int*)>("eglGetPlatformDisplayEXT")) {
        const auto query = Fn<const char* (*)(void*, int)>("eglQueryString");
        const bool fast = Extension(query(nullptr, kExtensions), "EGL_ANGLE_experimental_present_path");
        for (const auto label : {"angle-d3d11", "angle-vulkan", "warp"}) {
          if (mode != "auto" && mode != label) continue;
          const bool vk = std::string_view(label) == "angle-vulkan";
          const bool warp = std::string_view(label) == "warp";
          int attrs[] = {0x3203, vk ? 0x3450 : 0x3208, 0x3209, warp ? 0x320b : 0x320a, kNone, 0x33a9, kNone};
          if (fast && !vk && !warp) {
            attrs[4] = 0x33a4;
            if (Select(get(0x3202, nullptr, attrs), label)) return true;
            attrs[4] = kNone;
          }
          if (Select(get(0x3202, nullptr, attrs), label)) return true;
        }
      }
    }
    Log(kLogWarn, "EGL driver unavailable, mode=%s, Win32 error=%lu", mode.data(), GetLastError());
    if (egl) FreeLibrary(egl);
    if (gl) FreeLibrary(gl);
    egl = gl = nullptr;
    lookup = nullptr;
    return false;
  }

  Driver() {
    const char* option = std::getenv("ELIXIR_GLES_BACKEND");
    const std::string_view mode = option && *option ? option : "auto";
    if ((mode == "auto" || mode == "native") && Load(_wgetenv(L"ELIXIR_GLES_DIR"), "native")) return;
    if (mode == "auto" || mode == "angle-d3d11" || mode == "angle-vulkan" || mode == "warp") {
      const auto* override_path = _wgetenv(L"ELIXIR_ANGLE_DIR");
      if (override_path && *override_path && Load(override_path, mode)) return;
      const auto& bundled = elixir::graphics::AngleDirectory();
      if (!bundled.empty()) Load(bundled.c_str(), mode);
    }
  }
};

Driver& Host() {
  static auto* driver = new Driver;
  return *driver;
}

unsigned Result(unsigned value) {
  if (!value) {
    last_error = Host().Error();
    if (last_error == kContextLost) Log(kLogWarn, "EGL %s context lost, guest must recreate resources", Host().backend);
    if (last_error == kSuccess) last_error = 0x3001;
  }
  return value;
}

ELIXIR_ANDROID_FN(void*, eglGetDisplay)(void* native) noexcept {
  if (native) { last_error = 0x300c; return nullptr; }
  if (!Host().display) last_error = 0x3001;
  return Host().display;
}

ELIXIR_ANDROID_FN(int, eglGetError)() noexcept {
  const int host = Host().Error();
  return last_error != kSuccess ? std::exchange(last_error, kSuccess) : host;
}

ELIXIR_ANDROID_FN(void*, eglGetProcAddress)(const char* name) noexcept {
  return !name ? nullptr : name[0] == 'e' ? FindEglEntryPoint(name) : FindGlesEntryPoint(name);
}

ELIXIR_ANDROID_FN(unsigned, eglInitialize)(void* display, int* major, int* minor) noexcept {
  auto& driver = Host();
  if (!display || display != driver.display) { last_error = 0x3008; return 0; }
  std::lock_guard lock(driver.mutex);
  auto init = driver.Fn<unsigned (*)(void*, int*, int*)>("eglInitialize");
  if (!Result(init(display, major, minor))) return 0;
  if (!driver.initialized) {
    const auto query = driver.Fn<const char* (*)(void*, int)>("eglQueryString");
    const char* version = query(display, 0x3054);
    const auto extensions = query(display, kExtensions);
    auto setter = Extension(extensions, "EGL_ANDROID_blob_cache") ? driver.Proc("eglSetBlobCacheFuncsANDROID") : nullptr;
    InstallEglCache(display, driver.backend, version ? version : "", setter);
    Log(kLogInfo, "EGL %s initialized, version=%s, blob cache=%d", driver.backend, version ? version : "?", setter != nullptr);
    driver.initialized = true;
  }
  return 1;
}

ELIXIR_ANDROID_FN(unsigned, eglTerminate)(void* display) noexcept {
  auto& driver = Host();
  if (!display || display != driver.display) { last_error = 0x3008; return 0; }
  std::lock_guard lock(driver.mutex);
  if (!Result(driver.Fn<unsigned (*)(void*)>("eglTerminate")(display))) return 0;
  ClearProgramContexts();
  if (driver.initialized) ReleaseEglCache(display);
  driver.initialized = false;
  return 1;
}

ELIXIR_ANDROID_FN(unsigned, eglMakeCurrent)(void* display, void* draw, void* read, void* context) noexcept {
  static const auto bind = Host().Fn<unsigned (*)(void*, void*, void*, void*)>("eglMakeCurrent");
  if (!Result(bind && bind(display, draw, read, context))) {
    Log(kLogWarn, "EGL %s failed to bind a context (0x%x)", Host().backend, last_error);
    return 0;
  }
  if (context) {
    auto& driver = Host();
    if (draw && driver.immediate && !driver.SetInterval(display, 0)) {
      const int error = driver.Error();
      static std::once_flag warned;
      std::call_once(warned, [error] { Log(kLogWarn, "EGL ANGLE Vulkan could not set swap interval 0 (0x%x)", error); });
    }
    static std::once_flag logged;
    std::call_once(logged, [] {
      const auto query = Host().Fn<const char* (*)(unsigned)>("glGetString");
      const char* gpu = query ? query(0x1f01) : nullptr;
      const char* version = query ? query(0x1f02) : nullptr;
      Log(kLogInfo, "renderer=%s stage=context gpu=%s driver=%s", Host().backend, gpu ? gpu : "?", version ? version : "?");
    });
  }
  return 1;
}

ELIXIR_ANDROID_FN(void*, eglCreateContext)(void* display, void* config, void* share, const int* attrs) noexcept {
  const auto create = Host().Fn<void* (*)(void*, void*, void*, const int*)>("eglCreateContext");
  if (!create) { last_error = 0x3008; return nullptr; }
  auto context = create(display, config, share, attrs);
  if (context) RegisterProgramContext(context, share);
  return context;
}

ELIXIR_ANDROID_FN(unsigned, eglDestroyContext)(void* display, void* context) noexcept {
  const auto destroy = Host().Fn<unsigned (*)(void*, void*)>("eglDestroyContext");
  if (!Result(destroy && destroy(display, context))) return 0;
  ForgetProgramContext(context);
  return 1;
}

ELIXIR_ANDROID_FN(void*, eglCreateWindowSurface)(void* display, void* config, void* window, const int* attrs) noexcept {
  const auto hwnd = ResolveEglWindow(window);
  if (!hwnd) { last_error = 0x300b; return nullptr; }
  const auto create = Host().Fn<void* (*)(void*, void*, HWND, const int*)>("eglCreateWindowSurface");
  if (!create) { last_error = 0x3008; return nullptr; }
  if (Host().initial_interval && (!attrs || *attrs == kNone)) {
    static constexpr int immediate[] = {kSwapIntervalAngle, 0, kNone};
    return create(display, config, hwnd, immediate);
  }
  return create(display, config, hwnd, attrs);
}

ELIXIR_ANDROID_FN(unsigned, eglSwapBuffers)(void* display, void* surface) noexcept {
  static const auto swap = Host().Fn<unsigned (*)(void*, void*)>("eglSwapBuffers");
  const auto ok = Result(swap && swap(display, surface));
  if (ok) egl_frames.fetch_add(1, std::memory_order_relaxed);
  if (const auto hook = present_hook.load(std::memory_order_acquire)) {
    if (ok || last_error == kContextLost || last_error == 0x300d || last_error == 0x300b) hook(!ok);
  }
  return ok;
}

ELIXIR_ANDROID_FN(unsigned, eglSwapInterval)(void* display, int interval) noexcept {
  return Result(Host().SetInterval(display, interval));
}

ELIXIR_ANDROID_FN(const char*, eglQueryString)(void* display, int what) noexcept {
  const auto query = Host().Fn<const char* (*)(void*, int)>("eglQueryString");
  if (!query) { last_error = 0x3008; return nullptr; }
  const char* answer = query(display, what);
  if (!answer || what != kExtensions) return answer;
  static std::mutex mutex;
  static std::unordered_set<std::string> results;
  std::string filtered;
  for (const auto allowed : {"EGL_KHR_create_context", "EGL_KHR_surfaceless_context", "EGL_KHR_gl_colorspace",
      "EGL_KHR_image_base", "EGL_KHR_gl_texture_2D_image", "EGL_KHR_gl_texture_cubemap_image", "EGL_KHR_gl_renderbuffer_image",
      "EGL_KHR_fence_sync", "EGL_KHR_reusable_sync", "EGL_KHR_wait_sync", "EGL_KHR_partial_update",
      "EGL_EXT_buffer_age", "EGL_KHR_swap_buffers_with_damage", "EGL_EXT_swap_buffers_with_damage",
      "EGL_EXT_create_context_robustness", "EGL_ANDROID_presentation_time", "EGL_KHR_no_config_context"}) {
    if (Extension(answer, allowed)) {
      if (!filtered.empty()) filtered += ' ';
      filtered += allowed;
    }
  }
  std::lock_guard lock(mutex);
  return results.emplace(std::move(filtered)).first->c_str();
}

#define MANUAL(name)
#define ENTRY(name, core, ...) struct Id_##name { static constexpr auto value = #name; };
#include "android/egl_entries.inc"
#undef ENTRY
#undef MANUAL

const Entry entries[] = {
#define MANUAL(name) {#name, true, reinterpret_cast<void*>(&elixir_android_##name)},
#define ENTRY(name, core, ...) {#name, core, reinterpret_cast<void*>(&Forward<Id_##name, __VA_ARGS__>::Call)},
#include "android/egl_entries.inc"
#undef ENTRY
#undef MANUAL
};
}

namespace elixir::android {

void* FindEglEntryPoint(const char* name) noexcept {
  return gles::Lookup(entries, name);
}

void RegisterEglExports(bionic::ExportTable& table) {
  for (const auto& entry : entries) {
    if (!entry.core) continue;
    table.Add(kLibEgl, entry.name, entry.thunk);
  }
}
}

namespace elixir::android {
void SetEglPresentHook(EglPresentHook hook) { present_hook.store(hook, std::memory_order_release); }
std::uint64_t EglFrames() { return egl_frames.load(std::memory_order_relaxed); }
const char* SelectedEglDriver() { return Host().display ? Host().backend : nullptr; }
}

namespace elixir::android::gles {
void* Resolve(const char* name) noexcept { return Host().Proc(name); }

void Missing(const char* name) noexcept {
  if (name[0] == 'e') last_error = 0x3008;
}
}
