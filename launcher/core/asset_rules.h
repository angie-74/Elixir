// Copyright 2026 Elixir Project Authors
// Licensed under the Apache License, Version 2.0
//
// The rule file layout follows rbxcache (MIT), Copyright (c) 2026 pirxcy.
#ifndef ELIXIR_LAUNCHER_CORE_ASSET_RULES_H_
#define ELIXIR_LAUNCHER_CORE_ASSET_RULES_H_

#include <cstdint>
#include <map>
#include <string>
#include <string_view>
#include <vector>

#include "core/asset_cache.h"
#include "core/asset_entry.h"
#include "core/paths.h"

namespace elixir::launcher {

inline constexpr std::uint64_t kMaxReplacementBytes = 64ull << 20;

struct AssetRule {
  std::string name;
  std::vector<std::string> targets;
  std::vector<std::uint64_t> numbers;
  std::wstring file;
  bool enabled = true;
};

struct AssetRuleFile {
  bool ok = false;
  std::wstring error;
  std::vector<AssetRule> rules;
  int unusable = 0;
};

AssetRuleFile ReadAssetRules(const std::wstring& path);
bool WriteAssetRules(const std::wstring& path, const std::vector<AssetRule>& rules, std::wstring* error);

std::wstring AssetsDirectory(const LauncherPaths& paths);
std::wstring AssetRulesFile(const LauncherPaths& paths);

struct AssetTarget {
  AssetKind kind = AssetKind::kOther;
  std::string id;
  std::string texture;
  std::uint32_t sum = 0;
  std::uint32_t size = 0;
};

AssetTarget AssetTargetOf(const AssetRecord& record);
std::string AssetFingerprint(std::uint32_t sum, std::uint32_t size);
std::vector<std::string> AssetTargetNames(const AssetTarget& target);
bool AssetRuleMatches(const AssetRule& rule, const AssetTarget& target);
const AssetRule* FindAssetRule(const std::vector<AssetRule>& rules, const AssetTarget& target);

bool AssetFileSuits(AssetKind kind, const std::wstring& file);

std::vector<AssetRule> LoadActiveAssetRules(const LauncherPaths& paths);
bool SetAssetReplacement(const LauncherPaths& paths, const AssetTarget& target, const std::wstring& source,
                         std::wstring* error);
bool ClearAssetReplacement(const LauncherPaths& paths, const AssetTarget& target, std::wstring* error);

struct AppliedAsset {
  AssetTarget original;
  std::string signature;
  std::uint32_t written_sum = 0;
  std::uint32_t written_size = 0;
};

struct AppliedAssets {
  std::string rules;
  std::int64_t last_row = 0;
  std::map<std::string, AppliedAsset> entries;
};

AppliedAssets LoadAppliedAssets(const AssetCachePaths& cache);
std::wstring AssetOriginalFile(const AssetCachePaths& cache, const std::string& id);

struct AssetApplyResult {
  int replaced = 0;
  int restored = 0;
  int failed = 0;
  bool in_use = false;
  std::wstring error;
};

bool AssetRulesNeedApplying(const LauncherPaths& shared, const LauncherPaths& window);
AssetApplyResult ApplyAssetRules(const LauncherPaths& shared, const LauncherPaths& window);

}

#endif
