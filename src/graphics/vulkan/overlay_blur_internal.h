#pragma once

#include <atomic>

#include "graphics/vulkan/overlay_blur.h"

namespace elixir::vulkan {

extern std::atomic<unsigned> g_overlay_blur;
uint64_t OverlayBlurSubmissions();
bool EnableOverlayBlur(VkPhysicalDevice physical, VkSwapchainCreateInfoKHR* info);
void RememberBlurSwapchain(VkDevice device, VkPhysicalDevice physical, VkSwapchainKHR swapchain,
                           const VkSwapchainCreateInfoKHR& info);
void RememberBlurQueue(VkDevice device, uint32_t family, VkQueue queue);
void ForgetBlurSwapchain(VkDevice device, VkSwapchainKHR swapchain);
void ForgetBlurDevice(VkDevice device);
VkResult PresentOverlayBlur(PFN_vkQueuePresentKHR present, VkQueue queue, const VkPresentInfoKHR* info, unsigned levels);

}
