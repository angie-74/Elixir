// Copyright 2026 Elixir Project Authors
// Licensed under the Apache License, Version 2.0
#include <windows.h>

#include <cstdio>
#include <cstring>
#include <filesystem>
#include <string>
#include <vector>

#include <mcpelauncher/linker.h>

#include "mac/engine_host.h"
#include "platform/windows/crash_reporter.h"

namespace {

bool g_quiet = false;

void HostLogSink(int priority, const char* tag, const char* message) {
  if (g_quiet && priority < 5) return;
  std::fprintf(stderr, "[guest %d/%s] %s\n", priority, tag != nullptr ? tag : "", message != nullptr ? message : "");
}

void DescribeCode(std::uintptr_t address, char* text, std::size_t size) {
  std::snprintf(text, size, "%s", elixir::platform::DescribeAddress(address).c_str());
}

void ReportHandledFault(void* pointers, const char* reason) {
  elixir::platform::ReportHandledException(pointers, reason);
}

void Note(const std::string& line) {
  if (!g_quiet) std::fprintf(stderr, "elixir_mac_host: %s\n", line.c_str());
}

bool TakeValue(const std::string& argument, const char* name, std::string* value) {
  const std::string prefix = std::string("--") + name + "=";
  if (argument.rfind(prefix, 0) != 0) return false;
  *value = argument.substr(prefix.size());
  return true;
}

int Usage() {
  std::fprintf(stderr,
               "usage: elixir_mac_host --engine=<file> --guest-runtime=<folder>\n"
               "       [--mount=<guest folder>=<Windows folder>]... [--mount-ro=<guest folder>=<Windows folder>]...\n"
               "       [--env=NAME=value]... [--web-data=<Windows folder>] [--quiet] [--park-windows]\n"
               "       [--] [arguments for the engine]\n"
               "Runs the engine that runs Roblox's macOS client inside Elixir's runtime.\n");
  return elixir::mac::kEngineExitUsage;
}

bool GuestFault(std::uintptr_t address, elixir::platform::SymbolInfo* info) {
  Dl_info found{};
  if (linker::dladdr(reinterpret_cast<const void*>(address), &found) == 0 || found.dli_fname == nullptr) return false;
  const char* name = std::strrchr(found.dli_fname, '/');
  info->module = name != nullptr ? name + 1 : found.dli_fname;
  info->module_offset = address - reinterpret_cast<std::uintptr_t>(found.dli_fbase);
  if (found.dli_sname != nullptr) {
    info->symbol = found.dli_sname;
    info->symbol_offset = address - reinterpret_cast<std::uintptr_t>(found.dli_saddr);
  }
  return true;
}

}

int main(int argc, char** argv) {
  elixir::mac::EngineHost host;
  std::string engine;
  std::string guest_runtime;
  bool rest = false;
  for (int i = 1; i < argc; ++i) {
    const std::string argument = argv[i];
    std::string value;
    if (rest) {
      host.arguments.push_back(argument);
    } else if (argument == "--") {
      rest = true;
    } else if (argument == "--quiet") {
      g_quiet = true;
    } else if (argument == "--park-windows") {
      host.park_windows = true;
    } else if (TakeValue(argument, "engine", &value)) {
      engine = value;
    } else if (TakeValue(argument, "guest-runtime", &value)) {
      guest_runtime = value;
    } else if (TakeValue(argument, "web-data", &value)) {
      host.web_data = value;
    } else if (TakeValue(argument, "mount", &value) || TakeValue(argument, "mount-ro", &value)) {
      const std::size_t split = value.find('=');
      if (split == std::string::npos || split == 0 || split + 1 >= value.size() || value[0] != '/') return Usage();
      elixir::bionic::vfs::Mount mount;
      mount.guest_prefix = value.substr(0, split);
      mount.host_path = std::filesystem::path(value.substr(split + 1)).generic_string();
      mount.read_only = argument.rfind("--mount-ro=", 0) == 0;
      host.mounts.push_back(std::move(mount));
    } else if (TakeValue(argument, "env", &value)) {
      const std::size_t split = value.find('=');
      if (split == std::string::npos || split == 0) return Usage();
      host.environment.emplace_back(value.substr(0, split), value.substr(split + 1));
    } else {
      return Usage();
    }
  }
  if (engine.empty() || guest_runtime.empty()) return Usage();
  host.engine = engine;
  host.guest_runtime = guest_runtime;
  host.log_sink = &HostLogSink;
  host.describe_code = &DescribeCode;
  host.report_fault = &ReportHandledFault;
  host.note = &Note;

  {
    elixir::platform::CrashReporterOptions crash;
    crash.directory = (std::filesystem::path(argv[0]).parent_path() / "mac-host-crashes").wstring();
    crash.write_minidump = true;
    crash.product_version = "mac-host";
    crash.guest_symbolizer = &GuestFault;
    elixir::platform::InstallCrashReporter(crash);
  }

  std::string error;
  const int result = elixir::mac::RunEngine(host, &error);
  if (!error.empty()) std::fprintf(stderr, "elixir_mac_host: %s\n", error.c_str());
  return result;
}
