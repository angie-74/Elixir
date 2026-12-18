#include "graphics/vulkan/etc2_gpu.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <mutex>
#include <thread>
#include <vector>

#include "graphics/vulkan/generated/vk_sysv_thunks.h"
#include "elixir_runtime/startup_trace.h"
#include "graphics/vulkan/pipeline_cache.h"

namespace elixir::vulkan {
namespace {

#include "graphics/vulkan/generated/etc2_gpu.inc"

using uint = std::uint32_t;
using std::abs;
using std::clamp;
using std::max;
using std::min;

int bitCount(uint value) { return __builtin_popcount(value); }

int findLSB(uint value) { return value == 0 ? -1 : __builtin_ctz(value); }

#define BC_TABLE(type, name, count) constexpr type name[count] = {
#define BC_TABLE_END };
#define BC_IN_ARRAY(type, name, count) const type(&name)[count]
#define BC_INOUT_ARRAY(type, name, count) type(&name)[count]
#define BC_INOUT(type, name) type& name
#include "graphics/vulkan/texture/bc_block.glsl"
#undef BC_TABLE
#undef BC_TABLE_END
#undef BC_IN_ARRAY
#undef BC_INOUT_ARRAY
#undef BC_INOUT

bool IsColor(EtcFormat format) {
  return format == EtcFormat::kEtc2Rgb8 || format == EtcFormat::kEtc2Rgb8A1 ||
         format == EtcFormat::kEtc2Rgba8;
}

void EncodeColorBlock(EtcFormat format, const std::uint8_t* source, uint valid,
                      std::uint8_t* destination) {
  std::uint8_t texels[64];
  DecodeEtcImage(format, source, EtcBlockBytes(format), 4, 4, texels,
                 sizeof(texels));
  uint px[16];
  std::memcpy(px, texels, sizeof(px));
  uint bytes[8];
  const std::uint8_t* color =
      format == EtcFormat::kEtc2Rgba8 ? source + 8 : source;
  for (int i = 0; i < 8; ++i) {
    bytes[i] = color[i];
  }
  uint block[4];
  BcEncodeColor(px, valid, bytes, format == EtcFormat::kEtc2Rgb8A1, block);
  std::memcpy(destination, block, sizeof(block));
}

void EncodeScalarBlocks(EtcFormat format, const std::uint8_t* source,
                        uint valid, std::uint8_t* destination) {
  const bool is_signed =
      format == EtcFormat::kEacR11Signed || format == EtcFormat::kEacRg11Signed;
  const int channels = static_cast<int>(EtcBlockBytes(format) / 8);
  std::uint8_t texels[64];
  DecodeEtcImage(format, source, EtcBlockBytes(format), 4, 4, texels,
                 sizeof(texels));
  for (int channel = 0; channel < channels; ++channel) {
    int values[16];
    for (int i = 0; i < 16; ++i) {
      const std::uint8_t* texel = texels + (i * channels + channel) * 2;
      const int wide = texel[0] | (texel[1] << 8);
      if (is_signed) {
        const int whole = static_cast<std::int16_t>(wide);
        values[i] = whole < 0 ? -(-whole >> 5) : whole >> 5;
      } else {
        values[i] = wide >> 5;
      }
    }
    uint block[2];
    BcEncodeScalar(values, valid, is_signed, block);
    std::memcpy(destination + channel * 8, block, sizeof(block));
  }
}

constexpr std::size_t kSlots = 3;
constexpr std::uint32_t kBatchLimit = 128;
constexpr VkDeviceSize kCompressedLimit = 16ull << 20;
constexpr VkDeviceSize kAutoMinimum = 512ull << 10;
std::atomic<EtcGpuMode> requested{EtcGpuMode::kCpu};

struct Constants {
  std::uint32_t format, width, height, blocks_wide, blocks_high;
  std::uint32_t source_word, source_row_words, source_layer_words;
  std::uint32_t target_word, target_row_words, target_layer_words;
};

static_assert(sizeof(Constants) == 44);

#define ELIXIR_ETC_COMPUTE_PROCS(X) \
  X(GetDeviceQueue)                 \
  X(CreateShaderModule)             \
  X(DestroyShaderModule)            \
  X(CreateDescriptorSetLayout)      \
  X(DestroyDescriptorSetLayout)     \
  X(CreatePipelineLayout)           \
  X(DestroyPipelineLayout)          \
  X(CreateComputePipelines)         \
  X(DestroyPipeline)                \
  X(CreateDescriptorPool)           \
  X(DestroyDescriptorPool)          \
  X(ResetDescriptorPool)            \
  X(AllocateDescriptorSets)         \
  X(UpdateDescriptorSets)           \
  X(CreateCommandPool)              \
  X(DestroyCommandPool)             \
  X(ResetCommandPool)               \
  X(AllocateCommandBuffers)         \
  X(BeginCommandBuffer)             \
  X(EndCommandBuffer)               \
  X(CmdPipelineBarrier)             \
  X(CmdBindPipeline)                \
  X(CmdBindDescriptorSets)          \
  X(CmdPushConstants)               \
  X(CmdDispatch)                    \
  X(QueueSubmit)                    \
  X(CreateFence)                    \
  X(DestroyFence)                   \
  X(GetFenceStatus)                 \
  X(WaitForFences)                  \
  X(ResetFences)                    \
  X(CreateBuffer)                   \
  X(DestroyBuffer)                  \
  X(GetBufferMemoryRequirements)    \
  X(AllocateMemory)                 \
  X(FreeMemory)                     \
  X(BindBufferMemory)               \
  X(MapMemory)                      \
  X(UnmapMemory)

struct Compute {
#define DECLARE(name) PFN_vk##name name = nullptr;
  ELIXIR_ETC_COMPUTE_PROCS(DECLARE)
#undef DECLARE
  bool Load(VkDevice device, PFN_vkGetDeviceProcAddr get) {
#define LOAD(name) name = reinterpret_cast<PFN_vk##name>(get(device, "vk" #name)); if (!name) return false;
    ELIXIR_ETC_COMPUTE_PROCS(LOAD)
#undef LOAD
    return true;
  }
};
#undef ELIXIR_ETC_COMPUTE_PROCS

struct Slot {
  VkCommandPool pool{};
  VkCommandBuffer command{};
  VkDescriptorPool descriptors{};
  VkFence fence{};
  VkBuffer buffer{};
  VkDeviceMemory memory{};
  std::uint8_t* mapped{};
  VkDeviceSize capacity{};
  VkDeviceSize allocated{};
  std::uint32_t family{};
  bool pending = false;
};

}

std::size_t BcBlockBytes(EtcFormat format) {
  return format == EtcFormat::kEacR11 || format == EtcFormat::kEacR11Signed ? 8 : 16;
}

bool EncodeEtcImageToBc(EtcFormat format, const std::uint8_t* source, std::size_t source_bytes,
                       std::uint32_t width, std::uint32_t height, std::uint8_t* target, std::size_t target_bytes) {
  if (!source || !target || !width || !height) return false;
  const auto columns = (std::uint64_t{width} + 3) / 4;
  const auto rows = (std::uint64_t{height} + 3) / 4;
  const auto input = EtcBlockBytes(format);
  const auto output = BcBlockBytes(format);
  if (!input || columns * rows > source_bytes / input || columns * rows > target_bytes / output) return false;
  EtcDecodeJob job{format, source, source_bytes, width, height, target, target_bytes};
  EncodeEtcRows(job, [](const EtcDecodeJob& job, std::uint32_t first, std::uint32_t count) {
    const auto columns = (std::uint64_t{job.width} + 3) / 4;
    const auto input = EtcBlockBytes(job.format);
    const auto output = BcBlockBytes(job.format);
    for (std::uint64_t y = first; y < first + count; ++y) {
      for (std::uint64_t x = 0; x < columns; ++x) {
        const auto w = std::min<std::uint64_t>(4, job.width - x * 4);
        const auto h = std::min<std::uint64_t>(4, job.height - y * 4);
        const auto valid = (((1u << w) - 1) * 0x1111u) & ((1u << (4 * h)) - 1);
        const auto block = y * columns + x;
        const auto encode = IsColor(job.format) ? EncodeColorBlock : EncodeScalarBlocks;
        encode(job.format, job.source + block * input, valid, job.destination + block * output);
      }
    }
  });
  return true;
}

void SetEtcGpuMode(EtcGpuMode mode) { requested.store(mode, std::memory_order_relaxed); }
EtcGpuMode GetEtcGpuMode() { return requested.load(std::memory_order_relaxed); }

struct EtcGpuDecoder::State {
  Compute api;
  VkDevice device{};
  VkPhysicalDeviceLimits limits{};
  VkPhysicalDeviceMemoryProperties memory{};
  VkDescriptorSetLayout layout{};
  VkPipelineLayout pipeline_layout{};
  VkPipeline decoder{};
  bool compressed = false;
  std::vector<std::pair<VkQueue, std::uint32_t>> queues;
  std::array<Slot, kSlots> slots{};
  std::mutex mutex;
  std::thread builder;
  std::atomic<bool> ready{false};
  EtcGpuMode mode = EtcGpuMode::kCpu;

