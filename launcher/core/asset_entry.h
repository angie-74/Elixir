// Copyright 2026 Elixir Project Authors
// Licensed under the Apache License, Version 2.0
//
// The entry and texture pack layouts follow rbxcache (MIT), Copyright (c) 2026 pirxcy.
#ifndef ELIXIR_LAUNCHER_CORE_ASSET_ENTRY_H_
#define ELIXIR_LAUNCHER_CORE_ASSET_ENTRY_H_

#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace elixir::launcher {

inline constexpr std::uint32_t kAssetChecksumSeed = 0x00C4E564u;
inline constexpr std::size_t kAssetInlineLimit = 7000;
inline constexpr std::size_t kAssetHeadBytes = 4096;
inline constexpr std::uint32_t kMaxTextureSide = 8192;

std::uint32_t Xxh32(std::string_view data, std::uint32_t seed);
std::uint32_t AssetChecksum(std::string_view data);

struct AssetWrapper {
  std::uint32_t status = 0;
  std::size_t headers_size = 0;
  std::size_t body_offset = 0;
  std::size_t body_size = 0;
  std::uint32_t body_sum = 0;
};

bool ParseAssetWrapper(std::string_view entry, AssetWrapper* wrapper);
std::string ReplaceAssetBody(std::string_view entry, const AssetWrapper& wrapper, std::string_view body);
std::string WrapAssetBody(std::string_view body);

enum class AssetKind { kOther, kPicture, kTexture, kSound, kFont, kVideo, kShape };

struct AssetType {
  AssetKind kind = AssetKind::kOther;
  const char* extension = "";
};

AssetType SniffAsset(std::string_view body);
bool IsReplaceableKind(AssetKind kind);
const char* AssetKindName(AssetKind kind);
AssetKind AssetKindFromName(std::string_view name);

struct TexturePack {
  struct Level {
    std::uint64_t offset = 0;
    std::uint64_t stored = 0;
    std::uint64_t raw = 0;
  };
  std::uint32_t vk_format = 0;
  std::uint32_t width = 0;
  std::uint32_t height = 0;
  std::uint32_t scheme = 0;
  std::vector<Level> levels;
  std::size_t dfd_offset = 0;
  std::size_t dfd_size = 0;
  std::size_t kvd_offset = 0;
  std::size_t kvd_size = 0;
  std::string content_hash;
  int pack_index = -1;
  int first_level = -1;
  std::uint32_t full_width = 0;
  std::uint32_t full_height = 0;
};

bool ParseTexturePack(std::string_view body, TexturePack* pack);
bool TextureHasAlpha(const TexturePack& pack);
bool TextureIsWritable(const TexturePack& pack);
void TextureLevelSize(const TexturePack& pack, std::size_t level, std::uint32_t* width, std::uint32_t* height);
bool DecodeTextureLevel(std::string_view body, const TexturePack& pack, std::size_t level, std::uint32_t* width,
                        std::uint32_t* height, std::vector<std::uint8_t>* rgba);
std::string RebuildTexturePack(std::string_view body, const TexturePack& pack, const std::vector<std::string>& levels);

}

#endif
