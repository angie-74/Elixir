// Copyright 2026 Elixir Project Authors
// Licensed under the Apache License, Version 2.0
//
// The layout of Roblox's shader pack follows rbxcache (MIT), Copyright (c) 2026 pirxcy.
#include "graphics/vulkan/shader_pack.h"

#include <windows.h>

#include <algorithm>
#include <cstring>
#include <utility>

namespace elixir::vulkan {

namespace {

constexpr std::size_t kHeaderBytes = 16;
constexpr std::size_t kVariantBytes = 68;
constexpr std::size_t kNameBytes = 68;
constexpr std::size_t kNameLength = 64;
constexpr std::size_t kFlagBytes = 64;
constexpr std::size_t kFeatureBytes = 65;
constexpr std::size_t kRecordBytes = 64;
constexpr std::size_t kBlobHeaderBytes = 24;
constexpr std::size_t kLibraryHeaderBytes = 12;
constexpr std::uint32_t kMetalLibraryMagic = 0x424C544Du;
constexpr std::uint32_t kOpSourceExtension = 4;
constexpr std::uint32_t kOpFunction = 54;

std::uint16_t U16(std::string_view bytes, std::size_t at) {
  return static_cast<std::uint16_t>(static_cast<unsigned char>(bytes[at]) |
                                    (static_cast<unsigned char>(bytes[at + 1]) << 8));
}

std::uint32_t U32(std::string_view bytes, std::size_t at) {
  return static_cast<std::uint32_t>(U16(bytes, at)) | (static_cast<std::uint32_t>(U16(bytes, at + 2)) << 16);
}

}

std::uint64_t HashShaderCode(const void* code, std::size_t size) {
  const auto* bytes = static_cast<const unsigned char*>(code);
  std::uint64_t hash = 0xCBF29CE484222325ull;
  std::size_t i = 0;
  for (; i + 8 <= size; i += 8) {
    std::uint64_t word;
    std::memcpy(&word, bytes + i, 8);
    hash = (hash ^ word) * 0x100000001B3ull;
    hash ^= hash >> 29;
  }
  for (; i < size; ++i) hash = (hash ^ bytes[i]) * 0x100000001B3ull;
  return hash ^ (hash >> 32);
}

namespace {

bool ReadPack(std::string_view bytes, std::size_t blob_header, std::uint32_t magic, bool whole_words,
              std::vector<ShaderPackEntry>* entries) {
  entries->clear();
  if (bytes.size() < kHeaderBytes || bytes.substr(0, 4) != "RBXS") return false;
  const std::size_t variants = U16(bytes, 6);
  const std::size_t flags = U16(bytes, 8);
  const std::size_t features = U16(bytes, 10);
  const std::size_t names = U16(bytes, 12);
  const std::size_t records = U16(bytes, 14);
  const std::size_t name_table = kHeaderBytes + variants * kVariantBytes;
  const std::size_t record_table = name_table + names * kNameBytes + flags * kFlagBytes + features * kFeatureBytes;
  if (names == 0 || records == 0 || record_table + records * kRecordBytes > bytes.size()) return false;
  entries->reserve(records);
  for (std::size_t i = 0; i < records; ++i) {
    const std::size_t at = record_table + i * kRecordBytes;
    const std::size_t offset = U32(bytes, at + 16);
    const std::size_t size = U32(bytes, at + 20);
    const std::size_t name = U16(bytes, at + 30);
    if (name >= names || size < blob_header + 20 || offset > bytes.size() || size > bytes.size() - offset ||
        (whole_words && (size - blob_header) % 4 != 0) || U32(bytes, offset + blob_header) != magic) {
      entries->clear();
      return false;
    }
    const std::string_view text = bytes.substr(name_table + name * kNameBytes, kNameLength);
    ShaderPackEntry entry;
    entry.name = std::string(text.substr(0, text.find('\0')));
    entry.stage = bytes[at + 28];
    entry.offset = static_cast<std::uint32_t>(offset + blob_header);
    entry.size = static_cast<std::uint32_t>(size - blob_header);
    entries->push_back(std::move(entry));
  }
  return true;
}

}

bool ReadShaderPack(std::string_view bytes, std::vector<ShaderPackEntry>* entries) {
  return ReadPack(bytes, kBlobHeaderBytes, kSpirvMagic, true, entries);
}

bool ReadTranslatedShaderPack(std::string_view bytes, std::vector<ShaderPackEntry>* entries) {
  return ReadPack(bytes, kLibraryHeaderBytes, kMetalLibraryMagic, false, entries);
}

std::uint64_t HashShaderOrigin(const void* code, std::size_t size) {
  const auto* bytes = static_cast<const unsigned char*>(code);
  std::uint64_t hash = 0xCBF29CE484222325ull;
  for (std::size_t i = 0; i < size; ++i) hash = (hash ^ bytes[i]) * 0x100000001B3ull;
  return hash;
}

bool ReadShaderOrigin(const std::uint32_t* words, std::size_t count, std::uint64_t* origin) {
  if (words == nullptr || count < 5 || words[0] != kSpirvMagic) return false;
  for (std::size_t at = 5; at < count;) {
    const std::uint32_t length = words[at] >> 16;
    const std::uint32_t op = words[at] & 0xFFFFu;
    if (length == 0 || length > count - at) return false;
    if (op == kOpFunction) return false;
    if (op == kOpSourceExtension && length >= 2) {
      const char* text = reinterpret_cast<const char*>(words + at + 1);
      const std::string_view name(text, strnlen(text, (length - 1) * 4));
      if (name.size() >= kShaderOriginPrefix.size() + 16 &&
          name.substr(0, kShaderOriginPrefix.size()) == kShaderOriginPrefix) {
        std::uint64_t value = 0;
        bool whole = true;
        for (std::size_t i = 0; i < 16 && whole; ++i) {
          const char c = name[kShaderOriginPrefix.size() + i];
          const int digit = c >= '0' && c <= '9' ? c - '0' : c >= 'a' && c <= 'f' ? c - 'a' + 10 : -1;
          whole = digit >= 0;
          value = (value << 4) | static_cast<std::uint64_t>(digit & 0xF);
        }
        if (whole) {
          *origin = value;
          return true;
        }
      }
    }
    at += length;
  }
  return false;
}

bool ReadWholeFile(const std::wstring& path, std::size_t limit, std::string* bytes) {
  bytes->clear();
  const HANDLE file = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                                  nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL | FILE_FLAG_SEQUENTIAL_SCAN, nullptr);
  if (file == INVALID_HANDLE_VALUE) return false;
  LARGE_INTEGER size{};
  bool ok = GetFileSizeEx(file, &size) && size.QuadPart > 0 && static_cast<std::uint64_t>(size.QuadPart) <= limit;
  if (ok) {
    bytes->resize(static_cast<std::size_t>(size.QuadPart));
    std::size_t done = 0;
    while (ok && done < bytes->size()) {
      const DWORD want = static_cast<DWORD>(std::min<std::size_t>(bytes->size() - done, 16u << 20));
      DWORD got = 0;
      ok = ReadFile(file, bytes->data() + done, want, &got, nullptr) && got != 0;
      done += got;
    }
  }
  CloseHandle(file);
  if (!ok) bytes->clear();
  return ok;
}