  bool SupportsBc(const VkDeviceCreateInfo& creation, VkPhysicalDevice physical) const {
    const auto formats = ELIXIR_VK_HOST(vkGetPhysicalDeviceFormatProperties);
    const auto* features = creation.pEnabledFeatures;
    for (auto* node = static_cast<const VkBaseInStructure*>(creation.pNext); node && !features; node = node->pNext) {
      if (node->sType == VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2) {
        features = &reinterpret_cast<const VkPhysicalDeviceFeatures2*>(node)->features;
      }
    }
    if (!formats || !features || !features->textureCompressionBC) return false;
    constexpr VkFormatFeatureFlags bits = VK_FORMAT_FEATURE_SAMPLED_IMAGE_BIT |
        VK_FORMAT_FEATURE_SAMPLED_IMAGE_FILTER_LINEAR_BIT | VK_FORMAT_FEATURE_TRANSFER_SRC_BIT |
        VK_FORMAT_FEATURE_TRANSFER_DST_BIT;
    for (const auto f : {VK_FORMAT_BC7_UNORM_BLOCK, VK_FORMAT_BC7_SRGB_BLOCK, VK_FORMAT_BC4_UNORM_BLOCK,
                         VK_FORMAT_BC4_SNORM_BLOCK, VK_FORMAT_BC5_UNORM_BLOCK, VK_FORMAT_BC5_SNORM_BLOCK}) {
      VkFormatProperties properties{};
      formats(physical, f, &properties);
      if ((properties.optimalTilingFeatures & bits) != bits) return false;
    }
    return true;
  }

