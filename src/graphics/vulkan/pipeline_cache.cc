#include "graphics/vulkan/pipeline_cache.h"

#include <array>
#include <atomic>
#include <cstdint>
#include <cwchar>
#include <cstring>
#include <iterator>
#include <memory>
#include <mutex>
#include <shared_mutex>
#include <string>
#include <type_traits>
#include <unordered_map>

#include "graphics/cache_file.h"
#include "graphics/vulkan/generated/vk_sysv_thunks.h"
#include "elixir_runtime/startup_trace.h"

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
    elixir::trace::Scope read("vulkan.cache_read");
    auto bytes = file_.Load(directory / name, props_.driverVersion);
    if (!Matches(bytes, props_)) bytes.clear();
    read.End();
    VkPipelineCacheCreateInfo info{VK_STRUCTURE_TYPE_PIPELINE_CACHE_CREATE_INFO};
    info.initialDataSize = bytes.size();
    info.pInitialData = bytes.empty() ? nullptr : bytes.data();
    VkPipelineCache candidate = VK_NULL_HANDLE;
    elixir::trace::Scope create_cache(bytes.empty() ? "vulkan.create_cache_empty" : "vulkan.create_cache_seeded");
    VkResult result = create(device_, &info, nullptr, &candidate);
    if (result != VK_SUCCESS && !bytes.empty() && result != VK_ERROR_DEVICE_LOST) {
      elixir::trace::Mark("vulkan.cache_seed_rejected");
      info.initialDataSize = 0;
      info.pInitialData = nullptr;
      candidate = VK_NULL_HANDLE;
      result = create(device_, &info, nullptr, &candidate);
    }
    create_cache.End();
    if (result != VK_SUCCESS || !candidate) return false;
    if (info.initialDataSize) elixir::trace::Mark("vulkan.cache_seed_accepted");
    cache_ = candidate;
    merge_ = reinterpret_cast<PFN_vkMergePipelineCaches>(resolver(device_, "vkMergePipelineCaches"));
    seeded_ = info.initialDataSize != 0;
    file_.Start([this] { return Snapshot(); });
    return true;
  }

  VkPipelineCache handle() const { return cache_; }

  void Changed() { file_.Changed(); }

  std::shared_lock<std::shared_mutex> TryUse() {
    return std::shared_lock<std::shared_mutex>(managed_, std::try_to_lock);
  }

  void Track(VkPipelineCache guest) {
    if (!merge_ || !guest || guest == cache_) return;
    std::lock_guard lock(ownership_);
    for (auto& entry : guests_) {
      if (entry.handle.load(std::memory_order_relaxed)) continue;
      if (seeded_) {
        elixir::trace::Scope trace("vulkan.seed_guest_cache");
        const auto result = merge_(device_, guest, 1, &cache_);
        if (result != VK_SUCCESS) {
          elixir::trace::Mark("vulkan.guest_seed_rejected");
          return;
        }
      }
      entry.handle.store(guest, std::memory_order_release);
      elixir::trace::Mark("vulkan.guest_cache_tracked");
      return;
    }
  }

  void GuestChanged(VkPipelineCache guest) {
    if (auto* entry = FindGuest(guest)) {
      entry->dirty.store(true, std::memory_order_release);
      file_.Changed();
    }
  }

  void Retire(VkPipelineCache guest) {
    if (!guest) return;
    std::lock_guard lock(ownership_);
    if (auto* entry = FindGuest(guest)) {
      if (entry->dirty.exchange(false) && Collect(guest)) file_.Changed();
      entry->handle.store(VK_NULL_HANDLE, std::memory_order_release);
    }
  }

  VkResult MergeGuest(PFN_vkMergePipelineCaches merge, VkPipelineCache destination,
                      uint32_t count, const VkPipelineCache* sources) {
    std::lock_guard lock(ownership_);
    const auto result = merge(device_, destination, count, sources);
    if (result == VK_SUCCESS) GuestChanged(destination);
    return result;
  }

 private:
  struct Guest {
    std::atomic<VkPipelineCache> handle{VK_NULL_HANDLE};
    std::atomic<bool> dirty{false};
  };

  Guest* FindGuest(VkPipelineCache handle) {
    if (handle && merge_) {
      for (auto& entry : guests_) {
        if (entry.handle.load(std::memory_order_acquire) == handle) return &entry;
      }
    }
    return nullptr;
  }

  bool Collect(VkPipelineCache guest) {
    std::unique_lock lock(managed_);
    elixir::trace::Scope trace("vulkan.collect_guest_cache");
    const auto result = merge_(device_, cache_, 1, &guest);
    if (result != VK_SUCCESS) {
      elixir::trace::Mark("vulkan.guest_merge_rejected");
      return false;
    }
    seeded_ = true;
    return true;
  }

  Bytes Snapshot() {
    elixir::trace::Scope trace("vulkan.cache_snapshot");
    {
      std::lock_guard lock(ownership_);
      for (auto& entry : guests_) {
        if (entry.dirty.exchange(false) && !Collect(entry.handle.load(std::memory_order_relaxed))) {
          entry.dirty.store(true, std::memory_order_release);
        }
      }
    }
    std::shared_lock lock(managed_);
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
  PFN_vkMergePipelineCaches merge_ = nullptr;
  std::shared_mutex managed_;
  std::mutex ownership_;
  std::array<Guest, 8> guests_{};
  bool seeded_ = false;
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

void TrackGuestPipelineCache(VkDevice device, const VkPipelineCacheCreateInfo* info, VkPipelineCache guest) {
  if (!info || info->flags || info->pNext || info->initialDataSize || !guest) return;
  auto& state = State();
  std::shared_lock lock(state.mutex);
  const auto found = state.devices.find(device);
  if (found != state.devices.end()) found->second->Track(guest);
}

void RetireGuestPipelineCache(VkDevice device, VkPipelineCache guest) {
  if (!guest) return;
  auto& state = State();
  std::shared_lock lock(state.mutex);
  const auto found = state.devices.find(device);
  if (found != state.devices.end()) found->second->Retire(guest);
}

VkResult MergeGuestPipelineCaches(PFN_vkMergePipelineCaches merge, VkDevice device, VkPipelineCache destination,
                                  uint32_t count, const VkPipelineCache* sources) {
  auto& state = State();
  std::shared_lock lock(state.mutex);
  const auto found = state.devices.find(device);
  if (found != state.devices.end()) return found->second->MergeGuest(merge, destination, count, sources);
  lock.unlock();
  return merge(device, destination, count, sources);
}

template <class Create, class Info>
static VkResult CreateCached(Create create, VkDevice device, VkPipelineCache supplied, uint32_t count,
                             const Info* infos, VkPipeline* pipelines) {
  constexpr bool graphics = std::is_same_v<Info, VkGraphicsPipelineCreateInfo>;
  if (!supplied && SupportsCache(count, infos)) {
    auto& state = State();
    std::shared_lock lock(state.mutex);
    const auto found = state.devices.find(device);
    if (found != state.devices.end()) {
      auto access = found->second->TryUse();
      if (access.owns_lock()) {
        elixir::trace::Scope trace(graphics ? "vulkan.graphics_pipeline_managed" : "vulkan.compute_pipeline_managed");
        const VkResult result = create(device, found->second->handle(), count, infos, nullptr, pipelines);
        trace.End();
        if (result == VK_SUCCESS) found->second->Changed();
        return result;
      }
    }
  }
  elixir::trace::Scope trace(supplied ? (graphics ? "vulkan.graphics_pipeline_guest" : "vulkan.compute_pipeline_guest")
                                      : (graphics ? "vulkan.graphics_pipeline_uncached" : "vulkan.compute_pipeline_uncached"));
  const auto result = create(device, supplied, count, infos, nullptr, pipelines);
  trace.End();
  if (supplied && result == VK_SUCCESS) {
    auto& state = State();
    std::shared_lock lock(state.mutex);
    const auto found = state.devices.find(device);
    if (found != state.devices.end()) found->second->GuestChanged(supplied);
  }
  return result;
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
