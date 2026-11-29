// Copyright 2026 Elixir Project Authors
// Licensed under the Apache License, Version 2.0
//
// The frames of the sky shaders follow rbxcache (MIT), Copyright (c) 2026 pirxcy.
#include "graphics/vulkan/sky_shaders.h"

#include <zlib.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdarg>
#include <cstdio>
#include <cstring>
#include <future>
#include <iterator>
#include <map>
#include <memory>
#include <mutex>
#include <set>
#include <unordered_map>
#include <utility>

#include "graphics/vulkan/generated/vk_sysv_thunks.h"
#include "graphics/vulkan/post_chain.h"
#include "graphics/vulkan/shader_pack.h"
#include "graphics/vulkan/sky_maps.h"

namespace elixir::vulkan {

namespace {

#include "graphics/vulkan/generated/sky_shaders_data.inc"

constexpr std::size_t kDataNameBytes = 48;
constexpr std::size_t kDataEntryBytes = kDataNameBytes + 8;
constexpr std::uint32_t kClockBytes = 16;
constexpr double kClockWrapSeconds = 3600.0;
constexpr double kTurnSeconds = 3.6;
constexpr double kPacePerSecond = 1.15;
constexpr double kTau = 6.283185307179586;
constexpr std::uint32_t kMostOwnSets = 8;
constexpr std::size_t kFogParamsEnd = 300;
constexpr std::size_t kFogColour = 304;
constexpr std::size_t kExposure = 324;
constexpr VkDeviceSize kSceneBytes = 328;
constexpr std::size_t kMostSetBuffers = 1u << 18;
constexpr std::uint64_t kUploadWaitNanoseconds = 5'000'000'000ull;

constexpr std::uint32_t kGlobalsOffsets[] = {0, 128, 144, 160, 176, 208, 224, 240, 256, 272, 288, 304, 320};
constexpr std::uint32_t kClassicParams[] = {0, 64, 192, 208};
constexpr std::uint32_t kAtmosphereParams[] = {0, 64, 192, 208, 224, 240, 256};

constexpr std::string_view kClassicVertex = "SkyVS";
constexpr std::string_view kAtmosphereVertex = "AdvSkyVS";
constexpr std::string_view kClassicFragments[] = {"SkyFS",          "SkyRGBEFS",         "SkyLinearFS",
                                                  "SkyLinearVColorFS", "SkyRGBELinearFS", "SkyRGBELinearVColorFS"};
constexpr std::string_view kAtmosphereFragments[] = {"AdvSkyFS",         "AdvSkyLinearFS",     "AdvSkyEnvFS",
                                                     "AdvSkyLinearEnvFS", "AdvSkyRGBEFS",      "AdvSkyRGBELinearFS",
                                                     "AdvSkyRGBEEnvFS",   "AdvSkyRGBELinearEnvFS"};

void Log(const char* format, ...) {
  std::va_list args;
  va_start(args, format);
  std::fputs("[vulkan] ", stderr);
  std::vfprintf(stderr, format, args);
  std::fputc('\n', stderr);
  va_end(args);
}

std::string Format(const char* format, ...) {
  char text[320];
  std::va_list args;
  va_start(args, format);
  std::vsnprintf(text, sizeof(text), format, args);
  va_end(args);
  return text;
}

struct DataEntry {
  std::string name;
  std::uint32_t offset = 0;
  std::uint32_t size = 0;
  bool maps = false;
};

struct ShaderData {
  std::vector<std::uint32_t> words;
  std::vector<DataEntry> entries;
};

const ShaderData& Data() {
  static const ShaderData* data = [] {
    auto* loaded = new ShaderData();
    std::vector<std::uint32_t> words((kSkyShaderBytes + 3) / 4);
    uLongf size = static_cast<uLongf>(kSkyShaderBytes);
    auto* bytes = reinterpret_cast<Bytef*>(words.data());
    if (uncompress(bytes, &size, kSkyShaderData, static_cast<uLong>(sizeof(kSkyShaderData))) != Z_OK ||
        size != kSkyShaderBytes || size < 8 || std::memcmp(bytes, "ESKY", 4) != 0 ||
        crc32(0, bytes, static_cast<uInt>(size)) != kSkyShaderChecksum) {
      return loaded;
    }
    const std::size_t count = words[1];
    if (count > 4096 || 8 + count * kDataEntryBytes > size) return loaded;
    for (std::size_t i = 0; i < count; ++i) {
      const char* at = reinterpret_cast<const char*>(bytes) + 8 + i * kDataEntryBytes;
      DataEntry entry;
      entry.name.assign(at, strnlen(at, kDataNameBytes));
      std::memcpy(&entry.offset, at + kDataNameBytes, 4);
      std::memcpy(&entry.size, at + kDataNameBytes + 4, 4);
      if (entry.offset % 4 != 0 || entry.size % 4 != 0 || entry.size < 20 || entry.offset > size ||
          entry.size > size - entry.offset || words[entry.offset / 4] != kSpirvMagic) {
        loaded->entries.clear();
        return loaded;
      }
      ShaderInterface shader;
      entry.maps = ReadShaderInterface(words.data() + entry.offset / 4, entry.size / 4, &shader) && shader.array_textures;
      loaded->entries.push_back(std::move(entry));
    }
    loaded->words = std::move(words);
    return loaded;
  }();
  return *data;
}

bool Contains(std::string_view text, std::string_view part) { return text.find(part) != std::string_view::npos; }

template <std::size_t N>
bool OneOf(std::string_view name, const std::string_view (&names)[N]) {
  return std::find(std::begin(names), std::end(names), name) != std::end(names);
}

struct CodeKey {
  std::uint64_t hash = 0;
  std::uint32_t size = 0;
  bool operator<(const CodeKey& other) const { return hash != other.hash ? hash < other.hash : size < other.size; }
};

struct SetShape {
  std::vector<SkyBinding> bindings;
  bool known = false;
  bool one_picture = false;
  VkShaderStageFlags picture_stages = 0;
};

struct LayoutInfo {
  std::vector<std::uint64_t> sets;
  std::vector<VkDescriptorSetLayout> set_handles;
  std::vector<VkPushConstantRange> pushes;
  std::vector<SetShape> shapes;
  bool clock = false;
  int trace_id = 0;
};

struct TargetImage {
  VkFormat format = VK_FORMAT_UNDEFINED;
  VkExtent2D extent{};
  bool plain = false;
};

struct TargetView {
  std::uint64_t image = 0;
  VkFormat format = VK_FORMAT_UNDEFINED;
  VkExtent2D extent{};
  bool plain = false;
};

struct SetPicture {
  VkImageView view = VK_NULL_HANDLE;
  VkImageLayout layout = VK_IMAGE_LAYOUT_UNDEFINED;
};

struct Twin {
  VkDevice device = VK_NULL_HANDLE;
  VkPipeline pipeline = VK_NULL_HANDLE;
  VkPipelineLayout layout = VK_NULL_HANDLE;
  std::uint32_t set = 0;
  std::string label;
  bool drawn = false;
};

struct JoinedPictures {
  VkDevice device = VK_NULL_HANDLE;
  std::uint64_t image = 0;
  VkImageLayout layout = VK_IMAGE_LAYOUT_UNDEFINED;
  PostPictures pictures;
  std::string refused;
  bool filled[2] = {false, false};
  bool glowing = false;
  int newest = 0;
  bool timed = false;
  std::chrono::steady_clock::time_point last;
  int waited = 0;
};

struct PendingPicture {
  std::uint64_t view = 0;
  std::uint64_t image = 0;
  bool dropped = false;
};

struct AwaitedPicture {
  std::uint64_t view = 0;
  int history = -1;
  bool bloom = false;
};

struct PostDevice {
  bool tried = false;
  std::string refused;
  PostShared shared;
  std::vector<VkPipelineLayout> layouts;
};

struct JoinedDraw {
  VkPipeline twin = VK_NULL_HANDLE;
  VkPipeline plain = VK_NULL_HANDLE;
  VkPipelineLayout layout = VK_NULL_HANDLE;
  VkDescriptorSet pictures = VK_NULL_HANDLE;
  std::uint32_t set = 0;
};

struct Recording {
  VkCommandBuffer commands = VK_NULL_HANDLE;
  std::uint64_t textures = 0;
  VkPipeline armed = VK_NULL_HANDLE;
};

struct TwinPlan {
  std::uint32_t index = 0;
  std::vector<VkPipelineShaderStageCreateInfo> stages;
  VkPipelineLayout layout = VK_NULL_HANDLE;
  std::uint32_t set = 0;
  std::string label;
  std::string shaders;
};

constexpr std::size_t kMostJoinedPictures = 6;
constexpr std::size_t kMostSetPictures = 1u << 16;
constexpr std::size_t kTemplateSlots = 256;
constexpr std::uint64_t kNoOffset = ~0ull;
constexpr int kWaitsBeforeSaying = 240;

struct TemplateSlot {
  std::atomic<std::uint64_t> key{0};
  std::atomic<std::uint64_t> offset{kNoOffset};
};

struct SkyPipeline {
  VkPipelineLayout layout = VK_NULL_HANDLE;
  VkDescriptorSet pictures = VK_NULL_HANDLE;
  VkShaderStageFlags picture_stages = 0;
  std::string label;
  bool scene_values = false;
  bool drawn = false;
};

struct SetBuffer {
  VkBuffer buffer = VK_NULL_HANDLE;
  VkDeviceSize offset = 0;
  VkDeviceSize range = 0;
};

struct BufferPlace {
  VkDeviceMemory memory = VK_NULL_HANDLE;
  VkDeviceSize offset = 0;
};

struct MemoryMap {
  unsigned char* data = nullptr;
  VkDeviceSize offset = 0;
  VkDeviceSize size = 0;
};

struct TemplateFirst {
  std::size_t offset = 0;
};

struct OwnSet {
  VkDescriptorSetLayout layout = VK_NULL_HANDLE;
  VkDescriptorSet set = VK_NULL_HANDLE;
};

struct DeviceInfo {
  VkPhysicalDevice physical = VK_NULL_HANDLE;
  VkPhysicalDeviceMemoryProperties memory{};
  std::vector<VkQueueFlags> families;
  bool tried = false;
  std::string refused;
  VkImage image = VK_NULL_HANDLE;
  VkDeviceMemory image_memory = VK_NULL_HANDLE;
  VkImageView view = VK_NULL_HANDLE;
  VkSampler sampler = VK_NULL_HANDLE;
  VkDescriptorPool pool = VK_NULL_HANDLE;
  std::map<VkShaderStageFlags, OwnSet> sets;
  VkBuffer staging = VK_NULL_HANDLE;
  VkDeviceMemory staging_memory = VK_NULL_HANDLE;
  VkCommandPool upload_pool = VK_NULL_HANDLE;
  VkFence upload_fence = VK_NULL_HANDLE;
  std::uint32_t size = 0;
  std::uint32_t layers = 0;
  std::uint32_t levels = 0;
  bool upload_pending = false;
};

struct QueueInfo {
  VkDevice device = VK_NULL_HANDLE;
  std::uint32_t family = 0;
};

struct Tenure {
  VkPipelineLayout layout = VK_NULL_HANDLE;
  VkDescriptorSet pictures = VK_NULL_HANDLE;
  VkShaderStageFlags picture_stages = 0;
  bool scene_values = false;
};

struct Shaders {
  std::mutex mutex;
  bool trace = false;
  bool hide_interface = false;
  bool keep_interface_boxes = false;
  ShaderLook look;
  std::unordered_map<std::uint64_t, std::vector<std::uint32_t>> last_pass_code;
  std::map<std::string, LastPassDone> edited;
  std::unordered_map<std::uint64_t, std::string> pipeline_labels;
  std::unordered_map<std::uint64_t, std::vector<std::uint64_t>> bound;
  std::set<std::string> bind_orders;
  std::string sky;
  std::string classic_changed;
  std::string atmosphere_changed;
  std::chrono::steady_clock::time_point start = std::chrono::steady_clock::now();
  std::uint32_t map_size = kSkyMapSize;
  std::shared_future<std::shared_ptr<const SkyMaps>> maps;
  std::map<CodeKey, std::string> names;
  std::unordered_map<std::uint64_t, std::string> modules;
  std::unordered_map<std::uint64_t, SetShape> set_layouts;
  std::unordered_map<std::uint64_t, LayoutInfo> layouts;
  std::unordered_map<std::uint64_t, SkyPipeline> sky_pipelines;
  std::unordered_map<std::uint64_t, DeviceInfo> devices;
  std::unordered_map<std::uint64_t, QueueInfo> queues;
  std::unordered_map<std::uint64_t, Tenure> tenures;
  std::unordered_map<std::uint64_t, SetBuffer> set_buffers;
  std::unordered_map<std::uint64_t, BufferPlace> buffer_places;
  std::unordered_map<std::uint64_t, MemoryMap> memory_maps;
  std::unordered_map<std::uint64_t, TemplateFirst> templates;
  float fog[3] = {0.0f, 0.0f, 0.0f};
  std::map<std::pair<std::uint64_t, std::string>, VkShaderModule> own_modules;
  std::set<std::string> said;
  std::unordered_map<std::uint64_t, int> set_ids;
  std::map<std::string, int> set_shapes;
  std::map<std::string, int> layout_shapes;
  std::set<std::string> pipeline_shapes;
  int traced_updates = 0;
  double clock_rate = 1.0;
  std::unordered_map<std::uint64_t, TargetImage> target_images;
  std::unordered_map<std::uint64_t, TargetView> target_views;
  std::unordered_map<std::uint64_t, SetPicture> set_pictures;
  std::unordered_map<std::uint64_t, std::vector<std::uint64_t>> frames;
  std::unordered_map<std::uint64_t, Twin> twins;
  std::unordered_map<std::uint64_t, VkPipelineLayout> join_layouts;
  std::unordered_map<std::uint64_t, PostDevice> post;
  std::unordered_map<std::uint64_t, JoinedPictures> joined;
  std::unordered_map<std::uint64_t, std::vector<PendingPicture>> pending;
  std::unordered_map<std::uint64_t, std::vector<AwaitedPicture>> awaiting;
  std::set<std::uint64_t> secondary;
};

std::atomic<bool> g_active{false};
std::atomic<bool> g_clock_wanted{false};
std::atomic<bool> g_upload_pending{false};
std::atomic<bool> g_fog_wanted{false};
std::atomic<std::uint64_t> g_templates{0};
std::atomic<bool> g_trace{false};
std::atomic<std::uint64_t> g_template_updates{0};
std::atomic<std::uint64_t> g_template_names{0};
std::atomic<std::uint64_t> g_bloom{0};
std::atomic<std::uint64_t> g_tenures{0};
std::atomic<bool> g_join{false};
std::atomic<std::uint64_t> g_twins{0};
std::atomic<std::uint64_t> g_pending{0};
std::atomic<std::uint64_t> g_awaiting{0};
std::atomic<std::uint64_t> g_secondary{0};
std::atomic<std::uint64_t> g_view_bits[16];
TemplateSlot g_picture_templates[kTemplateSlots];
thread_local Recording t_recordings[4];
thread_local unsigned t_recording_turn = 0;

Shaders& State() {
  static Shaders* state = new Shaders();
  return *state;
}

template <typename Handle>
std::uint64_t Key(Handle handle) {
  return static_cast<std::uint64_t>(reinterpret_cast<std::uintptr_t>(handle));
}

std::uint64_t BloomBit(std::uint64_t key) { return 1ull << ((key * 0x9E3779B97F4A7C15ull) >> 58); }

void RebuildBloomLocked(Shaders& state) {
  std::uint64_t bloom = 0;
  for (const auto& pipeline : state.sky_pipelines) bloom |= BloomBit(pipeline.first);
  g_bloom.store(bloom, std::memory_order_release);
}

void RebuildTenuresLocked(Shaders& state) {
  std::uint64_t bloom = 0;
  for (const auto& tenure : state.tenures) bloom |= BloomBit(tenure.first);
  g_tenures.store(bloom, std::memory_order_release);
}

void RebuildTemplatesLocked(Shaders& state) {
  std::uint64_t bloom = 0;
  for (const auto& item : state.templates) bloom |= BloomBit(item.first);
  g_templates.store(bloom, std::memory_order_release);
}

void SayOnceLocked(Shaders& state, const std::string& line) {
  if (state.said.size() < 64 && state.said.insert(line).second) Log("%s", line.c_str());
}

std::string Stages(VkShaderStageFlags flags) {
  std::string text;
  if ((flags & VK_SHADER_STAGE_VERTEX_BIT) != 0) text.push_back('V');
  if ((flags & VK_SHADER_STAGE_FRAGMENT_BIT) != 0) text.push_back('F');
  if ((flags & VK_SHADER_STAGE_COMPUTE_BIT) != 0) text.push_back('C');
  if ((flags & ~(VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT | VK_SHADER_STAGE_COMPUTE_BIT)) != 0) {
    text.push_back('+');
  }
  return text;
}

const SkyBinding* FindBinding(const std::vector<SkyBinding>& bindings, std::uint32_t binding) {
  for (const SkyBinding& item : bindings) {
    if (item.binding == binding) return &item;
  }
  return nullptr;
}

bool IsUniformBuffer(VkDescriptorType type) {
  return type == VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER || type == VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER_DYNAMIC;
}

VkShaderModule OwnModuleLocked(Shaders& state, VkDevice device, const std::string& name) {
  const auto key = std::make_pair(Key(device), name);
  const auto known = state.own_modules.find(key);
  if (known != state.own_modules.end()) return known->second;
  const SkyShaderCode code = FindSkyShader(name);
  VkShaderModule module = VK_NULL_HANDLE;
  if (code.words != nullptr) {
    VkShaderModuleCreateInfo info{};
    info.sType = VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO;
    info.codeSize = code.bytes;
    info.pCode = code.words;
    if (ELIXIR_VK_HOST(vkCreateShaderModule)(device, &info, nullptr, &module) != VK_SUCCESS) module = VK_NULL_HANDLE;
  }
  state.own_modules[key] = module;
  return module;
}

VkShaderModule EditedModuleLocked(Shaders& state, VkDevice device, VkShaderModule plain, const LastPassShape& shape,
                                  const LastPassJoin& join, const std::string& label, LastPassDone* done) {
  const std::string name = Format("last pass %llx %d%d %u%d%d", static_cast<unsigned long long>(Key(plain)),
                                  shape.linear ? 1 : 0, shape.whole_view ? 1 : 0, join.set, join.history ? 1 : 0,
                                  join.bloom ? 1 : 0);
  const auto key = std::make_pair(Key(device), name);
  const auto known = state.own_modules.find(key);
  if (known != state.own_modules.end()) {
    *done = state.edited[name];
    return known->second;
  }
  VkShaderModule module = VK_NULL_HANDLE;
  LastPassDone made;
  std::string why;
  std::vector<std::uint32_t> words;
  const auto code = state.last_pass_code.find(Key(plain));
  if (code == state.last_pass_code.end()) {
    why = "its code was not seen when Roblox made it";
  } else if (EditLastPass(code->second.data(), code->second.size(), state.look, shape, join, &words, &made, &why)) {
    VkShaderModuleCreateInfo info{};
    info.sType = VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO;
    info.codeSize = words.size() * sizeof(std::uint32_t);
    info.pCode = words.data();
    if (ELIXIR_VK_HOST(vkCreateShaderModule)(device, &info, nullptr, &module) != VK_SUCCESS) {
      module = VK_NULL_HANDLE;
      why = "the graphics driver refused the changed shader";
    }
  }
  if (module == VK_NULL_HANDLE) {
    made = LastPassDone();
    SayOnceLocked(state, join.Any() ? "shaders: bloom and motion blur stay out of " + label + ": " + why
                                    : "shaders: " + label + " keeps Roblox's own code: " + why);
  }
  state.own_modules[key] = module;
  state.edited[name] = made;
  *done = made;
  return module;
}

bool FindMemoryType(const VkPhysicalDeviceMemoryProperties& memory, std::uint32_t allowed, VkMemoryPropertyFlags wanted,
                    std::uint32_t* type) {
  for (std::uint32_t i = 0; i < memory.memoryTypeCount && i < VK_MAX_MEMORY_TYPES; ++i) {
    if ((allowed & (1u << i)) != 0 && (memory.memoryTypes[i].propertyFlags & wanted) == wanted) {
      *type = i;
      return true;
    }
  }
  return false;
}

void ReleaseUploadLocked(VkDevice device, DeviceInfo* info) {
  if (info->upload_fence != VK_NULL_HANDLE) ELIXIR_VK_HOST(vkDestroyFence)(device, info->upload_fence, nullptr);
  if (info->upload_pool != VK_NULL_HANDLE) ELIXIR_VK_HOST(vkDestroyCommandPool)(device, info->upload_pool, nullptr);
  if (info->staging != VK_NULL_HANDLE) ELIXIR_VK_HOST(vkDestroyBuffer)(device, info->staging, nullptr);
  if (info->staging_memory != VK_NULL_HANDLE) ELIXIR_VK_HOST(vkFreeMemory)(device, info->staging_memory, nullptr);
  info->upload_fence = VK_NULL_HANDLE;
  info->upload_pool = VK_NULL_HANDLE;
  info->staging = VK_NULL_HANDLE;
  info->staging_memory = VK_NULL_HANDLE;
  info->upload_pending = false;
}

void ReleaseMapsLocked(VkDevice device, DeviceInfo* info) {
  ReleaseUploadLocked(device, info);
  for (const auto& own : info->sets) {
    if (own.second.layout != VK_NULL_HANDLE) {
      ELIXIR_VK_HOST(vkDestroyDescriptorSetLayout)(device, own.second.layout, nullptr);
    }
  }
  info->sets.clear();
  if (info->pool != VK_NULL_HANDLE) ELIXIR_VK_HOST(vkDestroyDescriptorPool)(device, info->pool, nullptr);
  if (info->sampler != VK_NULL_HANDLE) ELIXIR_VK_HOST(vkDestroySampler)(device, info->sampler, nullptr);
  if (info->view != VK_NULL_HANDLE) ELIXIR_VK_HOST(vkDestroyImageView)(device, info->view, nullptr);
  if (info->image != VK_NULL_HANDLE) ELIXIR_VK_HOST(vkDestroyImage)(device, info->image, nullptr);
  if (info->image_memory != VK_NULL_HANDLE) ELIXIR_VK_HOST(vkFreeMemory)(device, info->image_memory, nullptr);
  info->pool = VK_NULL_HANDLE;
  info->sampler = VK_NULL_HANDLE;
  info->view = VK_NULL_HANDLE;
  info->image = VK_NULL_HANDLE;
  info->image_memory = VK_NULL_HANDLE;
}

void NoteUploadsLocked(Shaders& state) {
  bool pending = false;
  for (const auto& device : state.devices) pending = pending || device.second.upload_pending;
  g_upload_pending.store(pending, std::memory_order_release);
}

bool MakeMapsLocked(Shaders& state, VkDevice device, DeviceInfo* info) {
  if (info->tried) return info->refused.empty();
  info->tried = true;
  std::shared_ptr<const SkyMaps> maps;
  try {
    if (state.maps.valid()) maps = state.maps.get();
    if (maps == nullptr) maps = std::make_shared<const SkyMaps>(GenerateSkyMaps(state.map_size));
  } catch (const std::exception&) {
    maps.reset();
  }
  if (maps == nullptr || maps->pixels.empty() || maps->levels == 0 || maps->layers == 0) {
    info->refused = "its pictures could not be made";
    return false;
  }
  const auto refuse = [device, info](const char* what, VkResult result) {
    ReleaseMapsLocked(device, info);
    info->refused = Format("the graphics driver did not make %s (result %d)", what, static_cast<int>(result));
    return false;
  };

  VkImageCreateInfo image{};
  image.sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO;
  image.imageType = VK_IMAGE_TYPE_2D;
  image.format = VK_FORMAT_R8G8B8A8_UNORM;
  image.extent = VkExtent3D{maps->size, maps->size, 1};
  image.mipLevels = maps->levels;
  image.arrayLayers = maps->layers;
  image.samples = VK_SAMPLE_COUNT_1_BIT;
  image.tiling = VK_IMAGE_TILING_OPTIMAL;
  image.usage = VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT;
  image.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
  image.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
  VkResult result = ELIXIR_VK_HOST(vkCreateImage)(device, &image, nullptr, &info->image);
  if (result != VK_SUCCESS) return refuse("the sky's pictures", result);

  VkMemoryRequirements needs{};
  ELIXIR_VK_HOST(vkGetImageMemoryRequirements)(device, info->image, &needs);
  VkMemoryAllocateInfo allocate{};
  allocate.sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO;
  allocate.allocationSize = needs.size;
  if (!FindMemoryType(info->memory, needs.memoryTypeBits, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT,
                      &allocate.memoryTypeIndex) &&
      !FindMemoryType(info->memory, needs.memoryTypeBits, 0, &allocate.memoryTypeIndex)) {
    return refuse("room for the sky's pictures", VK_ERROR_OUT_OF_DEVICE_MEMORY);
  }
  result = ELIXIR_VK_HOST(vkAllocateMemory)(device, &allocate, nullptr, &info->image_memory);
  if (result != VK_SUCCESS) return refuse("room for the sky's pictures", result);
  result = ELIXIR_VK_HOST(vkBindImageMemory)(device, info->image, info->image_memory, 0);
  if (result != VK_SUCCESS) return refuse("room for the sky's pictures", result);

  VkImageViewCreateInfo view{};
  view.sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO;
  view.image = info->image;
  view.viewType = VK_IMAGE_VIEW_TYPE_2D_ARRAY;
  view.format = image.format;
  view.subresourceRange = VkImageSubresourceRange{VK_IMAGE_ASPECT_COLOR_BIT, 0, maps->levels, 0, maps->layers};
  result = ELIXIR_VK_HOST(vkCreateImageView)(device, &view, nullptr, &info->view);
  if (result != VK_SUCCESS) return refuse("a view of the sky's pictures", result);

  VkSamplerCreateInfo sampler{};
  sampler.sType = VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO;
  sampler.magFilter = VK_FILTER_LINEAR;
  sampler.minFilter = VK_FILTER_LINEAR;
  sampler.mipmapMode = VK_SAMPLER_MIPMAP_MODE_LINEAR;
  sampler.addressModeU = VK_SAMPLER_ADDRESS_MODE_REPEAT;
  sampler.addressModeV = VK_SAMPLER_ADDRESS_MODE_REPEAT;
  sampler.addressModeW = VK_SAMPLER_ADDRESS_MODE_REPEAT;
  sampler.maxAnisotropy = 1.0f;
  sampler.maxLod = VK_LOD_CLAMP_NONE;
  result = ELIXIR_VK_HOST(vkCreateSampler)(device, &sampler, nullptr, &info->sampler);
  if (result != VK_SUCCESS) return refuse("a sampler for the sky's pictures", result);

  const VkDescriptorPoolSize pool_size{VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, kMostOwnSets};
  VkDescriptorPoolCreateInfo pool{};
  pool.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO;
  pool.maxSets = kMostOwnSets;
  pool.poolSizeCount = 1;
  pool.pPoolSizes = &pool_size;
  result = ELIXIR_VK_HOST(vkCreateDescriptorPool)(device, &pool, nullptr, &info->pool);
  if (result != VK_SUCCESS) return refuse("a place for the sky's picture sets", result);

  VkBufferCreateInfo buffer{};
  buffer.sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO;
  buffer.size = maps->pixels.size();
  buffer.usage = VK_BUFFER_USAGE_TRANSFER_SRC_BIT;
  buffer.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
  result = ELIXIR_VK_HOST(vkCreateBuffer)(device, &buffer, nullptr, &info->staging);
  if (result != VK_SUCCESS) return refuse("a buffer for the sky's pictures", result);
  ELIXIR_VK_HOST(vkGetBufferMemoryRequirements)(device, info->staging, &needs);
  allocate.allocationSize = needs.size;
  bool coherent = true;
  if (!FindMemoryType(info->memory, needs.memoryTypeBits,
                      VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT,
                      &allocate.memoryTypeIndex)) {
    coherent = false;
    if (!FindMemoryType(info->memory, needs.memoryTypeBits, VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT,
                        &allocate.memoryTypeIndex)) {
      return refuse("a buffer for the sky's pictures", VK_ERROR_OUT_OF_HOST_MEMORY);
    }
  }
  result = ELIXIR_VK_HOST(vkAllocateMemory)(device, &allocate, nullptr, &info->staging_memory);
  if (result != VK_SUCCESS) return refuse("a buffer for the sky's pictures", result);
  result = ELIXIR_VK_HOST(vkBindBufferMemory)(device, info->staging, info->staging_memory, 0);
  if (result != VK_SUCCESS) return refuse("a buffer for the sky's pictures", result);
  void* mapped = nullptr;
  result = ELIXIR_VK_HOST(vkMapMemory)(device, info->staging_memory, 0, VK_WHOLE_SIZE, 0, &mapped);
  if (result != VK_SUCCESS || mapped == nullptr) return refuse("a buffer for the sky's pictures", result);
  std::memcpy(mapped, maps->pixels.data(), maps->pixels.size());
  if (!coherent) {
    VkMappedMemoryRange range{};
    range.sType = VK_STRUCTURE_TYPE_MAPPED_MEMORY_RANGE;
    range.memory = info->staging_memory;
    range.size = VK_WHOLE_SIZE;
    ELIXIR_VK_HOST(vkFlushMappedMemoryRanges)(device, 1, &range);
  }
  ELIXIR_VK_HOST(vkUnmapMemory)(device, info->staging_memory);

  info->size = maps->size;
  info->layers = maps->layers;
  info->levels = maps->levels;
  info->upload_pending = true;
  NoteUploadsLocked(state);
  Log("sky: %s draws from Elixir's own pictures (%u x %u, %u layers)", state.sky.c_str(), info->size, info->size,
      info->layers);
  return true;
}

VkDescriptorSet OwnSetLocked(VkDevice device, DeviceInfo* info, VkShaderStageFlags stages) {
  const auto known = info->sets.find(stages);
  if (known != info->sets.end()) return known->second.set;
  if (info->sets.size() >= kMostOwnSets) return VK_NULL_HANDLE;
  OwnSet own;
  const VkDescriptorSetLayoutBinding binding{0, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1, stages, nullptr};
  VkDescriptorSetLayoutCreateInfo layout{};
  layout.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO;
  layout.bindingCount = 1;
  layout.pBindings = &binding;
  if (ELIXIR_VK_HOST(vkCreateDescriptorSetLayout)(device, &layout, nullptr, &own.layout) != VK_SUCCESS) {
    return VK_NULL_HANDLE;
  }
  VkDescriptorSetAllocateInfo allocate{};
  allocate.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO;
  allocate.descriptorPool = info->pool;
  allocate.descriptorSetCount = 1;
  allocate.pSetLayouts = &own.layout;
  if (ELIXIR_VK_HOST(vkAllocateDescriptorSets)(device, &allocate, &own.set) != VK_SUCCESS || own.set == VK_NULL_HANDLE) {
    ELIXIR_VK_HOST(vkDestroyDescriptorSetLayout)(device, own.layout, nullptr);
    return VK_NULL_HANDLE;
  }
  const VkDescriptorImageInfo picture{info->sampler, info->view, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL};
  VkWriteDescriptorSet write{};
  write.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
  write.dstSet = own.set;
  write.descriptorCount = 1;
  write.descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
  write.pImageInfo = &picture;
  ELIXIR_VK_HOST(vkUpdateDescriptorSets)(device, 1, &write, 0, nullptr);
  info->sets[stages] = own;
  return own.set;
}

std::string UploadMapsLocked(VkDevice device, VkQueue queue, std::uint32_t family, DeviceInfo* info) {
  const auto failed = [device, info](const char* what, VkResult result) {
    ReleaseUploadLocked(device, info);
    return Format("%s (result %d)", what, static_cast<int>(result));
  };
  VkCommandPoolCreateInfo pool{};
  pool.sType = VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO;
  pool.flags = VK_COMMAND_POOL_CREATE_TRANSIENT_BIT;
  pool.queueFamilyIndex = family;
  VkResult result = ELIXIR_VK_HOST(vkCreateCommandPool)(device, &pool, nullptr, &info->upload_pool);
  if (result != VK_SUCCESS) return failed("no command pool", result);
  VkCommandBufferAllocateInfo allocate{};
  allocate.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO;
  allocate.commandPool = info->upload_pool;
  allocate.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
  allocate.commandBufferCount = 1;
  VkCommandBuffer commands = VK_NULL_HANDLE;
  result = ELIXIR_VK_HOST(vkAllocateCommandBuffers)(device, &allocate, &commands);
  if (result != VK_SUCCESS || commands == VK_NULL_HANDLE) return failed("no command buffer", result);
  VkCommandBufferBeginInfo begin{};
  begin.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO;
  begin.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
  result = ELIXIR_VK_HOST(vkBeginCommandBuffer)(commands, &begin);
  if (result != VK_SUCCESS) return failed("the command buffer did not start", result);

  VkImageMemoryBarrier barrier{};
  barrier.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER;
  barrier.dstAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
  barrier.oldLayout = VK_IMAGE_LAYOUT_UNDEFINED;
  barrier.newLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
  barrier.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
  barrier.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
  barrier.image = info->image;
  barrier.subresourceRange = VkImageSubresourceRange{VK_IMAGE_ASPECT_COLOR_BIT, 0, info->levels, 0, info->layers};
  ELIXIR_VK_HOST(vkCmdPipelineBarrier)(commands, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 0,
                                       nullptr, 0, nullptr, 1, &barrier);
  std::vector<VkBufferImageCopy> regions;
  VkDeviceSize offset = 0;
  for (std::uint32_t level = 0; level < info->levels; ++level) {
    const std::uint32_t extent = std::max<std::uint32_t>(1, info->size >> level);
    VkBufferImageCopy region{};
    region.bufferOffset = offset;
    region.imageSubresource = VkImageSubresourceLayers{VK_IMAGE_ASPECT_COLOR_BIT, level, 0, info->layers};
    region.imageExtent = VkExtent3D{extent, extent, 1};
    regions.push_back(region);
    offset += static_cast<VkDeviceSize>(extent) * extent * 4 * info->layers;
  }
  ELIXIR_VK_HOST(vkCmdCopyBufferToImage)(commands, info->staging, info->image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
                                         static_cast<std::uint32_t>(regions.size()), regions.data());
  barrier.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
  barrier.dstAccessMask = VK_ACCESS_SHADER_READ_BIT;
  barrier.oldLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
  barrier.newLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
  ELIXIR_VK_HOST(vkCmdPipelineBarrier)(commands, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT,
                                       0, 0, nullptr, 0, nullptr, 1, &barrier);
  result = ELIXIR_VK_HOST(vkEndCommandBuffer)(commands);
  if (result != VK_SUCCESS) return failed("the command buffer did not end", result);
  VkFenceCreateInfo fence{};
  fence.sType = VK_STRUCTURE_TYPE_FENCE_CREATE_INFO;
  result = ELIXIR_VK_HOST(vkCreateFence)(device, &fence, nullptr, &info->upload_fence);
  if (result != VK_SUCCESS) return failed("no fence", result);
  VkSubmitInfo submit{};
  submit.sType = VK_STRUCTURE_TYPE_SUBMIT_INFO;
  submit.commandBufferCount = 1;
  submit.pCommandBuffers = &commands;
  result = ELIXIR_VK_HOST(vkQueueSubmit)(queue, 1, &submit, info->upload_fence);
  if (result != VK_SUCCESS) return failed("the graphics card did not take them", result);
  result = ELIXIR_VK_HOST(vkWaitForFences)(device, 1, &info->upload_fence, VK_TRUE, kUploadWaitNanoseconds);
  if (result != VK_SUCCESS) {
    info->upload_pending = false;
    return Format("the graphics card did not finish taking them (result %d)", static_cast<int>(result));
  }
  ReleaseUploadLocked(device, info);
  return {};
}

template <typename Map>
std::uint64_t BloomOfKeys(const Map& map) {
  std::uint64_t bits = 0;
  for (const auto& item : map) bits |= BloomBit(item.first);
  return bits;
}

std::size_t ViewSlot(std::uint64_t key) { return static_cast<std::size_t>((key * 0x9E3779B97F4A7C15ull) >> 54); }

bool ViewMayBeTarget(std::uint64_t key) {
  const std::size_t slot = ViewSlot(key);
  return (g_view_bits[slot >> 6].load(std::memory_order_relaxed) & (1ull << (slot & 63))) != 0;
}

void RebuildViewBitsLocked(Shaders& state) {
  std::uint64_t bits[std::size(g_view_bits)] = {};
  for (const auto& view : state.target_views) {
    const std::size_t slot = ViewSlot(view.first);
    bits[slot >> 6] |= 1ull << (slot & 63);
  }
  for (std::size_t i = 0; i < std::size(g_view_bits); ++i) g_view_bits[i].store(bits[i], std::memory_order_release);
}

std::size_t TemplateSlotOf(std::uint64_t key) { return static_cast<std::size_t>((key * 0x9E3779B97F4A7C15ull) >> 56); }

void NamePictureTemplateLocked(std::uint64_t key, std::uint64_t offset) {
  std::size_t at = TemplateSlotOf(key);
  for (std::size_t probe = 0; probe < kTemplateSlots; ++probe, at = (at + 1) % kTemplateSlots) {
    const std::uint64_t held = g_picture_templates[at].key.load(std::memory_order_relaxed);
    if (held != 0 && held != key) continue;
    if (held == 0 && offset == kNoOffset) return;
    g_picture_templates[at].offset.store(offset, std::memory_order_release);
    g_picture_templates[at].key.store(key, std::memory_order_release);
    return;
  }
}

std::uint64_t PictureTemplateOffset(std::uint64_t key) {
  std::size_t at = TemplateSlotOf(key);
  for (std::size_t probe = 0; probe < kTemplateSlots; ++probe, at = (at + 1) % kTemplateSlots) {
    const std::uint64_t held = g_picture_templates[at].key.load(std::memory_order_acquire);
    if (held == 0) return kNoOffset;
    if (held == key) return g_picture_templates[at].offset.load(std::memory_order_acquire);
  }
  return kNoOffset;
}

Recording* FindRecording(VkCommandBuffer commands) {
  for (Recording& recording : t_recordings) {
    if (recording.commands == commands) return &recording;
  }
  return nullptr;
}

Recording& RecordingFor(VkCommandBuffer commands) {
  if (Recording* known = FindRecording(commands)) return *known;
  Recording& fresh = t_recordings[t_recording_turn++ % std::size(t_recordings)];
  fresh = Recording{commands, 0, VK_NULL_HANDLE};
  return fresh;
}

PostVk HostPost() {
  PostVk host;
#define X(name) host.name = ELIXIR_VK_HOST(vk##name);
  ELIXIR_POST_FUNCTIONS(X)
#undef X
  return host;
}

void NameSetPictureLocked(Shaders& state, VkDescriptorSet set, const VkDescriptorImageInfo& info) {
  if (state.target_views.count(Key(info.imageView)) == 0) return;
  const std::uint64_t key = Key(set);
  if (state.set_pictures.size() >= kMostSetPictures && state.set_pictures.count(key) == 0) return;
  state.set_pictures[key] = SetPicture{info.imageView, info.imageLayout};
}

void DropPicturesLocked(Shaders& state, std::uint64_t view) {
  const auto joined = state.joined.find(view);
  if (joined == state.joined.end()) return;
  if (state.trace) Log("trace: bloom and motion blur let go of the pictures they kept for one of the game's");
  FreePostPictures(HostPost(), joined->second.device, &joined->second.pictures);
  state.joined.erase(joined);
}

void DropViewLocked(Shaders& state, std::uint64_t view) {
  if (state.target_views.erase(view) == 0) return;
  RebuildViewBitsLocked(state);
  DropPicturesLocked(state, view);
  for (auto it = state.set_pictures.begin(); it != state.set_pictures.end();) {
    it = Key(it->second.view) == view ? state.set_pictures.erase(it) : std::next(it);
  }
}

PostDevice* PostDeviceLocked(Shaders& state, VkDevice device) {
  PostDevice& post = state.post[Key(device)];
  if (!post.tried) {
    post.tried = true;
    const auto known = state.devices.find(Key(device));
    if (known == state.devices.end()) {
      post.refused = "its graphics device is not one Elixir has seen";
    } else {
      VkFormatProperties properties{};
      ELIXIR_VK_HOST(vkGetPhysicalDeviceFormatProperties)(known->second.physical, kPostFormat, &properties);
      if (!PostFormatFits(properties)) {
        post.refused = "the graphics card cannot draw into the kind of picture they need";
      } else {
        MakePostShared(HostPost(), device, state.look, &post.shared, &post.refused);
      }
    }
    if (!post.refused.empty()) SayOnceLocked(state, "shaders: bloom and motion blur stay off: " + post.refused);
  }
  return post.refused.empty() ? &post : nullptr;
}

VkPipelineLayout JoinLayoutLocked(Shaders& state, VkDevice device, PostDevice* post, VkPipelineLayout plain,
                                  std::uint32_t* set) {
  const auto layout = state.layouts.find(Key(plain));
  if (layout == state.layouts.end() || layout->second.set_handles.size() < 2 || layout->second.set_handles.size() > 3) {
    return VK_NULL_HANDLE;
  }
  *set = static_cast<std::uint32_t>(layout->second.set_handles.size());
  const auto known = state.join_layouts.find(Key(plain));
  if (known != state.join_layouts.end()) return known->second;
  std::vector<VkDescriptorSetLayout> sets = layout->second.set_handles;
  sets.push_back(post->shared.join_layout);
  VkPipelineLayoutCreateInfo info{};
  info.sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO;
  info.setLayoutCount = static_cast<std::uint32_t>(sets.size());
  info.pSetLayouts = sets.data();
  info.pushConstantRangeCount = static_cast<std::uint32_t>(layout->second.pushes.size());
  info.pPushConstantRanges = layout->second.pushes.empty() ? nullptr : layout->second.pushes.data();
  VkPipelineLayout made = VK_NULL_HANDLE;
  if (ELIXIR_VK_HOST(vkCreatePipelineLayout)(device, &info, nullptr, &made) != VK_SUCCESS) return VK_NULL_HANDLE;
  state.join_layouts[Key(plain)] = made;
  post->layouts.push_back(made);
  return made;
}

JoinedPictures* PicturesLocked(Shaders& state, VkDevice device, PostDevice* post, const SetPicture& picture) {
  const std::uint64_t key = Key(picture.view);
  const auto known = state.joined.find(key);
  if (known != state.joined.end()) return known->second.refused.empty() ? &known->second : nullptr;
  if (state.joined.size() >= kMostJoinedPictures) {
    SayOnceLocked(state, "shaders: bloom and motion blur stay off for a picture: too many are finished this way at once");
    return nullptr;
  }
  JoinedPictures made;
  made.device = device;
  made.layout = picture.layout;
  const auto view = state.target_views.find(key);
  const auto card = state.devices.find(Key(device));
  const bool readable = picture.layout == VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL ||
                        picture.layout == VK_IMAGE_LAYOUT_GENERAL || picture.layout == VK_IMAGE_LAYOUT_READ_ONLY_OPTIMAL;
  if (view == state.target_views.end() || card == state.devices.end()) {
    made.refused = "it is not one Elixir has seen being made";
  } else if (!view->second.plain) {
    made.refused = "it is not a plain picture";
  } else if (!readable) {
    made.refused = Format("it is read in a way Elixir does not know (layout %d)", static_cast<int>(picture.layout));
  } else {
    made.image = view->second.image;
    if (MakePostPictures(HostPost(), post->shared, card->second.memory, picture.view, picture.layout,
                         view->second.extent, &made.pictures, &made.refused)) {
      Log("shaders: bloom and motion blur keep pictures of their own beside the game's (%u x %u, format %d, %zu bloom "
          "steps)",
          view->second.extent.width, view->second.extent.height, static_cast<int>(view->second.format),
          made.pictures.levels.empty() ? std::size_t{0} : made.pictures.levels.size() - 1);
    }
  }
  if (!made.refused.empty()) {
    SayOnceLocked(state, "shaders: bloom and motion blur stay off for a picture: " + made.refused);
  }
  const auto placed = state.joined.emplace(key, std::move(made)).first;
  return placed->second.refused.empty() ? &placed->second : nullptr;
}

bool BeginJoinedDraw(VkCommandBuffer commands, JoinedDraw* draw) {
  Recording* recording = FindRecording(commands);
  if (recording == nullptr || recording->armed == VK_NULL_HANDLE) return false;
  Shaders& state = State();
  std::lock_guard<std::mutex> lock(state.mutex);
  const auto twin = state.twins.find(Key(recording->armed));
  if (twin == state.twins.end()) {
    recording->armed = VK_NULL_HANDLE;
    return false;
  }
  if ((g_secondary.load(std::memory_order_relaxed) & BloomBit(Key(commands))) != 0 &&
      state.secondary.count(Key(commands)) != 0) {
    SayOnceLocked(state, "shaders: bloom and motion blur stay off: Roblox draws its last step from a secondary "
                         "command buffer");
    return false;
  }
  const auto picture = state.set_pictures.find(recording->textures);
  if (picture == state.set_pictures.end() || state.target_views.count(Key(picture->second.view)) == 0) {
    SayOnceLocked(state, "shaders: bloom and motion blur wait: the set that names the game's picture was not seen "
                         "being filled");
    return false;
  }
  PostDevice* post = PostDeviceLocked(state, twin->second.device);
  if (post == nullptr) return false;
  JoinedPictures* pictures = PicturesLocked(state, twin->second.device, post, picture->second);
  if (pictures == nullptr) return false;
  if (pictures->layout != picture->second.layout) {
    SayOnceLocked(state, "shaders: bloom and motion blur skip a draw: the game's picture is read in another way than "
                         "before");
    return false;
  }
  const std::uint64_t view = Key(picture->second.view);
  std::vector<PendingPicture>& pending = state.pending[Key(commands)];
  bool listed = false;
  for (const PendingPicture& item : pending) listed = listed || item.view == view;
  if (!listed && pending.size() < kMostJoinedPictures) pending.push_back(PendingPicture{view, pictures->image, false});
  g_pending.fetch_or(BloomBit(Key(commands)), std::memory_order_release);
  const bool usable = (!post->shared.history || pictures->filled[pictures->newest]) &&
                      (!post->shared.bloom || pictures->glowing);
  if (!usable) {
    if (pictures->timed && ++pictures->waited == kWaitsBeforeSaying) {
      SayOnceLocked(state, "shaders: bloom and motion blur are still waiting: no frame that fills their pictures has "
                           "reached the graphics card");
    }
    return false;
  }
  if (!twin->second.drawn) {
    twin->second.drawn = true;
    LastPassDone done;
    done.bloom = post->shared.bloom;
    done.motion_blur = post->shared.history;
    SayOnceLocked(state, "shaders: a first frame is drawn with " + ShaderLookText(state.look, done) + " in " +
                             twin->second.label);
  }
  draw->twin = twin->second.pipeline;
  draw->plain = recording->armed;
  draw->layout = twin->second.layout;
  draw->pictures = pictures->pictures.joins[post->shared.history ? pictures->newest : 0];
  draw->set = twin->second.set;
  return true;
}

void AppendPost(VkCommandBuffer commands) {
  Shaders& state = State();
  std::lock_guard<std::mutex> lock(state.mutex);
  const auto found = state.pending.find(Key(commands));
  if (found == state.pending.end()) return;
  const std::vector<PendingPicture> list = std::move(found->second);
  state.pending.erase(found);
  g_pending.store(BloomOfKeys(state.pending), std::memory_order_release);
  const auto now = std::chrono::steady_clock::now();
  const PostVk host = HostPost();
  for (const PendingPicture& item : list) {
    if (item.dropped) continue;
    const auto joined = state.joined.find(item.view);
    if (joined == state.joined.end() || !joined->second.refused.empty()) continue;
    const auto post = state.post.find(Key(joined->second.device));
    if (post == state.post.end() || !post->second.refused.empty()) continue;
    JoinedPictures& pictures = joined->second;
    const PostShared& shared = post->second.shared;
    const int target = 1 - pictures.newest;
    const bool kept = shared.history && pictures.filled[pictures.newest] && pictures.timed;
    const double seconds = kept ? std::chrono::duration<double>(now - pictures.last).count() : 0.0;
    RecordPost(host, shared, pictures.pictures, state.look, commands, target, kept,
               kept ? ShaderMotionKept(state.look, seconds) : 0.0f);
    pictures.last = now;
    pictures.timed = true;
    if (shared.history) pictures.newest = target;
    state.awaiting[Key(commands)].push_back(AwaitedPicture{item.view, shared.history ? target : -1, shared.bloom});
    g_awaiting.fetch_or(BloomBit(Key(commands)), std::memory_order_release);
  }
}

void DropPendingLocked(Shaders& state, VkCommandBuffer commands, std::uint64_t image) {
  const auto found = state.pending.find(Key(commands));
  if (found == state.pending.end()) return;
  for (PendingPicture& item : found->second) {
    if (item.image != image || item.dropped) continue;
    item.dropped = true;
    SayOnceLocked(state, "shaders: bloom and motion blur skip a frame's picture: Roblox uses it again after its last "
                         "step");
  }
}

void NoteViewsUsed(VkCommandBuffer commands, const VkImageView* views, std::uint32_t count) {
  if (views == nullptr || count == 0) return;
  Shaders& state = State();
  std::lock_guard<std::mutex> lock(state.mutex);
  for (std::uint32_t i = 0; i < count; ++i) {
    const auto view = state.target_views.find(Key(views[i]));
    if (view != state.target_views.end()) DropPendingLocked(state, commands, view->second.image);
  }
}

void NotePassBegun(VkCommandBuffer commands, const VkRenderPassBeginInfo* begin) {
  if (begin == nullptr || (g_pending.load(std::memory_order_relaxed) & BloomBit(Key(commands))) == 0) return;
  for (const VkBaseInStructure* next = static_cast<const VkBaseInStructure*>(begin->pNext); next != nullptr;
       next = next->pNext) {
    if (next->sType != VK_STRUCTURE_TYPE_RENDER_PASS_ATTACHMENT_BEGIN_INFO) continue;
    const auto* given = reinterpret_cast<const VkRenderPassAttachmentBeginInfo*>(next);
    NoteViewsUsed(commands, given->pAttachments, given->attachmentCount);
  }
  Shaders& state = State();
  std::lock_guard<std::mutex> lock(state.mutex);
  const auto frame = state.frames.find(Key(begin->framebuffer));
  if (frame == state.frames.end()) return;
  for (const std::uint64_t view : frame->second) {
    const auto target = state.target_views.find(view);
    if (target != state.target_views.end()) DropPendingLocked(state, commands, target->second.image);
  }
}

void NoteRenderingBegun(VkCommandBuffer commands, const VkRenderingInfo* info) {
  if (info == nullptr || (g_pending.load(std::memory_order_relaxed) & BloomBit(Key(commands))) == 0) return;
  std::vector<VkImageView> views;
  for (std::uint32_t i = 0; info->pColorAttachments != nullptr && i < info->colorAttachmentCount; ++i) {
    views.push_back(info->pColorAttachments[i].imageView);
    views.push_back(info->pColorAttachments[i].resolveImageView);
  }
  NoteViewsUsed(commands, views.data(), static_cast<std::uint32_t>(views.size()));
}

void NoteImageChanged(VkCommandBuffer commands, VkImage image) {
  Shaders& state = State();
  std::lock_guard<std::mutex> lock(state.mutex);
  DropPendingLocked(state, commands, Key(image));
}

void NoteBoundPipeline(VkCommandBuffer commands, VkPipeline pipeline) {
  if ((g_twins.load(std::memory_order_relaxed) & BloomBit(Key(pipeline))) != 0) {
    RecordingFor(commands).armed = pipeline;
  } else if (Recording* known = FindRecording(commands)) {
    known->armed = VK_NULL_HANDLE;
  }
}

bool PlanTwinLocked(Shaders& state, VkDevice device, const VkGraphicsPipelineCreateInfo& info,
                    const VkPipelineShaderStageCreateInfo* stages, TwinPlan* plan) {
  if (!state.look.Joined() || info.pStages == nullptr || stages == nullptr) return false;
  int vertex = -1;
  int fragment = -1;
  for (std::uint32_t s = 0; s < info.stageCount; ++s) {
    if (info.pStages[s].stage == VK_SHADER_STAGE_VERTEX_BIT) vertex = static_cast<int>(s);
    if (info.pStages[s].stage == VK_SHADER_STAGE_FRAGMENT_BIT) fragment = static_cast<int>(s);
  }
  if (vertex < 0 || fragment < 0) return false;
  const auto vertex_module = state.modules.find(Key(info.pStages[vertex].module));
  const auto fragment_module = state.modules.find(Key(info.pStages[fragment].module));
  if (vertex_module == state.modules.end() || fragment_module == state.modules.end() ||
      !IsLastPassShader(fragment_module->second)) {
    return false;
  }
  const std::string label = vertex_module->second + " + " + fragment_module->second;
  PostDevice* post = PostDeviceLocked(state, device);
  if (post == nullptr) return false;
  std::uint32_t set = 0;
  const VkPipelineLayout layout = JoinLayoutLocked(state, device, post, info.layout, &set);
  if (layout == VK_NULL_HANDLE) {
    SayOnceLocked(state, "shaders: bloom and motion blur stay out of " + label +
                             ": its pipeline layout has no room for their pictures");
    return false;
  }
  LastPassJoin join;
  join.set = set;
  join.history = post->shared.history;
  join.bloom = post->shared.bloom;
  LastPassDone done;
  const VkShaderModule edited =
      EditedModuleLocked(state, device, info.pStages[fragment].module,
                         LastPassShapeFor(vertex_module->second, fragment_module->second), join, label, &done);
  if (edited == VK_NULL_HANDLE) return false;
  plan->stages.assign(stages, stages + info.stageCount);
  plan->stages[fragment].module = edited;
  plan->layout = layout;
  plan->set = set;
  plan->label = label;
  plan->shaders = ShaderLookText(state.look, done);
  return true;
}

void MakeTwins(VkDevice device, VkPipelineCache cache, std::uint32_t count, const VkGraphicsPipelineCreateInfo* plain,
               const VkGraphicsPipelineCreateInfo* used, const VkPipeline* pipelines) {
  if (!g_join.load(std::memory_order_relaxed)) return;
  Shaders& state = State();
  std::vector<TwinPlan> plans;
  {
    std::lock_guard<std::mutex> lock(state.mutex);
    for (std::uint32_t i = 0; i < count; ++i) {
      if (pipelines[i] == VK_NULL_HANDLE) continue;
      TwinPlan plan;
      plan.index = i;
      if (PlanTwinLocked(state, device, plain[i], used[i].pStages, &plan)) plans.push_back(std::move(plan));
    }
  }
  for (const TwinPlan& plan : plans) {
    VkGraphicsPipelineCreateInfo info = used[plan.index];
    info.pStages = plan.stages.data();
    info.layout = plan.layout;
    info.flags &= ~static_cast<VkPipelineCreateFlags>(VK_PIPELINE_CREATE_DERIVATIVE_BIT);
    info.basePipelineHandle = VK_NULL_HANDLE;
    info.basePipelineIndex = -1;
    VkPipeline twin = VK_NULL_HANDLE;
    const VkResult result = ELIXIR_VK_HOST(vkCreateGraphicsPipelines)(device, cache, 1, &info, nullptr, &twin);
    std::lock_guard<std::mutex> lock(state.mutex);
    if (result != VK_SUCCESS || twin == VK_NULL_HANDLE) {
      if (twin != VK_NULL_HANDLE) ELIXIR_VK_HOST(vkDestroyPipeline)(device, twin, nullptr);
      SayOnceLocked(state, "shaders: bloom and motion blur stay out of " + plan.label +
                               Format(": the graphics driver refused the pipeline (result %d)",
                                      static_cast<int>(result)));
      continue;
    }
    const std::uint64_t key = Key(pipelines[plan.index]);
    const auto old = state.twins.find(key);
    if (old != state.twins.end()) ELIXIR_VK_HOST(vkDestroyPipeline)(old->second.device, old->second.pipeline, nullptr);
    state.twins[key] = Twin{device, twin, plan.layout, plan.set, plan.label, false};
    g_twins.store(BloomOfKeys(state.twins), std::memory_order_release);
    SayOnceLocked(state, "shaders: " + plan.shaders + " in " + plan.label + ", from the second frame on");
  }
}

struct Replacement {
  std::vector<VkPipelineShaderStageCreateInfo> stages;
  VkSpecializationInfo specialization{};
  VkSpecializationMapEntry entries[2]{};
  std::int32_t values[2]{};
  std::string label;
  VkDescriptorSet pictures = VK_NULL_HANDLE;
  VkShaderStageFlags picture_stages = 0;
  bool sky = false;
  bool undrawn = false;
  bool scene_values = false;
  std::string shaders;
};

std::string PipelineShape(const Shaders& state, const VkGraphicsPipelineCreateInfo& info) {
  std::string shape;
  for (std::uint32_t s = 0; s < info.stageCount; ++s) {
    const auto module = state.modules.find(Key(info.pStages[s].module));
    shape += Stages(info.pStages[s].stage) + "=" + (module == state.modules.end() ? std::string("?") : module->second) +
             " ";
  }
  const auto layout = state.layouts.find(Key(info.layout));
  shape += layout == state.layouts.end() ? std::string("L?") : Format("L%d", layout->second.trace_id);
  if (info.pVertexInputState != nullptr) {
    shape += " in";
    for (std::uint32_t a = 0; a < info.pVertexInputState->vertexAttributeDescriptionCount; ++a) {
      const VkVertexInputAttributeDescription& attribute = info.pVertexInputState->pVertexAttributeDescriptions[a];
      shape += Format(" %u:f%d@%u", attribute.location, static_cast<int>(attribute.format), attribute.offset);
    }
  }
  if (info.pColorBlendState != nullptr && info.pColorBlendState->attachmentCount != 0) {
    const VkPipelineColorBlendAttachmentState& blend = info.pColorBlendState->pAttachments[0];
    shape += Format(" blend%u(%d,%d;%d,%d) x%u", blend.blendEnable, static_cast<int>(blend.srcColorBlendFactor),
                    static_cast<int>(blend.dstColorBlendFactor), static_cast<int>(blend.srcAlphaBlendFactor),
                    static_cast<int>(blend.dstAlphaBlendFactor), info.pColorBlendState->attachmentCount);
  }
  if (info.pDepthStencilState != nullptr) {
    shape += Format(" depth t%u w%u c%d", info.pDepthStencilState->depthTestEnable,
                    info.pDepthStencilState->depthWriteEnable, static_cast<int>(info.pDepthStencilState->depthCompareOp));
  }
  return shape;
}

std::string PipelineNames(const Shaders& state, const VkGraphicsPipelineCreateInfo& info) {
  std::string names;
  for (std::uint32_t s = 0; s < info.stageCount; ++s) {
    const auto module = state.modules.find(Key(info.pStages[s].module));
    if (!names.empty()) names += "+";
    names += module == state.modules.end() ? std::string("?") : module->second;
  }
  return names;
}

std::unique_ptr<Replacement> PlanReplacementLocked(Shaders& state, VkDevice device,
                                                   const VkGraphicsPipelineCreateInfo& info) {
  if (info.pStages == nullptr) return nullptr;
  int vertex = -1;
  int fragment = -1;
  for (std::uint32_t s = 0; s < info.stageCount; ++s) {
    if (info.pStages[s].stage == VK_SHADER_STAGE_VERTEX_BIT) vertex = static_cast<int>(s);
    if (info.pStages[s].stage == VK_SHADER_STAGE_FRAGMENT_BIT) fragment = static_cast<int>(s);
  }
  if (vertex < 0 || fragment < 0) return nullptr;
  const auto vertex_module = state.modules.find(Key(info.pStages[vertex].module));
  const auto fragment_module = state.modules.find(Key(info.pStages[fragment].module));
  if (vertex_module == state.modules.end() || fragment_module == state.modules.end()) return nullptr;
  const std::string& vertex_name = vertex_module->second;
  const std::string& fragment_name = fragment_module->second;

  if (state.look.Plain() && IsLastPassShader(fragment_name)) {
    const std::string label = vertex_name + " + " + fragment_name;
    LastPassDone done;
    const VkShaderModule edited =
        EditedModuleLocked(state, device, info.pStages[fragment].module, LastPassShapeFor(vertex_name, fragment_name),
                           LastPassJoin(), label, &done);
    if (edited == VK_NULL_HANDLE) return nullptr;
    auto replacement = std::make_unique<Replacement>();
    replacement->label = label;
    replacement->shaders = ShaderLookText(state.look, done);
    replacement->stages.assign(info.pStages, info.pStages + info.stageCount);
    replacement->stages[fragment].module = edited;
    return replacement;
  }

  if (state.hide_interface && fragment_name.rfind("UI", 0) == 0 &&
      (!state.keep_interface_boxes || fragment_name == "UIFS")) {
    const VkShaderModule clear = OwnModuleLocked(state, device, "test_clear");
    if (clear == VK_NULL_HANDLE) return nullptr;
    auto replacement = std::make_unique<Replacement>();
    replacement->stages.assign(info.pStages, info.pStages + info.stageCount);
    replacement->stages[fragment].module = clear;
    replacement->stages[fragment].pName = "main";
    replacement->stages[fragment].pSpecializationInfo = nullptr;
    return replacement;
  }

  const bool classic_bodies = vertex_name == "StarsVS" && fragment_name == "StarsFS";
  const bool atmosphere_bodies = (vertex_name == "AdvSunVS" && fragment_name == "AdvSunFS") ||
                                 (vertex_name == "AdvStarsVS" && fragment_name == "AdvStarsFS");
  if (classic_bodies || atmosphere_bodies) {
    if (state.sky.empty() || !SkyUsesMaps(state.sky)) return nullptr;
    const std::string& family_changed = atmosphere_bodies ? state.atmosphere_changed : state.classic_changed;
    const auto known = state.devices.find(Key(device));
    if (!family_changed.empty() || known == state.devices.end() || !known->second.refused.empty()) return nullptr;
    const VkShaderModule nothing = OwnModuleLocked(state, device, "nothing");
    if (nothing == VK_NULL_HANDLE) return nullptr;
    auto replacement = std::make_unique<Replacement>();
    replacement->undrawn = true;
    replacement->label = vertex_name + " + " + fragment_name;
    replacement->stages.assign(info.pStages, info.pStages + info.stageCount);
    replacement->stages[fragment].module = nothing;
    replacement->stages[fragment].pName = "main";
    replacement->stages[fragment].pSpecializationInfo = nullptr;
    return replacement;
  }

  SkyPlan plan;
  if (state.sky.empty() || !PlanSkyPipeline(state.sky, vertex_name, fragment_name, true, &plan)) return nullptr;
  const VkPipelineDepthStencilStateCreateInfo* depth = info.pDepthStencilState;
  const bool depth_test = depth != nullptr && depth->sType == VK_STRUCTURE_TYPE_PIPELINE_DEPTH_STENCIL_STATE_CREATE_INFO &&
                          depth->depthTestEnable != VK_FALSE;
  PlanSkyPipeline(state.sky, vertex_name, fragment_name, depth_test, &plan);
  const std::string pair = vertex_name + " + " + fragment_name;
  std::string why;
  const std::string& changed = plan.family == SkyFamily::kClassic ? state.classic_changed : state.atmosphere_changed;
  const auto layout = state.layouts.find(Key(info.layout));
  VkDescriptorSet pictures = VK_NULL_HANDLE;
  VkShaderStageFlags picture_stages = 0;
  if (!changed.empty()) {
    why = "this version of Roblox has other sky shaders than Elixir knows (" + changed + ")";
  } else if (layout == state.layouts.end() || layout->second.shapes.size() < 2) {
    why = "its pipeline layout is not one Elixir has seen";
  } else if (!layout->second.clock) {
    why = "its pipeline layout has no room for the clock";
  } else if (!layout->second.shapes[0].known || !layout->second.shapes[1].known) {
    why = "its descriptor layouts are not ones Elixir has seen";
  } else {
    std::vector<std::uint32_t> locations;
    if (info.pVertexInputState != nullptr) {
      for (std::uint32_t a = 0; a < info.pVertexInputState->vertexAttributeDescriptionCount; ++a) {
        locations.push_back(info.pVertexInputState->pVertexAttributeDescriptions[a].location);
      }
    }
    const SetShape& textures = layout->second.shapes[1];
    if (SkyPlanFits(plan, layout->second.shapes[0].bindings, textures.bindings, locations, &why) && plan.maps) {
      const auto known = state.devices.find(Key(device));
      if (!textures.one_picture) {
        why = "the sky's picture is not bound on its own";
      } else if (known == state.devices.end()) {
        why = "its graphics device is not one Elixir has seen";
      } else if (!MakeMapsLocked(state, device, &known->second)) {
        why = known->second.refused;
      } else {
        picture_stages = textures.picture_stages;
        pictures = OwnSetLocked(device, &known->second, picture_stages);
        if (pictures == VK_NULL_HANDLE) why = "the graphics driver did not make a set for the sky's pictures";
      }
    }
  }
  if (!why.empty()) {
    SayOnceLocked(state, "sky: " + pair + " keeps Roblox's own shaders: " + why);
    return nullptr;
  }
  bool blended = false;
  VkBlendFactor source = VK_BLEND_FACTOR_ONE;
  VkBlendFactor destination = VK_BLEND_FACTOR_ZERO;
  VkBlendOp operation = VK_BLEND_OP_ADD;
  if (info.pColorBlendState != nullptr && info.pColorBlendState->attachmentCount != 0 &&
      info.pColorBlendState->pAttachments != nullptr) {
    const VkPipelineColorBlendAttachmentState& blend = info.pColorBlendState->pAttachments[0];
    blended = blend.blendEnable != VK_FALSE;
    source = blend.srcColorBlendFactor;
    destination = blend.dstColorBlendFactor;
    operation = blend.colorBlendOp;
  }
  if (SkyPaintFor(plan, blended, source, destination, operation) == SkyPaint::kNothing) {
    const VkShaderModule nothing = OwnModuleLocked(state, device, "nothing");
    if (nothing == VK_NULL_HANDLE) {
      SayOnceLocked(state, "sky: " + pair + " keeps Roblox's own shaders: the graphics driver did not take nothing");
      return nullptr;
    }
    auto replacement = std::make_unique<Replacement>();
    replacement->undrawn = true;
    replacement->label = pair + Format(" (blend %d,%d)", static_cast<int>(source), static_cast<int>(destination));
    replacement->stages.assign(info.pStages, info.pStages + info.stageCount);
    replacement->stages[fragment].module = nothing;
    replacement->stages[fragment].pName = "main";
    replacement->stages[fragment].pSpecializationInfo = nullptr;
    return replacement;
  }
  const VkShaderModule vertex_own = OwnModuleLocked(state, device, plan.vertex);
  const VkShaderModule fragment_own = OwnModuleLocked(state, device, plan.fragment);
  if (vertex_own == VK_NULL_HANDLE || fragment_own == VK_NULL_HANDLE) {
    SayOnceLocked(state, "sky: " + pair + " keeps Roblox's own shaders: the graphics driver did not take " + plan.fragment);
    return nullptr;
  }
  auto replacement = std::make_unique<Replacement>();
  replacement->sky = true;
  replacement->label = pair + " as " + plan.fragment;
  replacement->pictures = pictures;
  replacement->picture_stages = picture_stages;
  replacement->scene_values = plan.globals;
  replacement->stages.assign(info.pStages, info.pStages + info.stageCount);
  replacement->values[0] = plan.rgbe ? 1 : 0;
  replacement->values[1] = plan.family == SkyFamily::kClassic ? (plan.vertex_colour ? 1 : 0) : (plan.linear ? 1 : 0);
  replacement->entries[0] = VkSpecializationMapEntry{0, 0, sizeof(std::int32_t)};
  replacement->entries[1] =
      VkSpecializationMapEntry{plan.family == SkyFamily::kClassic ? 1u : 2u, sizeof(std::int32_t), sizeof(std::int32_t)};
  replacement->specialization.mapEntryCount = 2;
  replacement->specialization.pMapEntries = replacement->entries;
  replacement->specialization.dataSize = sizeof(replacement->values);
  replacement->specialization.pData = replacement->values;
  replacement->stages[vertex].module = vertex_own;
  replacement->stages[vertex].pName = "main";
  replacement->stages[vertex].pSpecializationInfo = nullptr;
  replacement->stages[fragment].module = fragment_own;
  replacement->stages[fragment].pName = "main";
  replacement->stages[fragment].pSpecializationInfo = &replacement->specialization;
  return replacement;
}

VkDescriptorSet PicturesFor(VkCommandBuffer commands, VkPipelineLayout layout) {
  Shaders& state = State();
  std::lock_guard<std::mutex> lock(state.mutex);
  const auto tenure = state.tenures.find(Key(commands));
  if (tenure == state.tenures.end()) return VK_NULL_HANDLE;
  bool fits = layout == tenure->second.layout;
  if (!fits) {
    const auto known = state.layouts.find(Key(layout));
    fits = known != state.layouts.end() && known->second.shapes.size() >= 2 && known->second.shapes[1].one_picture &&
           known->second.shapes[1].picture_stages == tenure->second.picture_stages;
  }
  if (!fits) {
    SayOnceLocked(state, "sky: a set bound through another layout was left where the sky's pictures go");
    return VK_NULL_HANDLE;
  }
  SayOnceLocked(state, "sky: Roblox's sky picture gives way to Elixir's pictures as it is bound");
  return tenure->second.pictures;
}

void NameSetBufferLocked(Shaders& state, VkDescriptorSet set, const VkDescriptorBufferInfo& info) {
  const std::uint64_t key = Key(set);
  if (state.set_buffers.size() >= kMostSetBuffers && state.set_buffers.count(key) == 0) return;
  state.set_buffers[key] = SetBuffer{info.buffer, info.offset, info.range};
}

void RememberTemplate(VkDescriptorUpdateTemplate made, const VkDescriptorUpdateTemplateCreateInfo* info) {
  const bool fog = g_fog_wanted.load(std::memory_order_relaxed);
  const bool join = g_join.load(std::memory_order_relaxed);
  if ((!fog && !join) || info == nullptr || made == VK_NULL_HANDLE ||
      info->templateType != VK_DESCRIPTOR_UPDATE_TEMPLATE_TYPE_DESCRIPTOR_SET || info->pDescriptorUpdateEntries == nullptr) {
    return;
  }
  for (std::uint32_t i = 0; i < info->descriptorUpdateEntryCount; ++i) {
    const VkDescriptorUpdateTemplateEntry& entry = info->pDescriptorUpdateEntries[i];
    if (entry.dstBinding != 0 || entry.dstArrayElement != 0 || entry.descriptorCount == 0) continue;
    Shaders& state = State();
    std::lock_guard<std::mutex> lock(state.mutex);
    if (fog && IsUniformBuffer(entry.descriptorType)) {
      state.templates[Key(made)] = TemplateFirst{entry.offset};
      RebuildTemplatesLocked(state);
    } else if (join && entry.descriptorType == VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER) {
      NamePictureTemplateLocked(Key(made), entry.offset);
    }
    return;
  }
}

void ForgetTemplate(VkDescriptorUpdateTemplate gone) {
  if (g_join.load(std::memory_order_relaxed) && PictureTemplateOffset(Key(gone)) != kNoOffset) {
    Shaders& state = State();
    std::lock_guard<std::mutex> lock(state.mutex);
    NamePictureTemplateLocked(Key(gone), kNoOffset);
  }
  if ((g_templates.load(std::memory_order_relaxed) & BloomBit(Key(gone))) == 0) return;
  Shaders& state = State();
  std::lock_guard<std::mutex> lock(state.mutex);
  if (state.templates.erase(Key(gone)) != 0) RebuildTemplatesLocked(state);
}

void RememberTemplateUpdate(VkDescriptorSet set, VkDescriptorUpdateTemplate with, const void* data) {
  if (data != nullptr && g_join.load(std::memory_order_relaxed)) {
    const std::uint64_t offset = PictureTemplateOffset(Key(with));
    if (offset != kNoOffset) {
      VkDescriptorImageInfo info{};
      std::memcpy(&info, static_cast<const unsigned char*>(data) + offset, sizeof(info));
      if (ViewMayBeTarget(Key(info.imageView))) {
        Shaders& state = State();
        std::lock_guard<std::mutex> lock(state.mutex);
        NameSetPictureLocked(state, set, info);
      }
    }
  }
  if (!g_fog_wanted.load(std::memory_order_relaxed)) return;
  const bool trace = g_trace.load(std::memory_order_relaxed);
  if (trace) g_template_updates.fetch_add(1, std::memory_order_relaxed);
  if (data == nullptr || (g_templates.load(std::memory_order_relaxed) & BloomBit(Key(with))) == 0) return;
  Shaders& state = State();
  std::lock_guard<std::mutex> lock(state.mutex);
  const auto known = state.templates.find(Key(with));
  if (known == state.templates.end()) return;
  if (trace) g_template_names.fetch_add(1, std::memory_order_relaxed);
  VkDescriptorBufferInfo info{};
  std::memcpy(&info, static_cast<const unsigned char*>(data) + known->second.offset, sizeof(info));
  NameSetBufferLocked(state, set, info);
}

void MatchFog(VkCommandBuffer commands, VkPipelineLayout layout, VkDescriptorSet set, std::uint32_t dynamic_offset) {
  Shaders& state = State();
  std::lock_guard<std::mutex> lock(state.mutex);
  const auto tenure = state.tenures.find(Key(commands));
  if (tenure == state.tenures.end() || !tenure->second.scene_values || layout != tenure->second.layout) return;
  const auto named = state.set_buffers.find(Key(set));
  if (named == state.set_buffers.end()) {
    SayOnceLocked(state, "sky: plain fog keeps the game's colour: the set that names the scene's values was not seen");
    return;
  }
  const auto placed = state.buffer_places.find(Key(named->second.buffer));
  if (placed == state.buffer_places.end()) {
    SayOnceLocked(state, "sky: plain fog keeps the game's colour: the buffer of the scene's values was not seen");
    return;
  }
  const auto mapped = state.memory_maps.find(Key(placed->second.memory));
  if (mapped == state.memory_maps.end() || mapped->second.data == nullptr) {
    SayOnceLocked(state, "sky: plain fog keeps the game's colour: the scene's values are not kept in mapped memory");
    return;
  }
  const VkDeviceSize in_buffer = named->second.offset + dynamic_offset;
  const VkDeviceSize in_memory = placed->second.offset + in_buffer;
  const bool range_fits = named->second.range == VK_WHOLE_SIZE || named->second.range >= kSceneBytes;
  const bool map_fits = in_memory >= mapped->second.offset &&
                        (mapped->second.size == VK_WHOLE_SIZE ||
                         in_memory - mapped->second.offset + kSceneBytes <= mapped->second.size);
  if (!range_fits || !map_fits) {
    SayOnceLocked(state, "sky: plain fog keeps the game's colour: the scene's values lie outside what is mapped");
    return;
  }
  unsigned char* block = mapped->second.data + (in_memory - mapped->second.offset);
  float plain = 0.0f;
  float exposure = 0.0f;
  float own[3] = {0.0f, 0.0f, 0.0f};
  std::memcpy(&plain, block + kFogParamsEnd, sizeof(plain));
  std::memcpy(&exposure, block + kExposure, sizeof(exposure));
  std::memcpy(own, block + kFogColour, sizeof(own));
  if (!(plain != 0.0f)) {
    SayOnceLocked(state, "sky: this game's haze takes its colour from the sky's own picture");
    return;
  }
  if (!std::isfinite(exposure) || exposure < 0.001f || exposure > 1000.0f) return;
  float wanted[3];
  for (int i = 0; i < 3; ++i) wanted[i] = SkyFogValue(state.fog[i], exposure);
  if (std::memcmp(own, wanted, sizeof(wanted)) == 0) return;
  std::memcpy(block + kFogColour, wanted, sizeof(wanted));
  SayOnceLocked(state, Format("sky: plain fog takes the sky's colour; how far it lets one see is the game's (its own "
                              "colour was %.3f %.3f %.3f, exposure %.2f)",
                              own[0], own[1], own[2], exposure));
}

}

std::vector<std::string> SkyShaderNames() {
  std::vector<std::string> names;
  for (const DataEntry& entry : Data().entries) names.push_back(entry.name);
  return names;
}

SkyShaderCode FindSkyShader(std::string_view name) {
  const ShaderData& data = Data();
  for (const DataEntry& entry : data.entries) {
    if (entry.name == name) return SkyShaderCode{data.words.data() + entry.offset / 4, entry.size, entry.maps};
  }
  return {};
}

std::vector<std::string> SkyNames() {
  constexpr std::string_view suffix = ".classic_globals";
  std::vector<std::string> names;
  for (const DataEntry& entry : Data().entries) {
    if (entry.name.size() > suffix.size() &&
        std::string_view(entry.name).substr(entry.name.size() - suffix.size()) == suffix) {
      names.push_back(entry.name.substr(0, entry.name.size() - suffix.size()));
    }
  }
  return names;
}

bool IsSkyName(std::string_view name) {
  const std::vector<std::string> names = SkyNames();
  return std::find(names.begin(), names.end(), name) != names.end();
}

bool SkyUsesMaps(std::string_view name) { return FindSkyShader(std::string(name) + ".classic_globals").maps; }

bool SkyFogColour(std::string_view sky, float shown[3]) {
  struct Fog {
    std::string_view sky;
    float shown[3];
  };
  static constexpr Fog kFog[] = {
      {"clear", {0.81f, 0.88f, 0.91f}},  {"clouds", {0.84f, 0.88f, 0.89f}}, {"sunset", {0.75f, 0.60f, 0.37f}},
      {"rain", {0.45f, 0.49f, 0.55f}},   {"storm", {0.24f, 0.28f, 0.33f}},  {"snow", {0.79f, 0.81f, 0.84f}},
      {"aurora", {0.15f, 0.20f, 0.25f}}, {"stars", {0.15f, 0.18f, 0.25f}},  {"galaxy", {0.16f, 0.21f, 0.23f}},
      {"dusk", {0.64f, 0.48f, 0.47f}},   {"bloodmoon", {0.15f, 0.18f, 0.25f}}, {"lanterns", {0.20f, 0.20f, 0.25f}},
  };
  for (const Fog& fog : kFog) {
    if (fog.sky != sky) continue;
    std::copy(std::begin(fog.shown), std::end(fog.shown), shown);
    return true;
  }
  return false;
}

float SkyFogValue(float shown, float exposure) {
  const double y = std::clamp(static_cast<double>(shown), 0.0, 0.990);
  const double a = 1.0 - y;
  const double b = 1.29738 - 1.23941 * y;
  const double c = 0.39093 * y;
  const double x = (2.0 * c) / (b + std::sqrt(b * b + 4.0 * a * c));
  return static_cast<float>((x * 0.25) / std::max(static_cast<double>(exposure), 0.001));
}

bool PlanSkyPipeline(std::string_view sky, std::string_view vertex_shader, std::string_view fragment_shader,
                     bool depth_test, SkyPlan* plan) {
  *plan = SkyPlan{};
  if (sky.empty()) return false;
  std::string kind;
  if (vertex_shader == kClassicVertex && OneOf(fragment_shader, kClassicFragments)) {
    plan->family = SkyFamily::kClassic;
    plan->vertex = "classic_vertex";
    plan->globals = !Contains(fragment_shader, "Linear");
    plan->reflection = !depth_test;
    plan->vertex_colour = plan->globals || Contains(fragment_shader, "VColor");
    kind = plan->globals ? "classic_globals" : "classic_plain";
  } else if (vertex_shader == kAtmosphereVertex && OneOf(fragment_shader, kAtmosphereFragments)) {
    plan->family = SkyFamily::kAtmosphere;
    plan->vertex = "adv_vertex";
    plan->globals = true;
    plan->params_in_fragment = true;
    plan->reflection = !depth_test || Contains(fragment_shader, "Env");
    plan->linear = Contains(fragment_shader, "Linear");
    kind = "adv";
  } else {
    return false;
  }
  plan->rgbe = Contains(fragment_shader, "RGBE");
  plan->fragment = std::string(sky) + "." + kind + (plan->reflection ? "_env" : "");
  plan->maps = FindSkyShader(plan->fragment).maps;
  return true;
}

bool SkyPlanFits(const SkyPlan& plan, const std::vector<SkyBinding>& buffers, const std::vector<SkyBinding>& textures,
                 const std::vector<std::uint32_t>& vertex_locations, std::string* why) {
  why->clear();
  const SkyBinding* params = FindBinding(buffers, 1);
  const SkyBinding* globals = FindBinding(buffers, 0);
  const SkyBinding* texture = FindBinding(textures, 0);
  const auto has_location = [&vertex_locations](std::uint32_t location) {
    return std::find(vertex_locations.begin(), vertex_locations.end(), location) != vertex_locations.end();
  };
  if (plan.family == SkyFamily::kNone) {
    *why = "it is not a sky";
  } else if (params == nullptr || !IsUniformBuffer(params->type) || (params->stages & VK_SHADER_STAGE_VERTEX_BIT) == 0) {
    *why = "the vertex shader is not given the sky's values";
  } else if (plan.params_in_fragment && (params->stages & VK_SHADER_STAGE_FRAGMENT_BIT) == 0) {
    *why = "the pixel shader is not given the sky's values";
  } else if (plan.globals && (globals == nullptr || !IsUniformBuffer(globals->type) ||
                              (globals->stages & VK_SHADER_STAGE_FRAGMENT_BIT) == 0)) {
    *why = "the pixel shader is not given the scene's values";
  } else if (texture == nullptr || texture->type != VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER ||
             (texture->stages & VK_SHADER_STAGE_FRAGMENT_BIT) == 0) {
    *why = "the pixel shader is not given the sky's picture";
  } else if (!has_location(0) || !has_location(4) || (plan.family == SkyFamily::kClassic && !has_location(2))) {
    *why = "the sky's vertices are laid out differently";
  }
  return why->empty();
}

SkyPaint SkyPaintFor(const SkyPlan& plan, bool blended, VkBlendFactor source, VkBlendFactor destination,
                     VkBlendOp operation) {
  if (!plan.maps || !blended) return SkyPaint::kSky;
  const bool covers = operation == VK_BLEND_OP_ADD &&
                      (source == VK_BLEND_FACTOR_ONE || source == VK_BLEND_FACTOR_SRC_ALPHA) &&
                      (destination == VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA || destination == VK_BLEND_FACTOR_ZERO);
  return covers ? SkyPaint::kSky : SkyPaint::kNothing;
}

bool SkyShaderIsKnown(std::string_view name, const ShaderInterface& shader, std::string* why) {
  why->clear();
  const bool classic_vertex = name == kClassicVertex;
  const bool atmosphere_vertex = name == kAtmosphereVertex;
  const bool classic_fragment = OneOf(name, kClassicFragments);
  const bool atmosphere_fragment = OneOf(name, kAtmosphereFragments);
  if (!classic_vertex && !atmosphere_vertex && !classic_fragment && !atmosphere_fragment) {
    *why = "not a sky shader";
    return false;
  }
  const bool atmosphere = atmosphere_vertex || atmosphere_fragment;
  const bool vertex = classic_vertex || atmosphere_vertex;
  const std::vector<ShaderVarying> between =
      atmosphere ? std::vector<ShaderVarying>{{0, 3}, {1, 2}, {2, 4}} : std::vector<ShaderVarying>{{0, 2}, {1, 4}};
  const std::vector<ShaderVarying> attributes =
      atmosphere ? std::vector<ShaderVarying>{{0, 3}, {4, 2}, {5, 4}} : std::vector<ShaderVarying>{{0, 4}, {2, 4}, {4, 2}};
  const std::vector<std::uint32_t> params_offsets =
      atmosphere ? std::vector<std::uint32_t>(std::begin(kAtmosphereParams), std::end(kAtmosphereParams))
                 : std::vector<std::uint32_t>(std::begin(kClassicParams), std::end(kClassicParams));
  const ShaderBlock* globals = FindShaderBlock(shader, 0, 0);
  const ShaderBlock* params = FindShaderBlock(shader, 0, 1);
  const bool wants_params = vertex || atmosphere_fragment;
  const bool wants_globals = atmosphere_fragment || (classic_fragment && !Contains(name, "Linear"));
  const auto globals_known = [globals] {
    return globals != nullptr && globals->offsets.size() >= std::size(kGlobalsOffsets) &&
           std::equal(std::begin(kGlobalsOffsets), std::end(kGlobalsOffsets), globals->offsets.begin());
  };
  if (vertex && shader.inputs != attributes) {
    *why = "its vertices are laid out differently";
  } else if (vertex && shader.outputs != between) {
    *why = "it hands other values to the pixel shader";
  } else if (!vertex && shader.inputs != between) {
    *why = "it takes other values from the vertex shader";
  } else if (!vertex && shader.outputs != std::vector<ShaderVarying>{{0, 4}}) {
    *why = "it writes something other than one colour";
  } else if (wants_params && (params == nullptr || params->offsets != params_offsets)) {
    *why = "the sky's values are laid out differently";
  } else if (!wants_params && params != nullptr) {
    *why = "it reads the sky's values";
  } else if (wants_globals && !globals_known()) {
    *why = "the scene's values are laid out differently";
  } else if (!wants_globals && globals != nullptr) {
    *why = "it reads the scene's values";
  } else if (!vertex && shader.textures != std::vector<ShaderTexture>{{1, 0}}) {
    *why = "it reads other pictures";
  } else if (vertex && !shader.textures.empty()) {
    *why = "it reads pictures";
  }
  return why->empty();
}

SkyClock SkyClockAt(double seconds) {
  const double wrapped = std::fmod(std::max(seconds, 0.0), kClockWrapSeconds);
  SkyClock clock;
  clock.turn = static_cast<float>(0.5 - 0.5 * std::cos(kTau * wrapped / kTurnSeconds));
  clock.pace = static_cast<float>(wrapped * kPacePerSecond);
  clock.seconds = static_cast<float>(wrapped);
  return clock;
}

void ConfigureSkyShaders(const SkyOptions& options) {
  Shaders& state = State();
  std::lock_guard<std::mutex> lock(state.mutex);
  state.trace = options.trace_pipelines;
  state.hide_interface = options.hide_interface;
  state.keep_interface_boxes = options.keep_interface_boxes;
  state.look = options.look;
  state.clock_rate = options.clock_rate > 0.0 ? options.clock_rate : 1.0;
  state.last_pass_code.clear();
  state.edited.clear();
  state.pipeline_labels.clear();
  state.bound.clear();
  state.bind_orders.clear();
  state.sky.clear();
  state.names.clear();
  state.classic_changed.clear();
  state.atmosphere_changed.clear();
  state.start = std::chrono::steady_clock::now();
  state.maps = std::shared_future<std::shared_ptr<const SkyMaps>>();
  state.map_size = options.map_size != 0 ? options.map_size : kSkyMapSize;
  if (!options.sky.empty()) {
    if (IsSkyName(options.sky)) {
      state.sky = options.sky;
    } else {
      Log("sky: \"%.40s\" is not a sky Elixir has; Roblox's own sky stays", options.sky.c_str());
    }
  }
  const bool wanted = state.trace || state.hide_interface || !state.sky.empty() || state.look.Any();
  if (wanted) {
    std::string bytes;
    std::vector<ShaderPackEntry> entries;
    if (!options.shader_pack.empty() && ReadWholeFile(options.shader_pack, kLargestShaderPack, &bytes) &&
        ReadShaderPack(bytes, &entries)) {
      bool classic_vertex = false;
      bool atmosphere_vertex = false;
      for (const ShaderPackEntry& entry : entries) {
        const CodeKey key{HashShaderCode(bytes.data() + entry.offset, entry.size), entry.size};
        if (!state.names.emplace(key, entry.name).second) continue;
        const bool classic = entry.name == kClassicVertex || OneOf(entry.name, kClassicFragments);
        const bool atmosphere = entry.name == kAtmosphereVertex || OneOf(entry.name, kAtmosphereFragments);
        if (!classic && !atmosphere) continue;
        classic_vertex = classic_vertex || entry.name == kClassicVertex;
        atmosphere_vertex = atmosphere_vertex || entry.name == kAtmosphereVertex;
        std::vector<std::uint32_t> words(entry.size / 4);
        std::memcpy(words.data(), bytes.data() + entry.offset, words.size() * 4);
        ShaderInterface shader;
        std::string why;
        if (!ReadShaderInterface(words.data(), words.size(), &shader)) why = "it cannot be read";
        if (why.empty()) SkyShaderIsKnown(entry.name, shader, &why);
        std::string& changed = classic ? state.classic_changed : state.atmosphere_changed;
        if (!why.empty() && changed.empty()) changed = entry.name + ": " + why;
      }
      if (!classic_vertex && state.classic_changed.empty()) state.classic_changed = "SkyVS is missing";
      if (!atmosphere_vertex && state.atmosphere_changed.empty()) state.atmosphere_changed = "AdvSkyVS is missing";
    }
    if (state.names.empty()) {
      Log("sky: Roblox's shader pack could not be read, so its shaders cannot be told apart; nothing is changed");
      state.sky.clear();
      state.hide_interface = false;
      state.look = ShaderLook();
    } else if (!state.sky.empty()) {
      Log("sky: %s is chosen; Roblox's sky shaders are replaced when it builds its sky pipelines (%zu shaders known)",
          state.sky.c_str(), state.names.size());
      if (!state.classic_changed.empty()) {
        Log("sky: skies without an Atmosphere keep Roblox's own: %s", state.classic_changed.c_str());
      }
      if (!state.atmosphere_changed.empty()) {
        Log("sky: skies with an Atmosphere keep Roblox's own: %s", state.atmosphere_changed.c_str());
      }
    }
    if (state.hide_interface) {
      Log(state.keep_interface_boxes ? "sky: test switch: of Roblox's interface only the boxes are drawn"
                                     : "sky: test switch: Roblox's interface is not drawn");
    }
    if (state.look.Any()) {
      LastPassDone all;
      all.sharpen = all.colour = all.vignette = all.bloom = all.motion_blur = true;
      Log("shaders: %s; they go into the step Roblox finishes the game's picture with, before its interface is drawn",
          ShaderLookText(state.look, all).c_str());
    }
  }
  state.set_buffers.clear();
  state.buffer_places.clear();
  state.memory_maps.clear();
  state.templates.clear();
  RebuildTemplatesLocked(state);
  const bool fog = !state.sky.empty() && SkyUsesMaps(state.sky) && SkyFogColour(state.sky, state.fog);
  g_fog_wanted.store(fog, std::memory_order_release);
  if (!state.sky.empty() && SkyUsesMaps(state.sky)) {
    const std::uint32_t size = state.map_size;
    state.maps = std::async(std::launch::async, [size] {
                   return std::make_shared<const SkyMaps>(GenerateSkyMaps(size));
                 }).share();
  }
  g_trace.store(state.trace, std::memory_order_release);
  g_join.store(state.look.Joined(), std::memory_order_release);
  g_clock_wanted.store(!state.sky.empty(), std::memory_order_release);
  g_active.store(state.trace || state.hide_interface || !state.sky.empty() || state.look.Any(),
                 std::memory_order_release);
}

void RememberSkyDevice(VkDevice device, VkPhysicalDevice physical_device,
                       const VkPhysicalDeviceMemoryProperties& memory) {
  if (!g_active.load(std::memory_order_acquire) || device == VK_NULL_HANDLE) return;
  Shaders& state = State();
  std::lock_guard<std::mutex> lock(state.mutex);
  DeviceInfo info;
  info.physical = physical_device;
  info.memory = memory;
  state.devices[Key(device)] = std::move(info);
}

void ForgetSkyDevice(VkDevice device) {
  if (!g_active.load(std::memory_order_acquire)) return;
  Shaders& state = State();
  std::vector<VkShaderModule> modules;
  {
    std::lock_guard<std::mutex> lock(state.mutex);
    for (auto it = state.own_modules.begin(); it != state.own_modules.end();) {
      if (it->first.first == Key(device)) {
        if (it->second != VK_NULL_HANDLE) modules.push_back(it->second);
        it = state.own_modules.erase(it);
      } else {
        ++it;
      }
    }
    state.sky_pipelines.clear();
    RebuildBloomLocked(state);
    state.pipeline_labels.clear();
    state.bound.clear();
    const PostVk host = HostPost();
    for (auto& twin : state.twins) {
      if (twin.second.device == device) ELIXIR_VK_HOST(vkDestroyPipeline)(device, twin.second.pipeline, nullptr);
    }
    state.twins.clear();
    g_twins.store(0, std::memory_order_release);
    for (auto& joined : state.joined) FreePostPictures(host, joined.second.device, &joined.second.pictures);
    state.joined.clear();
    const auto post = state.post.find(Key(device));
    if (post != state.post.end()) {
      for (const VkPipelineLayout layout : post->second.layouts) {
        ELIXIR_VK_HOST(vkDestroyPipelineLayout)(device, layout, nullptr);
      }
      FreePostShared(host, &post->second.shared);
      state.post.erase(post);
    }
    state.join_layouts.clear();
    state.target_images.clear();
    state.target_views.clear();
    RebuildViewBitsLocked(state);
    state.set_pictures.clear();
    state.frames.clear();
    state.pending.clear();
    state.awaiting.clear();
    state.secondary.clear();
    g_pending.store(0, std::memory_order_release);
    g_awaiting.store(0, std::memory_order_release);
    g_secondary.store(0, std::memory_order_release);
    for (TemplateSlot& slot : g_picture_templates) {
      slot.key.store(0, std::memory_order_release);
      slot.offset.store(kNoOffset, std::memory_order_release);
    }
    if (state.trace) {
      Log("trace: %llu sets filled from templates, %llu of them named a buffer first (%zu sets, %zu templates kept)",
          static_cast<unsigned long long>(g_template_updates.exchange(0)),
          static_cast<unsigned long long>(g_template_names.exchange(0)), state.set_buffers.size(),
          state.templates.size());
    }
    state.tenures.clear();
    RebuildTenuresLocked(state);
    state.set_buffers.clear();
    state.buffer_places.clear();
    state.memory_maps.clear();
    state.templates.clear();
    RebuildTemplatesLocked(state);
    for (auto it = state.queues.begin(); it != state.queues.end();) {
      it = it->second.device == device ? state.queues.erase(it) : std::next(it);
    }
    const auto known = state.devices.find(Key(device));
    if (known != state.devices.end()) {
      ReleaseMapsLocked(device, &known->second);
      state.devices.erase(known);
    }
    NoteUploadsLocked(state);
  }
  for (const VkShaderModule module : modules) ELIXIR_VK_HOST(vkDestroyShaderModule)(device, module, nullptr);
}

namespace {

void TraceBoundPipeline(VkCommandBuffer commands, VkPipeline pipeline) {
  Shaders& state = State();
  std::lock_guard<std::mutex> lock(state.mutex);
  std::vector<std::uint64_t>& order = state.bound[Key(commands)];
  if (order.size() < 512) order.push_back(Key(pipeline));
}

void TraceBindOrder(VkCommandBuffer commands) {
  Shaders& state = State();
  std::lock_guard<std::mutex> lock(state.mutex);
  const auto recorded = state.bound.find(Key(commands));
  if (recorded == state.bound.end()) return;
  std::string order;
  std::string last;
  int repeats = 0;
  const auto flush = [&order, &last, &repeats] {
    if (last.empty()) return;
    if (!order.empty()) order += " > ";
    order += last;
    if (repeats > 1) order += Format(" x%d", repeats);
  };
  for (const std::uint64_t pipeline : recorded->second) {
    const auto label = state.pipeline_labels.find(pipeline);
    const std::string name = label == state.pipeline_labels.end() ? std::string("?") : label->second;
    if (name == last) {
      ++repeats;
      continue;
    }
    flush();
    last = name;
    repeats = 1;
  }
  flush();
  state.bound.erase(recorded);
  if (order.empty() || state.bind_orders.size() >= 48 || !state.bind_orders.insert(order).second) return;
  for (std::size_t at = 0; at < order.size(); at += 900) {
    Log("trace: one command buffer binds%s %s", at == 0 ? ":" : " (on):", order.substr(at, 900).c_str());
  }
}

}

void ForgetSkyCommands(VkCommandBuffer commands) {
  if (g_trace.load(std::memory_order_relaxed)) TraceBindOrder(commands);
  if (g_join.load(std::memory_order_relaxed)) {
    if (Recording* known = FindRecording(commands)) *known = Recording{commands, 0, VK_NULL_HANDLE};
    const std::uint64_t bit = BloomBit(Key(commands));
    if (((g_pending.load(std::memory_order_relaxed) | g_awaiting.load(std::memory_order_relaxed)) & bit) != 0) {
      Shaders& state = State();
      std::lock_guard<std::mutex> lock(state.mutex);
      if (state.pending.erase(Key(commands)) != 0) g_pending.store(BloomOfKeys(state.pending), std::memory_order_release);
      if (state.awaiting.erase(Key(commands)) != 0) {
        g_awaiting.store(BloomOfKeys(state.awaiting), std::memory_order_release);
      }
    }
  }
  if ((g_tenures.load(std::memory_order_relaxed) & BloomBit(Key(commands))) == 0) return;
  Shaders& state = State();
  std::lock_guard<std::mutex> lock(state.mutex);
  if (state.tenures.erase(Key(commands)) != 0) RebuildTenuresLocked(state);
}

void RememberSkyBuffer(VkBuffer buffer, VkDeviceMemory memory, VkDeviceSize offset) {
  if (!g_fog_wanted.load(std::memory_order_relaxed)) return;
  Shaders& state = State();
  std::lock_guard<std::mutex> lock(state.mutex);
  state.buffer_places[Key(buffer)] = BufferPlace{memory, offset};
}

void ForgetSkyBuffer(VkBuffer buffer) {
  if (!g_fog_wanted.load(std::memory_order_relaxed)) return;
  Shaders& state = State();
  std::lock_guard<std::mutex> lock(state.mutex);
  state.buffer_places.erase(Key(buffer));
}

void RememberSkyMemory(VkDeviceMemory memory, VkDeviceSize offset, VkDeviceSize size, void* data) {
  if (!g_fog_wanted.load(std::memory_order_relaxed)) return;
  Shaders& state = State();
  std::lock_guard<std::mutex> lock(state.mutex);
  state.memory_maps[Key(memory)] = MemoryMap{static_cast<unsigned char*>(data), offset, size};
}

void ForgetSkyMemory(VkDeviceMemory memory) {
  if (!g_fog_wanted.load(std::memory_order_relaxed)) return;
  Shaders& state = State();
  std::lock_guard<std::mutex> lock(state.mutex);
  state.memory_maps.erase(Key(memory));
}

void RememberSkyTarget(VkImage image, const VkImageCreateInfo& info) {
  const VkImageUsageFlags wanted = VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_SAMPLED_BIT;
  if (!g_join.load(std::memory_order_relaxed) || image == VK_NULL_HANDLE || (info.usage & wanted) != wanted) return;
  TargetImage target;
  target.format = info.format;
  target.extent = VkExtent2D{info.extent.width, info.extent.height};
  target.plain = info.imageType == VK_IMAGE_TYPE_2D && info.samples == VK_SAMPLE_COUNT_1_BIT;
  Shaders& state = State();
  std::lock_guard<std::mutex> lock(state.mutex);
  state.target_images[Key(image)] = target;
}

void ForgetSkyTarget(VkImage image) {
  if (!g_join.load(std::memory_order_relaxed)) return;
  Shaders& state = State();
  std::lock_guard<std::mutex> lock(state.mutex);
  if (state.target_images.erase(Key(image)) == 0) return;
  std::vector<std::uint64_t> views;
  for (const auto& view : state.target_views) {
    if (view.second.image == Key(image)) views.push_back(view.first);
  }
  for (const std::uint64_t view : views) DropViewLocked(state, view);
}

void RememberSkyView(VkImageView view, const VkImageViewCreateInfo& info) {
  if (!g_join.load(std::memory_order_relaxed) || view == VK_NULL_HANDLE) return;
  Shaders& state = State();
  std::lock_guard<std::mutex> lock(state.mutex);
  const auto image = state.target_images.find(Key(info.image));
  if (image == state.target_images.end()) return;
  const std::uint32_t level = std::min<std::uint32_t>(info.subresourceRange.baseMipLevel, 30);
  TargetView made;
  made.image = Key(info.image);
  made.format = info.format;
  made.extent = VkExtent2D{std::max<std::uint32_t>(1, image->second.extent.width >> level),
                           std::max<std::uint32_t>(1, image->second.extent.height >> level)};
  made.plain = image->second.plain && info.viewType == VK_IMAGE_VIEW_TYPE_2D &&
               (info.subresourceRange.aspectMask & VK_IMAGE_ASPECT_COLOR_BIT) != 0;
  DropPicturesLocked(state, Key(view));
  state.target_views[Key(view)] = made;
  const std::size_t slot = ViewSlot(Key(view));
  g_view_bits[slot >> 6].fetch_or(1ull << (slot & 63), std::memory_order_release);
}

void RememberSkyCommandLevel(VkCommandBufferLevel level, std::uint32_t count, const VkCommandBuffer* commands) {
  if (!g_join.load(std::memory_order_relaxed) || commands == nullptr) return;
  const bool secondary = level == VK_COMMAND_BUFFER_LEVEL_SECONDARY;
  if (!secondary && g_secondary.load(std::memory_order_relaxed) == 0) return;
  Shaders& state = State();
  std::lock_guard<std::mutex> lock(state.mutex);
  for (std::uint32_t i = 0; i < count; ++i) {
    if (secondary) {
      state.secondary.insert(Key(commands[i]));
    } else {
      state.secondary.erase(Key(commands[i]));
    }
  }
  std::uint64_t bits = 0;
  for (const std::uint64_t key : state.secondary) bits |= BloomBit(key);
  g_secondary.store(bits, std::memory_order_release);
}

bool SkySubmitsWatched() { return g_awaiting.load(std::memory_order_relaxed) != 0; }

void NoteSkySubmitted(VkCommandBuffer commands) {
  if ((g_awaiting.load(std::memory_order_relaxed) & BloomBit(Key(commands))) == 0) return;
  Shaders& state = State();
  std::lock_guard<std::mutex> lock(state.mutex);
  const auto found = state.awaiting.find(Key(commands));
  if (found == state.awaiting.end()) return;
  for (const AwaitedPicture& awaited : found->second) {
    const auto joined = state.joined.find(awaited.view);
    if (joined == state.joined.end()) continue;
    if (awaited.history == 0 || awaited.history == 1) joined->second.filled[awaited.history] = true;
    if (awaited.bloom) joined->second.glowing = true;
  }
  state.awaiting.erase(found);
  g_awaiting.store(BloomOfKeys(state.awaiting), std::memory_order_release);
}

void SendSkyMaps(VkQueue queue) {
  if (!g_upload_pending.load(std::memory_order_acquire)) return;
  Shaders& state = State();
  std::lock_guard<std::mutex> lock(state.mutex);
  const auto known = state.queues.find(Key(queue));
  if (known == state.queues.end()) return;
  const VkDevice device = known->second.device;
  const std::uint32_t family = known->second.family;
  const auto found = state.devices.find(Key(device));
  if (found == state.devices.end() || !found->second.upload_pending) return;
  DeviceInfo& info = found->second;
  if (info.families.empty()) {
    std::uint32_t count = 0;
    ELIXIR_VK_HOST(vkGetPhysicalDeviceQueueFamilyProperties)(info.physical, &count, nullptr);
    std::vector<VkQueueFamilyProperties> families(count);
    if (count != 0) ELIXIR_VK_HOST(vkGetPhysicalDeviceQueueFamilyProperties)(info.physical, &count, families.data());
    for (std::uint32_t i = 0; i < count && i < families.size(); ++i) info.families.push_back(families[i].queueFlags);
  }
  if (family >= info.families.size() || (info.families[family] & VK_QUEUE_GRAPHICS_BIT) == 0) return;
  const auto started = std::chrono::steady_clock::now();
  const std::string failed = UploadMapsLocked(device, queue, family, &info);
  NoteUploadsLocked(state);
  if (failed.empty()) {
    Log("sky: its pictures are in the graphics card's memory (%.1f ms)",
        std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - started).count());
  } else {
    SayOnceLocked(state, "sky: its pictures could not be sent to the graphics card: " + failed);
  }
}

}

