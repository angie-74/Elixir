// Copyright 2026 Elixir Project Authors
// Licensed under the Apache License, Version 2.0
#include "core/mac_versions.h"

#include <windows.h>

#include <algorithm>
#include <future>
#include <mutex>
#include <optional>
#include <set>

#include "core/i18n.h"
#include "core/json.h"
#include "core/util.h"
#include "update/http_download.h"

namespace elixir::launcher {
namespace {

constexpr std::size_t kShaLength = 40;
constexpr std::size_t kMostVersionLength = 40;
constexpr std::size_t kMostPartDigits = 9;
constexpr std::size_t kMostCachedCommits = 400;
constexpr std::size_t kMostCachedArchives = 400;
constexpr std::uint64_t kMostCacheBytes = 512 * 1024;
constexpr std::size_t kMostHistoryFileBytes = 16 * 1024;
constexpr int kMostWorkers = 8;
constexpr std::string_view kDateShape = "0000-00-00T00:00:00Z";
constexpr char kHistoryFiles[] =
    "https://raw.githubusercontent.com/Roblox-DeployHistory-Updates/version-hash-saver/";

bool Cancelled(const std::atomic<bool>* cancel) { return cancel != nullptr && cancel->load(); }

bool IsCommitSha(std::string_view sha) {
  return sha.size() == kShaLength && std::all_of(sha.begin(), sha.end(), [](char c) {
           return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'f');
         });
}

bool IsCommitDate(std::string_view date) {
  if (date.size() != kDateShape.size()) return false;
  for (std::size_t i = 0; i < date.size(); ++i) {
    const bool digit = date[i] >= '0' && date[i] <= '9';
    if (kDateShape[i] == '0' ? !digit : date[i] != kDateShape[i]) return false;
  }
  return true;
}

std::vector<std::uint64_t> PartsOf(std::string_view version) {
  std::vector<std::uint64_t> parts;
  if (!IsMacVersionText(version)) return parts;
  std::uint64_t part = 0;
  for (const char c : version) {
    if (c == '.') {
      parts.push_back(part);
      part = 0;
    } else {
      part = part * 10 + static_cast<std::uint64_t>(c - '0');
    }
  }
  parts.push_back(part);
  return parts;
}

std::mutex& CacheLock() {
  static std::mutex lock;
  return lock;
}

bool IsVerdictToKeep(update::MacRemoteVerdict verdict) {
  return verdict == update::MacRemoteVerdict::kIntel || verdict == update::MacRemoteVerdict::kNotIntel;
}

}

bool IsMacVersionText(std::string_view version) {
  if (version.empty() || version.size() > kMostVersionLength) return false;
  std::size_t digits = 0;
  for (const char c : version) {
    if (c == '.') {
      if (digits == 0) return false;
      digits = 0;
    } else if (c >= '0' && c <= '9') {
      if (++digits > kMostPartDigits) return false;
    } else {
      return false;
    }
  }
  return digits > 0;
}

int CompareMacVersions(std::string_view a, std::string_view b) {
  const std::vector<std::uint64_t> left = PartsOf(a);
  const std::vector<std::uint64_t> right = PartsOf(b);
  if (left < right) return -1;
  if (right < left) return 1;
  return 0;
}

std::wstring MacHistoryApiPath() {
  return L"/repos/Roblox-DeployHistory-Updates/version-hash-saver/commits?path=MacPlayer.json&per_page=" +
         std::to_wstring(kMacMostHistoryCommits);
}

std::string MacHistoryFileUrl(std::string_view sha) {
  if (!IsCommitSha(sha)) return {};
  return std::string(kHistoryFiles) + std::string(sha) + "/MacPlayer.json";
}

const std::vector<std::string>& MacHistoryFileHosts() {
  static const std::vector<std::string> hosts = {"raw.githubusercontent.com"};
  return hosts;
}