  bool Initialize(const VkDeviceCreateInfo& creation, VkPhysicalDevice physical) {
    const auto properties = ELIXIR_VK_HOST(vkGetPhysicalDeviceProperties);
    const auto families = ELIXIR_VK_HOST(vkGetPhysicalDeviceQueueFamilyProperties);
    if (!properties || !families || !creation.pQueueCreateInfos) return false;
    VkPhysicalDeviceProperties caps{};
    properties(physical, &caps);
    limits = caps.limits;
    if (caps.deviceType == VK_PHYSICAL_DEVICE_TYPE_CPU || !limits.minStorageBufferOffsetAlignment ||
        limits.maxComputeWorkGroupInvocations < 64 || limits.maxComputeWorkGroupSize[0] < 8 ||
        limits.maxComputeWorkGroupSize[1] < 8 || limits.maxPushConstantsSize < sizeof(Constants) ||
        limits.maxPerStageDescriptorStorageBuffers < 2) return false;
    std::uint32_t count = 0;
    families(physical, &count, nullptr);
    if (!count || count > 256) return false;
    std::vector<VkQueueFamilyProperties> props(count);
    families(physical, &count, props.data());
    for (std::uint32_t i = 0; i < creation.queueCreateInfoCount; ++i) {
      const auto& q = creation.pQueueCreateInfos[i];
      const auto family = q.queueFamilyIndex;
      if (q.flags || family >= count || !(props[family].queueFlags & VK_QUEUE_COMPUTE_BIT)) continue;
      for (std::uint32_t j = 0; j < q.queueCount; ++j) {
        VkQueue queue{};
        api.GetDeviceQueue(device, family, j, &queue);
        if (queue) queues.emplace_back(queue, family);
      }
    }
    if (queues.empty()) return false;
    compressed = mode == EtcGpuMode::kCompressed && SupportsBc(creation, physical);
    const VkDescriptorSetLayoutBinding bindings[2] = {
        {0, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1, VK_SHADER_STAGE_COMPUTE_BIT, nullptr},
        {1, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1, VK_SHADER_STAGE_COMPUTE_BIT, nullptr}};
    VkDescriptorSetLayoutCreateInfo set{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO};
    set.bindingCount = 2;
    set.pBindings = bindings;
    if (api.CreateDescriptorSetLayout(device, &set, nullptr, &layout) != VK_SUCCESS) return false;
    const VkPushConstantRange range{VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof(Constants)};
    VkPipelineLayoutCreateInfo pipe{VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO};
    pipe.setLayoutCount = 1;
    pipe.pSetLayouts = &layout;
    pipe.pushConstantRangeCount = 1;
    pipe.pPushConstantRanges = &range;
    return api.CreatePipelineLayout(device, &pipe, nullptr, &pipeline_layout) == VK_SUCCESS;
  }

