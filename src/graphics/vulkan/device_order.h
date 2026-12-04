// Copyright 2026 Elixir Project Authors
// Licensed under the Apache License, Version 2.0
#ifndef ELIXIR_GRAPHICS_VULKAN_DEVICE_ORDER_H_
#define ELIXIR_GRAPHICS_VULKAN_DEVICE_ORDER_H_

#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

#include "graphics/vulkan/vulkan_host_headers.h"

namespace elixir::vulkan {

enum class DeviceOrderPolicy {
  kLoader,
  kPreferDiscrete,
  kPreferIntegrated,
};

struct DeviceCandidate {
  VkPhysicalDeviceType type = VK_PHYSICAL_DEVICE_TYPE_OTHER;
  bool can_present = true;
  std::uint32_t vendor = 0;
  std::uint32_t device = 0;
};

struct CardChoice {
  std::uint32_t vendor = 0;
  std::uint32_t device = 0;
  bool set = false;
};

struct DeviceQueries {
  PFN_vkGetPhysicalDeviceProperties properties = nullptr;
  PFN_vkGetPhysicalDeviceQueueFamilyProperties queue_families = nullptr;
  PFN_vkGetPhysicalDeviceWin32PresentationSupportKHR can_present = nullptr;
};

DeviceOrderPolicy ResolveDeviceOrderPolicy(std::string_view requested, std::string_view windows_preference);
DeviceOrderPolicy CachedDeviceOrderPolicy();
void SetDeviceOrderPolicyForTest(const DeviceOrderPolicy* policy);
const char* DeviceOrderPolicyName(DeviceOrderPolicy policy);
const char* PhysicalDeviceTypeName(VkPhysicalDeviceType type);

bool ParseCardChoice(std::string_view text, CardChoice* choice);
std::string CardChoiceText(const CardChoice& choice);
void SetCardChoice(const CardChoice& choice);
CardChoice CurrentCardChoice();
bool IsChosenCard(const CardChoice& choice, const DeviceCandidate& device);

std::size_t PreferredDevice(DeviceOrderPolicy policy, const std::vector<DeviceCandidate>& devices,
                            const CardChoice& choice = {});
DeviceCandidate DescribeDevice(VkPhysicalDevice device, const DeviceQueries& queries, std::string* name = nullptr);

std::string WindowsGpuPreference(std::wstring_view program_path = {});

}

#endif