bool ParseMacHistoryCommits(std::string_view json, std::vector<MacHistoryCommit>* commits, std::string* why) {
  const auto fail = [why](const char* text) {
    if (why != nullptr) *why = text;
    return false;
  };
  if (commits == nullptr) return fail("nowhere to put the result");
  commits->clear();
  std::string parse_error;
  const std::optional<Json> document = Json::Parse(json, &parse_error);
  if (!document || !document->is_array()) return fail("the answer is not a list of changes");
  std::set<std::string> seen;
  for (const Json& item : document->items()) {
    if (commits->size() >= kMacMostHistoryCommits) break;
    if (!item.is_object()) continue;
    const std::string sha = item.GetString("sha");
    const Json* commit = item.Find("commit");
    if (!IsCommitSha(sha) || commit == nullptr || !commit->is_object()) continue;
    std::string date;
    for (const char* who : {"committer", "author"}) {
      const Json* person = commit->Find(who);
      if (person == nullptr || !person->is_object()) continue;
      const std::string stamped = person->GetString("date");
      if (!IsCommitDate(stamped)) continue;
      date = stamped;
      break;
    }
    if (date.empty() || !seen.insert(sha).second) continue;
    commits->push_back(MacHistoryCommit{sha, date});
  }
  if (commits->empty()) return fail("the answer names no change");
  std::stable_sort(commits->begin(), commits->end(),
                   [](const MacHistoryCommit& a, const MacHistoryCommit& b) { return a.date > b.date; });
  return true;
}

MacVersionCache ParseMacVersionCache(std::string_view json) {
  MacVersionCache cache;
  std::string parse_error;
  const std::optional<Json> document = Json::Parse(json, &parse_error);
  if (!document || !document->is_object() || document->GetInt("schema", 0) != 1) return cache;
  if (const Json* history = document->Find("history"); history != nullptr && history->is_array()) {
    for (const Json& item : history->items()) {
      if (cache.history.size() >= kMacMostHistoryCommits) break;
      if (!item.is_object()) continue;
      MacHistoryCommit commit{item.GetString("sha"), item.GetString("date")};
      if (IsCommitSha(commit.sha) && IsCommitDate(commit.date)) cache.history.push_back(std::move(commit));
    }
  }
  if (const Json* commits = document->Find("commits"); commits != nullptr && commits->is_object()) {
    for (const Json::Member& member : commits->members()) {
      if (cache.commits.size() >= kMostCachedCommits) break;
      if (!IsCommitSha(member.first) || !member.second.is_object()) continue;
      update::MacClientVersion version;
      version.version = member.second.GetString("version");
      version.upload = member.second.GetString("upload");
      if (!IsMacVersionText(version.version) || !update::IsMacUploadName(version.upload)) continue;
      cache.commits[member.first] = std::move(version);
    }
  }
  if (const Json* intel = document->Find("intel"); intel != nullptr && intel->is_object()) {
    for (const Json::Member& member : intel->members()) {
      if (cache.intel.size() >= kMostCachedArchives) break;
      if (!update::IsMacUploadName(member.first) || !member.second.is_bool()) continue;
      cache.intel[member.first] = member.second.AsBool(false);
    }
  }
  return cache;
}

std::string SerializeMacVersionCache(const MacVersionCache& cache) {
  Json document = Json::MakeObject();
  document.Set("schema", Json(1));
  Json history = Json::MakeArray();
  for (const MacHistoryCommit& commit : cache.history) {
    Json item = Json::MakeObject();
    item.Set("sha", Json(commit.sha));
    item.Set("date", Json(commit.date));
    history.Push(std::move(item));
  }
  document.Set("history", std::move(history));
  Json commits = Json::MakeObject();
  for (const auto& [sha, version] : cache.commits) {
    Json item = Json::MakeObject();
    item.Set("version", Json(version.version));
    item.Set("upload", Json(version.upload));
    commits.Set(sha, std::move(item));
  }
  document.Set("commits", std::move(commits));
  Json intel = Json::MakeObject();
  for (const auto& [upload, runs] : cache.intel) intel.Set(upload, Json(runs));
  document.Set("intel", std::move(intel));
  return document.Dump();
}

std::wstring MacVersionCachePath(const LauncherPaths& paths) {
  return JoinPath(MacPathsOf(paths).root, L"versions.json");
}

MacVersionCache ReadMacVersionCache(const std::wstring& path) {
  std::string text;
  std::wstring error;
  if (!PathIsFile(path) || !ReadFileBytes(path, &text, &error, kMostCacheBytes)) return {};
  return ParseMacVersionCache(text);
}

