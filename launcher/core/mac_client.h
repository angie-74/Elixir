// Copyright 2026 Elixir Project Authors
// Licensed under the Apache License, Version 2.0
#ifndef ELIXIR_LAUNCHER_CORE_MAC_CLIENT_H_
#define ELIXIR_LAUNCHER_CORE_MAC_CLIENT_H_

#include <atomic>
#include <cstdint>
#include <functional>
#include <string>
#include <vector>

#include "core/config.h"
#include "core/paths.h"
#include "update/mac_deployment.h"

namespace elixir::launcher {

inline constexpr wchar_t kMacEngineFileName[] = L"rosemary";
inline constexpr wchar_t kMacBundleName[] = L"RobloxPlayer.app";
inline constexpr char kMacBundleIdentifier[] = "com.roblox.RobloxPlayer";
inline constexpr std::uint64_t kMacMostClientBytes = 1024ull * 1024 * 1024;

struct MacPaths {
  std::wstring root;
  std::wstring engines;
  std::wstring system_files;
  std::wstring apps;
  std::wstring downloads;
};

MacPaths MacPathsOf(const LauncherPaths& paths);

struct MacFile {
  std::string name;
  std::string url;
  std::string sha256;
  std::uint64_t size = 0;
};

bool MacSupportAvailable();
const MacFile& MacEngineFile();
std::string MacEngineId();
const std::vector<MacFile>& MacSystemFiles();
std::uint64_t MacSystemFilesSize();

std::wstring MacEngineDirectory(const MacPaths& paths, std::string_view engine);
std::wstring MacEnginePath(const MacPaths& paths, std::string_view engine);
std::wstring MacSystemFilePath(const MacPaths& paths, const MacFile& file);

bool MacEngineInstalled(const MacPaths& paths, std::string_view engine);
bool MacSystemFilesPresent(const MacPaths& paths);
bool MacClientReady(const LauncherConfig& config, const LauncherPaths& paths);
bool MacEngineStale(const LauncherConfig& config);

std::wstring MacClientResourcesDirectory(const std::wstring& install_dir);
bool RobloxIsInstalled(const LauncherConfig& config, const LauncherPaths& paths);
std::string InstalledRobloxVersion(const LauncherConfig& config);

enum class MacStage { kChecking, kEngine, kSystemFiles, kRoblox, kUnpacking };

struct MacProgress {
  MacStage stage = MacStage::kChecking;
  int step = 0;
  int steps = 0;
  std::uint64_t done = 0;
  std::uint64_t total = 0;
};
using MacProgressCallback = std::function<void(const MacProgress&)>;

struct MacLatest {
  bool ok = false;
  std::string version;
  std::string upload;
  std::wstring error;
};

MacLatest FetchLatestMacClient(const std::atomic<bool>* cancel);

struct MacInstallResult {
  bool ok = false;
  bool cancelled = false;
  bool already_current = false;
  std::wstring error;
  std::string log;
  MacInstalled installed;
};

update::MacRemoteArchive InspectMacClientArchive(std::string_view upload, const std::atomic<bool>* cancel);

MacInstallResult InstallMacClient(const LauncherPaths& paths, const MacInstalled& current,
                                  const MacProgressCallback& progress, const std::atomic<bool>* cancel,
                                  const update::MacClientVersion* wanted = nullptr);

struct MacUnpackResult {
  bool ok = false;
  std::wstring error;
  std::string log;
  std::string version;
  std::size_t files = 0;
  std::size_t modes = 0;
};

MacUnpackResult UnpackMacClient(const std::wstring& archive, const std::wstring& destination);

void RemoveOtherMacClients(const MacPaths& paths, const MacInstalled& keep, const MacInstalled& keep_too = {});
bool MacClientOnDisk(const MacInstalled& installed);
void RemoveOtherMacEngines(const MacPaths& paths, std::string_view keep);

}

#endif