namespace vk = elixir::vulkan;

extern "C" {

ELIXIR_SYSV VkResult elixir_vk_intercept_vkCreateShaderModule(VkDevice device,
                                                              const VkShaderModuleCreateInfo* pCreateInfo,
                                                              const VkAllocationCallbacks*,
                                                              VkShaderModule* pShaderModule) {
  const VkResult result = ELIXIR_VK_HOST(vkCreateShaderModule)(device, pCreateInfo, nullptr, pShaderModule);
  if (result != VK_SUCCESS || !vk::g_active.load(std::memory_order_acquire) || pCreateInfo == nullptr ||
      pCreateInfo->pCode == nullptr || pShaderModule == nullptr) {
    return result;
  }
  const vk::CodeKey key{vk::HashShaderCode(pCreateInfo->pCode, pCreateInfo->codeSize),
                        static_cast<std::uint32_t>(pCreateInfo->codeSize)};
  vk::Shaders& state = vk::State();
  std::lock_guard<std::mutex> lock(state.mutex);
  const auto named = state.names.find(key);
  if (named != state.names.end()) {
    state.modules[vk::Key(*pShaderModule)] = named->second;
    if (state.look.Any() && vk::IsLastPassShader(named->second) && pCreateInfo->codeSize % 4 == 0) {
      state.last_pass_code[vk::Key(*pShaderModule)].assign(pCreateInfo->pCode,
                                                           pCreateInfo->pCode + pCreateInfo->codeSize / 4);
    }
  }
  return result;
}

ELIXIR_SYSV void elixir_vk_intercept_vkDestroyShaderModule(VkDevice device, VkShaderModule shaderModule,
                                                           const VkAllocationCallbacks*) {
  if (vk::g_active.load(std::memory_order_acquire)) {
    vk::Shaders& state = vk::State();
    std::lock_guard<std::mutex> lock(state.mutex);
    state.modules.erase(vk::Key(shaderModule));
    state.last_pass_code.erase(vk::Key(shaderModule));
  }
  ELIXIR_VK_HOST(vkDestroyShaderModule)(device, shaderModule, nullptr);
}

ELIXIR_SYSV VkResult elixir_vk_intercept_vkCreateDescriptorSetLayout(VkDevice device,
                                                                     const VkDescriptorSetLayoutCreateInfo* pCreateInfo,
                                                                     const VkAllocationCallbacks*,
                                                                     VkDescriptorSetLayout* pSetLayout) {
  const VkResult result = ELIXIR_VK_HOST(vkCreateDescriptorSetLayout)(device, pCreateInfo, nullptr, pSetLayout);
  if (result != VK_SUCCESS || !vk::g_active.load(std::memory_order_acquire) || pCreateInfo == nullptr ||
      pSetLayout == nullptr) {
    return result;
  }
  vk::SetShape made;
  made.known = true;
  std::string shape;
  for (std::uint32_t i = 0; i < pCreateInfo->bindingCount; ++i) {
    const VkDescriptorSetLayoutBinding& binding = pCreateInfo->pBindings[i];
    made.bindings.push_back(vk::SkyBinding{binding.binding, binding.descriptorType, binding.stageFlags});
    shape += vk::Format("%sb%u type%d x%u %s", i == 0 ? "" : "; ", binding.binding,
                        static_cast<int>(binding.descriptorType), binding.descriptorCount,
                        vk::Stages(binding.stageFlags).c_str());
  }
  if (pCreateInfo->flags == 0 && pCreateInfo->pNext == nullptr && pCreateInfo->bindingCount == 1) {
    const VkDescriptorSetLayoutBinding& only = pCreateInfo->pBindings[0];
    made.one_picture = only.binding == 0 && only.descriptorType == VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER &&
                       only.descriptorCount == 1 && only.pImmutableSamplers == nullptr;
    if (made.one_picture) made.picture_stages = only.stageFlags;
  }
  vk::Shaders& state = vk::State();
  std::lock_guard<std::mutex> lock(state.mutex);
  state.set_layouts[vk::Key(*pSetLayout)] = std::move(made);
  if (state.trace) {
    const auto inserted = state.set_shapes.emplace(shape, static_cast<int>(state.set_shapes.size()) + 1);
    if (inserted.second) vk::Log("trace: set layout S%d: %s", inserted.first->second, shape.c_str());
    state.set_ids[vk::Key(*pSetLayout)] = inserted.first->second;
  }
  return result;
}

ELIXIR_SYSV void elixir_vk_intercept_vkDestroyDescriptorSetLayout(VkDevice device,
                                                                  VkDescriptorSetLayout descriptorSetLayout,
                                                                  const VkAllocationCallbacks*) {
  if (vk::g_active.load(std::memory_order_acquire)) {
    vk::Shaders& state = vk::State();
    std::lock_guard<std::mutex> lock(state.mutex);
    state.set_layouts.erase(vk::Key(descriptorSetLayout));
    state.set_ids.erase(vk::Key(descriptorSetLayout));
  }
  ELIXIR_VK_HOST(vkDestroyDescriptorSetLayout)(device, descriptorSetLayout, nullptr);
}

ELIXIR_SYSV VkResult elixir_vk_intercept_vkCreatePipelineLayout(VkDevice device,
                                                                const VkPipelineLayoutCreateInfo* pCreateInfo,
                                                                const VkAllocationCallbacks*,
                                                                VkPipelineLayout* pPipelineLayout) {
  if (!vk::g_active.load(std::memory_order_acquire) || pCreateInfo == nullptr || pPipelineLayout == nullptr) {
    return ELIXIR_VK_HOST(vkCreatePipelineLayout)(device, pCreateInfo, nullptr, pPipelineLayout);
  }
  VkPipelineLayoutCreateInfo info = *pCreateInfo;
  const VkPushConstantRange range{VK_SHADER_STAGE_FRAGMENT_BIT, 0, vk::kClockBytes};
  bool clock = false;
  if (vk::g_clock_wanted.load(std::memory_order_acquire) && pCreateInfo->pushConstantRangeCount == 0) {
    info.pushConstantRangeCount = 1;
    info.pPushConstantRanges = &range;
    clock = true;
  }
  VkResult result = ELIXIR_VK_HOST(vkCreatePipelineLayout)(device, &info, nullptr, pPipelineLayout);
  if (result != VK_SUCCESS && clock) {
    clock = false;
    result = ELIXIR_VK_HOST(vkCreatePipelineLayout)(device, pCreateInfo, nullptr, pPipelineLayout);
  }
  if (result != VK_SUCCESS) return result;
  vk::LayoutInfo layout;
  layout.clock = clock;
  for (std::uint32_t i = 0; i < pCreateInfo->setLayoutCount; ++i) {
    layout.sets.push_back(vk::Key(pCreateInfo->pSetLayouts[i]));
    layout.set_handles.push_back(pCreateInfo->pSetLayouts[i]);
  }
  if (clock) {
    layout.pushes.push_back(range);
  } else if (pCreateInfo->pPushConstantRanges != nullptr) {
    layout.pushes.assign(pCreateInfo->pPushConstantRanges,
                         pCreateInfo->pPushConstantRanges + pCreateInfo->pushConstantRangeCount);
  }
  vk::Shaders& state = vk::State();
  std::lock_guard<std::mutex> lock(state.mutex);
  for (const std::uint64_t set : layout.sets) {
    const auto known = state.set_layouts.find(set);
    layout.shapes.push_back(known == state.set_layouts.end() ? vk::SetShape{} : known->second);
  }
  if (state.trace) {
    std::string shape = "sets";
    for (const std::uint64_t set : layout.sets) {
      const auto known = state.set_ids.find(set);
      shape += known == state.set_ids.end() ? std::string(" S?") : vk::Format(" S%d", known->second);
    }
    for (std::uint32_t i = 0; i < pCreateInfo->pushConstantRangeCount; ++i) {
      const VkPushConstantRange& pushed = pCreateInfo->pPushConstantRanges[i];
      shape += vk::Format("; push %s %u+%u", vk::Stages(pushed.stageFlags).c_str(), pushed.offset, pushed.size);
    }
    const auto inserted = state.layout_shapes.emplace(shape, static_cast<int>(state.layout_shapes.size()) + 1);
    if (inserted.second) vk::Log("trace: pipeline layout L%d: %s", inserted.first->second, shape.c_str());
    layout.trace_id = inserted.first->second;
  }
  state.layouts[vk::Key(*pPipelineLayout)] = std::move(layout);
  return result;
}

ELIXIR_SYSV void elixir_vk_intercept_vkDestroyPipelineLayout(VkDevice device, VkPipelineLayout pipelineLayout,
                                                             const VkAllocationCallbacks*) {
  if (vk::g_active.load(std::memory_order_acquire)) {
    vk::Shaders& state = vk::State();
    std::lock_guard<std::mutex> lock(state.mutex);
    state.layouts.erase(vk::Key(pipelineLayout));
    state.join_layouts.erase(vk::Key(pipelineLayout));
    bool forgotten = false;
    for (auto it = state.sky_pipelines.begin(); it != state.sky_pipelines.end();) {
      if (it->second.layout == pipelineLayout) {
        it = state.sky_pipelines.erase(it);
        forgotten = true;
      } else {
        ++it;
      }
    }
    if (forgotten) vk::RebuildBloomLocked(state);
    bool left = false;
    for (auto it = state.tenures.begin(); it != state.tenures.end();) {
      if (it->second.layout == pipelineLayout) {
        it = state.tenures.erase(it);
        left = true;
      } else {
        ++it;
      }
    }
    if (left) vk::RebuildTenuresLocked(state);
  }
  ELIXIR_VK_HOST(vkDestroyPipelineLayout)(device, pipelineLayout, nullptr);
}

ELIXIR_SYSV VkResult elixir_vk_intercept_vkCreateGraphicsPipelines(VkDevice device, VkPipelineCache pipelineCache,
                                                                   uint32_t createInfoCount,
                                                                   const VkGraphicsPipelineCreateInfo* pCreateInfos,
                                                                   const VkAllocationCallbacks*,
                                                                   VkPipeline* pPipelines) {
  if (!vk::g_active.load(std::memory_order_acquire) || pCreateInfos == nullptr || pPipelines == nullptr ||
      createInfoCount == 0) {
    return ELIXIR_VK_HOST(vkCreateGraphicsPipelines)(device, pipelineCache, createInfoCount, pCreateInfos, nullptr,
                                                     pPipelines);
  }
  std::vector<std::unique_ptr<vk::Replacement>> replacements(createInfoCount);
  std::vector<VkGraphicsPipelineCreateInfo> infos;
  vk::Shaders& state = vk::State();
  {
    std::lock_guard<std::mutex> lock(state.mutex);
    for (std::uint32_t i = 0; i < createInfoCount; ++i) {
      if (state.trace) {
        const std::string shape = vk::PipelineShape(state, pCreateInfos[i]);
        if (state.pipeline_shapes.size() < 4096 && state.pipeline_shapes.insert(shape).second) {
          vk::Log("trace: pipeline %s", shape.c_str());
        }
      }
      replacements[i] = vk::PlanReplacementLocked(state, device, pCreateInfos[i]);
      if (replacements[i] == nullptr) continue;
      if (infos.empty()) infos.assign(pCreateInfos, pCreateInfos + createInfoCount);
      infos[i].pStages = replacements[i]->stages.data();
    }
  }
  if (infos.empty()) {
    const VkResult plain = ELIXIR_VK_HOST(vkCreateGraphicsPipelines)(device, pipelineCache, createInfoCount,
                                                                    pCreateInfos, nullptr, pPipelines);
    if (plain == VK_SUCCESS && vk::g_trace.load(std::memory_order_relaxed)) {
      std::lock_guard<std::mutex> lock(state.mutex);
      for (std::uint32_t i = 0; i < createInfoCount; ++i) {
        state.pipeline_labels[vk::Key(pPipelines[i])] = vk::PipelineNames(state, pCreateInfos[i]);
      }
    }
    if (plain == VK_SUCCESS) vk::MakeTwins(device, pipelineCache, createInfoCount, pCreateInfos, pCreateInfos, pPipelines);
    return plain;
  }
  const VkResult result =
      ELIXIR_VK_HOST(vkCreateGraphicsPipelines)(device, pipelineCache, createInfoCount, infos.data(), nullptr, pPipelines);
  if (result != VK_SUCCESS) {
    for (std::uint32_t i = 0; i < createInfoCount; ++i) {
      if (pPipelines[i] != VK_NULL_HANDLE) ELIXIR_VK_HOST(vkDestroyPipeline)(device, pPipelines[i], nullptr);
      pPipelines[i] = VK_NULL_HANDLE;
    }
    {
      std::lock_guard<std::mutex> lock(state.mutex);
      vk::SayOnceLocked(state, vk::Format("sky: the graphics driver refused a changed pipeline (result %d); "
                                          "Roblox's own shaders are used for it",
                                          static_cast<int>(result)));
    }
    return ELIXIR_VK_HOST(vkCreateGraphicsPipelines)(device, pipelineCache, createInfoCount, pCreateInfos, nullptr,
                                                     pPipelines);
  }
  std::unique_lock<std::mutex> lock(state.mutex);
  for (std::uint32_t i = 0; i < createInfoCount; ++i) {
    if (replacements[i] != nullptr && !replacements[i]->shaders.empty() && pPipelines[i] != VK_NULL_HANDLE) {
      vk::SayOnceLocked(state, "shaders: " + replacements[i]->shaders + " in " + replacements[i]->label);
    }
    if (replacements[i] != nullptr && replacements[i]->undrawn && pPipelines[i] != VK_NULL_HANDLE) {
      vk::SayOnceLocked(state, "sky: " + state.sky + " leaves " + replacements[i]->label +
                                   " undrawn: Roblox lays it over the sky, which has its own sun, moon and stars");
    }
    if (state.trace && pPipelines[i] != VK_NULL_HANDLE) {
      state.pipeline_labels[vk::Key(pPipelines[i])] = vk::PipelineNames(state, pCreateInfos[i]);
    }
    if (replacements[i] == nullptr || !replacements[i]->sky || pPipelines[i] == VK_NULL_HANDLE) continue;
    vk::SkyPipeline pipeline;
    pipeline.layout = pCreateInfos[i].layout;
    pipeline.pictures = replacements[i]->pictures;
    pipeline.picture_stages = replacements[i]->picture_stages;
    pipeline.scene_values = replacements[i]->scene_values;
    pipeline.label = replacements[i]->label;
    vk::SayOnceLocked(state, "sky: " + state.sky + " replaces " + pipeline.label);
    state.sky_pipelines[vk::Key(pPipelines[i])] = std::move(pipeline);
  }
  vk::RebuildBloomLocked(state);
  lock.unlock();
  vk::MakeTwins(device, pipelineCache, createInfoCount, pCreateInfos, infos.data(), pPipelines);
  return result;
}

ELIXIR_SYSV void elixir_vk_intercept_vkDestroyPipeline(VkDevice device, VkPipeline pipeline,
                                                       const VkAllocationCallbacks*) {
  if ((vk::g_bloom.load(std::memory_order_acquire) & vk::BloomBit(vk::Key(pipeline))) != 0) {
    vk::Shaders& state = vk::State();
    std::lock_guard<std::mutex> lock(state.mutex);
    if (state.sky_pipelines.erase(vk::Key(pipeline)) != 0) vk::RebuildBloomLocked(state);
  }
  if ((vk::g_twins.load(std::memory_order_acquire) & vk::BloomBit(vk::Key(pipeline))) != 0) {
    vk::Shaders& state = vk::State();
    std::lock_guard<std::mutex> lock(state.mutex);
    const auto twin = state.twins.find(vk::Key(pipeline));
    if (twin != state.twins.end()) {
      ELIXIR_VK_HOST(vkDestroyPipeline)(twin->second.device, twin->second.pipeline, nullptr);
      state.twins.erase(twin);
      vk::g_twins.store(vk::BloomOfKeys(state.twins), std::memory_order_release);
    }
  }
  ELIXIR_VK_HOST(vkDestroyPipeline)(device, pipeline, nullptr);
}

ELIXIR_SYSV void elixir_vk_intercept_vkCmdBindPipeline(VkCommandBuffer commandBuffer,
                                                       VkPipelineBindPoint pipelineBindPoint, VkPipeline pipeline) {
  ELIXIR_VK_HOST(vkCmdBindPipeline)(commandBuffer, pipelineBindPoint, pipeline);
  if (pipelineBindPoint != VK_PIPELINE_BIND_POINT_GRAPHICS) return;
  if (vk::g_join.load(std::memory_order_relaxed)) vk::NoteBoundPipeline(commandBuffer, pipeline);
  if (vk::g_trace.load(std::memory_order_relaxed)) vk::TraceBoundPipeline(commandBuffer, pipeline);
  const std::uint64_t bloom = vk::g_bloom.load(std::memory_order_relaxed);
  const bool sky = (bloom & vk::BloomBit(vk::Key(pipeline))) != 0;
  const bool held = (vk::g_tenures.load(std::memory_order_relaxed) & vk::BloomBit(vk::Key(commandBuffer))) != 0;
  if (!sky && !held) return;
  VkPipelineLayout layout = VK_NULL_HANDLE;
  VkDescriptorSet pictures = VK_NULL_HANDLE;
  double seconds = 0.0;
  {
    vk::Shaders& state = vk::State();
    std::lock_guard<std::mutex> lock(state.mutex);
    const auto found = state.sky_pipelines.find(vk::Key(pipeline));
    const bool with_pictures = found != state.sky_pipelines.end() && found->second.pictures != VK_NULL_HANDLE;
    if (with_pictures) {
      state.tenures[vk::Key(commandBuffer)] = vk::Tenure{found->second.layout, found->second.pictures,
                                                         found->second.picture_stages, found->second.scene_values};
      vk::RebuildTenuresLocked(state);
    } else if (held && state.tenures.erase(vk::Key(commandBuffer)) != 0) {
      vk::RebuildTenuresLocked(state);
    }
    if (found == state.sky_pipelines.end()) return;
    layout = found->second.layout;
    pictures = found->second.pictures;
    seconds = std::chrono::duration<double>(std::chrono::steady_clock::now() - state.start).count() * state.clock_rate;
    if (!found->second.drawn) {
      found->second.drawn = true;
      vk::SayOnceLocked(state, "sky: first draw through " + found->second.label);
    }
  }
  const vk::SkyClock clock = vk::SkyClockAt(seconds);
  const float values[4] = {clock.turn, clock.pace, clock.seconds, 0.0f};
  ELIXIR_VK_HOST(vkCmdPushConstants)(commandBuffer, layout, VK_SHADER_STAGE_FRAGMENT_BIT, 0, vk::kClockBytes, values);
  if (pictures != VK_NULL_HANDLE) {
    ELIXIR_VK_HOST(vkCmdBindDescriptorSets)(commandBuffer, VK_PIPELINE_BIND_POINT_GRAPHICS, layout, 1, 1, &pictures, 0,
                                            nullptr);
  }
}

ELIXIR_SYSV void elixir_vk_intercept_vkCmdBindDescriptorSets(VkCommandBuffer commandBuffer,
                                                             VkPipelineBindPoint pipelineBindPoint,
                                                             VkPipelineLayout layout, uint32_t firstSet,
                                                             uint32_t descriptorSetCount,
                                                             const VkDescriptorSet* pDescriptorSets,
                                                             uint32_t dynamicOffsetCount,
                                                             const uint32_t* pDynamicOffsets) {
  const auto host = ELIXIR_VK_HOST(vkCmdBindDescriptorSets);
  if (vk::g_join.load(std::memory_order_relaxed) && pipelineBindPoint == VK_PIPELINE_BIND_POINT_GRAPHICS &&
      pDescriptorSets != nullptr && firstSet <= 1 && descriptorSetCount > 1 - firstSet) {
    vk::RecordingFor(commandBuffer).textures = vk::Key(pDescriptorSets[1 - firstSet]);
  }
  const bool held = (vk::g_tenures.load(std::memory_order_relaxed) & vk::BloomBit(vk::Key(commandBuffer))) != 0 &&
                    pipelineBindPoint == VK_PIPELINE_BIND_POINT_GRAPHICS && pDescriptorSets != nullptr &&
                    descriptorSetCount != 0;
  if (held && firstSet == 0 && dynamicOffsetCount != 0 && pDynamicOffsets != nullptr &&
      vk::g_fog_wanted.load(std::memory_order_relaxed)) {
    vk::MatchFog(commandBuffer, layout, pDescriptorSets[0], pDynamicOffsets[0]);
  }
  if (held && firstSet <= 1 && descriptorSetCount > 1 - firstSet) {
    const VkDescriptorSet pictures = vk::PicturesFor(commandBuffer, layout);
    if (pictures != VK_NULL_HANDLE) {
      VkDescriptorSet few[8];
      std::vector<VkDescriptorSet> many;
      VkDescriptorSet* sets = few;
      if (descriptorSetCount > std::size(few)) {
        many.assign(pDescriptorSets, pDescriptorSets + descriptorSetCount);
        sets = many.data();
      } else {
        std::copy(pDescriptorSets, pDescriptorSets + descriptorSetCount, few);
      }
      sets[1 - firstSet] = pictures;
      host(commandBuffer, pipelineBindPoint, layout, firstSet, descriptorSetCount, sets, dynamicOffsetCount,
           pDynamicOffsets);
      return;
    }
  }
  host(commandBuffer, pipelineBindPoint, layout, firstSet, descriptorSetCount, pDescriptorSets, dynamicOffsetCount,
       pDynamicOffsets);
}

ELIXIR_SYSV void elixir_vk_intercept_vkUpdateDescriptorSets(VkDevice device, uint32_t descriptorWriteCount,
                                                            const VkWriteDescriptorSet* pDescriptorWrites,
                                                            uint32_t descriptorCopyCount,
                                                            const VkCopyDescriptorSet* pDescriptorCopies) {
  ELIXIR_VK_HOST(vkUpdateDescriptorSets)(device, descriptorWriteCount, pDescriptorWrites, descriptorCopyCount,
                                         pDescriptorCopies);
  if (vk::g_active.load(std::memory_order_relaxed)) {
    vk::Shaders& traced = vk::State();
    std::lock_guard<std::mutex> lock(traced.mutex);
    for (uint32_t i = 0; traced.trace && pDescriptorWrites != nullptr && i < descriptorWriteCount; ++i) {
      if (traced.traced_updates >= 60) break;
      ++traced.traced_updates;
      vk::Log("trace: set written: binding %u, type %d, %u descriptors, element %u", pDescriptorWrites[i].dstBinding,
              static_cast<int>(pDescriptorWrites[i].descriptorType), pDescriptorWrites[i].descriptorCount,
              pDescriptorWrites[i].dstArrayElement);
    }
  }
  if (vk::g_join.load(std::memory_order_relaxed)) {
    for (uint32_t i = 0; pDescriptorWrites != nullptr && i < descriptorWriteCount; ++i) {
      const VkWriteDescriptorSet& write = pDescriptorWrites[i];
      if (write.dstBinding != 0 || write.dstArrayElement != 0 || write.descriptorCount == 0 ||
          write.descriptorType != VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER || write.pImageInfo == nullptr ||
          !vk::ViewMayBeTarget(vk::Key(write.pImageInfo[0].imageView))) {
        continue;
      }
      vk::Shaders& state = vk::State();
      std::lock_guard<std::mutex> lock(state.mutex);
      vk::NameSetPictureLocked(state, write.dstSet, write.pImageInfo[0]);
    }
  }
  if (!vk::g_fog_wanted.load(std::memory_order_relaxed)) return;
  bool first = false;
  for (uint32_t i = 0; pDescriptorWrites != nullptr && i < descriptorWriteCount; ++i) {
    first = first || (pDescriptorWrites[i].dstBinding == 0 && pDescriptorWrites[i].dstArrayElement == 0 &&
                      pDescriptorWrites[i].descriptorCount != 0);
  }
  for (uint32_t i = 0; pDescriptorCopies != nullptr && i < descriptorCopyCount; ++i) {
    first = first || pDescriptorCopies[i].dstBinding == 0;
  }
  if (!first) return;
  vk::Shaders& state = vk::State();
  std::lock_guard<std::mutex> lock(state.mutex);
  for (uint32_t i = 0; pDescriptorWrites != nullptr && i < descriptorWriteCount; ++i) {
    const VkWriteDescriptorSet& write = pDescriptorWrites[i];
    if (write.dstBinding != 0 || write.dstArrayElement != 0 || write.descriptorCount == 0) continue;
    const std::uint64_t set = vk::Key(write.dstSet);
    if (vk::IsUniformBuffer(write.descriptorType) && write.pBufferInfo != nullptr) {
      vk::NameSetBufferLocked(state, write.dstSet, write.pBufferInfo[0]);
    } else {
      state.set_buffers.erase(set);
    }
  }
  for (uint32_t i = 0; pDescriptorCopies != nullptr && i < descriptorCopyCount; ++i) {
    if (pDescriptorCopies[i].dstBinding == 0) state.set_buffers.erase(vk::Key(pDescriptorCopies[i].dstSet));
  }
}

ELIXIR_SYSV VkResult elixir_vk_intercept_vkCreateDescriptorUpdateTemplate(
    VkDevice device, const VkDescriptorUpdateTemplateCreateInfo* pCreateInfo, const VkAllocationCallbacks*,
    VkDescriptorUpdateTemplate* pDescriptorUpdateTemplate) {
  const VkResult result =
      ELIXIR_VK_HOST(vkCreateDescriptorUpdateTemplate)(device, pCreateInfo, nullptr, pDescriptorUpdateTemplate);
  if (result == VK_SUCCESS && pDescriptorUpdateTemplate != nullptr) {
    vk::RememberTemplate(*pDescriptorUpdateTemplate, pCreateInfo);
  }
  return result;
}

ELIXIR_SYSV VkResult elixir_vk_intercept_vkCreateDescriptorUpdateTemplateKHR(
    VkDevice device, const VkDescriptorUpdateTemplateCreateInfo* pCreateInfo, const VkAllocationCallbacks*,
    VkDescriptorUpdateTemplate* pDescriptorUpdateTemplate) {
  const VkResult result =
      ELIXIR_VK_HOST(vkCreateDescriptorUpdateTemplateKHR)(device, pCreateInfo, nullptr, pDescriptorUpdateTemplate);
  if (result == VK_SUCCESS && pDescriptorUpdateTemplate != nullptr) {
    vk::RememberTemplate(*pDescriptorUpdateTemplate, pCreateInfo);
  }
  return result;
}

ELIXIR_SYSV void elixir_vk_intercept_vkDestroyDescriptorUpdateTemplate(
    VkDevice device, VkDescriptorUpdateTemplate descriptorUpdateTemplate, const VkAllocationCallbacks*) {
  vk::ForgetTemplate(descriptorUpdateTemplate);
  ELIXIR_VK_HOST(vkDestroyDescriptorUpdateTemplate)(device, descriptorUpdateTemplate, nullptr);
}

ELIXIR_SYSV void elixir_vk_intercept_vkDestroyDescriptorUpdateTemplateKHR(
    VkDevice device, VkDescriptorUpdateTemplate descriptorUpdateTemplate, const VkAllocationCallbacks*) {
  vk::ForgetTemplate(descriptorUpdateTemplate);
  ELIXIR_VK_HOST(vkDestroyDescriptorUpdateTemplateKHR)(device, descriptorUpdateTemplate, nullptr);
}

ELIXIR_SYSV void elixir_vk_intercept_vkUpdateDescriptorSetWithTemplate(VkDevice device, VkDescriptorSet descriptorSet,
                                                                       VkDescriptorUpdateTemplate descriptorUpdateTemplate,
                                                                       const void* pData) {
  ELIXIR_VK_HOST(vkUpdateDescriptorSetWithTemplate)(device, descriptorSet, descriptorUpdateTemplate, pData);
  vk::RememberTemplateUpdate(descriptorSet, descriptorUpdateTemplate, pData);
}

ELIXIR_SYSV void elixir_vk_intercept_vkUpdateDescriptorSetWithTemplateKHR(
    VkDevice device, VkDescriptorSet descriptorSet, VkDescriptorUpdateTemplate descriptorUpdateTemplate,
    const void* pData) {
  ELIXIR_VK_HOST(vkUpdateDescriptorSetWithTemplateKHR)(device, descriptorSet, descriptorUpdateTemplate, pData);
  vk::RememberTemplateUpdate(descriptorSet, descriptorUpdateTemplate, pData);
}

ELIXIR_SYSV void elixir_vk_intercept_vkGetDeviceQueue(VkDevice device, uint32_t queueFamilyIndex, uint32_t queueIndex,
                                                      VkQueue* pQueue) {
  ELIXIR_VK_HOST(vkGetDeviceQueue)(device, queueFamilyIndex, queueIndex, pQueue);
  if (pQueue == nullptr || *pQueue == VK_NULL_HANDLE || !vk::g_active.load(std::memory_order_acquire)) return;
  vk::Shaders& state = vk::State();
  std::lock_guard<std::mutex> lock(state.mutex);
  state.queues[vk::Key(*pQueue)] = vk::QueueInfo{device, queueFamilyIndex};
}

ELIXIR_SYSV void elixir_vk_intercept_vkGetDeviceQueue2(VkDevice device, const VkDeviceQueueInfo2* pQueueInfo,
                                                       VkQueue* pQueue) {
  ELIXIR_VK_HOST(vkGetDeviceQueue2)(device, pQueueInfo, pQueue);
  if (pQueueInfo == nullptr || pQueue == nullptr || *pQueue == VK_NULL_HANDLE ||
      !vk::g_active.load(std::memory_order_acquire)) {
    return;
  }
  vk::Shaders& state = vk::State();
  std::lock_guard<std::mutex> lock(state.mutex);
  state.queues[vk::Key(*pQueue)] = vk::QueueInfo{device, pQueueInfo->queueFamilyIndex};
}

ELIXIR_SYSV void elixir_vk_intercept_vkDestroyImageView(VkDevice device, VkImageView imageView,
                                                        const VkAllocationCallbacks*) {
  if (vk::g_join.load(std::memory_order_relaxed) && vk::ViewMayBeTarget(vk::Key(imageView))) {
    vk::Shaders& state = vk::State();
    std::lock_guard<std::mutex> lock(state.mutex);
    vk::DropViewLocked(state, vk::Key(imageView));
  }
  ELIXIR_VK_HOST(vkDestroyImageView)(device, imageView, nullptr);
}

ELIXIR_SYSV VkResult elixir_vk_intercept_vkCreateFramebuffer(VkDevice device, const VkFramebufferCreateInfo* pCreateInfo,
                                                             const VkAllocationCallbacks*,
                                                             VkFramebuffer* pFramebuffer) {
  const VkResult result = ELIXIR_VK_HOST(vkCreateFramebuffer)(device, pCreateInfo, nullptr, pFramebuffer);
  if (result != VK_SUCCESS || !vk::g_join.load(std::memory_order_relaxed) || pCreateInfo == nullptr ||
      pFramebuffer == nullptr || pCreateInfo->pAttachments == nullptr ||
      (pCreateInfo->flags & VK_FRAMEBUFFER_CREATE_IMAGELESS_BIT) != 0) {
    return result;
  }
  std::vector<std::uint64_t> views;
  for (uint32_t i = 0; i < pCreateInfo->attachmentCount; ++i) {
    if (vk::ViewMayBeTarget(vk::Key(pCreateInfo->pAttachments[i]))) views.push_back(vk::Key(pCreateInfo->pAttachments[i]));
  }
  vk::Shaders& state = vk::State();
  std::lock_guard<std::mutex> lock(state.mutex);
  if (views.empty()) {
    state.frames.erase(vk::Key(*pFramebuffer));
  } else {
    state.frames[vk::Key(*pFramebuffer)] = std::move(views);
  }
  return result;
}

ELIXIR_SYSV void elixir_vk_intercept_vkDestroyFramebuffer(VkDevice device, VkFramebuffer framebuffer,
                                                          const VkAllocationCallbacks*) {
  if (vk::g_join.load(std::memory_order_relaxed)) {
    vk::Shaders& state = vk::State();
    std::lock_guard<std::mutex> lock(state.mutex);
    state.frames.erase(vk::Key(framebuffer));
  }
  ELIXIR_VK_HOST(vkDestroyFramebuffer)(device, framebuffer, nullptr);
}

ELIXIR_SYSV void elixir_vk_intercept_vkCmdBeginRenderPass(VkCommandBuffer commandBuffer,
                                                          const VkRenderPassBeginInfo* pRenderPassBegin,
                                                          VkSubpassContents contents) {
  if (vk::g_pending.load(std::memory_order_relaxed) != 0) vk::NotePassBegun(commandBuffer, pRenderPassBegin);
  ELIXIR_VK_HOST(vkCmdBeginRenderPass)(commandBuffer, pRenderPassBegin, contents);
}

ELIXIR_SYSV void elixir_vk_intercept_vkCmdBeginRenderPass2(VkCommandBuffer commandBuffer,
                                                           const VkRenderPassBeginInfo* pRenderPassBegin,
                                                           const VkSubpassBeginInfo* pSubpassBeginInfo) {
  if (vk::g_pending.load(std::memory_order_relaxed) != 0) vk::NotePassBegun(commandBuffer, pRenderPassBegin);
  ELIXIR_VK_HOST(vkCmdBeginRenderPass2)(commandBuffer, pRenderPassBegin, pSubpassBeginInfo);
}

ELIXIR_SYSV void elixir_vk_intercept_vkCmdBeginRenderPass2KHR(VkCommandBuffer commandBuffer,
                                                              const VkRenderPassBeginInfo* pRenderPassBegin,
                                                              const VkSubpassBeginInfo* pSubpassBeginInfo) {
  if (vk::g_pending.load(std::memory_order_relaxed) != 0) vk::NotePassBegun(commandBuffer, pRenderPassBegin);
  ELIXIR_VK_HOST(vkCmdBeginRenderPass2KHR)(commandBuffer, pRenderPassBegin, pSubpassBeginInfo);
}

ELIXIR_SYSV void elixir_vk_intercept_vkCmdBeginRendering(VkCommandBuffer commandBuffer,
                                                         const VkRenderingInfo* pRenderingInfo) {
  if (vk::g_pending.load(std::memory_order_relaxed) != 0) vk::NoteRenderingBegun(commandBuffer, pRenderingInfo);
  ELIXIR_VK_HOST(vkCmdBeginRendering)(commandBuffer, pRenderingInfo);
}

ELIXIR_SYSV void elixir_vk_intercept_vkCmdBeginRenderingKHR(VkCommandBuffer commandBuffer,
                                                            const VkRenderingInfo* pRenderingInfo) {
  if (vk::g_pending.load(std::memory_order_relaxed) != 0) vk::NoteRenderingBegun(commandBuffer, pRenderingInfo);
  ELIXIR_VK_HOST(vkCmdBeginRenderingKHR)(commandBuffer, pRenderingInfo);
}

ELIXIR_SYSV void elixir_vk_intercept_vkCmdPipelineBarrier(VkCommandBuffer commandBuffer,
                                                          VkPipelineStageFlags srcStageMask,
                                                          VkPipelineStageFlags dstStageMask,
                                                          VkDependencyFlags dependencyFlags,
                                                          uint32_t memoryBarrierCount,
                                                          const VkMemoryBarrier* pMemoryBarriers,
                                                          uint32_t bufferMemoryBarrierCount,
                                                          const VkBufferMemoryBarrier* pBufferMemoryBarriers,
                                                          uint32_t imageMemoryBarrierCount,
                                                          const VkImageMemoryBarrier* pImageMemoryBarriers) {
  if ((vk::g_pending.load(std::memory_order_relaxed) & vk::BloomBit(vk::Key(commandBuffer))) != 0) {
    for (uint32_t i = 0; pImageMemoryBarriers != nullptr && i < imageMemoryBarrierCount; ++i) {
      vk::NoteImageChanged(commandBuffer, pImageMemoryBarriers[i].image);
    }
  }
  ELIXIR_VK_HOST(vkCmdPipelineBarrier)(commandBuffer, srcStageMask, dstStageMask, dependencyFlags, memoryBarrierCount,
                                       pMemoryBarriers, bufferMemoryBarrierCount, pBufferMemoryBarriers,
                                       imageMemoryBarrierCount, pImageMemoryBarriers);
}

ELIXIR_SYSV void elixir_vk_intercept_vkCmdPipelineBarrier2(VkCommandBuffer commandBuffer,
                                                           const VkDependencyInfo* pDependencyInfo) {
  if (pDependencyInfo != nullptr &&
      (vk::g_pending.load(std::memory_order_relaxed) & vk::BloomBit(vk::Key(commandBuffer))) != 0) {
    for (uint32_t i = 0; pDependencyInfo->pImageMemoryBarriers != nullptr && i < pDependencyInfo->imageMemoryBarrierCount;
         ++i) {
      vk::NoteImageChanged(commandBuffer, pDependencyInfo->pImageMemoryBarriers[i].image);
    }
  }
  ELIXIR_VK_HOST(vkCmdPipelineBarrier2)(commandBuffer, pDependencyInfo);
}

ELIXIR_SYSV void elixir_vk_intercept_vkCmdPipelineBarrier2KHR(VkCommandBuffer commandBuffer,
                                                              const VkDependencyInfo* pDependencyInfo) {
  if (pDependencyInfo != nullptr &&
      (vk::g_pending.load(std::memory_order_relaxed) & vk::BloomBit(vk::Key(commandBuffer))) != 0) {
    for (uint32_t i = 0; pDependencyInfo->pImageMemoryBarriers != nullptr && i < pDependencyInfo->imageMemoryBarrierCount;
         ++i) {
      vk::NoteImageChanged(commandBuffer, pDependencyInfo->pImageMemoryBarriers[i].image);
    }
  }
  ELIXIR_VK_HOST(vkCmdPipelineBarrier2KHR)(commandBuffer, pDependencyInfo);
}

ELIXIR_SYSV void elixir_vk_intercept_vkCmdDraw(VkCommandBuffer commandBuffer, uint32_t vertexCount,
                                               uint32_t instanceCount, uint32_t firstVertex, uint32_t firstInstance) {
  if (vk::g_join.load(std::memory_order_relaxed)) {
    vk::JoinedDraw joined;
    if (vk::BeginJoinedDraw(commandBuffer, &joined)) {
      ELIXIR_VK_HOST(vkCmdBindPipeline)(commandBuffer, VK_PIPELINE_BIND_POINT_GRAPHICS, joined.twin);
      ELIXIR_VK_HOST(vkCmdBindDescriptorSets)(commandBuffer, VK_PIPELINE_BIND_POINT_GRAPHICS, joined.layout,
                                              joined.set, 1, &joined.pictures, 0, nullptr);
      ELIXIR_VK_HOST(vkCmdDraw)(commandBuffer, vertexCount, instanceCount, firstVertex, firstInstance);
      ELIXIR_VK_HOST(vkCmdBindPipeline)(commandBuffer, VK_PIPELINE_BIND_POINT_GRAPHICS, joined.plain);
      return;
    }
  }
  ELIXIR_VK_HOST(vkCmdDraw)(commandBuffer, vertexCount, instanceCount, firstVertex, firstInstance);
}

ELIXIR_SYSV void elixir_vk_intercept_vkCmdDrawIndexed(VkCommandBuffer commandBuffer, uint32_t indexCount,
                                                      uint32_t instanceCount, uint32_t firstIndex,
                                                      int32_t vertexOffset, uint32_t firstInstance) {
  if (vk::g_join.load(std::memory_order_relaxed)) {
    vk::JoinedDraw joined;
    if (vk::BeginJoinedDraw(commandBuffer, &joined)) {
      ELIXIR_VK_HOST(vkCmdBindPipeline)(commandBuffer, VK_PIPELINE_BIND_POINT_GRAPHICS, joined.twin);
      ELIXIR_VK_HOST(vkCmdBindDescriptorSets)(commandBuffer, VK_PIPELINE_BIND_POINT_GRAPHICS, joined.layout,
                                              joined.set, 1, &joined.pictures, 0, nullptr);
      ELIXIR_VK_HOST(vkCmdDrawIndexed)(commandBuffer, indexCount, instanceCount, firstIndex, vertexOffset,
                                       firstInstance);
      ELIXIR_VK_HOST(vkCmdBindPipeline)(commandBuffer, VK_PIPELINE_BIND_POINT_GRAPHICS, joined.plain);
      return;
    }
  }
  ELIXIR_VK_HOST(vkCmdDrawIndexed)(commandBuffer, indexCount, instanceCount, firstIndex, vertexOffset, firstInstance);
}

ELIXIR_SYSV VkResult elixir_vk_intercept_vkEndCommandBuffer(VkCommandBuffer commandBuffer) {
  if ((vk::g_pending.load(std::memory_order_relaxed) & vk::BloomBit(vk::Key(commandBuffer))) != 0) {
    vk::AppendPost(commandBuffer);
  }
  return ELIXIR_VK_HOST(vkEndCommandBuffer)(commandBuffer);
}

}
