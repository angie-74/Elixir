// Copyright 2026 Elixir Project Authors
// Licensed under the Apache License, Version 2.0
#include "mac/engine_host.h"

#include <windows.h>

#include <cstdio>
#include <cstdlib>
#include <string>
#include <unordered_map>

#include <mcpelauncher/linker.h>

#include "abi/sysv_abi.h"
#include "bionic/core/core.h"
#include "bionic/export_table.h"
#include "bionic/guest_ext.h"
#include "bionic/guest_program.h"
#include "bionic/net.h"
#include "bionic/runtime.h"
#include "graphics/vulkan/extension_policy.h"
#include "graphics/vulkan/guest_vulkan.h"
#include "graphics/vulkan/present_policy.h"
#include "mac/host_exports.h"
#include "mac/root_certificates.h"
#include "mac/sdl_bridge.h"
#if defined(ELIXIR_MAC_HAS_WEBKIT)
#include "mac/webkit_bridge.h"
#endif
#include "platform/windows/guest_tls.h"

namespace elixir::mac {
namespace {

using abi::SysvFn;

constexpr std::uint32_t kGuestUser = 10100;

int Fail(std::string* error, int code, std::string text) {
  if (error != nullptr) *error = std::move(text);
  return code;
}

bool HasMount(const std::vector<bionic::vfs::Mount>& mounts, const char* prefix) {
  for (const bionic::vfs::Mount& mount : mounts) {
    if (mount.guest_prefix == prefix) return true;
  }
  return false;
}

}

int RunEngine(const EngineHost& host, std::string* error) {
  std::error_code ignored;
  if (host.engine.empty() || host.guest_runtime.empty()) {
    return Fail(error, kEngineExitUsage, "no engine or no guest runtime folder was named");
  }
  const std::filesystem::path engine_path = std::filesystem::absolute(host.engine, ignored);
  if (!std::filesystem::is_regular_file(engine_path, ignored)) {
    return Fail(error, kEngineExitMissing, "the Mac engine is missing: " + engine_path.string());
  }
  const std::string runtime_dir = std::filesystem::absolute(host.guest_runtime, ignored).generic_string();
  const auto note = [&host](const std::string& line) {
    if (host.note != nullptr) host.note(line);
  };
  const auto stage = [&host](const char* name, const std::string& detail) {
    if (host.stage != nullptr) host.stage(name, detail);
  };

  bionic::vfs::SetMarkerLinks(bionic::vfs::MarkerLinks::kWhenWindowsRefuses);
  bionic::vfs::SetUnixModes(true);
  bionic::net::SetUnixDatagramSockets(true);

  bionic::RuntimeOptions options;
  options.package_name = "com.elixir.mac";
  options.log_sink = host.log_sink;
  options.log_flush = host.log_flush;
  options.describe_code = host.describe_code;
  options.report_fault = host.report_fault;
  {
    bionic::core::GuestIdentity identity;
    identity.uid = kGuestUser;
    identity.gid = kGuestUser;
    bionic::core::SetGuestIdentity(identity);
  }
  bionic::ExportTable table;
  if (!bionic::InitializeGuestLibc(options, &table)) {
    return Fail(error, kEngineExitHost, "this PC cannot give guest code its thread pointer");
  }

  std::filesystem::path scratch = host.scratch;
  const bool own_scratch = scratch.empty();
  if (own_scratch) {
    scratch = std::filesystem::temp_directory_path(ignored) / ("elixir-mac-" + std::to_string(GetCurrentProcessId()));
  }
  std::filesystem::create_directories(scratch, ignored);
  std::vector<bionic::vfs::Mount> mounts = host.mounts;
  if (!HasMount(mounts, "/data/local/tmp")) mounts.push_back({"/data/local/tmp", scratch.generic_string(), false});
  if (!HasMount(mounts, "/tmp")) {
    std::filesystem::create_directories(scratch / "tmp", ignored);
    mounts.push_back({"/tmp", (scratch / "tmp").generic_string(), false});
  }
  if (!HasMount(mounts, "/etc/ssl")) {
    const std::size_t roots = WriteRootCertificateBundle(scratch / "ssl" / "certs" / "ca-certificates.crt");
    if (roots != 0) mounts.push_back({"/etc/ssl", (scratch / "ssl").generic_string(), true});
    note("certificates: " + std::to_string(roots) + " of Windows' trusted roots are offered to the Mac engine");
  }
  bionic::vfs::SetMounts(mounts.data(), mounts.size());

  linker::init();
  if (!table.conflicts().empty()) {
    std::string names;
    for (const std::string& conflict : table.conflicts()) names += (names.empty() ? "" : ", ") + conflict;
    return Fail(error, kEngineExitHost, "two of Elixir's own libraries offer the same name: " + names);
  }
  bionic::InstallSyntheticLibraries(table);
  {
    const char* loose = std::getenv("ELIXIR_MAC_TEST_LOOSE_WAITS");
    const bool exact = loose == nullptr || loose[0] != '1';
    bionic::SetExactTimedWaits(exact);
    if (host.note != nullptr) {
      host.note(exact ? "waits: a sleep or a timed wait of 1.5 ms or more ends at the time asked for; its last 0.6 ms "
                        "is spent watching the clock"
                      : "waits: test switch: timed waits end when Windows' timer next ticks");
    }
  }
  {
    vulkan::ShowHostSurfaceExtension(true);
    {
      const char* exact = std::getenv("ELIXIR_MAC_TEST_EXACT_PRESENT_MODES");
      vulkan::SetGuestKnowsCorePresentModesOnly(exact == nullptr || exact[0] != '1');
    }
    std::unordered_map<std::string, void*> exports;
    vulkan::RegisterVulkanExports(exports);
    linker::load_library("libvulkan.so", exports);
  }
  {
    PrepareHostSdl();
    if (host.park_windows) ParkWindowsOffScreen();
    WindowScaleHooks scale_hooks;
    scale_hooks.surface_made = [](void* window, void* hwnd, void* surface) {
      vulkan::RegisterNativeWindow(window, static_cast<HWND>(hwnd), true);
      vulkan::NoteSurfaceOfWindow(static_cast<VkSurfaceKHR>(surface), window);
    };
    scale_hooks.surface_gone = [](void* surface) {
      vulkan::ForgetSurfaceOfWindow(static_cast<VkSurfaceKHR>(surface));
    };
    scale_hooks.window_gone = [](void* window) { vulkan::UnregisterNativeWindow(window); };
    scale_hooks.scale_wanted = [](void* window, float scale, float stretch) {
      vulkan::SetNativeWindowRenderScale(window, RenderScale{scale, stretch});
    };
    scale_hooks.scale_in_effect = [](void* window) { return vulkan::WindowRenderScaleInEffect(window).y(); };
    scale_hooks.stretch_in_effect = [](void* window) { return vulkan::WindowRenderScaleInEffect(window).stretch(); };
    SetWindowScaleHooks(scale_hooks);
    std::unordered_map<std::string, void*> exports;
    SetSdlNote(host.note);
    RegisterSdlExports(exports);
    linker::load_library(kSdlLibraryName, exports);
  }
  {
    std::unordered_map<std::string, void*> exports;
    RegisterHostExports(exports);
    linker::load_library(kHostLibraryName, exports);
  }
#if defined(ELIXIR_MAC_HAS_WEBKIT)
  if (!host.web_data.empty()) {
    std::filesystem::create_directories(host.web_data, ignored);
    SetWebKitDataFolder(host.web_data);
    SetWebKitNote(host.note);
    std::unordered_map<std::string, void*> exports;
    const std::size_t offered = RegisterWebKitExports(exports);
    linker::load_library(kWebKitLibraryName, exports);
    note("web pages: Roblox's own pages are shown by Microsoft Edge WebView2 (" + std::to_string(offered) +
         " functions offered to the Mac engine)");
  }
#endif
  linker::update_LD_LIBRARY_PATH((engine_path.parent_path().generic_string() + ";" + runtime_dir).c_str());

  platform::EnsureGuestThread();
  {
    std::string extension_error;
    const std::string extension = runtime_dir + "/" + bionic::kGuestLibcExtensionName;
    if (!bionic::LoadGuestLibcExtension(extension, &extension_error)) {
      return Fail(error, kEngineExitHost, "cannot install the guest libc extension: " + extension_error);
    }
  }

  const auto guest_setenv =
      reinterpret_cast<SysvFn<int(const char*, const char*, int)>>(table.Find(bionic::kLibc, "setenv"));
  if (guest_setenv != nullptr) {
    guest_setenv("TMPDIR", "/data/local/tmp", 0);
    for (const auto& [name, value] : host.environment) guest_setenv(name.c_str(), value.c_str(), 1);
  }

  stage("loading", "the Mac engine");
  const ULONGLONG load_start = GetTickCount64();
  bionic::GuestProgram loaded;
  {
    std::string load_error;
    if (!bionic::LoadGuestProgram(engine_path.generic_string(), &loaded, &load_error)) {
      return Fail(error, kEngineExitLoad, "cannot load the Mac engine " + engine_path.string() + ": " + load_error);
    }
  }
  stage("loaded", "the Mac engine in " + std::to_string(GetTickCount64() - load_start) + " ms");

  std::vector<std::string> storage;
  storage.push_back(engine_path.generic_string());
  for (const std::string& argument : host.arguments) storage.push_back(argument);
  std::vector<char*> guest_argv;
  for (std::string& argument : storage) guest_argv.push_back(argument.data());
  guest_argv.push_back(nullptr);
  char** guest_environ = nullptr;
  if (auto* slot = static_cast<char***>(table.Find(bionic::kLibc, "environ"))) guest_environ = *slot;

  std::fflush(stdout);
  stage("roblox-started", "the Mac engine's own start");
  const int result = loaded.main(static_cast<int>(storage.size()), guest_argv.data(), guest_environ);
  std::fflush(stdout);
  std::fflush(stderr);
  if (const auto guest_exit = reinterpret_cast<SysvFn<void(int)>>(table.Find(bionic::kLibc, "exit"))) {
    guest_exit(result);
  }
  if (own_scratch) std::filesystem::remove_all(scratch, ignored);
  return result;
}

namespace {

struct EngineThread {
  const EngineHost* host = nullptr;
  std::string* error = nullptr;
  int result = kEngineExitHost;
};

DWORD WINAPI EngineThreadMain(void* parameter) {
  auto* run = static_cast<EngineThread*>(parameter);
  run->result = RunEngine(*run->host, run->error);
  return 0;
}

}

int RunEngineOnItsOwnThread(const EngineHost& host, std::string* error) {
  EngineThread run;
  run.host = &host;
  run.error = error;
  HANDLE thread = CreateThread(nullptr, kEngineStackBytes, &EngineThreadMain, &run, 0, nullptr);
  if (thread == nullptr) {
    return Fail(error, kEngineExitHost,
                "Windows did not start the Mac engine's thread (error " + std::to_string(GetLastError()) + ")");
  }
  WaitForSingleObject(thread, INFINITE);
  CloseHandle(thread);
  return run.result;
}

}
