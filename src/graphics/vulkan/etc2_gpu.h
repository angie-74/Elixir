#pragma once

#include <cstdint>
#include <memory>

#include "graphics/vulkan/etc2_decoder.h"
#include "graphics/vulkan/vulkan_host_headers.h"

namespace elixir::vulkan {

enum class EtcGpuMode { kCpu, kAuto, kGpu, kCompressed };

std::size_t BcBlockBytes(EtcFormat format);
bool EncodeEtcImageToBc(EtcFormat format, const std::uint8_t* source, std::size_t source_bytes,
                       std::uint32_t width, std::uint32_t height, std::uint8_t* target, std::size_t target_bytes);

void SetEtcGpuMode(EtcGpuMode mode);
EtcGpuMode GetEtcGpuMode();

struct EtcGpuJob {
  EtcFormat format{};
  std::uint32_t width = 0;
  std::uint32_t height = 0;
  std::uint32_t layers = 0;
  VkDeviceSize source_offset = 0;
  VkBuffer target = VK_NULL_HANDLE;
  VkDeviceSize target_offset = 0;
  VkDeviceSize target_bytes = 0;
};

class EtcGpuDecoder {
 public:
  static std::unique_ptr<EtcGpuDecoder> Create(VkDevice device, VkPhysicalDevice physical,
                                               const VkPhysicalDeviceMemoryProperties& memory,
                                               PFN_vkGetDeviceProcAddr get, const VkDeviceCreateInfo& creation);
  ~EtcGpuDecoder();
  bool Submit(VkQueue queue, const std::uint8_t* source, VkDeviceSize bytes, const EtcGpuJob* jobs, std::size_t count);
  bool Compressed() const;
  VkDeviceSize TrimIdleMemory();
  void Drain();

 private:
  struct State;
  EtcGpuDecoder();
  std::unique_ptr<State> state_;
};

}
