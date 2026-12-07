// Copyright 2026 Elixir Project Authors
// Licensed under the Apache License, Version 2.0
#include "update/macho_image.h"

#include <algorithm>

namespace elixir::update {
namespace {

constexpr std::uint32_t kThin32 = 0xFEEDFACEu;
constexpr std::uint32_t kThin64 = 0xFEEDFACFu;
constexpr std::uint32_t kFat32 = 0xCAFEBABEu;
constexpr std::uint32_t kFat64 = 0xCAFEBABFu;
constexpr std::uint32_t kSixtyFourBit = 0x01000000u;
constexpr std::uint32_t kIntelFamily = 7;
constexpr std::uint32_t kArmFamily = 12;
constexpr std::size_t kThinHeader32 = 28;
constexpr std::size_t kThinHeader64 = 32;
constexpr std::size_t kFatHeader = 8;
constexpr std::size_t kFatSlice32 = 20;
constexpr std::size_t kFatSlice64 = 32;

std::uint32_t Little32(std::string_view bytes, std::size_t at) {
  const auto* p = reinterpret_cast<const unsigned char*>(bytes.data()) + at;
  return static_cast<std::uint32_t>(p[0]) | static_cast<std::uint32_t>(p[1]) << 8 |
         static_cast<std::uint32_t>(p[2]) << 16 | static_cast<std::uint32_t>(p[3]) << 24;
}

std::uint32_t Big32(std::string_view bytes, std::size_t at) {
  const auto* p = reinterpret_cast<const unsigned char*>(bytes.data()) + at;
  return static_cast<std::uint32_t>(p[0]) << 24 | static_cast<std::uint32_t>(p[1]) << 16 |
         static_cast<std::uint32_t>(p[2]) << 8 | static_cast<std::uint32_t>(p[3]);
}

std::uint64_t Big64(std::string_view bytes, std::size_t at) {
  return static_cast<std::uint64_t>(Big32(bytes, at)) << 32 | Big32(bytes, at + 4);
}

MachCpu CpuOf(std::uint32_t type) {
  switch (type) {
    case kIntelFamily: return MachCpu::kX86;
    case kIntelFamily | kSixtyFourBit: return MachCpu::kX86_64;
    case kArmFamily: return MachCpu::kArm;
    case kArmFamily | kSixtyFourBit: return MachCpu::kArm64;
    default: return MachCpu::kUnknown;
  }
}

bool Fail(std::string* why, const char* text) {
  if (why != nullptr) *why = text;
  return false;
}

bool ReadThin(std::string_view head, std::uint64_t offset, std::uint64_t size, MachSlice* slice, std::string* why) {
  if (head.size() < kThinHeader32) return Fail(why, "the file is too short to be a Mach-O program");
  const std::uint32_t magic = Little32(head, 0);
  if (magic != kThin32 && magic != kThin64) return Fail(why, "the file is not a Mach-O program");
  const bool wide = magic == kThin64;
  if (wide && head.size() < kThinHeader64) return Fail(why, "the file is too short to be a Mach-O program");
  const std::uint32_t type = Little32(head, 4);
  if (((type & kSixtyFourBit) != 0) != wide) return Fail(why, "the Mach-O header names a processor of another width");
  const std::uint32_t commands = Little32(head, 16);
  const std::uint32_t commands_size = Little32(head, 20);
  const std::uint64_t header = wide ? kThinHeader64 : kThinHeader32;
  if (commands == 0 || commands_size < commands * 8ull || header + commands_size > size) {
    return Fail(why, "the Mach-O header's load commands do not fit the file");
  }
  slice->cpu_type = type;
  slice->cpu = CpuOf(type);
  slice->cpu_subtype = Little32(head, 8) & 0x00FFFFFFu;
  slice->file_type = Little32(head, 12);
  slice->offset = offset;
  slice->size = size;
  return true;
}

}

const char* MachCpuName(MachCpu cpu) {
  switch (cpu) {
    case MachCpu::kX86: return "x86";
    case MachCpu::kX86_64: return "x86-64";
    case MachCpu::kArm: return "ARM";
    case MachCpu::kArm64: return "ARM64";
    case MachCpu::kUnknown: break;
  }
  return "unknown";
}

const MachSlice* MachImage::Find(MachCpu cpu) const {
  for (const MachSlice& slice : slices) {
    if (slice.cpu == cpu) return &slice;
  }
  return nullptr;
}

bool ReadMachImage(std::string_view head, std::uint64_t file_size, MachImage* image, std::string* why) {
  if (image == nullptr) return Fail(why, "nowhere to put the result");
  *image = MachImage{};
  if (head.size() > file_size) head = head.substr(0, static_cast<std::size_t>(file_size));
  if (head.size() < kFatHeader) return Fail(why, "the file is too short to be a Mach-O program");
  const std::uint32_t magic = Big32(head, 0);
  if (magic != kFat32 && magic != kFat64) {
    MachSlice slice;
    if (!ReadThin(head, 0, file_size, &slice, why)) return false;
    image->slices.push_back(slice);
    return true;
  }
  const bool wide = magic == kFat64;
  const std::uint32_t count = Big32(head, 4);
  const std::size_t each = wide ? kFatSlice64 : kFatSlice32;
  if (count == 0 || count > kMachMostSlices) return Fail(why, "the file is not a universal Mach-O program");
  if (head.size() < kFatHeader + count * each) return Fail(why, "the universal Mach-O header is cut short");
  const std::uint64_t table_end = kFatHeader + count * each;
  for (std::uint32_t i = 0; i < count; ++i) {
    const std::size_t at = kFatHeader + i * each;
    MachSlice slice;
    slice.cpu_type = Big32(head, at);
    slice.cpu = CpuOf(slice.cpu_type);
    slice.cpu_subtype = Big32(head, at + 4) & 0x00FFFFFFu;
    slice.offset = wide ? Big64(head, at + 8) : Big32(head, at + 8);
    slice.size = wide ? Big64(head, at + 16) : Big32(head, at + 12);
    if (slice.size < kThinHeader32 || slice.offset < table_end || slice.offset > file_size ||
        slice.size > file_size - slice.offset) {
      return Fail(why, "a part of the universal Mach-O program lies outside the file");
    }
    for (const MachSlice& other : image->slices) {
      if (other.cpu_type == slice.cpu_type && other.cpu_subtype == slice.cpu_subtype) {
        return Fail(why, "the universal Mach-O program names one processor twice");
      }
      if (slice.offset < other.offset + other.size && other.offset < slice.offset + slice.size) {
        return Fail(why, "two parts of the universal Mach-O program overlap");
      }
    }
    if (slice.offset + kThinHeader64 <= head.size()) {
      MachSlice inner;
      std::string inner_why;
      const std::string_view part = head.substr(static_cast<std::size_t>(slice.offset));
      if (!ReadThin(part, slice.offset, slice.size, &inner, &inner_why) || inner.cpu_type != slice.cpu_type) {
        return Fail(why, "a part of the universal Mach-O program is not what its table says");
      }
      slice.file_type = inner.file_type;
    }
    image->slices.push_back(slice);
  }
  image->universal = true;
  return true;
}

std::string DescribeMachImage(const MachImage& image) {
  std::string text;
  for (const MachSlice& slice : image.slices) {
    if (!text.empty()) text += " and ";
    text += slice.cpu == MachCpu::kUnknown ? "processor type " + std::to_string(slice.cpu_type)
                                           : std::string(MachCpuName(slice.cpu));
  }
  if (text.empty()) return "nothing";
  return image.universal ? "universal: " + text : text;
}

}
