// Copyright 2026 Elixir Project Authors
// Licensed under the Apache License, Version 2.0
//
// The sky effects follow rbxcache (MIT), Copyright (c) 2026 pirxcy.
#include "graphics/vulkan/sky_shaders.h"

#include <zlib.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdarg>
#include <cstdio>
#include <cstring>
#include <map>
#include <memory>
#include <mutex>
#include <set>
#include <unordered_map>
#include <utility>

#include "graphics/vulkan/generated/vk_sysv_thunks.h"
#include "graphics/vulkan/shader_pack.h"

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

struct LayoutInfo {
  std::vector<std::uint64_t> sets;
  bool clock = false;
  int trace_id = 0;
};

struct SkyPipeline {
  VkPipelineLayout layout = VK_NULL_HANDLE;
  std::string label;
  bool drawn = false;
};

struct Shaders {
  std::mutex mutex;
  bool trace = false;
  bool hide_interface = false;
  std::string sky;
  std::string classic_changed;
  std::string atmosphere_changed;
  std::chrono::steady_clock::time_point start = std::chrono::steady_clock::now();
  std::map<CodeKey, std::string> names;
  std::unordered_map<std::uint64_t, std::string> modules;
  std::unordered_map<std::uint64_t, std::vector<SkyBinding>> set_bindings;
  std::unordered_map<std::uint64_t, LayoutInfo> layouts;
  std::unordered_map<std::uint64_t, SkyPipeline> sky_pipelines;
  std::map<std::pair<std::uint64_t, std::string>, VkShaderModule> own_modules;
  std::set<std::string> said;
  std::unordered_map<std::uint64_t, int> set_ids;
  std::map<std::string, int> set_shapes;
  std::map<std::string, int> layout_shapes;
  std::set<std::string> pipeline_shapes;
};

std::atomic<bool> g_active{false};
std::atomic<bool> g_clock_wanted{false};
std::atomic<std::uint64_t> g_bloom{0};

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

struct Replacement {
  std::vector<VkPipelineShaderStageCreateInfo> stages;
  VkSpecializationInfo specialization{};
  VkSpecializationMapEntry entries[2]{};
  std::int32_t values[2]{};
  std::string label;
  bool sky = false;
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

  if (state.hide_interface && fragment_name.rfind("UI", 0) == 0) {
    const VkShaderModule clear = OwnModuleLocked(state, device, "test_clear");
    if (clear == VK_NULL_HANDLE) return nullptr;
    auto replacement = std::make_unique<Replacement>();
    replacement->stages.assign(info.pStages, info.pStages + info.stageCount);
    replacement->stages[fragment].module = clear;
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
  if (!changed.empty()) {
    why = "this version of Roblox has other sky shaders than Elixir knows (" + changed + ")";
  } else if (layout == state.layouts.end() || layout->second.sets.size() < 2) {
    why = "its pipeline layout is not one Elixir has seen";
  } else if (!layout->second.clock) {
    why = "its pipeline layout has no room for the clock";
  } else {
    const auto buffers = state.set_bindings.find(layout->second.sets[0]);
    const auto textures = state.set_bindings.find(layout->second.sets[1]);
    std::vector<std::uint32_t> locations;
    if (info.pVertexInputState != nullptr) {
      for (std::uint32_t a = 0; a < info.pVertexInputState->vertexAttributeDescriptionCount; ++a) {
        locations.push_back(info.pVertexInputState->pVertexAttributeDescriptions[a].location);
      }
    }
    if (buffers == state.set_bindings.end() || textures == state.set_bindings.end()) {
      why = "its descriptor layouts are not ones Elixir has seen";
    } else {
      SkyPlanFits(plan, buffers->second, textures->second, locations, &why);
    }
  }
  if (!why.empty()) {
    SayOnceLocked(state, "sky: " + pair + " keeps Roblox's own shaders: " + why);
    return nullptr;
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

}

std::vector<std::string> SkyShaderNames() {
  std::vector<std::string> names;
  for (const DataEntry& entry : Data().entries) names.push_back(entry.name);
  return names;
}

SkyShaderCode FindSkyShader(std::string_view name) {
  const ShaderData& data = Data();
  for (const DataEntry& entry : data.entries) {
    if (entry.name == name) return SkyShaderCode{data.words.data() + entry.offset / 4, entry.size};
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
  state.sky.clear();
  state.names.clear();
  state.classic_changed.clear();
  state.atmosphere_changed.clear();
  state.start = std::chrono::steady_clock::now();
  if (!options.sky.empty()) {
    if (IsSkyName(options.sky)) {
      state.sky = options.sky;
    } else {
      Log("sky: \"%.40s\" is not a sky Elixir has; Roblox's own sky stays", options.sky.c_str());
    }
  }
  const bool wanted = state.trace || state.hide_interface || !state.sky.empty();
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
    if (state.hide_interface) Log("sky: test switch: Roblox's interface is not drawn");
  }
  g_clock_wanted.store(!state.sky.empty(), std::memory_order_release);
  g_active.store(state.trace || state.hide_interface || !state.sky.empty(), std::memory_order_release);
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
  }
  for (const VkShaderModule module : modules) ELIXIR_VK_HOST(vkDestroyShaderModule)(device, module, nullptr);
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
  if (named != state.names.end()) state.modules[vk::Key(*pShaderModule)] = named->second;
  return result;
}

ELIXIR_SYSV void elixir_vk_intercept_vkDestroyShaderModule(VkDevice device, VkShaderModule shaderModule,
                                                           const VkAllocationCallbacks*) {
  if (vk::g_active.load(std::memory_order_acquire)) {
    vk::Shaders& state = vk::State();
    std::lock_guard<std::mutex> lock(state.mutex);
    state.modules.erase(vk::Key(shaderModule));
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
  std::vector<vk::SkyBinding> bindings;
  std::string shape;
  for (std::uint32_t i = 0; i < pCreateInfo->bindingCount; ++i) {
    const VkDescriptorSetLayoutBinding& binding = pCreateInfo->pBindings[i];
    bindings.push_back(vk::SkyBinding{binding.binding, binding.descriptorType, binding.stageFlags});
    shape += vk::Format("%sb%u type%d x%u %s", i == 0 ? "" : "; ", binding.binding,
                        static_cast<int>(binding.descriptorType), binding.descriptorCount,
                        vk::Stages(binding.stageFlags).c_str());
  }
  vk::Shaders& state = vk::State();
  std::lock_guard<std::mutex> lock(state.mutex);
  state.set_bindings[vk::Key(*pSetLayout)] = std::move(bindings);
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
    state.set_bindings.erase(vk::Key(descriptorSetLayout));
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
  for (std::uint32_t i = 0; i < pCreateInfo->setLayoutCount; ++i) layout.sets.push_back(vk::Key(pCreateInfo->pSetLayouts[i]));
  vk::Shaders& state = vk::State();
  std::lock_guard<std::mutex> lock(state.mutex);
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
    return ELIXIR_VK_HOST(vkCreateGraphicsPipelines)(device, pipelineCache, createInfoCount, pCreateInfos, nullptr,
                                                     pPipelines);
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
      vk::SayOnceLocked(state, vk::Format("sky: the graphics driver refused a replaced pipeline (result %d); "
                                          "Roblox's own shaders are used for it",
                                          static_cast<int>(result)));
    }
    return ELIXIR_VK_HOST(vkCreateGraphicsPipelines)(device, pipelineCache, createInfoCount, pCreateInfos, nullptr,
                                                     pPipelines);
  }
  std::lock_guard<std::mutex> lock(state.mutex);
  for (std::uint32_t i = 0; i < createInfoCount; ++i) {
    if (replacements[i] == nullptr || !replacements[i]->sky || pPipelines[i] == VK_NULL_HANDLE) continue;
    vk::SkyPipeline pipeline;
    pipeline.layout = pCreateInfos[i].layout;
    pipeline.label = replacements[i]->label;
    vk::SayOnceLocked(state, "sky: " + state.sky + " replaces " + pipeline.label);
    state.sky_pipelines[vk::Key(pPipelines[i])] = std::move(pipeline);
  }
  vk::RebuildBloomLocked(state);
  return result;
}