  VkPipeline Compile(const std::uint32_t* code, std::size_t size) {
    VkShaderModuleCreateInfo module{VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO};
    module.codeSize = size;
    module.pCode = code;
    VkShaderModule shader{};
    elixir::trace::Scope shader_trace("vulkan.create_texture_shader");
    if (api.CreateShaderModule(device, &module, nullptr, &shader) != VK_SUCCESS) return {};
    shader_trace.End();
    VkComputePipelineCreateInfo info{VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO};
    info.layout = pipeline_layout;
    info.stage.sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
    info.stage.stage = VK_SHADER_STAGE_COMPUTE_BIT;
    info.stage.module = shader;
    info.stage.pName = "main";
    VkPipeline result{};
    const auto status = CreateComputePipelinesCached(api.CreateComputePipelines, device, VK_NULL_HANDLE, 1, &info, &result);
    api.DestroyShaderModule(device, shader, nullptr);
    return status == VK_SUCCESS ? result : VK_NULL_HANDLE;
  }

  void Build() {
    decoder = compressed ? Compile(kEncode, sizeof(kEncode)) : Compile(kDecode, sizeof(kDecode));
    ready.store(decoder != VK_NULL_HANDLE, std::memory_order_release);
    std::fprintf(stderr, "[vulkan] ETC2/EAC compute %s %s\n", compressed ? "BC encoder" : "decoder",
                 decoder ? "ready" : "unavailable; using CPU");
  }

  void FreeBuffer(Slot& s) {
    if (s.mapped) api.UnmapMemory(device, s.memory);
    if (s.buffer) api.DestroyBuffer(device, s.buffer, nullptr);
    if (s.memory) api.FreeMemory(device, s.memory, nullptr);
    s.capacity = 0;
    s.allocated = 0;
    s.buffer = {};
    s.memory = {};
    s.mapped = nullptr;
  }

  void Clear(Slot& s) {
    if (s.pool) api.DestroyCommandPool(device, s.pool, nullptr);
    if (s.descriptors) api.DestroyDescriptorPool(device, s.descriptors, nullptr);
    if (s.fence) api.DestroyFence(device, s.fence, nullptr);
    FreeBuffer(s);
    s = {};
  }

  void Drain() {
    if (builder.joinable()) builder.join();
    for (auto& s : slots) {
      if (s.pending) {
        elixir::trace::Scope trace("vulkan.wait_texture_fence");
        api.WaitForFences(device, 1, &s.fence, VK_TRUE, UINT64_MAX);
      }
      s.pending = false;
    }
  }

  ~State() {
    Drain();
    for (auto& s : slots) Clear(s);
    if (decoder) api.DestroyPipeline(device, decoder, nullptr);
    if (pipeline_layout) api.DestroyPipelineLayout(device, pipeline_layout, nullptr);
    if (layout) api.DestroyDescriptorSetLayout(device, layout, nullptr);
  }

