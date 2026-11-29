// Copyright 2026 Elixir Project Authors
// Licensed under the Apache License, Version 2.0
//
// The pack list and rule layouts follow rbxcache (MIT), Copyright (c) 2026 pirxcy.
#ifndef ELIXIR_LAUNCHER_CORE_ASSET_PACKS_H_
#define ELIXIR_LAUNCHER_CORE_ASSET_PACKS_H_

#include <cstddef>
#include <cstdint>
#include <functional>
#include <map>
#include <string>
#include <string_view>
#include <vector>

#include "core/activity.h"
#include "core/asset_rules.h"
#include "core/game_shortcuts.h"
#include "core/paths.h"

namespace elixir::launcher {

inline constexpr wchar_t kAssetPackRepository[] = L"https://raw.githubusercontent.com/PirxcyFinal/rbxcache/main/";
inline constexpr wchar_t kAssetPackListName[] = L"packs.json";
inline constexpr std::size_t kMaxPackRules = 4000;

struct AssetFetchResult {
  bool signed_in = false;
  long status = 0;
  std::string body;
  std::string detail;
};

using AssetFetchFunction = std::function<AssetFetchResult(std::uint64_t asset, std::uint64_t place, bool texture_pack)>;
using AssetProgress = std::function<void(std::size_t done, std::size_t total)>;

struct AssetPack {
  std::string id;
  std::wstring name;
  std::wstring game;
  std::wstring description;
  std::string config;
  bool installed = false;
  bool enabled = false;
  int rules = 0;
  int skipped = 0;
  int numbers = 0;
  int known = 0;
};

using PublishedAssets = std::map<std::uint64_t, std::vector<std::string>>;

std::wstring AssetPacksDirectory(const LauncherPaths& paths);
std::string AssetPackIdFor(std::string_view name);
bool ParseAssetPackList(std::string_view json, std::vector<AssetPack>* packs, PublishedAssets* published);
std::vector<AssetPack> ListAssetPacks(const LauncherPaths& paths, const std::vector<AssetPack>& listed);

struct AssetPackSetup {
  bool ok = false;
  bool signed_in = true;
  int rules = 0;
  int skipped = 0;
  std::wstring error;
};

AssetPackSetup InstallAssetPack(const LauncherPaths& paths, const AssetPack& pack, std::string_view rules_json,
                                const std::wstring& local_folder, const HttpGetFunction& get,
                                const AssetFetchFunction& fetch, std::uint64_t place, const AssetProgress& progress);
bool SetAssetPackEnabled(const LauncherPaths& paths, const std::string& id, bool enabled, std::wstring* error);
bool RemoveAssetPack(const LauncherPaths& paths, const std::string& id);
std::vector<AssetRule> LoadEnabledPackRules(const LauncherPaths& paths);

struct AssetLookup {
  long status = 0;
  std::vector<std::string> targets;
  std::string detail;
};

using AssetLookups = std::map<std::uint64_t, AssetLookup>;

AssetLookups LoadAssetLookups(const LauncherPaths& paths);
bool SaveAssetLookups(const LauncherPaths& paths, const AssetLookups& lookups);
void AddPublishedAssets(const LauncherPaths& paths, const PublishedAssets& published);

struct AssetLookupSummary {
  int asked = 0;
  int found = 0;
  int refused = 0;
  int failed = 0;
  bool signed_in = true;
};

std::vector<std::uint64_t> AssetNumbersOfPack(const LauncherPaths& paths, const std::string& id);
AssetLookupSummary LookUpAssetNumbers(const LauncherPaths& paths, const std::vector<std::uint64_t>& numbers,
                                      const AssetFetchFunction& fetch, std::uint64_t place,
                                      const AssetProgress& progress);
std::uint64_t PlaceForGame(const std::vector<ActivityGame>& games, const std::wstring& game);

}

#endif
