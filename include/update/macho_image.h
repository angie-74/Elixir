// Copyright 2026 Elixir Project Authors
// Licensed under the Apache License, Version 2.0
#ifndef ELIXIR_UPDATE_MACHO_IMAGE_H_
#define ELIXIR_UPDATE_MACHO_IMAGE_H_

#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace elixir::update {

enum class MachCpu { kUnknown, kX86, kX86_64, kArm, kArm64 };

const char* MachCpuName(MachCpu cpu);

inline constexpr std::uint32_t kMachExecutable = 2;
inline constexpr std::uint32_t kMachLibrary = 6;
inline constexpr std::uint32_t kMachBundle = 8;
inline constexpr std::size_t kMachHeadBytes = 4096;
inline constexpr std::size_t kMachMostSlices = 16;

struct MachSlice {
  MachCpu cpu = MachCpu::kUnknown;
  std::uint32_t cpu_type = 0;
  std::uint32_t cpu_subtype = 0;
  std::uint32_t file_type = 0;
  std::uint64_t offset = 0;
  std::uint64_t size = 0;
};

struct MachImage {
  bool universal = false;
  std::vector<MachSlice> slices;

  const MachSlice* Find(MachCpu cpu) const;
  bool Has(MachCpu cpu) const { return Find(cpu) != nullptr; }
};

bool ReadMachImage(std::string_view head, std::uint64_t file_size, MachImage* image, std::string* why);

std::string DescribeMachImage(const MachImage& image);

}

#endif
