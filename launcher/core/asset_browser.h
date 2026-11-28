// Copyright 2026 Elixir Project Authors
// Licensed under the Apache License, Version 2.0
#ifndef ELIXIR_LAUNCHER_CORE_ASSET_BROWSER_H_
#define ELIXIR_LAUNCHER_CORE_ASSET_BROWSER_H_

#include <cstdint>
#include <string>
#include <vector>

#include "core/asset_cache.h"
#include "core/asset_images.h"
#include "core/asset_rules.h"

namespace elixir::launcher {

inline constexpr std::uint32_t kAssetThumbnailSide = 96;

struct AssetItem {
  AssetKind kind = AssetKind::kOther;
  std::string key;
  AssetTarget target;
  std::vector<AssetId> entries;
  AssetId preview{};
  AssetId largest{};
  std::uint32_t preview_sum = 0;
  std::uint32_t preview_side = 0;
  std::uint32_t largest_side = 0;
  std::uint64_t bytes = 0;
  std::int64_t used_ms = 0;
  std::uint32_t width = 0;
  std::uint32_t height = 0;
  std::string extension;
  std::wstring replacement;
  bool written = false;
};

std::vector<AssetItem> BuildAssetItems(const std::vector<AssetRecord>& records, const AppliedAssets& applied,
                                       const std::vector<AssetRule>& rules);

bool RenderAssetPicture(AssetSnapshot* snapshot, const AssetItem& item, std::uint32_t side, Picture* out);
std::wstring AssetThumbnailFile(const AssetCachePaths& cache, const AssetItem& item);
bool WriteAssetThumbnail(AssetSnapshot* snapshot, const AssetItem& item, const std::wstring& file);

std::wstring AssetCopyExtension(const AssetItem& item);
bool SaveAssetCopy(AssetSnapshot* snapshot, const AssetItem& item, const std::wstring& path, std::wstring* error);

}

#endif
