#include "arm64/graphics_callbacks.h"

#include <array>
#include <cstring>
#include <memory>

#include "arm64/internal.h"
#include "graphics/vulkan/vulkan_host_headers.h"
#include "graphics/vulkan/generated/vk_sysv_thunks.h"

namespace elixir::arm64 {
namespace {

template <class Fn>
bool Translate(Machine& machine, Fn& fn, unsigned arguments) {
  if (!fn) return true;
  auto* callback = machine.Callback(reinterpret_cast<Word>(fn), false, arguments);
  if (!callback) return false;
  fn = reinterpret_cast<Fn>(callback);
  return true;
}

bool TranslateNode(Machine& machine, VkBaseInStructure* node) {
  switch (node->sType) {
    case VK_STRUCTURE_TYPE_DEBUG_UTILS_MESSENGER_CREATE_INFO_EXT:
      return Translate(machine, reinterpret_cast<VkDebugUtilsMessengerCreateInfoEXT*>(node)->pfnUserCallback, 4);
    case VK_STRUCTURE_TYPE_DEBUG_REPORT_CALLBACK_CREATE_INFO_EXT:
      return Translate(machine, reinterpret_cast<VkDebugReportCallbackCreateInfoEXT*>(node)->pfnCallback, 8);
    case VK_STRUCTURE_TYPE_DEVICE_DEVICE_MEMORY_REPORT_CREATE_INFO_EXT:
      return Translate(machine, reinterpret_cast<VkDeviceDeviceMemoryReportCreateInfoEXT*>(node)->pfnUserCallback, 2);
    default:
      return true;
  }
}

struct Chain {
  static constexpr unsigned limit = 128;
  std::array<std::unique_ptr<unsigned char[]>, limit> storage;

  bool Prepare(Machine& machine, const void*& head) {
    const auto* node = static_cast<const VkBaseInStructure*>(head);
    unsigned count = 0;
    unsigned through = 0;
    for (auto* p = node; p; p = p->pNext) {
      if (++count > limit) return false;
      if (p->sType == VK_STRUCTURE_TYPE_DEBUG_UTILS_MESSENGER_CREATE_INFO_EXT ||
          p->sType == VK_STRUCTURE_TYPE_DEBUG_REPORT_CALLBACK_CREATE_INFO_EXT ||
          p->sType == VK_STRUCTURE_TYPE_DEVICE_DEVICE_MEMORY_REPORT_CREATE_INFO_EXT) through = count;
    }
    VkBaseInStructure* previous = nullptr;
    std::size_t remaining = 64 * 1024;
    for (unsigned i = 0; i < through; ++i) {
      const auto length = vulkan::generated::StructSizeForSType(node->sType);
      if (length < sizeof(VkBaseInStructure) || length > remaining) return false;
      remaining -= length;
      storage[i] = std::make_unique<unsigned char[]>(length);
      std::memcpy(storage[i].get(), node, length);
      auto* copy = reinterpret_cast<VkBaseInStructure*>(storage[i].get());
      if (!TranslateNode(machine, copy)) return false;
      if (previous) previous->pNext = copy;
      else head = copy;
      previous = copy;
      node = node->pNext;
    }
    return true;
  }
};

template <class Info>
bool Create(Machine& machine, const Gate& gate, CallFrame& frame, unsigned index) {
  if (!frame.gp[index]) return false;
  auto info = *reinterpret_cast<const Info*>(frame.gp[index]);
  Chain chain;
  if (!TranslateNode(machine, reinterpret_cast<VkBaseInStructure*>(&info)) || !chain.Prepare(machine, info.pNext)) {
    frame.gp[0] = static_cast<std::uint32_t>(VK_ERROR_INITIALIZATION_FAILED);
    return true;
  }
  frame.gp[index] = reinterpret_cast<Word>(&info);
  CallHost(gate.fn, frame);
  return true;
}
}

bool GraphicsCall(Machine& machine, const Gate& gate, CallFrame& frame, std::string& error) {
  if (gate.name == "vkCreateInstance") return Create<VkInstanceCreateInfo>(machine, gate, frame, 0);
  if (gate.name == "vkCreateDevice") return Create<VkDeviceCreateInfo>(machine, gate, frame, 1);
  if (gate.name == "vkCreateDebugUtilsMessengerEXT")
    return Create<VkDebugUtilsMessengerCreateInfoEXT>(machine, gate, frame, 1);
  if (gate.name == "vkCreateDebugReportCallbackEXT")
    return Create<VkDebugReportCallbackCreateInfoEXT>(machine, gate, frame, 1);
  return false;
}

}