  bool InitializeSlot(Slot& s, std::uint32_t family) {
    s.family = family;
    VkCommandPoolCreateInfo pool{VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO};
    pool.queueFamilyIndex = family;
    pool.flags = VK_COMMAND_POOL_CREATE_TRANSIENT_BIT;
    if (api.CreateCommandPool(device, &pool, nullptr, &s.pool) != VK_SUCCESS) return false;
    VkCommandBufferAllocateInfo cmd{VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO};
    cmd.commandPool = s.pool;
    cmd.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
    cmd.commandBufferCount = 1;
    const VkDescriptorPoolSize size{VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 2 * kBatchLimit};
    VkDescriptorPoolCreateInfo descriptors{VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO};
    descriptors.maxSets = kBatchLimit;
    descriptors.poolSizeCount = 1;
    descriptors.pPoolSizes = &size;
    VkFenceCreateInfo fence{VK_STRUCTURE_TYPE_FENCE_CREATE_INFO};
    return api.AllocateCommandBuffers(device, &cmd, &s.command) == VK_SUCCESS &&
           api.CreateDescriptorPool(device, &descriptors, nullptr, &s.descriptors) == VK_SUCCESS &&
           api.CreateFence(device, &fence, nullptr, &s.fence) == VK_SUCCESS;
  }

  bool Grow(Slot& s, VkDeviceSize bytes) {
    if (s.capacity >= bytes) return true;
    FreeBuffer(s);
    VkDeviceSize capacity = 65536;
    while (capacity < bytes) capacity *= 2;
    VkBufferCreateInfo info{VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO};
    info.usage = VK_BUFFER_USAGE_STORAGE_BUFFER_BIT;
    info.size = capacity;
    if (api.CreateBuffer(device, &info, nullptr, &s.buffer) != VK_SUCCESS) return false;
    VkMemoryRequirements requirements{};
    api.GetBufferMemoryRequirements(device, s.buffer, &requirements);
    const auto need = VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT;
    const auto reject = VK_MEMORY_PROPERTY_PROTECTED_BIT | VK_MEMORY_PROPERTY_DEVICE_COHERENT_BIT_AMD |
                        VK_MEMORY_PROPERTY_DEVICE_UNCACHED_BIT_AMD;
    for (std::uint32_t i = 0; i < memory.memoryTypeCount; ++i) {
      const auto flags = memory.memoryTypes[i].propertyFlags;
      if (!(requirements.memoryTypeBits & (1u << i)) || (flags & need) != need || (flags & reject)) continue;
      VkMemoryAllocateInfo allocation{VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO};
      allocation.allocationSize = requirements.size;
      allocation.memoryTypeIndex = i;
      VkDeviceMemory memory_handle{};
      if (api.AllocateMemory(device, &allocation, nullptr, &memory_handle) != VK_SUCCESS) continue;
      s.memory = memory_handle;
      s.allocated = allocation.allocationSize;
      void* ptr = nullptr;
      if (api.BindBufferMemory(device, s.buffer, s.memory, 0) != VK_SUCCESS ||
          api.MapMemory(device, s.memory, 0, capacity, 0, &ptr) != VK_SUCCESS) return false;
      s.mapped = static_cast<std::uint8_t*>(ptr);
      s.capacity = capacity;
      return true;
    }
    return false;
  }

  bool CanDecode(const EtcGpuJob& job, VkDeviceSize bytes) const {
    if (!job.target || !job.width || !job.height || !job.layers ||
        job.width > limits.maxImageDimension2D || job.height > limits.maxImageDimension2D ||
        job.layers > limits.maxImageArrayLayers || job.layers > limits.maxComputeWorkGroupCount[2] ||
        (job.width + 31) / 32 > limits.maxComputeWorkGroupCount[0] ||
        (job.height + 31) / 32 > limits.maxComputeWorkGroupCount[1] ||
        job.source_offset >= bytes || job.source_offset % 4 || job.target_offset % 4) return false;
    const VkDeviceSize blocks = VkDeviceSize{(job.width + 3) / 4} * ((job.height + 3) / 4) * job.layers;
    const VkDeviceSize input = blocks * EtcBlockBytes(job.format);
    const VkDeviceSize stride = VkDeviceSize{job.width} * EtcDecodedTexelBytes(job.format);
    const VkDeviceSize prefix = job.target_offset % limits.minStorageBufferOffsetAlignment;
    const VkDeviceSize output = compressed ? blocks * BcBlockBytes(job.format) : stride * job.height * job.layers;
    return input && input <= bytes - job.source_offset && (compressed || stride % 4 == 0) &&
           output == job.target_bytes &&
           prefix + job.target_bytes <= limits.maxStorageBufferRange;
  }

