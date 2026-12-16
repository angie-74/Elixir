#pragma once

#include "graphics/vulkan/vulkan_host_headers.h"

namespace elixir::vulkan {

inline bool IsMemoryPressure(VkResult result) {
  return result == VK_ERROR_OUT_OF_DEVICE_MEMORY || result == VK_ERROR_OUT_OF_HOST_MEMORY ||
         result == VK_ERROR_TOO_MANY_OBJECTS || result == VK_ERROR_MEMORY_MAP_FAILED;
}

template <class Request, class Trim, class Report>
VkResult AllocateWithRecovery(Request request, Trim trim, Report report) {
  const auto first = request();
  if (!IsMemoryPressure(first)) return first;
  const auto reclaimed = trim();
  const auto result = reclaimed ? request() : first;
  report(first, reclaimed, result);
  return result;
}

}
