// Copyright 2026 Elixir Project Authors
// Licensed under the Apache License, Version 2.0
#ifndef ELIXIR_LAUNCHER_CORE_MAC_VERSIONS_H_
#define ELIXIR_LAUNCHER_CORE_MAC_VERSIONS_H_

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <map>
#include <string>
#include <string_view>
#include <vector>

#include "core/mac_client.h"
#include "core/paths.h"
#include "core/roblox_download.h"
#include "update/mac_deployment.h"

namespace elixir::launcher {

inline constexpr std::size_t kMacMostHistoryCommits = 100;
inline constexpr std::size_t kMacMostListedVersions = 80;

struct MacHistoryCommit {
  std::string sha;
  std::string date;
};

struct MacListedVersion {
  std::string version;
  std::string upload;
  std::string published_at;
  bool checked = false;
  update::MacRemoteVerdict verdict = update::MacRemoteVerdict::kUnknown;
};

struct MacVersionList {
  bool ok = false;
  bool stale = false;
  std::vector<MacListedVersion> versions;
  std::string latest_upload;
  std::wstring error;
  std::int64_t retry_at = 0;
};

struct MacVersionCache {
  std::vector<MacHistoryCommit> history;
  std::map<std::string, update::MacClientVersion> commits;
  std::map<std::string, bool> intel;
};

bool IsMacVersionText(std::string_view version);
int CompareMacVersions(std::string_view a, std::string_view b);

std::wstring MacHistoryApiPath();
std::string MacHistoryFileUrl(std::string_view sha);
const std::vector<std::string>& MacHistoryFileHosts();
bool ParseMacHistoryCommits(std::string_view json, std::vector<MacHistoryCommit>* commits, std::string* why);

MacVersionCache ParseMacVersionCache(std::string_view json);
std::string SerializeMacVersionCache(const MacVersionCache& cache);
std::wstring MacVersionCachePath(const LauncherPaths& paths);
MacVersionCache ReadMacVersionCache(const std::wstring& path);
bool WriteMacVersionCache(const std::wstring& path, const MacVersionCache& cache);

std::vector<MacListedVersion> AssembleMacVersions(const std::vector<MacHistoryCommit>& history,
                                                  const MacVersionCache& cache, const MacLatest& latest);

struct MacVersionSources {
  std::function<MacLatest()> latest;
  std::function<GitHubApiResponse()> history;
  std::function<bool(const std::string& sha, update::MacClientVersion* version)> file;
  int workers = 1;
};

MacVersionList BuildMacVersionList(const MacVersionSources& sources, MacVersionCache* cache, std::int64_t now,
                                   const std::atomic<bool>* cancel);

MacVersionList FetchMacVersionList(const LauncherPaths& paths, const std::atomic<bool>* cancel);

update::MacRemoteVerdict CheckMacVersionArchive(const LauncherPaths& paths, const std::string& upload,
                                                const std::atomic<bool>* cancel);

}

#endif