bool WriteMacVersionCache(const std::wstring& path, const MacVersionCache& cache) {
  std::wstring error;
  if (!EnsureDirectory(ParentDirectory(path), &error)) return false;
  return AtomicWriteFile(path, SerializeMacVersionCache(cache), AtomicWriteBackup::kNone, &error);
}

std::vector<MacListedVersion> AssembleMacVersions(const std::vector<MacHistoryCommit>& history,
                                                  const MacVersionCache& cache, const MacLatest& latest) {
  std::vector<MacListedVersion> versions;
  std::map<std::string, std::size_t> place;
  for (const MacHistoryCommit& commit : history) {
    const auto known = cache.commits.find(commit.sha);
    if (known == cache.commits.end()) continue;
    const auto found = place.find(known->second.upload);
    if (found != place.end()) {
      MacListedVersion& listed = versions[found->second];
      if (commit.date < listed.published_at) listed.published_at = commit.date;
      continue;
    }
    place[known->second.upload] = versions.size();
    MacListedVersion listed;
    listed.version = known->second.version;
    listed.upload = known->second.upload;
    listed.published_at = commit.date;
    versions.push_back(std::move(listed));
  }
  if (latest.ok && IsMacVersionText(latest.version) && update::IsMacUploadName(latest.upload) &&
      place.find(latest.upload) == place.end()) {
    MacListedVersion listed;
    listed.version = latest.version;
    listed.upload = latest.upload;
    versions.push_back(std::move(listed));
  }
  std::stable_sort(versions.begin(), versions.end(), [](const MacListedVersion& a, const MacListedVersion& b) {
    const int order = CompareMacVersions(a.version, b.version);
    if (order != 0) return order > 0;
    return a.published_at > b.published_at;
  });
  if (versions.size() > kMacMostListedVersions) versions.resize(kMacMostListedVersions);
  for (MacListedVersion& listed : versions) {
    const auto known = cache.intel.find(listed.upload);
    if (known == cache.intel.end()) continue;
    listed.checked = true;
    listed.verdict = known->second ? update::MacRemoteVerdict::kIntel : update::MacRemoteVerdict::kNotIntel;
  }
  return versions;
}

MacVersionList BuildMacVersionList(const MacVersionSources& sources, MacVersionCache* cache, std::int64_t now,
                                   const std::atomic<bool>* cancel) {
  MacVersionList list;
  MacVersionCache scratch;
  if (cache == nullptr) cache = &scratch;
  const MacLatest latest = sources.latest ? sources.latest() : MacLatest{};
  if (latest.ok && update::IsMacUploadName(latest.upload)) list.latest_upload = latest.upload;
  std::vector<MacHistoryCommit> history;
  bool fresh = false;
  if (sources.history && !Cancelled(cancel)) {
    const GitHubApiResponse response = sources.history();
    if (response.error.empty() && response.status >= 200 && response.status < 300) {
      std::string why;
      if (ParseMacHistoryCommits(response.body, &history, &why)) {
        fresh = true;
      } else {
        list.error = T(L"The version list couldn’t be read. Try again later.");
      }
    } else {
      const GitHubApiFailure failure = DescribeGitHubApiFailure(response, now);
      list.error = failure.reason;
      list.retry_at = failure.retry_at;
    }
  }
  if (Cancelled(cancel)) {
    MacVersionList stopped;
    stopped.error = L"Cancelled.";
    return stopped;
  }
  if (fresh) {
    std::vector<std::string> missing;
    for (const MacHistoryCommit& commit : history) {
      if (cache->commits.find(commit.sha) == cache->commits.end()) missing.push_back(commit.sha);
    }
    if (sources.file && !missing.empty()) {
      std::vector<update::MacClientVersion> found(missing.size());
      std::vector<char> good(missing.size(), 0);
      std::atomic<std::size_t> next{0};
      const auto work = [&] {
        for (;;) {
          const std::size_t i = next.fetch_add(1);
          if (i >= missing.size() || Cancelled(cancel)) return;
          update::MacClientVersion version;
          if (!sources.file(missing[i], &version)) continue;
          if (!IsMacVersionText(version.version) || !update::IsMacUploadName(version.upload)) continue;
          found[i] = std::move(version);
          good[i] = 1;
        }
      };
      const int workers = std::clamp(sources.workers, 1, kMostWorkers);
      std::vector<std::future<void>> others;
      for (int worker = 1; worker < workers; ++worker) others.push_back(std::async(std::launch::async, work));
      work();
      for (std::future<void>& other : others) other.get();
      for (std::size_t i = 0; i < missing.size(); ++i) {
        if (good[i] != 0) cache->commits[missing[i]] = std::move(found[i]);
      }
    }
    std::map<std::string, update::MacClientVersion> kept;
    for (const MacHistoryCommit& commit : history) {
      const auto known = cache->commits.find(commit.sha);
      if (known != cache->commits.end()) kept.insert(*known);
    }
    cache->commits = std::move(kept);
    cache->history = history;
  } else {
    history = cache->history;
    list.stale = true;
  }
  list.versions = AssembleMacVersions(history, *cache, latest);
  if (fresh) {
    std::map<std::string, bool> kept;
    for (const MacListedVersion& listed : list.versions) {
      const auto known = cache->intel.find(listed.upload);
      if (known != cache->intel.end()) kept.insert(*known);
    }
    cache->intel = std::move(kept);
  }
  list.ok = !list.versions.empty();
  if (!list.ok && list.error.empty()) {
    list.error = T(L"No Roblox versions are available right now. Try again later.");
  }
  return list;
}

