// Copyright 2026 Elixir Project Authors
// Licensed under the Apache License, Version 2.0
#ifndef ELIXIR_LAUNCHER_CORE_ASSET_CACHE_H_
#define ELIXIR_LAUNCHER_CORE_ASSET_CACHE_H_

#include <windows.h>

#include <array>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <memory>
#include <mutex>
#include <string>
#include <string_view>
#include <vector>

#include "core/asset_entry.h"
#include "core/paths.h"
#include "core/sqlite.h"

namespace elixir::launcher {

using AssetId = std::array<std::uint8_t, 16>;

std::string AssetIdHex(const AssetId& id);
bool ParseAssetId(std::string_view hex, AssetId* id);

inline constexpr int kAssetBodyCategory = 10;
inline constexpr std::uint64_t kMaxAssetEntryBytes = 512ull << 20;

struct AssetCachePaths {
  std::wstring data_root;
  std::wstring database;
  std::wstring files;
  std::wstring state;
};

AssetCachePaths AssetCachePathsFor(const LauncherPaths& paths);
std::wstring AssetEntryFile(const AssetCachePaths& paths, const AssetId& id);
bool AssetCacheExists(const AssetCachePaths& paths);

struct AssetRecord {
  AssetId id{};
  std::int64_t row = 0;
  std::uint64_t stored = 0;
  std::int64_t used_ms = 0;
  bool in_database = false;
  AssetKind kind = AssetKind::kOther;
  std::string extension;
  std::uint32_t body_sum = 0;
  std::uint32_t body_size = 0;
  std::string texture;
  int pack_index = -1;
  int first_level = -1;
  std::uint32_t levels = 0;
  std::uint32_t width = 0;
  std::uint32_t height = 0;
  std::uint32_t full_width = 0;
  std::uint32_t full_height = 0;
  std::uint32_t vk_format = 0;
  bool writable = false;
};

bool DescribeAssetEntry(std::string_view head, AssetRecord* record);

using AssetScanProgress = std::function<void(std::size_t done, std::size_t total)>;

struct AssetScanRange {
  bool everything = true;
  std::int64_t after_row = 0;
  std::vector<AssetId> also;
};

bool ScanAssetIndex(SqliteDb* db, const AssetCachePaths& paths, const AssetScanRange& range,
                    std::vector<AssetRecord>* records, std::int64_t* last_row, const AssetScanProgress& progress,
                    std::wstring* error);

bool ReadAssetEntry(SqliteDb* db, const AssetCachePaths& paths, const AssetId& id, std::string* entry);

class AssetSnapshot {
 public:
  static std::shared_ptr<AssetSnapshot> Take(const AssetCachePaths& paths, std::wstring* error);
  ~AssetSnapshot();
  AssetSnapshot(const AssetSnapshot&) = delete;
  AssetSnapshot& operator=(const AssetSnapshot&) = delete;

  bool Scan(std::vector<AssetRecord>* records, const AssetScanProgress& progress, std::wstring* error);
  bool ReadEntry(const AssetId& id, std::string* entry);
  bool SourceChanged() const;
  const AssetCachePaths& paths() const { return paths_; }

 private:
  AssetSnapshot() = default;

  AssetCachePaths paths_;
  std::wstring copy_;
  std::uint64_t source_stamp_[4] = {};
  std::mutex mutex_;
  SqliteDb db_;
};

class AssetStore {
 public:
  static std::unique_ptr<AssetStore> Open(const AssetCachePaths& paths, bool* in_use, std::wstring* error);
  ~AssetStore();
  AssetStore(const AssetStore&) = delete;
  AssetStore& operator=(const AssetStore&) = delete;

  SqliteDb* db() { return &db_; }
  const AssetCachePaths& paths() const { return paths_; }
  bool ReadEntry(const AssetId& id, std::string* entry);
  bool WriteEntry(const AssetId& id, std::string_view entry, std::wstring* error);

 private:
  AssetStore() = default;

  AssetCachePaths paths_;
  HANDLE reservation_ = nullptr;
  SqliteDb db_;
};

}

#endif
