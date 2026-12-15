#include "graphics/vulkan/pipeline_cache.h"

#include <cstdint>
#include <cwchar>
#include <cstring>
#include <iterator>
#include <memory>
#include <mutex>
#include <shared_mutex>
#include <string>
#include <unordered_map>

#include "graphics/cache_file.h"
#include "graphics/vulkan/generated/vk_sysv_thunks.h"

namespace elixir::vulkan {
namespace {

using Bytes = graphics::CacheBytes;
using Path = std::filesystem::path;

bool Matches(const Bytes& bytes, const VkPhysicalDeviceProperties& props) {
  VkPipelineCacheHeaderVersionOne header{};
  if (bytes.size() < sizeof(header)) return false;
  std::memcpy(&header, bytes.data(), sizeof(header));
  return header.headerSize == sizeof(header) && header.headerVersion == VK_PIPELINE_CACHE_HEADER_VERSION_ONE &&
         header.vendorID == props.vendorID && header.deviceID == props.deviceID &&
         std::memcmp(header.pipelineCacheUUID, props.pipelineCacheUUID, VK_UUID_SIZE) == 0;
}

class DeviceCache {
 public:
  explicit DeviceCache(VkDevice device) : device_(device) {}
  ~DeviceCache() {
    file_.Close();
    if (cache_) destroy_(device_, cache_, nullptr);
  }

  bool Open(const Path& directory, VkPhysicalDevice physical, PFN_vkGetDeviceProcAddr resolver) {
    const auto props = ELIXIR_VK_HOST(vkGetPhysicalDeviceProperties);
    if (!props || !resolver || !physical) return false;
    const auto create = reinterpret_cast<PFN_vkCreatePipelineCache>(resolver(device_, "vkCreatePipelineCache"));
    read_ = reinterpret_cast<PFN_vkGetPipelineCacheData>(resolver(device_, "vkGetPipelineCacheData"));
    destroy_ = reinterpret_cast<PFN_vkDestroyPipelineCache>(resolver(device_, "vkDestroyPipelineCache"));
    if (!create || !read_ || !destroy_) return false;
    props(physical, &props_);
    wchar_t name[48]{};
    std::swprintf(name, std::size(name), L"%08x-%08x.bin", props_.vendorID, props_.deviceID);
    auto bytes = file_.Load(directory / name, props_.driverVersion);
    if (!Matches(bytes, props_)) bytes.clear();
    VkPipelineCacheCreateInfo info{VK_STRUCTURE_TYPE_PIPELINE_CACHE_CREATE_INFO};
    info.initialDataSize = bytes.size();
    info.pInitialData = bytes.empty() ? nullptr : bytes.data();
    VkPipelineCache candidate = VK_NULL_HANDLE;
    VkResult result = create(device_, &info, nullptr, &candidate);
    if (result != VK_SUCCESS && !bytes.empty() && result != VK_ERROR_DEVICE_LOST) {
      info.initialDataSize = 0;
      info.pInitialData = nullptr;
      candidate = VK_NULL_HANDLE;
      result = create(device_, &info, nullptr, &candidate);
    }
    if (result != VK_SUCCESS || !candidate) return false;
    cache_ = candidate;
    file_.Start([this] { return Snapshot(); });
    return true;
  }

  VkPipelineCache handle() const { return cache_; }

  void Changed() { file_.Changed(); }

 private:
  Bytes Snapshot() {
    std::size_t size = 0;
    if (read_(device_, cache_, &size, nullptr) != VK_SUCCESS || size < sizeof(VkPipelineCacheHeaderVersionOne) ||
        size > graphics::kCacheLimit) return {};
    Bytes bytes(size);
    if (read_(device_, cache_, &size, bytes.data()) != VK_SUCCESS || size > bytes.size()) return {};
    bytes.resize(size);
    if (!Matches(bytes, props_)) return {};
    return bytes;
  }

  VkDevice device_;
  VkPipelineCache cache_ = VK_NULL_HANDLE;
  PFN_vkGetPipelineCacheData read_ = nullptr;
  PFN_vkDestroyPipelineCache destroy_ = nullptr;
  VkPhysicalDeviceProperties props_{};
  graphics::CacheFile file_;
};

struct Registry {
  std::shared_mutex mutex;
  Path directory;
  std::unordered_map<VkDevice, std::unique_ptr<DeviceCache>> devices;
};

Registry& State() {
  static auto* state = new Registry;
  return *state;
}

template <class Info>
bool SupportsCache(std::uint32_t count, const Info* infos) {
  if (!infos || !count) return false;
  for (std::uint32_t i = 0; i < count; ++i) {
    for (auto* item = static_cast<const VkBaseInStructure*>(infos[i].pNext); item; item = item->pNext) {
      if (item->sType == VK_STRUCTURE_TYPE_PIPELINE_BINARY_INFO_KHR) return false;
      if (item->sType == VK_STRUCTURE_TYPE_PIPELINE_CREATE_FLAGS_2_CREATE_INFO &&
          (reinterpret_cast<const VkPipelineCreateFlags2CreateInfo*>(item)->flags &
           VK_PIPELINE_CREATE_2_CAPTURE_DATA_BIT_KHR)) return false;
    }
  }
  return true;
}

}

void ConfigurePipelineCache(const Path& directory) {
  auto& state = State();
  std::unique_lock lock(state.mutex);
  state.directory = directory;
}

void RegisterPipelineCache(VkDevice device, VkPhysicalDevice physical, PFN_vkGetDeviceProcAddr resolver) try {
  if (!device) return;
  auto& state = State();
  Path directory;
  {
    std::shared_lock lock(state.mutex);
    if (state.directory.empty() || state.devices.count(device)) return;
    directory = state.directory;
  }
  auto entry = std::make_unique<DeviceCache>(device);
  if (!entry->Open(directory, physical, resolver)) return;
  std::unique_lock lock(state.mutex);
  state.devices.emplace(device, std::move(entry));
} catch (...) {
}

void ForgetPipelineCache(VkDevice device) {
  auto& state = State();
  std::unique_ptr<DeviceCache> entry;
  {
    std::unique_lock lock(state.mutex);
    auto found = state.devices.find(device);
    if (found == state.devices.end()) return;
    entry = std::move(found->second);
    state.devices.erase(found);
  }
}

template <class Create, class Info>
static VkResult CreateCached(Create create, VkDevice device, VkPipelineCache supplied, uint32_t count,
                             const Info* infos, VkPipeline* pipelines) {
  if (!supplied && SupportsCache(count, infos)) {
    auto& state = State();
    std::shared_lock lock(state.mutex);
    const auto found = state.devices.find(device);
    if (found != state.devices.end()) {
      const VkResult result = create(device, found->second->handle(), count, infos, nullptr, pipelines);
      if (result == VK_SUCCESS) found->second->Changed();
      return result;
    }
  }
  return create(device, supplied, count, infos, nullptr, pipelines);
}

VkResult CreateGraphicsPipelinesCached(PFN_vkCreateGraphicsPipelines create, VkDevice device, VkPipelineCache supplied,
                                       uint32_t count, const VkGraphicsPipelineCreateInfo* infos, VkPipeline* pipelines) {
  return CreateCached(create, device, supplied, count, infos, pipelines);
}

VkResult CreateComputePipelinesCached(PFN_vkCreateComputePipelines create, VkDevice device, VkPipelineCache supplied,
                                       uint32_t count, const VkComputePipelineCreateInfo* infos, VkPipeline* pipelines) {
  return CreateCached(create, device, supplied, count, infos, pipelines);
}

}