MacVersionList FetchMacVersionList(const LauncherPaths& paths, const std::atomic<bool>* cancel) {
  const std::wstring file = MacVersionCachePath(paths);
  MacVersionCache cache;
  {
    const std::lock_guard<std::mutex> guard(CacheLock());
    cache = ReadMacVersionCache(file);
  }
  MacVersionSources sources;
  sources.latest = [cancel] { return FetchLatestMacClient(cancel); };
  sources.history = [cancel] { return FetchGitHubApi(MacHistoryApiPath(), cancel); };
  sources.file = [cancel](const std::string& sha, update::MacClientVersion* version) {
    mocktail::update::HttpTransferRequest request;
    request.url = MacHistoryFileUrl(sha);
    request.allowed_hosts = MacHistoryFileHosts();
    request.maximum_bytes = kMostHistoryFileBytes;
    request.transfer_timeout_ms = 20000;
    request.maximum_attempts = 2;
    request.cancel = cancel;
    const mocktail::update::HttpBytesResult answer = mocktail::update::DownloadBytes(request);
    std::string why;
    return static_cast<bool>(answer) && update::ParseMacClientVersion(answer.bytes, version, &why);
  };
  sources.workers = 6;
  MacVersionList list = BuildMacVersionList(sources, &cache, UnixNow(), cancel);
  if (Cancelled(cancel) || list.stale) return list;
  const std::lock_guard<std::mutex> guard(CacheLock());
  const MacVersionCache on_disk = ReadMacVersionCache(file);
  for (MacListedVersion& listed : list.versions) {
    const auto known = on_disk.intel.find(listed.upload);
    if (known == on_disk.intel.end()) continue;
    cache.intel[listed.upload] = known->second;
    listed.checked = true;
    listed.verdict = known->second ? update::MacRemoteVerdict::kIntel : update::MacRemoteVerdict::kNotIntel;
  }
  WriteMacVersionCache(file, cache);
  return list;
}

update::MacRemoteVerdict CheckMacVersionArchive(const LauncherPaths& paths, const std::string& upload,
                                                const std::atomic<bool>* cancel) {
  const update::MacRemoteArchive remote = InspectMacClientArchive(upload, cancel);
  if (!IsVerdictToKeep(remote.verdict)) return remote.verdict;
  const std::wstring file = MacVersionCachePath(paths);
  const std::lock_guard<std::mutex> guard(CacheLock());
  MacVersionCache cache = ReadMacVersionCache(file);
  if (cache.intel.size() < kMostCachedArchives || cache.intel.find(upload) != cache.intel.end()) {
    cache.intel[upload] = remote.verdict == update::MacRemoteVerdict::kIntel;
    WriteMacVersionCache(file, cache);
  }
  return remote.verdict;
}

}
