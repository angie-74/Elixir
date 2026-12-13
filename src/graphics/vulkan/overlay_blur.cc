#include "graphics/vulkan/overlay_blur_internal.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <mutex>
#include <unordered_map>
#include <vector>

#include "graphics/vulkan/generated/vk_sysv_thunks.h"

namespace elixir::vulkan {

std::atomic<unsigned> g_overlay_blur{0};

namespace {

constexpr VkImageUsageFlags kTransfers = VK_IMAGE_USAGE_TRANSFER_SRC_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT;
constexpr VkFormatFeatureFlags kFiltering = VK_FORMAT_FEATURE_BLIT_SRC_BIT | VK_FORMAT_FEATURE_BLIT_DST_BIT |
                                            VK_FORMAT_FEATURE_SAMPLED_IMAGE_FILTER_LINEAR_BIT;
std::atomic<uint64_t> submissions{0};

struct Frame {
  VkImage scene{};
  VkCommandBuffer commands{};
  VkSemaphore ready{};
  VkFence fence{};
  unsigned phase = 0;
  bool submitted = false;
};

struct Chain {
  VkDevice device{};
  VkPhysicalDevice physical{};
  VkFormat format{};
  VkExtent2D extent{};
  VkImage scratch{};
  VkDeviceMemory memory{};
  VkCommandPool pool{};
  VkQueue queue{};
  uint32_t memory_types = 0;
  bool disabled = false;
  std::vector<uint32_t> families;
  std::vector<Frame> frames;
};

struct Queue {
  VkDevice device;
  uint32_t family;
};

struct Registry {
  std::mutex mutex;
  std::unordered_map<VkQueue, Queue> queues;
  std::unordered_map<VkSwapchainKHR, Chain> chains;
};

Registry& BlurRegistry() {
  static auto* registry = new Registry;
  return *registry;
}

void Release(Chain& chain) {
  const auto device = chain.device;
  for (auto& frame : chain.frames) {
    if (frame.submitted) ELIXIR_VK_HOST(vkWaitForFences)(device, 1, &frame.fence, VK_TRUE, UINT64_MAX);
    if (frame.fence) ELIXIR_VK_HOST(vkDestroyFence)(device, frame.fence, nullptr);
    if (frame.ready) ELIXIR_VK_HOST(vkDestroySemaphore)(device, frame.ready, nullptr);
  }
  if (chain.pool) ELIXIR_VK_HOST(vkDestroyCommandPool)(device, chain.pool, nullptr);
  if (chain.scratch) ELIXIR_VK_HOST(vkDestroyImage)(device, chain.scratch, nullptr);
  if (chain.memory) ELIXIR_VK_HOST(vkFreeMemory)(device, chain.memory, nullptr);
}

bool Prepare(Chain& chain, VkSwapchainKHR swapchain, VkQueue queue, uint32_t family) {
  if (!chain.families.empty() && std::find(chain.families.begin(), chain.families.end(), family) ==
                                     chain.families.end()) return false;
  const auto properties = ELIXIR_VK_HOST(vkGetPhysicalDeviceQueueFamilyProperties);
  const auto images = ELIXIR_VK_HOST(vkGetSwapchainImagesKHR);
  if (!properties || !images || !ELIXIR_VK_HOST(vkCmdBlitImage) || !ELIXIR_VK_HOST(vkCmdPipelineBarrier) ||
      !ELIXIR_VK_HOST(vkQueueSubmit)) return false;
  uint32_t count = 0;
  properties(chain.physical, &count, nullptr);
  if (family >= count || count > 64) return false;
  std::vector<VkQueueFamilyProperties> queues(count);
  properties(chain.physical, &count, queues.data());
  if (family >= count || !(queues[family].queueFlags & VK_QUEUE_GRAPHICS_BIT)) return false;
  VkPhysicalDeviceMemoryProperties memory{};
  ELIXIR_VK_HOST(vkGetPhysicalDeviceMemoryProperties)(chain.physical, &memory);
  for (uint32_t i = 0; i < memory.memoryTypeCount; ++i) {
    const auto flags = memory.memoryTypes[i].propertyFlags;
    if ((flags & VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT) &&
        !(flags & (VK_MEMORY_PROPERTY_PROTECTED_BIT | VK_MEMORY_PROPERTY_LAZILY_ALLOCATED_BIT))) {
      chain.memory_types |= 1u << i;
    }
  }
  if (!chain.memory_types || images(chain.device, swapchain, &count, nullptr) != VK_SUCCESS ||
      !count || count > 32) return false;
  std::vector<VkImage> handles(count);
  if (images(chain.device, swapchain, &count, handles.data()) != VK_SUCCESS) return false;
  chain.frames.resize(count);
  for (uint32_t i = 0; i < count; ++i) chain.frames[i].scene = handles[i];
  VkCommandPoolCreateInfo info{VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO};
  info.queueFamilyIndex = family;
  info.flags = VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT;
  if (ELIXIR_VK_HOST(vkCreateCommandPool)(chain.device, &info, nullptr, &chain.pool) != VK_SUCCESS) return false;
  chain.queue = queue;
  return true;
}

bool AllocateScratch(Chain& chain) {
  const auto device = chain.device;
  VkImageCreateInfo image{VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO};
  image.imageType = VK_IMAGE_TYPE_2D;
  image.format = chain.format;
  image.extent = {chain.extent.width, chain.extent.height, 1};
  image.mipLevels = 5;
  image.arrayLayers = 1;
  image.samples = VK_SAMPLE_COUNT_1_BIT;
  image.tiling = VK_IMAGE_TILING_OPTIMAL;
  image.usage = kTransfers;
  if (ELIXIR_VK_HOST(vkCreateImage)(device, &image, nullptr, &chain.scratch) != VK_SUCCESS) return false;
  VkMemoryRequirements requirements{};
  ELIXIR_VK_HOST(vkGetImageMemoryRequirements)(device, chain.scratch, &requirements);
  const uint32_t types = requirements.memoryTypeBits & chain.memory_types;
  if (!types) return false;
  VkMemoryAllocateInfo allocation{VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO};
  allocation.allocationSize = requirements.size;
  while (!(types & (1u << allocation.memoryTypeIndex))) ++allocation.memoryTypeIndex;
  return ELIXIR_VK_HOST(vkAllocateMemory)(device, &allocation, nullptr, &chain.memory) == VK_SUCCESS &&
         ELIXIR_VK_HOST(vkBindImageMemory)(device, chain.scratch, chain.memory, 0) == VK_SUCCESS;
}

bool Allocate(const Chain& chain, Frame& frame) {
  const auto device = chain.device;
  VkCommandBufferAllocateInfo commands{VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO};
  commands.commandPool = chain.pool;
  commands.commandBufferCount = 1;
  commands.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
  VkSemaphoreCreateInfo semaphore{VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO};
  VkFenceCreateInfo fence{VK_STRUCTURE_TYPE_FENCE_CREATE_INFO};
  return ELIXIR_VK_HOST(vkAllocateCommandBuffers)(device, &commands, &frame.commands) == VK_SUCCESS &&
         ELIXIR_VK_HOST(vkCreateSemaphore)(device, &semaphore, nullptr, &frame.ready) == VK_SUCCESS &&
         ELIXIR_VK_HOST(vkCreateFence)(device, &fence, nullptr, &frame.fence) == VK_SUCCESS;
}

bool Record(const Chain& chain, Frame& frame, unsigned phase) {
  if (frame.phase == phase) return true;
  if (frame.phase && ELIXIR_VK_HOST(vkResetCommandBuffer)(frame.commands, 0) != VK_SUCCESS) return false;
  VkCommandBufferBeginInfo begin{VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO};
  if (ELIXIR_VK_HOST(vkBeginCommandBuffer)(frame.commands, &begin) != VK_SUCCESS) return false;
  RecordAnimatedOverlayBlur(frame.commands, frame.scene, chain.extent, chain.scratch, phase,
                            VK_IMAGE_LAYOUT_PRESENT_SRC_KHR, ELIXIR_VK_HOST(vkCmdPipelineBarrier),
                            ELIXIR_VK_HOST(vkCmdBlitImage));
  if (ELIXIR_VK_HOST(vkEndCommandBuffer)(frame.commands) != VK_SUCCESS) return false;
  frame.phase = phase;
  return true;
}

}

void SetOverlayBlur(float amount) {
  const float normalized = std::isfinite(amount) ? std::clamp(amount, 0.f, 1.f) : 0.f;
  g_overlay_blur.store(static_cast<unsigned>(normalized * kBlurSteps + .5f), std::memory_order_relaxed);
}

uint64_t OverlayBlurSubmissions() {
  return submissions.load(std::memory_order_relaxed);
}

bool EnableOverlayBlur(VkPhysicalDevice physical, VkSwapchainCreateInfoKHR* info) {
  if (!info || !physical || info->imageArrayLayers != 1 || info->imageExtent.width < 16 ||
      info->imageExtent.height < 16 || (info->flags & VK_SWAPCHAIN_CREATE_PROTECTED_BIT_KHR) ||
      info->presentMode == VK_PRESENT_MODE_SHARED_DEMAND_REFRESH_KHR ||
      info->presentMode == VK_PRESENT_MODE_SHARED_CONTINUOUS_REFRESH_KHR) return false;
  if (info->imageFormat != VK_FORMAT_B8G8R8A8_UNORM && info->imageFormat != VK_FORMAT_R8G8B8A8_UNORM &&
      info->imageFormat != VK_FORMAT_B8G8R8A8_SRGB && info->imageFormat != VK_FORMAT_R8G8B8A8_SRGB) return false;
  const auto capabilities = ELIXIR_VK_HOST(vkGetPhysicalDeviceSurfaceCapabilitiesKHR);
  const auto properties = ELIXIR_VK_HOST(vkGetPhysicalDeviceFormatProperties);
  VkSurfaceCapabilitiesKHR surface{};
  VkFormatProperties format{};
  if (!capabilities || !properties || capabilities(physical, info->surface, &surface) != VK_SUCCESS ||
      (surface.supportedUsageFlags & kTransfers) != kTransfers) return false;
  properties(physical, info->imageFormat, &format);
  if ((format.optimalTilingFeatures & kFiltering) != kFiltering) return false;
  info->imageUsage |= kTransfers;
  return true;
}

void RememberBlurQueue(VkDevice device, uint32_t family, VkQueue queue) {
  auto& registry = BlurRegistry();
  std::lock_guard<std::mutex> lock(registry.mutex);
  registry.queues[queue] = {device, family};
}

void RememberBlurSwapchain(VkDevice device, VkPhysicalDevice physical, VkSwapchainKHR swapchain,
                           const VkSwapchainCreateInfoKHR& info) {
  if (info.imageExtent.width < 16 || info.imageExtent.height < 16) return;
  auto& registry = BlurRegistry();
  std::lock_guard<std::mutex> lock(registry.mutex);
  auto& chain = registry.chains[swapchain];
  chain.device = device;
  chain.physical = physical;
  chain.format = info.imageFormat;
  chain.extent = info.imageExtent;
  if (info.imageSharingMode == VK_SHARING_MODE_CONCURRENT) {
    chain.families.assign(info.pQueueFamilyIndices, info.pQueueFamilyIndices + info.queueFamilyIndexCount);
  }
}

void ForgetBlurSwapchain(VkDevice device, VkSwapchainKHR swapchain) {
  auto& registry = BlurRegistry();
  std::lock_guard<std::mutex> lock(registry.mutex);
  const auto it = registry.chains.find(swapchain);
  if (it == registry.chains.end() || it->second.device != device) return;
  Release(it->second);
  registry.chains.erase(it);
}

void ForgetBlurDevice(VkDevice device) {
  auto& registry = BlurRegistry();
  std::lock_guard<std::mutex> lock(registry.mutex);
  for (auto it = registry.chains.begin(); it != registry.chains.end();) {
    if (it->second.device == device) {
      Release(it->second);
      it = registry.chains.erase(it);
    } else ++it;
  }
  for (auto it = registry.queues.begin(); it != registry.queues.end();) {
    if (it->second.device == device) it = registry.queues.erase(it);
    else ++it;
  }
}

VkResult PresentOverlayBlur(PFN_vkQueuePresentKHR present, VkQueue queue, const VkPresentInfoKHR* info, unsigned phase) {
  std::array<VkPipelineStageFlags, 16> stages;
  if (!info || info->swapchainCount != 1 || !info->pSwapchains || !info->pImageIndices ||
      info->waitSemaphoreCount > stages.size() || (!info->pWaitSemaphores && info->waitSemaphoreCount) ||
      phase < 1 || phase > kBlurSteps) return present(queue, info);
  for (auto* next = static_cast<const VkBaseInStructure*>(info->pNext); next; next = next->pNext) {
    if (next->sType == VK_STRUCTURE_TYPE_DEVICE_GROUP_PRESENT_INFO_KHR ||
        next->sType == VK_STRUCTURE_TYPE_PRESENT_REGIONS_KHR) return present(queue, info);
  }
  auto& registry = BlurRegistry();
  std::unique_lock<std::mutex> lock(registry.mutex);
  const auto fallback = [&] {
    lock.unlock();
    return present(queue, info);
  };
  const auto swapchain = *info->pSwapchains;
  const auto found = registry.chains.find(swapchain);
  if (found == registry.chains.end() || found->second.disabled) return fallback();
  auto& chain = found->second;
  if (!chain.queue) {
    const auto registered = registry.queues.find(queue);
    if (registered == registry.queues.end() || registered->second.device != chain.device) return fallback();
    if (!Prepare(chain, swapchain, queue, registered->second.family) || !AllocateScratch(chain)) {
      chain.disabled = true;
      return fallback();
    }
  }
  if (queue != chain.queue || *info->pImageIndices >= chain.frames.size()) return fallback();
  auto& frame = chain.frames[*info->pImageIndices];
  if (frame.submitted) {
    if (ELIXIR_VK_HOST(vkGetFenceStatus)(chain.device, frame.fence) != VK_SUCCESS) return fallback();
    if (ELIXIR_VK_HOST(vkResetFences)(chain.device, 1, &frame.fence) != VK_SUCCESS) return fallback();
    frame.submitted = false;
  }
  if ((!frame.commands && !Allocate(chain, frame)) || !Record(chain, frame, phase)) {
    chain.disabled = true;
    return fallback();
  }
  stages.fill(VK_PIPELINE_STAGE_ALL_COMMANDS_BIT);
  VkSubmitInfo submit{VK_STRUCTURE_TYPE_SUBMIT_INFO};
  submit.waitSemaphoreCount = info->waitSemaphoreCount;
  submit.pWaitSemaphores = info->pWaitSemaphores;
  submit.pWaitDstStageMask = stages.data();
  submit.commandBufferCount = 1;
  submit.pCommandBuffers = &frame.commands;
  submit.signalSemaphoreCount = 1;
  submit.pSignalSemaphores = &frame.ready;
  const auto result = ELIXIR_VK_HOST(vkQueueSubmit)(queue, 1, &submit, frame.fence);
  if (result != VK_SUCCESS) {
    chain.disabled = true;
    return result == VK_ERROR_DEVICE_LOST ? result : fallback();
  }
  frame.submitted = true;
  submissions.fetch_add(1, std::memory_order_relaxed);
  VkPresentInfoKHR output = *info;
  output.waitSemaphoreCount = 1;
  output.pWaitSemaphores = &frame.ready;
  const auto presented = present(queue, &output);
  if (presented != VK_SUCCESS && presented != VK_SUBOPTIMAL_KHR) chain.disabled = true;
  return presented;
}

}