bool ReadShaderInterface(const std::uint32_t* words, std::size_t count, ShaderInterface* out) {
  constexpr std::uint32_t kNone = 0xFFFFFFFFu;
  constexpr std::uint32_t kOpTypeFloat = 22;
  constexpr std::uint32_t kOpTypeVector = 23;
  constexpr std::uint32_t kOpTypeImage = 25;
  constexpr std::uint32_t kOpTypeSampler = 26;
  constexpr std::uint32_t kOpTypeRuntimeArray = 29;
  constexpr std::uint32_t kOpTypeStruct = 30;
  constexpr std::uint32_t kOpTypePointer = 32;
  constexpr std::uint32_t kOpVariable = 59;
  constexpr std::uint32_t kOpDecorate = 71;
  constexpr std::uint32_t kOpMemberDecorate = 72;
  constexpr std::uint32_t kBuiltIn = 11;
  constexpr std::uint32_t kLocation = 30;
  constexpr std::uint32_t kBinding = 33;
  constexpr std::uint32_t kDescriptorSet = 34;
  constexpr std::uint32_t kOffset = 35;
  constexpr std::uint32_t kUniformConstant = 0;
  constexpr std::uint32_t kInput = 1;
  constexpr std::uint32_t kUniform = 2;
  constexpr std::uint32_t kOutput = 3;
  constexpr std::uint32_t kPushConstant = 9;
  constexpr std::uint32_t kStorageBuffer = 12;
  struct Variable {
    std::uint32_t type = 0;
    std::uint32_t id = 0;
    std::uint32_t storage = 0;
  };
  *out = ShaderInterface{};
  if (words == nullptr || count < 5 || words[0] != kSpirvMagic) return false;
  const std::uint32_t bound = words[3];
  if (bound == 0 || bound > (1u << 22)) return false;
  std::vector<std::uint8_t> components(bound, 0);
  std::vector<std::uint32_t> pointee(bound, kNone);
  std::vector<std::uint32_t> location(bound, kNone);
  std::vector<std::uint32_t> binding(bound, kNone);
  std::vector<std::uint32_t> set(bound, kNone);
  std::vector<bool> builtin(bound, false);
  std::vector<bool> sampler(bound, false);
  std::vector<std::uint32_t> element(bound, kNone);
  std::vector<std::vector<std::uint32_t>> members(bound);
  std::vector<std::vector<std::uint32_t>> offsets(bound);
  std::vector<Variable> variables;
  for (std::size_t at = 5; at < count;) {
    const std::uint32_t length = words[at] >> 16;
    const std::uint32_t op = words[at] & 0xFFFFu;
    if (length == 0 || length > count - at) return false;
    const std::uint32_t* args = words + at + 1;
    const std::uint32_t given = length - 1;
    if (op == kOpDecorate && given >= 2 && args[0] < bound) {
      if (args[1] == kBuiltIn) builtin[args[0]] = true;
      if (given >= 3 && args[1] == kLocation) location[args[0]] = args[2];
      if (given >= 3 && args[1] == kBinding) binding[args[0]] = args[2];
      if (given >= 3 && args[1] == kDescriptorSet) set[args[0]] = args[2];
    } else if (op == kOpMemberDecorate && given >= 4 && args[0] < bound && args[2] == kOffset && args[1] < 4096) {
      std::vector<std::uint32_t>& list = offsets[args[0]];
      if (list.size() <= args[1]) list.resize(args[1] + 1, kNone);
      list[args[1]] = args[3];
    } else if (op == kOpTypeFloat && given >= 1 && args[0] < bound) {
      components[args[0]] = 1;
    } else if (op == kOpTypeVector && given >= 3 && args[0] < bound && args[1] < bound) {
      components[args[0]] = components[args[1]] == 1 && args[2] <= 4 ? static_cast<std::uint8_t>(args[2]) : 0;
    } else if (op == kOpTypeImage && given >= 5 && args[4] == 1) {
      out->array_textures = true;
    } else if (op == kOpTypeSampler && given >= 1 && args[0] < bound) {
      sampler[args[0]] = true;
    } else if (op == kOpTypeRuntimeArray && given >= 2 && args[0] < bound && args[1] < bound) {
      element[args[0]] = args[1];
    } else if (op == kOpTypeStruct && given >= 1 && args[0] < bound) {
      members[args[0]].assign(args + 1, args + given);
    } else if (op == kOpTypePointer && given >= 3 && args[0] < bound && args[2] < bound) {
      pointee[args[0]] = args[2];
    } else if (op == kOpVariable && given >= 3 && args[0] < bound && args[1] < bound) {
      variables.push_back(Variable{args[0], args[1], args[2]});
    }
    at += length;
  }
  for (const Variable& variable : variables) {
    const std::uint32_t type = pointee[variable.type];
    if (type == kNone) continue;
    if (variable.storage == kInput || variable.storage == kOutput) {
      if (builtin[variable.id] || location[variable.id] == kNone) continue;
      std::vector<ShaderVarying>& list = variable.storage == kInput ? out->inputs : out->outputs;
      list.push_back(ShaderVarying{location[variable.id], components[type]});
    } else if (variable.storage == kUniform || variable.storage == kStorageBuffer) {
      ShaderBlock block;
      block.set = set[variable.id];
      block.binding = binding[variable.id];
      block.storage = variable.storage == kStorageBuffer;
      std::uint32_t values = type;
      for (int depth = 0; depth < (block.storage ? 4 : 1); ++depth) {
        if (members[values].size() != 1 || members[values][0] >= bound) break;
        std::uint32_t inner = members[values][0];
        if (element[inner] != kNone) inner = element[inner];
        if (inner >= bound || members[inner].empty()) break;
        values = inner;
      }
      block.offsets = offsets[values];
      out->blocks.push_back(std::move(block));
    } else if (variable.storage == kUniformConstant) {
      const ShaderTexture texture{set[variable.id], binding[variable.id]};
      std::vector<ShaderTexture>& list = sampler[type] ? out->samplers : out->textures;
      if (std::find(list.begin(), list.end(), texture) == list.end()) list.push_back(texture);
    } else if (variable.storage == kPushConstant) {
      out->push_constants = true;
    }
  }
  const auto by_location = [](const ShaderVarying& a, const ShaderVarying& b) { return a.location < b.location; };
  std::sort(out->inputs.begin(), out->inputs.end(), by_location);
  std::sort(out->outputs.begin(), out->outputs.end(), by_location);
  std::sort(out->blocks.begin(), out->blocks.end(), [](const ShaderBlock& a, const ShaderBlock& b) {
    return a.set != b.set ? a.set < b.set : a.binding < b.binding;
  });
  return true;
}

const ShaderBlock* FindShaderBlock(const ShaderInterface& shader, std::uint32_t set, std::uint32_t binding) {
  for (const ShaderBlock& block : shader.blocks) {
    if (block.set == set && block.binding == binding) return &block;
  }
  return nullptr;
}

}
