// Copyright 2026 Elixir Project Authors
// Licensed under the Apache License, Version 2.0

#include "core/asset_entry.h"

#include <cstring>
#include <utility>

#include "core/etc2_writer.h"
#include "core/util.h"
#include "core/zstd_reader.h"
#include "graphics/vulkan/etc2_decoder.h"

namespace elixir::launcher {

namespace {

constexpr std::size_t kKtx2Header = 80;
constexpr std::size_t kKtx2Level = 24;
constexpr std::uint32_t kMaxLevels = 16;
constexpr std::uint32_t kSchemeNone = 0;
constexpr std::uint32_t kSchemeZstd = 2;
constexpr std::string_view kKtx2Magic("\xABKTX 20\xBB\r\n\x1A\n", 12);

std::uint32_t Rotl(std::uint32_t value, int bits) { return (value << bits) | (value >> (32 - bits)); }

std::uint32_t Le32(const char* data) {
  std::uint32_t value = 0;
  std::memcpy(&value, data, 4);
  return value;
}

std::uint64_t Le64(const char* data) {
  std::uint64_t value = 0;
  std::memcpy(&value, data, 8);
  return value;
}

void PutLe32(std::string* out, std::size_t at, std::uint32_t value) { std::memcpy(out->data() + at, &value, 4); }
void PutLe64(std::string* out, std::size_t at, std::uint64_t value) { std::memcpy(out->data() + at, &value, 8); }

bool StartsWith(std::string_view text, std::string_view prefix) {
  return text.size() >= prefix.size() && text.compare(0, prefix.size(), prefix) == 0;
}

bool ParseDecimal(std::string_view text, std::uint32_t* value) {
  if (text.empty() || text.size() > 9) return false;
  std::uint32_t result = 0;
  for (const char c : text) {
    if (c < '0' || c > '9') return false;
    result = result * 10 + static_cast<std::uint32_t>(c - '0');
  }
  *value = result;
  return true;
}

bool EtcFormatOf(std::uint32_t vk_format, elixir::vulkan::EtcFormat* format) {
  switch (vk_format) {
    case 147:
    case 148:
      *format = elixir::vulkan::EtcFormat::kEtc2Rgb8;
      return true;
    case 149:
    case 150:
      *format = elixir::vulkan::EtcFormat::kEtc2Rgb8A1;
      return true;
    case 151:
    case 152:
      *format = elixir::vulkan::EtcFormat::kEtc2Rgba8;
      return true;
    default:
      return false;
  }
}

}

std::uint32_t Xxh32(std::string_view data, std::uint32_t seed) {
  constexpr std::uint32_t p1 = 2654435761u, p2 = 2246822519u, p3 = 3266489917u, p4 = 668265263u, p5 = 374761393u;
  const char* cursor = data.data();
  const char* end = cursor + data.size();
  std::uint32_t hash = 0;
  if (data.size() >= 16) {
    std::uint32_t v1 = seed + p1 + p2;
    std::uint32_t v2 = seed + p2;
    std::uint32_t v3 = seed;
    std::uint32_t v4 = seed - p1;
    while (end - cursor >= 16) {
      v1 = Rotl(v1 + Le32(cursor) * p2, 13) * p1;
      v2 = Rotl(v2 + Le32(cursor + 4) * p2, 13) * p1;
      v3 = Rotl(v3 + Le32(cursor + 8) * p2, 13) * p1;
      v4 = Rotl(v4 + Le32(cursor + 12) * p2, 13) * p1;
      cursor += 16;
    }
    hash = Rotl(v1, 1) + Rotl(v2, 7) + Rotl(v3, 12) + Rotl(v4, 18);
  } else {
    hash = seed + p5;
  }
  hash += static_cast<std::uint32_t>(data.size());
  while (end - cursor >= 4) {
    hash = Rotl(hash + Le32(cursor) * p3, 17) * p4;
    cursor += 4;
  }
  while (cursor < end) {
    hash = Rotl(hash + static_cast<std::uint8_t>(*cursor) * p5, 11) * p1;
    ++cursor;
  }
  hash ^= hash >> 15;
  hash *= p2;
  hash ^= hash >> 13;
  hash *= p3;
  hash ^= hash >> 16;
  return hash;
}

std::uint32_t AssetChecksum(std::string_view data) { return data.empty() ? 0 : Xxh32(data, kAssetChecksumSeed); }

bool ParseAssetWrapper(std::string_view entry, AssetWrapper* wrapper) {
  if (entry.size() < 37 || !StartsWith(entry, "RBXH")) return false;
  const std::size_t address = Le32(entry.data() + 8);
  if (address > entry.size() - 37) return false;
  const std::size_t at = 12 + address;
  wrapper->status = Le32(entry.data() + at + 1);
  wrapper->headers_size = Le32(entry.data() + at + 5);
  wrapper->body_size = Le32(entry.data() + at + 13);
  wrapper->body_sum = Le32(entry.data() + at + 17);
  if (wrapper->headers_size > (64u << 20) || wrapper->body_size > (1u << 30)) return false;
  wrapper->body_offset = at + 25 + wrapper->headers_size;
  return true;
}

std::string ReplaceAssetBody(std::string_view entry, const AssetWrapper& wrapper, std::string_view body) {
  if (entry.size() < wrapper.body_offset) return {};
  std::string out(entry.substr(0, wrapper.body_offset));
  const std::size_t at = wrapper.body_offset - wrapper.headers_size - 25;
  PutLe32(&out, at + 13, static_cast<std::uint32_t>(body.size()));
  PutLe32(&out, at + 17, AssetChecksum(body));
  out.append(body);
  return out;
}

std::string WrapAssetBody(std::string_view body) {
  std::string out("RBXH", 4);
  out.resize(37, '\0');
  PutLe32(&out, 4, 2);
  PutLe32(&out, 13, 200);
  PutLe32(&out, 25, static_cast<std::uint32_t>(body.size()));
  PutLe32(&out, 29, AssetChecksum(body));
  out.append(body);
  return out;
}

AssetType SniffAsset(std::string_view body) {
  const auto is = [body](std::string_view magic) { return StartsWith(body, magic); };
  const auto byte = [body](std::size_t at) { return at < body.size() ? static_cast<std::uint8_t>(body[at]) : 0; };
  if (is("\x89PNG\r\n\x1A\n")) return {AssetKind::kPicture, "png"};
  if (is("\xFF\xD8\xFF")) return {AssetKind::kPicture, "jpg"};
  if (is("GIF87a") || is("GIF89a")) return {AssetKind::kPicture, "gif"};
  if (is(kKtx2Magic)) return {AssetKind::kTexture, "ktx2"};
  if (is("RIFF") && body.size() >= 12) {
    const std::string_view form = body.substr(8, 4);
    if (form == "WEBP") return {AssetKind::kPicture, "webp"};
    if (form == "WAVE") return {AssetKind::kSound, "wav"};
    if (form == "AVI ") return {AssetKind::kVideo, "avi"};
    return {};
  }
  if (is("OggS")) return {AssetKind::kSound, "ogg"};
  if (is("fLaC")) return {AssetKind::kSound, "flac"};
  if (is("ID3")) return {AssetKind::kSound, "mp3"};
  if (body.size() >= 12 && body.substr(4, 4) == "ftyp") {
    return body.substr(8, 3) == "M4A" ? AssetType{AssetKind::kSound, "m4a"} : AssetType{AssetKind::kVideo, "mp4"};
  }
  if (is("\x1A\x45\xDF\xA3")) return {AssetKind::kVideo, "webm"};
  if (is("OTTO")) return {AssetKind::kFont, "otf"};
  if (is("ttcf")) return {AssetKind::kFont, "ttc"};
  if (is("true")) return {AssetKind::kFont, "ttf"};
  if (is("wOFF")) return {AssetKind::kFont, "woff"};
  if (is("wOF2")) return {AssetKind::kFont, "woff2"};
  if (is(std::string_view("\x00\x01\x00\x00", 4)) && body.size() >= 12) {
    const unsigned tables = (byte(4) << 8) | byte(5);
    if (tables >= 4 && tables <= 128) return {AssetKind::kFont, "ttf"};
  }
  if (is("version ") && body.size() > 8 && body[8] >= '0' && body[8] <= '9') return {AssetKind::kShape, "mesh"};
  if (is("<roblox")) return {AssetKind::kShape, "rbxm"};
  if (is("CSGPHS") || is("CSGMDL") || is("CSGK")) return {AssetKind::kShape, "csg"};
  if (is("Kaydara FBX Binary") || is("glTF") || is("DRACO") || is("ply\n") || is("ply\r") || is("solid ")) {
    return {AssetKind::kShape, "model"};
  }
  if (body.size() >= 4 && byte(0) == 0xFF && (byte(1) & 0xE0) == 0xE0 && ((byte(1) >> 1) & 3) != 0 &&
      ((byte(1) >> 3) & 3) != 1 && (byte(2) >> 4) != 15 && ((byte(2) >> 2) & 3) != 3) {
    return {AssetKind::kSound, "mp3"};
  }
  return {};
}

bool IsReplaceableKind(AssetKind kind) {
  return kind == AssetKind::kPicture || kind == AssetKind::kTexture || kind == AssetKind::kSound ||
         kind == AssetKind::kFont;
}

const char* AssetKindName(AssetKind kind) {
  switch (kind) {
    case AssetKind::kPicture: return "picture";
    case AssetKind::kTexture: return "texture";
    case AssetKind::kSound: return "sound";
    case AssetKind::kFont: return "font";
    case AssetKind::kVideo: return "video";
    case AssetKind::kShape: return "shape";
    default: return "other";
  }
}

AssetKind AssetKindFromName(std::string_view name) {
  for (const AssetKind kind : {AssetKind::kPicture, AssetKind::kTexture, AssetKind::kSound, AssetKind::kFont,
                               AssetKind::kVideo, AssetKind::kShape}) {
    if (name == AssetKindName(kind)) return kind;
  }
  return AssetKind::kOther;
}

bool ParseTexturePack(std::string_view body, TexturePack* pack) {
  if (body.size() < kKtx2Header || !StartsWith(body, kKtx2Magic)) return false;
  const char* data = body.data();
  pack->vk_format = Le32(data + 12);
  pack->width = Le32(data + 20);
  pack->height = Le32(data + 24);
  const std::uint32_t depth = Le32(data + 28);
  const std::uint32_t layers = Le32(data + 32);
  const std::uint32_t faces = Le32(data + 36);
  const std::uint32_t levels = Le32(data + 40);
  pack->scheme = Le32(data + 44);
  pack->dfd_offset = Le32(data + 48);
  pack->dfd_size = Le32(data + 52);
  pack->kvd_offset = Le32(data + 56);
  pack->kvd_size = Le32(data + 60);
  if (pack->width == 0 || pack->height == 0 || pack->width > kMaxTextureSide || pack->height > kMaxTextureSide) {
    return false;
  }
  if (depth > 1 || layers > 1 || faces != 1 || levels == 0 || levels > kMaxLevels) return false;
  if (body.size() < kKtx2Header + kKtx2Level * levels) return false;
  pack->levels.clear();
  for (std::uint32_t i = 0; i < levels; ++i) {
    const char* row = data + kKtx2Header + kKtx2Level * i;
    pack->levels.push_back({Le64(row), Le64(row + 8), Le64(row + 16)});
  }
  pack->content_hash.clear();
  pack->pack_index = -1;
  pack->first_level = -1;
  pack->full_width = 0;
  pack->full_height = 0;
  if (pack->kvd_size == 0) return true;
  if (pack->kvd_offset > body.size() || pack->kvd_size > body.size() - pack->kvd_offset) return true;
  std::string layout;
  std::vector<std::pair<std::string, std::string>> pairs;
  std::size_t cursor = pack->kvd_offset;
  const std::size_t end = pack->kvd_offset + pack->kvd_size;
  while (cursor + 4 <= end) {
    const std::size_t length = Le32(data + cursor);
    if (length == 0 || length > end - cursor - 4) break;
    const std::string_view pair = body.substr(cursor + 4, length);
    const std::size_t split = pair.find('\0');
    if (split != std::string_view::npos) {
      std::string_view value = pair.substr(split + 1);
      while (!value.empty() && value.back() == '\0') value.remove_suffix(1);
      pairs.emplace_back(std::string(pair.substr(0, split)), std::string(value));
    }
    cursor += 4 + ((length + 3) & ~static_cast<std::size_t>(3));
  }
  std::uint32_t number = 0;
  for (const auto& [key, value] : pairs) {
    if (key == "contentHash") {
      pack->content_hash = ToLowerAscii(value);
    } else if (key == "packIndex" && ParseDecimal(value, &number)) {
      pack->pack_index = static_cast<int>(number);
    } else if (key == "transcodedWidth" && ParseDecimal(value, &number)) {
      pack->full_width = number;
    } else if (key == "transcodedHeight" && ParseDecimal(value, &number)) {
      pack->full_height = number;
    }
  }
  if (pack->pack_index >= 0) {
    const std::string wanted = "pack_" + std::to_string(pack->pack_index);
    for (const auto& [key, value] : pairs) {
      if (key != wanted) continue;
      const std::size_t comma = value.find(',');
      if (comma != std::string::npos && ParseDecimal(std::string_view(value).substr(0, comma), &number)) {
        pack->first_level = static_cast<int>(number);
      }
    }
  }
  if (pack->full_width == 0 || pack->full_height == 0 || pack->full_width > kMaxTextureSide ||
      pack->full_height > kMaxTextureSide) {
    const int shift = pack->first_level > 0 && pack->first_level < 14 ? pack->first_level : 0;
    pack->full_width = pack->width << shift;
    pack->full_height = pack->height << shift;
  }
  return true;
}

bool TextureHasAlpha(const TexturePack& pack) { return pack.vk_format == 151 || pack.vk_format == 152; }

bool TextureIsWritable(const TexturePack& pack) {
  if (pack.vk_format != 147 && pack.vk_format != 148 && pack.vk_format != 151 && pack.vk_format != 152) return false;
  if (pack.scheme != kSchemeNone && pack.scheme != kSchemeZstd) return false;
  if (pack.content_hash.empty()) return false;
  const Etc2Layout layout = TextureHasAlpha(pack) ? Etc2Layout::kRgba8 : Etc2Layout::kRgb8;
  for (std::size_t i = 0; i < pack.levels.size(); ++i) {
    std::uint32_t width = 0;
    std::uint32_t height = 0;
    TextureLevelSize(pack, i, &width, &height);
    if (pack.levels[i].raw != Etc2DataBytes(layout, width, height)) return false;
  }
  return true;
}

void TextureLevelSize(const TexturePack& pack, std::size_t level, std::uint32_t* width, std::uint32_t* height) {
  const std::uint32_t w = level < 32 ? pack.width >> level : 0;
  const std::uint32_t h = level < 32 ? pack.height >> level : 0;
  *width = w == 0 ? 1 : w;
  *height = h == 0 ? 1 : h;
}

bool DecodeTextureLevel(std::string_view body, const TexturePack& pack, std::size_t level, std::uint32_t* width,
                        std::uint32_t* height, std::vector<std::uint8_t>* rgba) {
  elixir::vulkan::EtcFormat format;
  if (level >= pack.levels.size() || !EtcFormatOf(pack.vk_format, &format)) return false;
  const TexturePack::Level& index = pack.levels[level];
  if (index.offset > body.size() || index.stored > body.size() - index.offset) return false;
  TextureLevelSize(pack, level, width, height);
  const std::size_t blocks = (static_cast<std::size_t>(*width) + 3) / 4 * ((static_cast<std::size_t>(*height) + 3) / 4);
  const std::size_t expected = blocks * elixir::vulkan::EtcBlockBytes(format);
  const std::string_view stored = body.substr(static_cast<std::size_t>(index.offset), static_cast<std::size_t>(index.stored));
  std::string unpacked;
  std::string_view raw = stored;
  if (pack.scheme == kSchemeZstd) {
    if (!ZstdDecode(stored, expected, &unpacked)) return false;
    raw = unpacked;
  } else if (pack.scheme != kSchemeNone) {
    return false;
  }
  if (raw.size() != expected) return false;
  rgba->assign(static_cast<std::size_t>(*width) * *height * 4, 0);
  return elixir::vulkan::DecodeEtcImage(format, reinterpret_cast<const std::uint8_t*>(raw.data()), raw.size(), *width,
                                        *height, rgba->data(), rgba->size());
}

std::string RebuildTexturePack(std::string_view body, const TexturePack& pack, const std::vector<std::string>& levels) {
  if (levels.size() != pack.levels.size() || body.size() < kKtx2Header) return {};
  if (pack.dfd_offset > body.size() || pack.dfd_size > body.size() - pack.dfd_offset) return {};
  if (pack.kvd_offset > body.size() || pack.kvd_size > body.size() - pack.kvd_offset) return {};
  if (Le64(body.data() + 72) != 0) return {};
  const std::size_t count = levels.size();
  std::string out(body.substr(0, kKtx2Header));
  out.append(kKtx2Level * count, '\0');
  const std::size_t dfd_at = out.size();
  out.append(body.substr(pack.dfd_offset, pack.dfd_size));
  const std::size_t kvd_at = out.size();
  out.append(body.substr(pack.kvd_offset, pack.kvd_size));
  PutLe32(&out, 48, static_cast<std::uint32_t>(pack.dfd_size == 0 ? 0 : dfd_at));
  PutLe32(&out, 56, static_cast<std::uint32_t>(pack.kvd_size == 0 ? 0 : kvd_at));
  PutLe64(&out, 64, 0);
  for (std::size_t i = count; i-- > 0;) {
    if (levels[i].size() != pack.levels[i].raw) return {};
    const std::string stored = pack.scheme == kSchemeZstd ? ZstdStore(levels[i]) : levels[i];
    const std::size_t row = kKtx2Header + kKtx2Level * i;
    PutLe64(&out, row, out.size());
    PutLe64(&out, row + 8, stored.size());
    PutLe64(&out, row + 16, levels[i].size());
    out.append(stored);
  }
  return out;
}

}