ELIXIR_SYSV void elixir_vk_intercept_vkDestroyPipeline(VkDevice device, VkPipeline pipeline,
                                                       const VkAllocationCallbacks*) {
  if ((vk::g_bloom.load(std::memory_order_acquire) & vk::BloomBit(vk::Key(pipeline))) != 0) {
    vk::Shaders& state = vk::State();
    std::lock_guard<std::mutex> lock(state.mutex);
    if (state.sky_pipelines.erase(vk::Key(pipeline)) != 0) vk::RebuildBloomLocked(state);
  }
  ELIXIR_VK_HOST(vkDestroyPipeline)(device, pipeline, nullptr);
}

ELIXIR_SYSV void elixir_vk_intercept_vkCmdBindPipeline(VkCommandBuffer commandBuffer,
                                                       VkPipelineBindPoint pipelineBindPoint, VkPipeline pipeline) {
  ELIXIR_VK_HOST(vkCmdBindPipeline)(commandBuffer, pipelineBindPoint, pipeline);
  const std::uint64_t bloom = vk::g_bloom.load(std::memory_order_relaxed);
  if (bloom == 0 || (bloom & vk::BloomBit(vk::Key(pipeline))) == 0 ||
      pipelineBindPoint != VK_PIPELINE_BIND_POINT_GRAPHICS) {
    return;
  }
  VkPipelineLayout layout = VK_NULL_HANDLE;
  double seconds = 0.0;
  {
    vk::Shaders& state = vk::State();
    std::lock_guard<std::mutex> lock(state.mutex);
    const auto found = state.sky_pipelines.find(vk::Key(pipeline));
    if (found == state.sky_pipelines.end()) return;
    layout = found->second.layout;
    seconds = std::chrono::duration<double>(std::chrono::steady_clock::now() - state.start).count();
    if (!found->second.drawn) {
      found->second.drawn = true;
      vk::SayOnceLocked(state, "sky: first draw through " + found->second.label);
    }
  }
  const vk::SkyClock clock = vk::SkyClockAt(seconds);
  const float values[4] = {clock.turn, clock.pace, clock.seconds, 0.0f};
  ELIXIR_VK_HOST(vkCmdPushConstants)(commandBuffer, layout, VK_SHADER_STAGE_FRAGMENT_BIT, 0, vk::kClockBytes, values);
}

}
