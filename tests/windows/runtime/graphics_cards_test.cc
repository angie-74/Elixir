// Copyright 2026 Elixir Project Authors
// Licensed under the Apache License, Version 2.0
#include <gtest/gtest.h>

#include <cstdio>
#include <string>
#include <vector>

#include "elixir_runtime/gpu_memory.h"

namespace elixir::runtime {
namespace {

constexpr std::uint32_t kAmd = 0x1002;
constexpr std::uint32_t kNvidia = 0x10DE;
constexpr std::uint32_t kIntel = 0x8086;
constexpr std::uint32_t kMicrosoft = 0x1414;
constexpr std::uint64_t kMiB = 1ull << 20;

TEST(GraphicsCards, DedicatedGpuCannotExceedRemainingLocalBudget) {
  const auto result = SelectVulkanGpuMemory("RX 5500", 4096 * kMiB, LocalVideoMemory{3072 * kMiB, 1920 * kMiB});
  ASSERT_TRUE(result);
  EXPECT_EQ(result->adapter_name, "RX 5500");
  EXPECT_EQ(result->bytes, 1152 * kMiB);
  EXPECT_EQ(result->source, VulkanGpuMemorySource::kAvailableLocalBudget);
  EXPECT_STREQ(VulkanGpuMemorySourceName(result->source), "remaining DXGI local budget");
}

TEST(GraphicsCards, LocalBudgetCannotInflateDedicatedMemory) {
  const auto result = SelectVulkanGpuMemory("Integrated", 512 * kMiB, LocalVideoMemory{8192 * kMiB, 256 * kMiB});
  ASSERT_TRUE(result);
  EXPECT_EQ(result->bytes, 512 * kMiB);
  EXPECT_EQ(result->source, VulkanGpuMemorySource::kDedicatedVideoMemory);
}

TEST(GraphicsCards, SharedMemoryUsesUnconsumedLocalBudget) {
  const auto result = SelectVulkanGpuMemory("Shared", 0, LocalVideoMemory{8192 * kMiB, 4097 * kMiB});
  ASSERT_TRUE(result);
  EXPECT_EQ(result->bytes, 4095 * kMiB);
  EXPECT_EQ(result->source, VulkanGpuMemorySource::kAvailableLocalBudget);
}

TEST(GraphicsCards, ExhaustedBudgetDoesNotWrapOrFallBackToNominalMemory) {
  for (const auto used : {0ull, 512ull, 1024ull, 1536ull}) {
    const auto total = used == 0 ? 0 : 512 * kMiB;
    EXPECT_FALSE(SelectVulkanGpuMemory("Dedicated", 8 * 1024 * kMiB, LocalVideoMemory{total, used * kMiB}));
    EXPECT_FALSE(SelectVulkanGpuMemory("Shared", 0, LocalVideoMemory{total, used * kMiB}));
  }
}

TEST(GraphicsCards, MissingBudgetRetainsOnlyKnownDedicatedMemory) {
  EXPECT_FALSE(SelectVulkanGpuMemory("Shared", 0, std::nullopt));
  const auto result = SelectVulkanGpuMemory("Dedicated", 8192 * kMiB, std::nullopt);
  ASSERT_TRUE(result);
  EXPECT_EQ(result->bytes, 8192 * kMiB);
  EXPECT_STREQ(VulkanGpuMemorySourceName(result->source), "dedicated video memory");
}

TEST(GraphicsCards, ACardWindowsHasAndVulkanDoesNotListIsNamed) {
  const std::vector<WindowsGraphicsCard> laptop = {
      {"AMD Radeon(TM) Graphics", kAmd, 0x1638, false},
      {"NVIDIA GeForce RTX 3050 Laptop GPU", kNvidia, 0x25A2, false},
      {"Microsoft Basic Render Driver", kMicrosoft, 0x008C, true}};
  EXPECT_EQ(GraphicsCardsVulkanDoesNotList(laptop, {{kAmd, 0x1638}}),
            (std::vector<std::string>{"NVIDIA GeForce RTX 3050 Laptop GPU"}))
      << "the dedicated card is hidden from Vulkan";
  EXPECT_EQ(GraphicsCardsVulkanDoesNotList(laptop, {{kNvidia, 0x25A2}}),
            (std::vector<std::string>{"AMD Radeon(TM) Graphics"}));
  EXPECT_TRUE(GraphicsCardsVulkanDoesNotList(laptop, {{kAmd, 0x1638}, {kNvidia, 0x25A2}}).empty());
  EXPECT_EQ(GraphicsCardsVulkanDoesNotList(laptop, {}),
            (std::vector<std::string>{"AMD Radeon(TM) Graphics", "NVIDIA GeForce RTX 3050 Laptop GPU"}))
      << "Vulkan lists nothing at all";
}

TEST(GraphicsCards, AnIntelPcWithADedicatedCardIsReadTheSameWay) {
  const std::vector<WindowsGraphicsCard> desktop = {{"NVIDIA GeForce RTX 4060", kNvidia, 0x2882, false},
                                                    {"Intel(R) UHD Graphics 770", kIntel, 0x4680, false}};
  EXPECT_EQ(GraphicsCardsVulkanDoesNotList(desktop, {{kIntel, 0x4680}}),
            (std::vector<std::string>{"NVIDIA GeForce RTX 4060"}));
  EXPECT_TRUE(GraphicsCardsVulkanDoesNotList(desktop, {{kIntel, 0x4680}, {kNvidia, 0x2882}}).empty());
}

TEST(GraphicsCards, CopiesSoftwareAndOtherAdaptersAreNotCards) {
  const std::vector<WindowsGraphicsCard> windows = {
      {"AMD Radeon 780M Graphics", kAmd, 0x1900, false},
      {"AMD Radeon 780M Graphics", kAmd, 0x1900, false},
      {"A virtual display adapter", 0x1234, 0x0001, false},
      {"Microsoft Basic Render Driver", kMicrosoft, 0x008C, true},
      {"A software copy of a card", kIntel, 0x4680, true},
      {"", kNvidia, 0x2882, false}};
  EXPECT_TRUE(GraphicsCardsVulkanDoesNotList(windows, {{kAmd, 0x1900}}).empty());
  EXPECT_EQ(GraphicsCardsVulkanDoesNotList(windows, {}), (std::vector<std::string>{"AMD Radeon 780M Graphics"}))
      << "a card that Windows shows twice is named once";
}

TEST(GraphicsCards, ThisPcsCardsAreRead) {
  std::vector<std::string> not_listed = {"left over"};
  const auto memory = DetectVulkanGpuMemory(&not_listed);
  for (const std::string& name : not_listed) {
    EXPECT_NE(name, "left over");
    EXPECT_FALSE(name.empty());
    std::printf("  Windows has %s, which Vulkan does not list\n", name.c_str());
  }
  if (memory) {
    std::printf("  Roblox would be offered %s; %zu card(s) of this PC are not listed by Vulkan\n",
                memory->adapter_name.c_str(), not_listed.size());
    EXPECT_FALSE(memory->adapter_name.empty());
  }
}

}
}
