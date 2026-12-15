// Copyright 2026 Mocktail Project Authors
// Licensed under the Apache License, Version 2.0
//
// Adapted from Mocktail's src/graphics/present_mode_policy.cc and
// src/graphics/vulkan_swapchain_policy.cc.
// Modified by Elixir.
#include "graphics/vulkan/present_policy.h"

#include <algorithm>
#include <atomic>
#include <cstdlib>
#include <cstring>
#include <memory>
#include <mutex>
#include <unordered_map>

namespace elixir::vulkan {
namespace {

std::atomic<bool> g_core_modes_only{false};

struct PresentQueue {
  VkDevice device{};
  PFN_vkWaitForPresent2KHR wait{};
  std::mutex gate;
  std::uint64_t last = 0;
  unsigned timeouts = 0;
};

std::mutex g_queues_mutex;
std::unordered_map<VkSwapchainKHR, std::shared_ptr<PresentQueue>> g_queues;

std::string_view EnvironmentOr(const char* name, const char* fallback) {
  const char* value = std::getenv(name);
  if (value == nullptr || value[0] == '\0') return fallback;
  return value;
}

}

unsigned MaxFrameLatency() {
  static const unsigned latency = [] {
    const auto value = EnvironmentOr("ELIXIR_MAX_FRAME_LATENCY", "0");
    return value.size() == 1 && value[0] >= '1' && value[0] <= '3' ? unsigned(value[0] - '0') : 0u;
  }();
  return latency;
}

bool EnablePresentWaitForSurface(VkPhysicalDevice physical, VkSurfaceKHR surface,
                                 PFN_vkGetPhysicalDeviceSurfaceCapabilities2KHR query) {
  if (!query || !physical || !surface) return false;
  VkPhysicalDeviceSurfaceInfo2KHR info{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_SURFACE_INFO_2_KHR};
  info.surface = surface;
  VkSurfaceCapabilitiesPresentWait2KHR wait{VK_STRUCTURE_TYPE_SURFACE_CAPABILITIES_PRESENT_WAIT_2_KHR};
  VkSurfaceCapabilitiesPresentId2KHR id{VK_STRUCTURE_TYPE_SURFACE_CAPABILITIES_PRESENT_ID_2_KHR};
  id.pNext = &wait;
  VkSurfaceCapabilities2KHR caps{VK_STRUCTURE_TYPE_SURFACE_CAPABILITIES_2_KHR};
  caps.pNext = &id;
  return query(physical, &info, &caps) == VK_SUCCESS && id.presentId2Supported && wait.presentWait2Supported;
}

void RegisterPresentWait(VkDevice device, VkSwapchainKHR chain, PFN_vkWaitForPresent2KHR wait) {
  if (!device || !chain || !wait) return;
  auto limiter = std::make_shared<PresentQueue>();
  limiter->device = device;
  limiter->wait = wait;
  std::lock_guard<std::mutex> lock(g_queues_mutex);
  g_queues[chain] = std::move(limiter);
}

void ForgetPresentWait(VkDevice device, VkSwapchainKHR chain) {
  if (!chain) return;
  std::shared_ptr<PresentQueue> retired;
  {
    std::lock_guard<std::mutex> lock(g_queues_mutex);
    const auto it = g_queues.find(chain);
    if (it == g_queues.end() || it->second->device != device) return;
    retired = std::move(it->second);
    g_queues.erase(it);
  }
  std::lock_guard<std::mutex> draining(retired->gate);
  retired->wait = nullptr;
}

VkResult PresentWithLatency(PFN_vkQueuePresentKHR present, VkQueue queue, const VkPresentInfoKHR* info,
                            unsigned latency) {
  if (!latency || latency > 3 || !info || info->swapchainCount != 1 || !info->pSwapchains) return present(queue, info);
  std::shared_ptr<PresentQueue> limiter;
  const auto chain = *info->pSwapchains;
  {
    std::lock_guard<std::mutex> lock(g_queues_mutex);
    const auto it = g_queues.find(chain);
    if (it != g_queues.end()) limiter = it->second;
  }
  if (!limiter) return present(queue, info);
  std::lock_guard<std::mutex> lock(limiter->gate);
  if (!limiter->wait) return present(queue, info);
  for (auto* entry = static_cast<const VkBaseInStructure*>(info->pNext); entry; entry = entry->pNext) {
    if (entry->sType == VK_STRUCTURE_TYPE_PRESENT_ID_KHR || entry->sType == VK_STRUCTURE_TYPE_PRESENT_ID_2_KHR) {
      limiter->wait = nullptr;
      return present(queue, info);
    }
  }
  const std::uint64_t next = limiter->last + 1;
  VkPresentId2KHR marker{VK_STRUCTURE_TYPE_PRESENT_ID_2_KHR, info->pNext, 1, &next};
  VkPresentInfoKHR tagged = *info;
  tagged.pNext = &marker;
  const VkResult result = present(queue, &tagged);
  if ((result != VK_SUCCESS && result != VK_SUBOPTIMAL_KHR) ||
      (info->pResults && *info->pResults != VK_SUCCESS && *info->pResults != VK_SUBOPTIMAL_KHR)) {
    limiter->wait = nullptr;
    return result;
  }
  limiter->last = next;
  if (next >= latency) {
    const VkPresentWait2InfoKHR wait{VK_STRUCTURE_TYPE_PRESENT_WAIT_2_INFO_KHR, nullptr, next - latency + 1,
                                     32'000'000ULL};
    const auto status = limiter->wait(limiter->device, chain, &wait);
    if (status == VK_SUCCESS) limiter->timeouts = 0;
    else if (status != VK_TIMEOUT || ++limiter->timeouts >= 3) limiter->wait = nullptr;
  }
  return result;
}

PresentModePolicy ResolvePresentModePolicy(std::string_view vsync_value,
                                           std::string_view frame_rate_value,
                                           std::string_view present_mode) {
  if (present_mode == "fifo") return PresentModePolicy::kFifo;
  if (present_mode == "mailbox") return PresentModePolicy::kMailbox;
  if (present_mode == "immediate") return PresentModePolicy::kImmediate;
  if (present_mode == "vsync") return PresentModePolicy::kFifo;
  if (present_mode == "uncapped") return PresentModePolicy::kUnthrottled;
  if (present_mode == "adaptive") return PresentModePolicy::kAdaptive;
  if (vsync_value == "on" || vsync_value == "1") return PresentModePolicy::kVsync;
  if (vsync_value == "off" || vsync_value == "0") return PresentModePolicy::kUnthrottled;
  if (frame_rate_value == "unlimited") return PresentModePolicy::kUnthrottled;
  if (frame_rate_value.empty() || frame_rate_value == "-1") return PresentModePolicy::kHostDefault;
  return PresentModePolicy::kVsync;
}

PresentModePolicy CachedPresentModePolicy() {
  static const PresentModePolicy policy = [] {
    const auto mode = EnvironmentOr("ELIXIR_PRESENT_MODE", "");
    return ResolvePresentModePolicy(EnvironmentOr("ELIXIR_VSYNC", mode == "auto" ? "on" : "auto"),
                                    EnvironmentOr("ELIXIR_FRAME_RATE_LIMIT", "-1"),
                                    mode);
  }();
  return policy;
}

std::vector<VkPresentModeKHR> FilterPresentModes(PresentModePolicy policy,
                                                 const std::vector<VkPresentModeKHR>& host_modes) {
  if (policy == PresentModePolicy::kHostDefault || host_modes.empty()) return host_modes;
  const auto supported = [&](VkPresentModeKHR mode) {
    return std::find(host_modes.begin(), host_modes.end(), mode) != host_modes.end();
  };
  if (const auto explicit_mode = ExplicitPresentMode(policy)) {
    if (supported(*explicit_mode)) return {*explicit_mode};
    if (supported(VK_PRESENT_MODE_FIFO_KHR)) return {VK_PRESENT_MODE_FIFO_KHR};
    return {};
  }
  if (policy == PresentModePolicy::kUnthrottled && supported(VK_PRESENT_MODE_IMMEDIATE_KHR)) {
    return {VK_PRESENT_MODE_IMMEDIATE_KHR};
  }
  if (supported(VK_PRESENT_MODE_MAILBOX_KHR)) return {VK_PRESENT_MODE_MAILBOX_KHR};
  if (supported(VK_PRESENT_MODE_FIFO_KHR)) return {VK_PRESENT_MODE_FIFO_KHR};
  return {};
}

void SetGuestKnowsCorePresentModesOnly(bool only) noexcept {
  g_core_modes_only.store(only, std::memory_order_release);
}

bool GuestKnowsCorePresentModesOnly() noexcept { return g_core_modes_only.load(std::memory_order_acquire); }

std::vector<VkPresentModeKHR> CorePresentModes(const std::vector<VkPresentModeKHR>& modes) {
  std::vector<VkPresentModeKHR> core;
  for (const VkPresentModeKHR mode : modes) {
    const VkPresentModeKHR shown = mode == VK_PRESENT_MODE_FIFO_LATEST_READY_KHR ? VK_PRESENT_MODE_MAILBOX_KHR : mode;
    if (shown != VK_PRESENT_MODE_IMMEDIATE_KHR && shown != VK_PRESENT_MODE_MAILBOX_KHR &&
        shown != VK_PRESENT_MODE_FIFO_KHR && shown != VK_PRESENT_MODE_FIFO_RELAXED_KHR) {
      continue;
    }
    if (std::find(core.begin(), core.end(), shown) == core.end()) core.push_back(shown);
  }
  if (core.empty()) core.push_back(VK_PRESENT_MODE_FIFO_KHR);
  return core;
}

std::optional<VkPresentModeKHR> ExplicitPresentMode(PresentModePolicy policy) {
  switch (policy) {
    case PresentModePolicy::kFifo: return VK_PRESENT_MODE_FIFO_KHR;
    case PresentModePolicy::kMailbox: return VK_PRESENT_MODE_MAILBOX_KHR;
    case PresentModePolicy::kImmediate: return VK_PRESENT_MODE_IMMEDIATE_KHR;
    case PresentModePolicy::kAdaptive: return VK_PRESENT_MODE_FIFO_RELAXED_KHR;
    default: return std::nullopt;
  }
}

const char* PresentModeKhrName(VkPresentModeKHR mode) {
  switch (mode) {
    case VK_PRESENT_MODE_IMMEDIATE_KHR: return "immediate";
    case VK_PRESENT_MODE_MAILBOX_KHR: return "mailbox";
    case VK_PRESENT_MODE_FIFO_KHR: return "fifo";
    case VK_PRESENT_MODE_FIFO_RELAXED_KHR: return "fifo-relaxed";
    case VK_PRESENT_MODE_FIFO_LATEST_READY_KHR: return "fifo-latest-ready";
    default: return "other";
  }
}

const char* PresentModePolicyName(PresentModePolicy policy) {
  switch (policy) {
    case PresentModePolicy::kHostDefault: return "host-default";
    case PresentModePolicy::kVsync: return "vsync";
    case PresentModePolicy::kUnthrottled: return "unthrottled";
    case PresentModePolicy::kFifo: return "fifo";
    case PresentModePolicy::kMailbox: return "mailbox";
    case PresentModePolicy::kImmediate: return "immediate";
    case PresentModePolicy::kAdaptive: return "adaptive";
  }
  return "unknown";
}

std::uint32_t PreferSwapchainMinImageCount(PresentModePolicy policy, std::uint32_t requested,
                                           std::uint32_t min_images, std::uint32_t max_images) {
  std::uint32_t count = std::max(requested, min_images);
  if (policy == PresentModePolicy::kUnthrottled) {
    constexpr std::uint32_t kUnthrottledImages = 5;
    count = std::max(count, kUnthrottledImages);
    if (min_images != 0) count = std::max(count, min_images + 2);
  } else if (policy == PresentModePolicy::kVsync) {
    constexpr std::uint32_t kVsyncImages = 4;
    count = std::max(count, kVsyncImages);
    if (min_images != 0) count = std::max(count, min_images + 2);
  } else if (policy == PresentModePolicy::kMailbox) {
    count = std::max(count, 3U);
    if (min_images < UINT32_MAX) count = std::max(count, min_images + 1);
  }
  if (max_images != 0) count = std::min(count, max_images);
  return count;
}

bool EnableSurfaceMaintenanceExtensions(const std::vector<VkExtensionProperties>& supported,
                                        std::vector<std::string>* enabled) {
  if (enabled == nullptr) return false;
  const auto supports = [&](const char* name) {
    return std::any_of(supported.begin(), supported.end(), [&](const VkExtensionProperties& e) {
      return std::strcmp(e.extensionName, name) == 0;
    });
  };
  const char* maintenance = supports(VK_KHR_SURFACE_MAINTENANCE_1_EXTENSION_NAME)
                                ? VK_KHR_SURFACE_MAINTENANCE_1_EXTENSION_NAME
                                : VK_EXT_SURFACE_MAINTENANCE_1_EXTENSION_NAME;
  if (!supports(maintenance) || !supports(VK_KHR_GET_SURFACE_CAPABILITIES_2_EXTENSION_NAME) ||
      !supports(VK_KHR_SURFACE_EXTENSION_NAME)) {
    return false;
  }
  for (const char* name : {VK_KHR_SURFACE_EXTENSION_NAME,
                           VK_KHR_GET_SURFACE_CAPABILITIES_2_EXTENSION_NAME, maintenance}) {
    if (std::find(enabled->begin(), enabled->end(), name) == enabled->end()) {
      enabled->emplace_back(name);
    }
  }
  return true;
}

VkResult ApplySwapchainPresentPolicy(PresentModePolicy policy, VkPhysicalDevice physical_device,
                                     const VulkanSurfaceQueries& queries,
                                     VkSwapchainCreateInfoKHR* create_info) {
  if (create_info == nullptr || physical_device == VK_NULL_HANDLE) {
    return VK_ERROR_INITIALIZATION_FAILED;
  }
  VkSwapchainCreateInfoKHR selected = *create_info;
  if (policy != PresentModePolicy::kHostDefault) {
    if (queries.present_modes == nullptr) return VK_ERROR_INITIALIZATION_FAILED;
    std::uint32_t count = 0;
    VkResult result = queries.present_modes(physical_device, selected.surface, &count, nullptr);
    if (result != VK_SUCCESS) return result;
    if (count == 0) return VK_ERROR_INITIALIZATION_FAILED;
    std::vector<VkPresentModeKHR> modes(count);
    result = queries.present_modes(physical_device, selected.surface, &count, modes.data());
    if (result != VK_SUCCESS && result != VK_INCOMPLETE) return result;
    modes.resize(std::min<std::size_t>(count, modes.size()));
    const auto filtered = FilterPresentModes(policy, modes);
    if (filtered.empty()) return VK_ERROR_INITIALIZATION_FAILED;
    selected.presentMode = filtered.front();
  }

  VkSurfaceCapabilitiesKHR capabilities{};
  VkResult result;
  if (queries.mode_capabilities != nullptr) {
    VkSurfacePresentModeKHR mode{};
    mode.sType = VK_STRUCTURE_TYPE_SURFACE_PRESENT_MODE_KHR;
    mode.presentMode = selected.presentMode;
    VkPhysicalDeviceSurfaceInfo2KHR info{};
    info.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_SURFACE_INFO_2_KHR;
    info.pNext = &mode;
    info.surface = selected.surface;
    VkSurfaceCapabilities2KHR output{};
    output.sType = VK_STRUCTURE_TYPE_SURFACE_CAPABILITIES_2_KHR;
    result = queries.mode_capabilities(physical_device, &info, &output);
    capabilities = output.surfaceCapabilities;
  } else {
    if (queries.capabilities == nullptr) return VK_ERROR_INITIALIZATION_FAILED;
    result = queries.capabilities(physical_device, selected.surface, &capabilities);
  }
  if (result != VK_SUCCESS) return result;

  auto image_policy = policy;
  if (selected.presentMode == VK_PRESENT_MODE_MAILBOX_KHR) {
    image_policy = PresentModePolicy::kMailbox;
  } else if (const auto explicit_mode = ExplicitPresentMode(policy);
             explicit_mode && selected.presentMode != *explicit_mode) {
    image_policy = PresentModePolicy::kFifo;
  }
  selected.minImageCount = PreferSwapchainMinImageCount(
      image_policy, selected.minImageCount, capabilities.minImageCount, capabilities.maxImageCount);
  *create_info = selected;
  return VK_SUCCESS;
}

}