  bool Dispatch(Slot& s, VkQueue queue, const std::uint8_t* source, VkDeviceSize bytes, const EtcGpuJob* jobs,
                std::uint32_t count) {
    if (api.ResetCommandPool(device, s.pool, 0) != VK_SUCCESS ||
        api.ResetDescriptorPool(device, s.descriptors, 0) != VK_SUCCESS || !Grow(s, bytes)) return false;
    std::array<VkDescriptorSetLayout, kBatchLimit> layouts;
    std::array<VkDescriptorSet, kBatchLimit> sets;
    std::fill_n(layouts.begin(), count, layout);
    VkDescriptorSetAllocateInfo allocate{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO};
    allocate.descriptorPool = s.descriptors;
    allocate.descriptorSetCount = count;
    allocate.pSetLayouts = layouts.data();
    if (api.AllocateDescriptorSets(device, &allocate, sets.data()) != VK_SUCCESS) return false;
    std::memcpy(s.mapped, source, bytes);
    VkCommandBufferBeginInfo begin{VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO};
    begin.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
    if (api.BeginCommandBuffer(s.command, &begin) != VK_SUCCESS) return false;
    VkMemoryBarrier input{VK_STRUCTURE_TYPE_MEMORY_BARRIER};
    input.srcAccessMask = VK_ACCESS_HOST_WRITE_BIT | VK_ACCESS_TRANSFER_READ_BIT;
    input.dstAccessMask = VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_SHADER_WRITE_BIT;
    api.CmdPipelineBarrier(s.command, VK_PIPELINE_STAGE_HOST_BIT | VK_PIPELINE_STAGE_TRANSFER_BIT,
                           VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, 0, 1, &input, 0, nullptr, 0, nullptr);
    api.CmdBindPipeline(s.command, VK_PIPELINE_BIND_POINT_COMPUTE, decoder);
    for (std::uint32_t i = 0; i < count; ++i) {
      const auto& job = jobs[i];
      const VkDeviceSize prefix = job.target_offset % limits.minStorageBufferOffsetAlignment;
      const VkDescriptorBufferInfo buffers[] = {{s.buffer, 0, bytes},
          {job.target, job.target_offset - prefix, prefix + job.target_bytes}};
      VkWriteDescriptorSet writes[2]{};
      for (std::uint32_t binding = 0; binding < 2; ++binding) {
        auto& write = writes[binding];
        write.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
        write.dstSet = sets[i];
        write.dstBinding = binding;
        write.descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
        write.descriptorCount = 1;
        write.pBufferInfo = &buffers[binding];
      }
      api.UpdateDescriptorSets(device, 2, writes, 0, nullptr);
      api.CmdBindDescriptorSets(s.command, VK_PIPELINE_BIND_POINT_COMPUTE, pipeline_layout, 0, 1, &sets[i], 0, nullptr);
      const auto wide = (job.width + 3) / 4;
      const auto high = (job.height + 3) / 4;
      const auto src_stride = static_cast<std::uint32_t>(wide * EtcBlockBytes(job.format) / 4);
      const auto dst_stride = static_cast<std::uint32_t>(
          (compressed ? wide * BcBlockBytes(job.format) : job.width * EtcDecodedTexelBytes(job.format)) / 4);
      const Constants params{static_cast<std::uint32_t>(job.format), job.width, job.height, wide, high,
                             static_cast<std::uint32_t>(job.source_offset / 4), src_stride, src_stride * high,
                             static_cast<std::uint32_t>(prefix / 4), dst_stride, dst_stride * (compressed ? high : job.height)};
      api.CmdPushConstants(s.command, pipeline_layout, VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof(params), &params);
      api.CmdDispatch(s.command, (wide + 7) / 8, (high + 7) / 8, job.layers);
    }
    VkMemoryBarrier output{VK_STRUCTURE_TYPE_MEMORY_BARRIER};
    output.srcAccessMask = VK_ACCESS_SHADER_WRITE_BIT;
    output.dstAccessMask = VK_ACCESS_TRANSFER_READ_BIT | VK_ACCESS_HOST_READ_BIT;
    api.CmdPipelineBarrier(s.command, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
                           VK_PIPELINE_STAGE_TRANSFER_BIT | VK_PIPELINE_STAGE_HOST_BIT, 0, 1, &output, 0, nullptr, 0, nullptr);
    if (api.EndCommandBuffer(s.command) != VK_SUCCESS || api.ResetFences(device, 1, &s.fence) != VK_SUCCESS) return false;
    VkSubmitInfo submit{VK_STRUCTURE_TYPE_SUBMIT_INFO};
    submit.commandBufferCount = 1;
    submit.pCommandBuffers = &s.command;
    elixir::trace::Scope trace("vulkan.texture_submit");
    if (api.QueueSubmit(queue, 1, &submit, s.fence) != VK_SUCCESS) return false;
    s.pending = true;
    return true;
  }
};

EtcGpuDecoder::EtcGpuDecoder() : state_(std::make_unique<State>()) {}
EtcGpuDecoder::~EtcGpuDecoder() = default;

std::unique_ptr<EtcGpuDecoder> EtcGpuDecoder::Create(VkDevice device, VkPhysicalDevice physical,
                                                     const VkPhysicalDeviceMemoryProperties& memory,
                                                     PFN_vkGetDeviceProcAddr get, const VkDeviceCreateInfo& creation) {
  const auto mode = GetEtcGpuMode();
  if (mode == EtcGpuMode::kCpu || !device || !physical || !get) return {};
  auto result = std::unique_ptr<EtcGpuDecoder>(new EtcGpuDecoder());
  auto& state = *result->state_;
  state.device = device;
  state.memory = memory;
  state.mode = mode;
  if (!state.api.Load(device, get) || !state.Initialize(creation, physical)) return {};
  if (mode == EtcGpuMode::kAuto || mode == EtcGpuMode::kCompressed) {
    try {
      state.builder = std::thread(&State::Build, &state);
    } catch (const std::system_error&) {
      return {};
    }
  } else {
    state.Build();
    if (!state.decoder) return {};
  }
  return result;
}

bool EtcGpuDecoder::Submit(VkQueue queue, const std::uint8_t* source, VkDeviceSize bytes, const EtcGpuJob* jobs,
                           std::size_t count) {
  auto& state = *state_;
  if (!queue || !source || !bytes || !jobs || !count || count > kBatchLimit || bytes > kCompressedLimit ||
      bytes > state.limits.maxStorageBufferRange || (state.mode == EtcGpuMode::kAuto && bytes < kAutoMinimum) ||
      !state.ready.load(std::memory_order_acquire)) return false;
  const auto match = std::find_if(state.queues.begin(), state.queues.end(),
                                  [queue](const auto& entry) { return entry.first == queue; });
  if (match == state.queues.end()) return false;
  for (std::size_t i = 0; i < count; ++i) {
    if (!state.CanDecode(jobs[i], bytes)) return false;
  }
  std::unique_lock<std::mutex> lock(state.mutex, std::try_to_lock);
  if (!lock) return false;
  for (auto& slot : state.slots) {
    if (slot.pending && state.api.GetFenceStatus(state.device, slot.fence) != VK_SUCCESS) continue;
    slot.pending = false;
    if (slot.pool && slot.family != match->second) state.Clear(slot);
    if ((!slot.pool && !state.InitializeSlot(slot, match->second)) ||
        !state.Dispatch(slot, queue, source, bytes, jobs, static_cast<std::uint32_t>(count))) {
      state.Clear(slot);
      return false;
    }
    return true;
  }
  return false;
}

bool EtcGpuDecoder::Compressed() const { return state_->compressed; }

VkDeviceSize EtcGpuDecoder::TrimIdleMemory() {
  auto& state = *state_;
  std::unique_lock<std::mutex> lock(state.mutex, std::try_to_lock);
  if (!lock) return 0;
  VkDeviceSize released = 0;
  for (auto& slot : state.slots) {
    if (!slot.memory || (slot.pending && state.api.GetFenceStatus(state.device, slot.fence) != VK_SUCCESS)) continue;
    released += slot.allocated;
    state.Clear(slot);
  }
  return released;
}

void EtcGpuDecoder::Drain() { state_->Drain(); }

}
