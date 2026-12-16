// Copyright 2026 Elixir Project Authors
// Licensed under the Apache License, Version 2.0
#ifndef ELIXIR_RUNTIME_GPU_MEMORY_H_
#define ELIXIR_RUNTIME_GPU_MEMORY_H_

#include <cstdint>
#include <optional>
#include <string>
#include <vector>

namespace elixir::runtime {

enum class VulkanGpuMemorySource { kDedicatedVideoMemory, kAvailableLocalBudget };

struct LocalVideoMemory {
  std::uint64_t budget;
  std::uint64_t usage;
};

struct VulkanGpuMemory {
  std::string adapter_name;
  std::uint64_t bytes;
  VulkanGpuMemorySource source;
};

const char* VulkanGpuMemorySourceName(VulkanGpuMemorySource source);
std::optional<VulkanGpuMemory> SelectVulkanGpuMemory(std::string adapter_name, std::uint64_t dedicated,
                                                    std::optional<LocalVideoMemory> local);

struct WindowsGraphicsCard {
  std::string name;
  std::uint32_t vendor = 0;
  std::uint32_t device = 0;
  bool software = false;
};

struct VulkanGraphicsCard {
  std::uint32_t vendor = 0;
  std::uint32_t device = 0;
};

std::vector<std::string> GraphicsCardsVulkanDoesNotList(const std::vector<WindowsGraphicsCard>& windows,
                                                        const std::vector<VulkanGraphicsCard>& vulkan);

std::optional<VulkanGpuMemory> DetectVulkanGpuMemory(std::vector<std::string>* not_listed = nullptr,
                                                     bool* ready = nullptr);

}

#endif
