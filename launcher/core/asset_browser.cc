// Copyright 2026 Elixir Project Authors
// Licensed under the Apache License, Version 2.0

#include "core/asset_browser.h"

#include <windows.h>

#include <algorithm>
#include <cstdio>
#include <unordered_map>
#include <utility>

#include "core/i18n.h"
#include "core/util.h"

namespace elixir::launcher {

namespace {

constexpr wchar_t kThumbnailFolder[] = L"thumbs";

bool BodyOf(AssetSnapshot* snapshot, const AssetId& id, std::string* entry, std::string_view* body) {
  if (!snapshot->ReadEntry(id, entry)) return false;
  AssetWrapper wrapper;
  if (!ParseAssetWrapper(*entry, &wrapper)) return false;
  if (entry->size() < wrapper.body_offset || entry->size() - wrapper.body_offset < wrapper.body_size) return false;
  *body = std::string_view(*entry).substr(wrapper.body_offset, wrapper.body_size);
  return true;
}

bool DecodeTexture(std::string_view body, std::uint32_t side, Picture* out) {
  TexturePack pack;
  if (!ParseTexturePack(body, &pack)) return false;
  std::size_t level = 0;
  if (side != 0) {
    while (level + 1 < pack.levels.size()) {
      std::uint32_t width = 0;
      std::uint32_t height = 0;
      TextureLevelSize(pack, level + 1, &width, &height);
      if (std::max(width, height) < side) break;
      ++level;
    }
  }
  return DecodeTextureLevel(body, pack, level, &out->width, &out->height, &out->rgba);
}

}

std::vector<AssetItem> BuildAssetItems(const std::vector<AssetRecord>& records, const AppliedAssets& applied,
                                       const std::vector<AssetRule>& rules) {
  std::vector<AssetItem> items;
  std::unordered_map<std::string, std::size_t> textures;
  for (const AssetRecord& record : records) {
    const std::string id = AssetIdHex(record.id);
    const auto mine = applied.entries.find(id);
    const bool written = mine != applied.entries.end() && mine->second.written_sum == record.body_sum &&
                         mine->second.written_size == record.body_size;
    const AssetTarget target = written ? mine->second.original : AssetTargetOf(record);
    if (!IsReplaceableKind(target.kind)) continue;
    const std::uint32_t side = std::max(record.width, record.height);
    if (target.kind == AssetKind::kTexture) {
      if (target.texture.empty() || (!written && !record.writable)) continue;
      const auto known = textures.find(target.texture);
      if (known != textures.end()) {
        AssetItem& item = items[known->second];
        item.entries.push_back(record.id);
        item.bytes += record.stored;
        item.used_ms = std::max(item.used_ms, record.used_ms);
        item.written = item.written || written;
        const bool better = item.preview_side < kAssetThumbnailSide ? side > item.preview_side
                                                                    : side >= kAssetThumbnailSide && side < item.preview_side;
        if (better) {
          item.preview = record.id;
          item.preview_sum = record.body_sum;
          item.preview_side = side;
        }
        if (side > item.largest_side) {
          item.largest = record.id;
          item.largest_side = side;
        }
        continue;
      }
      textures[target.texture] = items.size();
    }
    AssetItem item;
    item.kind = target.kind;
    item.key = target.kind == AssetKind::kTexture ? target.texture : id;
    item.target = target;
    item.entries.push_back(record.id);
    item.preview = record.id;
    item.largest = record.id;
    item.preview_sum = record.body_sum;
    item.preview_side = side;
    item.largest_side = side;
    item.bytes = record.stored;
    item.used_ms = record.used_ms;
    item.width = record.full_width;
    item.height = record.full_height;
    item.extension = record.extension;
    item.written = written;
    items.push_back(std::move(item));
  }
  for (AssetItem& item : items) {
    if (const AssetRule* rule = FindAssetRule(rules, item.target)) item.replacement = rule->file;
  }
  std::stable_sort(items.begin(), items.end(),
                   [](const AssetItem& a, const AssetItem& b) { return a.used_ms > b.used_ms; });
  return items;
}

bool RenderAssetPicture(AssetSnapshot* snapshot, const AssetItem& item, std::uint32_t side, Picture* out) {
  if (item.kind != AssetKind::kPicture && item.kind != AssetKind::kTexture) return false;
  Picture picture;
  if (!item.replacement.empty()) {
    if (!DecodePictureFile(item.replacement, &picture)) return false;
  } else {
    std::string entry;
    std::string_view body;
    if (snapshot == nullptr || !BodyOf(snapshot, item.preview, &entry, &body)) return false;
    if (item.kind == AssetKind::kTexture) {
      if (!DecodeTexture(body, side, &picture)) return false;
    } else if (!DecodePicture(body, &picture)) {
      return false;
    }
  }
  *out = side == 0 ? std::move(picture) : FitPicture(picture, side);
  return !out->empty();
}

std::wstring AssetThumbnailFile(const AssetCachePaths& cache, const AssetItem& item) {
  char name[96];
  if (!item.replacement.empty()) {
    WIN32_FILE_ATTRIBUTE_DATA data{};
    GetFileAttributesExW(item.replacement.c_str(), GetFileExInfoStandard, &data);
    std::snprintf(name, sizeof(name), "r-%08x-%08lx%08lx.png", Xxh32(ToLowerAscii(WideToUtf8(item.replacement)), 0),
                  static_cast<unsigned long>(data.ftLastWriteTime.dwHighDateTime),
                  static_cast<unsigned long>(data.ftLastWriteTime.dwLowDateTime));
  } else {
    std::snprintf(name, sizeof(name), "%s-%08x.png", AssetIdHex(item.preview).c_str(), item.preview_sum);
  }
  return JoinPath(JoinPath(cache.state, kThumbnailFolder), Utf8ToWide(name));
}

bool WriteAssetThumbnail(AssetSnapshot* snapshot, const AssetItem& item, const std::wstring& file) {
  Picture fitted;
  if (!RenderAssetPicture(snapshot, item, kAssetThumbnailSide, &fitted)) return false;
  Picture picture;
  picture.width = std::max(fitted.width, fitted.height);
  picture.height = picture.width;
  picture.rgba.assign(static_cast<std::size_t>(picture.width) * picture.height * 4, 0);
  const std::uint32_t left = (picture.width - fitted.width) / 2;
  const std::uint32_t top = (picture.height - fitted.height) / 2;
  for (std::uint32_t y = 0; y < fitted.height; ++y) {
    std::copy_n(fitted.rgba.data() + static_cast<std::size_t>(y) * fitted.width * 4, static_cast<std::size_t>(fitted.width) * 4,
                picture.rgba.data() + (static_cast<std::size_t>(y + top) * picture.width + left) * 4);
  }
  const std::string png = EncodePng(picture);
  if (png.empty()) return false;
  std::wstring error;
  return EnsureDirectory(ParentDirectory(file), &error) && AtomicWriteFile(file, png, AtomicWriteBackup::kNone, &error);
}

std::wstring AssetCopyExtension(const AssetItem& item) {
  if (!item.replacement.empty()) return ExtensionOf(item.replacement);
  if (item.kind == AssetKind::kTexture) return L".png";
  return item.extension.empty() ? std::wstring() : L"." + Utf8ToWide(item.extension);
}

bool SaveAssetCopy(AssetSnapshot* snapshot, const AssetItem& item, const std::wstring& path, std::wstring* error) {
  if (!item.replacement.empty()) {
    if (CopyFileW(item.replacement.c_str(), path.c_str(), FALSE)) return true;
    if (error != nullptr) *error = T(L"A file couldn’t be copied.");
    return false;
  }
  std::string entry;
  std::string_view body;
  std::string bytes;
  bool ok = snapshot != nullptr && BodyOf(snapshot, item.kind == AssetKind::kTexture ? item.largest : item.preview, &entry, &body);
  if (ok && item.kind == AssetKind::kTexture) {
    Picture picture;
    ok = DecodeTexture(body, 0, &picture);
    if (ok) bytes = EncodePng(picture);
    ok = ok && !bytes.empty();
  } else if (ok) {
    bytes.assign(body);
  }
  if (!ok) {
    if (error != nullptr) *error = T(L"That file can’t be read.");
    return false;
  }
  return AtomicWriteFile(path, bytes, AtomicWriteBackup::kNone, error);
}

}
