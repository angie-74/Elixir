// Copyright 2026 Elixir Project Authors
// Licensed under the Apache License, Version 2.0
#include "graphics/vulkan/window_size_pass.h"

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdarg>
#include <cstdio>
#include <limits>
#include <mutex>
#include <unordered_map>
#include <unordered_set>
#include <vector>

#include "graphics/vulkan/generated/vk_sysv_thunks.h"
#include "graphics/vulkan/pipeline_cache.h"
#include "graphics/vulkan/present_policy.h"
#include "graphics/vulkan/present_scaling.h"

namespace elixir::vulkan {

namespace {

void Log(const char* format, ...) {
  std::va_list args;
  va_start(args, format);
  std::fputs("[vulkan] ", stderr);
  std::vfprintf(stderr, format, args);
  std::fputc('\n', stderr);
  va_end(args);
}

template <typename Handle>
std::uint64_t Key(Handle handle) {
  return static_cast<std::uint64_t>(reinterpret_cast<std::uintptr_t>(handle));
}

struct Swapchain {
  WindowSizeScale scale;
  std::uint64_t surface = 0;
  std::vector<std::uint64_t> images;
  bool stale = false;
  std::uint32_t presented = 0;
};

struct Frame {
  WindowSizeScale scale;
  std::uint64_t swapchain = 0;
};

struct Commands {
  bool larger = false;
  WindowSizeScale scale;
  std::uint32_t viewports_set = 0;
  std::uint32_t scissors_set = 0;
  VkViewport viewports[kMostWindowSizeViewports]{};
  VkRect2D scissors[kMostWindowSizeViewports]{};
};

struct State {
  std::mutex mutex;
  std::unordered_map<std::uint64_t, Swapchain> swapchains;
  std::unordered_map<std::uint64_t, std::uint64_t> images;
  std::unordered_map<std::uint64_t, std::uint64_t> views;
  std::unordered_map<std::uint64_t, Frame> frames;
  std::unordered_map<std::uint64_t, Commands> commands;
  std::unordered_set<std::uint64_t> fixed_pipelines;
  std::string refusal;
  std::uint32_t refuse_after = 0;
  bool drawn_said = false;
  bool fixed_said = false;
};

State& TheState() {
  static State* state = new State();
  return *state;
}

std::atomic<bool> g_allowed{true};
std::atomic<bool> g_refused{false};
std::atomic<bool> g_active{false};
std::atomic<std::uint64_t> g_fixed{0};

std::uint64_t Bit(std::uint64_t key) { return 1ull << ((key * 0x9E3779B97F4A7C15ull) >> 58); }

void RebuildFixedLocked(State& state) {
  std::uint64_t bits = 0;
  for (const std::uint64_t key : state.fixed_pipelines) bits |= Bit(key);
  g_fixed.store(bits, std::memory_order_release);
}

void RefuseLocked(State& state, const std::string& why) {
  if (g_refused.exchange(true, std::memory_order_acq_rel)) return;
  state.refusal = why;
  for (auto& swapchain : state.swapchains) swapchain.second.stale = true;
  Log("resolution scale: Roblox's last step goes back to the game's own size, stretched by the graphics driver: %s",
      why.c_str());
}

std::int32_t Edge(std::int64_t value, std::uint32_t window, std::uint32_t guest) {
  const double scaled = std::round(static_cast<double>(value) * static_cast<double>(window) / static_cast<double>(guest));
  const double most = static_cast<double>(std::numeric_limits<std::int32_t>::max());
  const double least = static_cast<double>(std::numeric_limits<std::int32_t>::min());
  return static_cast<std::int32_t>(std::min(std::max(scaled, least), most));
}

bool StandsStill(const VkGraphicsPipelineCreateInfo& info) {
  if (info.pViewportState == nullptr) return false;
  if (info.pRasterizationState != nullptr && info.pRasterizationState->rasterizerDiscardEnable == VK_TRUE) return false;
  bool viewport = false;
  bool scissor = false;
  if (info.pDynamicState != nullptr && info.pDynamicState->pDynamicStates != nullptr) {
    for (std::uint32_t i = 0; i < info.pDynamicState->dynamicStateCount; ++i) {
      const VkDynamicState state = info.pDynamicState->pDynamicStates[i];
      viewport = viewport || state == VK_DYNAMIC_STATE_VIEWPORT || state == VK_DYNAMIC_STATE_VIEWPORT_WITH_COUNT;
      scissor = scissor || state == VK_DYNAMIC_STATE_SCISSOR || state == VK_DYNAMIC_STATE_SCISSOR_WITH_COUNT;
    }
  }
  return !viewport || !scissor;
}

void RememberWindowSizeImages(VkSwapchainKHR swapchain, std::uint32_t count, const VkImage* images) {
  State& state = TheState();
  std::lock_guard<std::mutex> lock(state.mutex);
  const auto known = state.swapchains.find(Key(swapchain));
  if (known == state.swapchains.end()) return;
  for (const std::uint64_t image : known->second.images) state.images.erase(image);
  known->second.images.clear();
  for (std::uint32_t i = 0; i < count; ++i) {
    if (images[i] == VK_NULL_HANDLE) continue;
    known->second.images.push_back(Key(images[i]));
    state.images[Key(images[i])] = Key(swapchain);
  }
}

void ForgetWindowSizeSwapchain(VkSwapchainKHR swapchain) {
  State& state = TheState();
  std::lock_guard<std::mutex> lock(state.mutex);
  const auto known = state.swapchains.find(Key(swapchain));
  if (known == state.swapchains.end()) return;
  for (const std::uint64_t image : known->second.images) state.images.erase(image);
  state.swapchains.erase(known);
  for (auto it = state.views.begin(); it != state.views.end();) {
    it = it->second == Key(swapchain) ? state.views.erase(it) : std::next(it);
  }
  for (auto it = state.frames.begin(); it != state.frames.end();) {
    it = it->second.swapchain == Key(swapchain) ? state.frames.erase(it) : std::next(it);
  }
  if (state.swapchains.empty()) {
    state.commands.clear();
    g_active.store(false, std::memory_order_release);
  }
}

bool WindowSizeViewports(VkCommandBuffer commands, std::uint32_t first, std::uint32_t count, const VkViewport* viewports,
                         VkViewport* larger) {
  State& state = TheState();
  std::lock_guard<std::mutex> lock(state.mutex);
  Commands& record = state.commands[Key(commands)];
  for (std::uint32_t i = 0; i < count && first + i < kMostWindowSizeViewports; ++i) {
    record.viewports[first + i] = viewports[i];
    record.viewports_set |= 1u << (first + i);
  }
  if (!record.larger) return false;
  if (count > kMostWindowSizeViewports) {
    RefuseLocked(state, "Roblox sets more viewports at once than expected");
    return false;
  }
  for (std::uint32_t i = 0; i < count; ++i) larger[i] = WindowSizeViewport(record.scale, viewports[i]);
  return true;
}

bool WindowSizeScissors(VkCommandBuffer commands, std::uint32_t first, std::uint32_t count, const VkRect2D* scissors,
                        VkRect2D* larger) {
  State& state = TheState();
  std::lock_guard<std::mutex> lock(state.mutex);
  Commands& record = state.commands[Key(commands)];
  for (std::uint32_t i = 0; i < count && first + i < kMostWindowSizeViewports; ++i) {
    record.scissors[first + i] = scissors[i];
    record.scissors_set |= 1u << (first + i);
  }
  if (!record.larger) return false;
  if (count > kMostWindowSizeViewports) {
    RefuseLocked(state, "Roblox sets more scissors at once than expected");
    return false;
  }
  for (std::uint32_t i = 0; i < count; ++i) larger[i] = WindowSizeRect(record.scale, scissors[i]);
  return true;
}

bool WindowSizePassScale(VkCommandBuffer commands, WindowSizeScale* scale) {
  State& state = TheState();
  std::lock_guard<std::mutex> lock(state.mutex);
  const auto record = state.commands.find(Key(commands));
  if (record == state.commands.end() || !record->second.larger) return false;
  *scale = record->second.scale;
  return true;
}

void SetAgain(VkCommandBuffer commands, const Commands& record, bool larger) {
  for (std::uint32_t i = 0; i < kMostWindowSizeViewports; ++i) {
    if ((record.viewports_set & (1u << i)) != 0) {
      const VkViewport viewport = larger ? WindowSizeViewport(record.scale, record.viewports[i]) : record.viewports[i];
      ELIXIR_VK_HOST(vkCmdSetViewport)(commands, i, 1, &viewport);
    }
    if ((record.scissors_set & (1u << i)) != 0) {
      const VkRect2D scissor = larger ? WindowSizeRect(record.scale, record.scissors[i]) : record.scissors[i];
      ELIXIR_VK_HOST(vkCmdSetScissor)(commands, i, 1, &scissor);
    }
  }
}

void EndWindowSizePass(VkCommandBuffer commands) {
  Commands copy;
  {
    State& state = TheState();
    std::lock_guard<std::mutex> lock(state.mutex);
    const auto record = state.commands.find(Key(commands));
    if (record == state.commands.end() || !record->second.larger) return;
    record->second.larger = false;
    copy = record->second;
  }
  SetAgain(commands, copy, false);
}

bool PlanFrame(State& state, const VkFramebufferCreateInfo& info, VkFramebufferCreateInfo* larger, Frame* made) {
  std::lock_guard<std::mutex> lock(state.mutex);
  std::uint64_t shown = 0;
  std::uint32_t found = 0;
  bool mixed = false;
  for (std::uint32_t i = 0; i < info.attachmentCount; ++i) {
    const auto view = state.views.find(Key(info.pAttachments[i]));
    if (view == state.views.end()) continue;
    mixed = mixed || (found != 0 && view->second != shown);
    shown = view->second;
    ++found;
  }
  if (found == 0) return false;
  const auto swapchain = state.swapchains.find(shown);
  if (swapchain == state.swapchains.end()) return false;
  const WindowSizeScale& known = swapchain->second.scale;
  if (mixed || found != info.attachmentCount) {
    RefuseLocked(state, "a step of Roblox's draws into the picture shown and into a picture of its own at once");
    return false;
  }
  if (info.width != known.guest.width || info.height != known.guest.height || info.layers != 1) {
    char why[160];
    std::snprintf(why, sizeof(why), "a step of Roblox's draws into the picture shown at %u x %u, not at %u x %u",
                  info.width, info.height, known.guest.width, known.guest.height);
    RefuseLocked(state, why);
    return false;
  }
  larger->width = known.window.width;
  larger->height = known.window.height;
  made->scale = known;
  made->swapchain = shown;
  return true;
}

void NoteWindowSizeCount(const char* what) {
  State& state = TheState();
  std::lock_guard<std::mutex> lock(state.mutex);
  RefuseLocked(state, std::string("Roblox sets its ") + what + " in a way that is not resized");
}

}

VkViewport WindowSizeViewport(const WindowSizeScale& scale, const VkViewport& viewport) {
  if (!scale.Usable()) return viewport;
  VkViewport larger = viewport;
  const double across = static_cast<double>(scale.window.width);
  const double down = static_cast<double>(scale.window.height);
  larger.x = static_cast<float>(static_cast<double>(viewport.x) * across / static_cast<double>(scale.guest.width));
  larger.width = static_cast<float>(static_cast<double>(viewport.width) * across / static_cast<double>(scale.guest.width));
  larger.y = static_cast<float>(static_cast<double>(viewport.y) * down / static_cast<double>(scale.guest.height));
  larger.height =
      static_cast<float>(static_cast<double>(viewport.height) * down / static_cast<double>(scale.guest.height));
  return larger;
}

VkRect2D WindowSizeRect(const WindowSizeScale& scale, const VkRect2D& rect) {
  if (!scale.Usable()) return rect;
  const std::int32_t left = Edge(rect.offset.x, scale.window.width, scale.guest.width);
  const std::int32_t top = Edge(rect.offset.y, scale.window.height, scale.guest.height);
  const std::int32_t right = Edge(static_cast<std::int64_t>(rect.offset.x) + static_cast<std::int64_t>(rect.extent.width),
                                  scale.window.width, scale.guest.width);
  const std::int32_t bottom =
      Edge(static_cast<std::int64_t>(rect.offset.y) + static_cast<std::int64_t>(rect.extent.height), scale.window.height,
           scale.guest.height);
  VkRect2D larger;
  larger.offset = VkOffset2D{left, top};
  larger.extent = VkExtent2D{static_cast<std::uint32_t>(std::max<std::int64_t>(static_cast<std::int64_t>(right) - left, 0)),
                             static_cast<std::uint32_t>(std::max<std::int64_t>(static_cast<std::int64_t>(bottom) - top, 0))};
  return larger;
}

void SetWindowSizePassAllowed(bool allowed) { g_allowed.store(allowed, std::memory_order_release); }

bool WindowSizePassUsable() {
  return g_allowed.load(std::memory_order_acquire) && !g_refused.load(std::memory_order_acquire);
}

bool WindowSizePassActive() { return g_active.load(std::memory_order_relaxed); }

void RefuseWindowSizePass(const std::string& why) {
  State& state = TheState();
  std::lock_guard<std::mutex> lock(state.mutex);
  RefuseLocked(state, why);
}

std::string WindowSizePassRefusal() {
  State& state = TheState();
  std::lock_guard<std::mutex> lock(state.mutex);
  return state.refusal;
}

void RefuseWindowSizePassAfterFrames(std::uint32_t frames) {
  State& state = TheState();
  std::lock_guard<std::mutex> lock(state.mutex);
  state.refuse_after = frames;
}

void ResetWindowSizePassForTest() {
  State& state = TheState();
  std::lock_guard<std::mutex> lock(state.mutex);
  state.swapchains.clear();
  state.images.clear();
  state.views.clear();
  state.frames.clear();
  state.commands.clear();
  state.fixed_pipelines.clear();
  state.fixed_said = false;
  state.refusal.clear();
  state.refuse_after = 0;
  state.drawn_said = false;
  g_allowed.store(true, std::memory_order_release);
  g_refused.store(false, std::memory_order_release);
  g_active.store(false, std::memory_order_release);
  g_fixed.store(0, std::memory_order_release);
}

void RememberWindowSizeSwapchain(VkSwapchainKHR swapchain, VkSurfaceKHR surface, const WindowSizeScale& scale) {
  if (swapchain == VK_NULL_HANDLE || !scale.Usable()) return;
  State& state = TheState();
  std::lock_guard<std::mutex> lock(state.mutex);
  Swapchain made;
  made.scale = scale;
  made.surface = Key(surface);
  made.stale = g_refused.load(std::memory_order_acquire);
  const auto known = state.swapchains.find(Key(swapchain));
  if (known != state.swapchains.end()) {
    for (const std::uint64_t image : known->second.images) state.images.erase(image);
  }
  state.swapchains[Key(swapchain)] = made;
  g_active.store(true, std::memory_order_release);
}

bool WindowSizeSwapchainIsStale(VkSwapchainKHR swapchain) {
  if (!g_active.load(std::memory_order_relaxed)) return false;
  State& state = TheState();
  std::lock_guard<std::mutex> lock(state.mutex);
  const auto known = state.swapchains.find(Key(swapchain));
  return known != state.swapchains.end() && known->second.stale;
}

bool WindowSizeSurfaceIsStale(VkSurfaceKHR surface) {
  if (!g_active.load(std::memory_order_relaxed)) return false;
  State& state = TheState();
  std::lock_guard<std::mutex> lock(state.mutex);
  for (const auto& swapchain : state.swapchains) {
    if (swapchain.second.stale && swapchain.second.surface == Key(surface)) return true;
  }
  return false;
}

void NoteWindowSizePresent(VkSwapchainKHR swapchain) {
  if (!g_active.load(std::memory_order_relaxed)) return;
  State& state = TheState();
  std::lock_guard<std::mutex> lock(state.mutex);
  const auto known = state.swapchains.find(Key(swapchain));
  if (known == state.swapchains.end()) return;
  ++known->second.presented;
  if (state.refuse_after != 0 && known->second.presented == state.refuse_after) {
    RefuseLocked(state, "a test asked for it");
  }
}

void RememberWindowSizeView(VkImageView view, const VkImageViewCreateInfo& info) {
  if (!g_active.load(std::memory_order_relaxed) || view == VK_NULL_HANDLE) return;
  State& state = TheState();
  std::lock_guard<std::mutex> lock(state.mutex);
  const auto image = state.images.find(Key(info.image));
  if (image == state.images.end()) {
    state.views.erase(Key(view));
  } else {
    state.views[Key(view)] = image->second;
  }
}

void ForgetWindowSizeView(VkImageView view) {
  if (!g_active.load(std::memory_order_relaxed)) return;
  State& state = TheState();
  std::lock_guard<std::mutex> lock(state.mutex);
  state.views.erase(Key(view));
}

bool CreateWindowSizeFrame(VkDevice device, const VkFramebufferCreateInfo& info, VkFramebuffer* frame,
                           VkResult* result) {
  if (!g_active.load(std::memory_order_relaxed) || frame == nullptr || result == nullptr) return false;
  if ((info.flags & VK_FRAMEBUFFER_CREATE_IMAGELESS_BIT) != 0 || info.pAttachments == nullptr) return false;
  State& state = TheState();
  VkFramebufferCreateInfo larger = info;
  Frame made;
  if (!PlanFrame(state, info, &larger, &made)) return false;
  const VkResult created = ELIXIR_VK_HOST(vkCreateFramebuffer)(device, &larger, nullptr, frame);
  std::lock_guard<std::mutex> lock(state.mutex);
  if (created != VK_SUCCESS) {
    char why[160];
    std::snprintf(why, sizeof(why), "the graphics driver refused a frame of the window's size for Roblox's last step (%d)",
                  static_cast<int>(created));
    RefuseLocked(state, why);
    return false;
  }
  state.frames[Key(*frame)] = made;
  *result = created;
  return true;
}

void ForgetWindowSizeFrame(VkFramebuffer frame) {
  if (!g_active.load(std::memory_order_relaxed)) return;
  State& state = TheState();
  std::lock_guard<std::mutex> lock(state.mutex);
  state.frames.erase(Key(frame));
}

bool WindowSizeFrameScale(VkFramebuffer frame, WindowSizeScale* scale) {
  if (!g_active.load(std::memory_order_relaxed) || frame == VK_NULL_HANDLE) return false;
  State& state = TheState();
  std::lock_guard<std::mutex> lock(state.mutex);
  const auto known = state.frames.find(Key(frame));
  if (known == state.frames.end()) return false;
  if (scale != nullptr) *scale = known->second.scale;
  return true;
}

bool BeginWindowSizePass(VkCommandBuffer commands, const VkRenderPassBeginInfo& begin, VkRenderPassBeginInfo* larger) {
  if (!g_active.load(std::memory_order_relaxed) || larger == nullptr) return false;
  State& state = TheState();
  std::lock_guard<std::mutex> lock(state.mutex);
  Commands& record = state.commands[Key(commands)];
  record.larger = false;
  for (const VkBaseInStructure* next = static_cast<const VkBaseInStructure*>(begin.pNext); next != nullptr;
       next = next->pNext) {
    if (next->sType != VK_STRUCTURE_TYPE_RENDER_PASS_ATTACHMENT_BEGIN_INFO) continue;
    const auto* given = reinterpret_cast<const VkRenderPassAttachmentBeginInfo*>(next);
    for (std::uint32_t i = 0; given->pAttachments != nullptr && i < given->attachmentCount; ++i) {
      if (state.views.count(Key(given->pAttachments[i])) != 0) {
        RefuseLocked(state, "Roblox names the picture shown when a step begins, not when it sets the step up");
      }
    }
  }
  const auto frame = state.frames.find(Key(begin.framebuffer));
  if (frame == state.frames.end()) return false;
  record.larger = true;
  record.scale = frame->second.scale;
  *larger = begin;
  larger->renderArea = WindowSizeRect(record.scale, begin.renderArea);
  if (!state.drawn_said) {
    state.drawn_said = true;
    Log("resolution scale: Roblox's last step and its interface are drawn at the window's size, %u x %u; the game "
        "itself stays at %u x %u",
        record.scale.window.width, record.scale.window.height, record.scale.guest.width, record.scale.guest.height);
  }
  return true;
}

void WindowSizePassBegun(VkCommandBuffer commands) {
  Commands copy;
  {
    State& state = TheState();
    std::lock_guard<std::mutex> lock(state.mutex);
    const auto record = state.commands.find(Key(commands));
    if (record == state.commands.end() || !record->second.larger) return;
    copy = record->second;
  }
  SetAgain(commands, copy, true);
}

void NoteWindowSizeRendering(const VkRenderingInfo& info) {
  if (!g_active.load(std::memory_order_relaxed)) return;
  State& state = TheState();
  std::lock_guard<std::mutex> lock(state.mutex);
  bool shown = false;
  for (std::uint32_t i = 0; info.pColorAttachments != nullptr && i < info.colorAttachmentCount; ++i) {
    shown = shown || state.views.count(Key(info.pColorAttachments[i].imageView)) != 0 ||
            state.views.count(Key(info.pColorAttachments[i].resolveImageView)) != 0;
  }
  if (shown) RefuseLocked(state, "Roblox draws into the picture shown without a step set up beforehand");
}

void NoteWindowSizePipelines(std::uint32_t count, const VkGraphicsPipelineCreateInfo* infos,
                             const VkPipeline* pipelines) {
  if (infos == nullptr || pipelines == nullptr) return;
  for (std::uint32_t i = 0; i < count; ++i) {
    if (pipelines[i] == VK_NULL_HANDLE) continue;
    const bool still = StandsStill(infos[i]);
    if (!still && (g_fixed.load(std::memory_order_relaxed) & Bit(Key(pipelines[i]))) == 0) continue;
    State& state = TheState();
    std::lock_guard<std::mutex> lock(state.mutex);
    if (still) {
      if (!state.fixed_said) {
        state.fixed_said = true;
        Log("resolution scale: Roblox makes pipelines whose viewport cannot be changed; the larger last step is given "
            "up if one of them is used in it");
      }
      state.fixed_pipelines.insert(Key(pipelines[i]));
    } else {
      state.fixed_pipelines.erase(Key(pipelines[i]));
    }
    RebuildFixedLocked(state);
  }
}

void ForgetWindowSizePipeline(VkPipeline pipeline) {
  if ((g_fixed.load(std::memory_order_relaxed) & Bit(Key(pipeline))) == 0) return;
  State& state = TheState();
  std::lock_guard<std::mutex> lock(state.mutex);
  if (state.fixed_pipelines.erase(Key(pipeline)) != 0) RebuildFixedLocked(state);
}

void NoteWindowSizeBind(VkCommandBuffer commands, VkPipeline pipeline) {
  if ((g_fixed.load(std::memory_order_relaxed) & Bit(Key(pipeline))) == 0 ||
      !g_active.load(std::memory_order_relaxed)) {
    return;
  }
  State& state = TheState();
  std::lock_guard<std::mutex> lock(state.mutex);
  if (state.fixed_pipelines.count(Key(pipeline)) == 0) return;
  const auto record = state.commands.find(Key(commands));
  if (record == state.commands.end() || !record->second.larger) return;
  RefuseLocked(state, "Roblox's last step uses a pipeline whose viewport cannot be changed");
}

void NoteWindowSizeTransfer(VkImage image, const char* what) {
  if (!g_active.load(std::memory_order_relaxed)) return;
  State& state = TheState();
  std::lock_guard<std::mutex> lock(state.mutex);
  if (state.images.count(Key(image)) == 0) return;
  RefuseLocked(state, std::string("Roblox ") + what + " the picture shown outside a drawing step");
}

void NoteWindowSizeExecute(VkCommandBuffer commands) {
  if (!g_active.load(std::memory_order_relaxed)) return;
  State& state = TheState();
  std::lock_guard<std::mutex> lock(state.mutex);
  const auto record = state.commands.find(Key(commands));
  if (record == state.commands.end() || !record->second.larger) return;
  RefuseLocked(state, "Roblox draws its last step from a secondary command buffer");
}

void ForgetWindowSizeCommands(VkCommandBuffer commands) {
  if (!g_active.load(std::memory_order_relaxed)) return;
  State& state = TheState();
  std::lock_guard<std::mutex> lock(state.mutex);
  state.commands.erase(Key(commands));
}

}

namespace vk = elixir::vulkan;

extern "C" {

ELIXIR_SYSV VkResult elixir_vk_intercept_vkGetSwapchainImagesKHR(VkDevice device, VkSwapchainKHR swapchain,
                                                                 uint32_t* pSwapchainImageCount,
                                                                 VkImage* pSwapchainImages) {
  const VkResult result =
      ELIXIR_VK_HOST(vkGetSwapchainImagesKHR)(device, swapchain, pSwapchainImageCount, pSwapchainImages);
  if ((result == VK_SUCCESS || result == VK_INCOMPLETE) && pSwapchainImages != nullptr &&
      pSwapchainImageCount != nullptr && vk::WindowSizePassActive()) {
    vk::RememberWindowSizeImages(swapchain, *pSwapchainImageCount, pSwapchainImages);
  }
  return result;
}

ELIXIR_SYSV void elixir_vk_intercept_vkDestroySwapchainKHR(VkDevice device, VkSwapchainKHR swapchain,
                                                           const VkAllocationCallbacks*) {
  if (vk::WindowSizePassActive()) vk::ForgetWindowSizeSwapchain(swapchain);
  if (vk::MaxFrameLatency()) vk::ForgetPresentWait(device, swapchain);
  ELIXIR_VK_HOST(vkDestroySwapchainKHR)(device, swapchain, nullptr);
}

ELIXIR_SYSV VkResult elixir_vk_intercept_vkCreateGraphicsPipelines(VkDevice device, VkPipelineCache pipelineCache,
                                                                   uint32_t createInfoCount,
                                                                   const VkGraphicsPipelineCreateInfo* pCreateInfos,
                                                                   const VkAllocationCallbacks*,
                                                                   VkPipeline* pPipelines) {
  const VkResult result = vk::CreateGraphicsPipelinesCached(ELIXIR_VK_HOST(vkCreateGraphicsPipelines), device,
                                                            pipelineCache, createInfoCount, pCreateInfos, pPipelines);
  if (result == VK_SUCCESS && vk::PresentStretchWanted()) {
    vk::NoteWindowSizePipelines(createInfoCount, pCreateInfos, pPipelines);
  }
  return result;
}

ELIXIR_SYSV void elixir_vk_intercept_vkDestroyPipeline(VkDevice device, VkPipeline pipeline,
                                                       const VkAllocationCallbacks*) {
  vk::ForgetWindowSizePipeline(pipeline);
  ELIXIR_VK_HOST(vkDestroyPipeline)(device, pipeline, nullptr);
}

ELIXIR_SYSV void elixir_vk_intercept_vkCmdBindPipeline(VkCommandBuffer commandBuffer,
                                                       VkPipelineBindPoint pipelineBindPoint, VkPipeline pipeline) {
  if (pipelineBindPoint == VK_PIPELINE_BIND_POINT_GRAPHICS) vk::NoteWindowSizeBind(commandBuffer, pipeline);
  ELIXIR_VK_HOST(vkCmdBindPipeline)(commandBuffer, pipelineBindPoint, pipeline);
}

ELIXIR_SYSV void elixir_vk_intercept_vkDestroyImageView(VkDevice device, VkImageView imageView,
                                                        const VkAllocationCallbacks*) {
  vk::ForgetWindowSizeView(imageView);
  ELIXIR_VK_HOST(vkDestroyImageView)(device, imageView, nullptr);
}

ELIXIR_SYSV VkResult elixir_vk_intercept_vkCreateFramebuffer(VkDevice device, const VkFramebufferCreateInfo* pCreateInfo,
                                                             const VkAllocationCallbacks*,
                                                             VkFramebuffer* pFramebuffer) {
  VkResult result = VK_SUCCESS;
  if (pCreateInfo == nullptr || !vk::CreateWindowSizeFrame(device, *pCreateInfo, pFramebuffer, &result)) {
    result = ELIXIR_VK_HOST(vkCreateFramebuffer)(device, pCreateInfo, nullptr, pFramebuffer);
  }
  return result;
}

ELIXIR_SYSV void elixir_vk_intercept_vkDestroyFramebuffer(VkDevice device, VkFramebuffer framebuffer,
                                                          const VkAllocationCallbacks*) {
  vk::ForgetWindowSizeFrame(framebuffer);
  ELIXIR_VK_HOST(vkDestroyFramebuffer)(device, framebuffer, nullptr);
}

ELIXIR_SYSV void elixir_vk_intercept_vkCmdBeginRenderPass(VkCommandBuffer commandBuffer,
                                                          const VkRenderPassBeginInfo* pRenderPassBegin,
                                                          VkSubpassContents contents) {
  VkRenderPassBeginInfo larger;
  if (pRenderPassBegin != nullptr && vk::BeginWindowSizePass(commandBuffer, *pRenderPassBegin, &larger)) {
    ELIXIR_VK_HOST(vkCmdBeginRenderPass)(commandBuffer, &larger, contents);
    vk::WindowSizePassBegun(commandBuffer);
    return;
  }
  ELIXIR_VK_HOST(vkCmdBeginRenderPass)(commandBuffer, pRenderPassBegin, contents);
}

ELIXIR_SYSV void elixir_vk_intercept_vkCmdBeginRenderPass2(VkCommandBuffer commandBuffer,
                                                           const VkRenderPassBeginInfo* pRenderPassBegin,
                                                           const VkSubpassBeginInfo* pSubpassBeginInfo) {
  VkRenderPassBeginInfo larger;
  if (pRenderPassBegin != nullptr && vk::BeginWindowSizePass(commandBuffer, *pRenderPassBegin, &larger)) {
    ELIXIR_VK_HOST(vkCmdBeginRenderPass2)(commandBuffer, &larger, pSubpassBeginInfo);
    vk::WindowSizePassBegun(commandBuffer);
    return;
  }
  ELIXIR_VK_HOST(vkCmdBeginRenderPass2)(commandBuffer, pRenderPassBegin, pSubpassBeginInfo);
}

ELIXIR_SYSV void elixir_vk_intercept_vkCmdBeginRenderPass2KHR(VkCommandBuffer commandBuffer,
                                                              const VkRenderPassBeginInfo* pRenderPassBegin,
                                                              const VkSubpassBeginInfo* pSubpassBeginInfo) {
  VkRenderPassBeginInfo larger;
  if (pRenderPassBegin != nullptr && vk::BeginWindowSizePass(commandBuffer, *pRenderPassBegin, &larger)) {
    ELIXIR_VK_HOST(vkCmdBeginRenderPass2KHR)(commandBuffer, &larger, pSubpassBeginInfo);
    vk::WindowSizePassBegun(commandBuffer);
    return;
  }
  ELIXIR_VK_HOST(vkCmdBeginRenderPass2KHR)(commandBuffer, pRenderPassBegin, pSubpassBeginInfo);
}

ELIXIR_SYSV void elixir_vk_intercept_vkCmdBeginRendering(VkCommandBuffer commandBuffer,
                                                         const VkRenderingInfo* pRenderingInfo) {
  if (pRenderingInfo != nullptr) vk::NoteWindowSizeRendering(*pRenderingInfo);
  ELIXIR_VK_HOST(vkCmdBeginRendering)(commandBuffer, pRenderingInfo);
}

ELIXIR_SYSV void elixir_vk_intercept_vkCmdBeginRenderingKHR(VkCommandBuffer commandBuffer,
                                                            const VkRenderingInfo* pRenderingInfo) {
  if (pRenderingInfo != nullptr) vk::NoteWindowSizeRendering(*pRenderingInfo);
  ELIXIR_VK_HOST(vkCmdBeginRenderingKHR)(commandBuffer, pRenderingInfo);
}

ELIXIR_SYSV void elixir_vk_intercept_vkCmdSetViewport(VkCommandBuffer commandBuffer, uint32_t firstViewport,
                                                      uint32_t viewportCount, const VkViewport* pViewports) {
  VkViewport larger[vk::kMostWindowSizeViewports];
  if (vk::WindowSizePassActive() && pViewports != nullptr && viewportCount != 0 &&
      vk::WindowSizeViewports(commandBuffer, firstViewport, viewportCount, pViewports, larger)) {
    ELIXIR_VK_HOST(vkCmdSetViewport)(commandBuffer, firstViewport, viewportCount, larger);
    return;
  }
  ELIXIR_VK_HOST(vkCmdSetViewport)(commandBuffer, firstViewport, viewportCount, pViewports);
}

ELIXIR_SYSV void elixir_vk_intercept_vkCmdSetScissor(VkCommandBuffer commandBuffer, uint32_t firstScissor,
                                                     uint32_t scissorCount, const VkRect2D* pScissors) {
  VkRect2D larger[vk::kMostWindowSizeViewports];
  if (vk::WindowSizePassActive() && pScissors != nullptr && scissorCount != 0 &&
      vk::WindowSizeScissors(commandBuffer, firstScissor, scissorCount, pScissors, larger)) {
    ELIXIR_VK_HOST(vkCmdSetScissor)(commandBuffer, firstScissor, scissorCount, larger);
    return;
  }
  ELIXIR_VK_HOST(vkCmdSetScissor)(commandBuffer, firstScissor, scissorCount, pScissors);
}

ELIXIR_SYSV void elixir_vk_intercept_vkCmdSetViewportWithCount(VkCommandBuffer commandBuffer, uint32_t viewportCount,
                                                               const VkViewport* pViewports) {
  if (vk::WindowSizePassActive()) vk::NoteWindowSizeCount("viewports");
  ELIXIR_VK_HOST(vkCmdSetViewportWithCount)(commandBuffer, viewportCount, pViewports);
}

ELIXIR_SYSV void elixir_vk_intercept_vkCmdSetViewportWithCountEXT(VkCommandBuffer commandBuffer,
                                                                  uint32_t viewportCount,
                                                                  const VkViewport* pViewports) {
  if (vk::WindowSizePassActive()) vk::NoteWindowSizeCount("viewports");
  ELIXIR_VK_HOST(vkCmdSetViewportWithCountEXT)(commandBuffer, viewportCount, pViewports);
}

ELIXIR_SYSV void elixir_vk_intercept_vkCmdSetScissorWithCount(VkCommandBuffer commandBuffer, uint32_t scissorCount,
                                                              const VkRect2D* pScissors) {
  if (vk::WindowSizePassActive()) vk::NoteWindowSizeCount("scissors");
  ELIXIR_VK_HOST(vkCmdSetScissorWithCount)(commandBuffer, scissorCount, pScissors);
}

ELIXIR_SYSV void elixir_vk_intercept_vkCmdSetScissorWithCountEXT(VkCommandBuffer commandBuffer, uint32_t scissorCount,
                                                                 const VkRect2D* pScissors) {
  if (vk::WindowSizePassActive()) vk::NoteWindowSizeCount("scissors");
  ELIXIR_VK_HOST(vkCmdSetScissorWithCountEXT)(commandBuffer, scissorCount, pScissors);
}

ELIXIR_SYSV void elixir_vk_intercept_vkCmdEndRenderPass(VkCommandBuffer commandBuffer) {
  ELIXIR_VK_HOST(vkCmdEndRenderPass)(commandBuffer);
  if (vk::WindowSizePassActive()) vk::EndWindowSizePass(commandBuffer);
}

ELIXIR_SYSV void elixir_vk_intercept_vkCmdEndRenderPass2(VkCommandBuffer commandBuffer,
                                                         const VkSubpassEndInfo* pSubpassEndInfo) {
  ELIXIR_VK_HOST(vkCmdEndRenderPass2)(commandBuffer, pSubpassEndInfo);
  if (vk::WindowSizePassActive()) vk::EndWindowSizePass(commandBuffer);
}

ELIXIR_SYSV void elixir_vk_intercept_vkCmdEndRenderPass2KHR(VkCommandBuffer commandBuffer,
                                                            const VkSubpassEndInfo* pSubpassEndInfo) {
  ELIXIR_VK_HOST(vkCmdEndRenderPass2KHR)(commandBuffer, pSubpassEndInfo);
  if (vk::WindowSizePassActive()) vk::EndWindowSizePass(commandBuffer);
}

ELIXIR_SYSV void elixir_vk_intercept_vkCmdClearAttachments(VkCommandBuffer commandBuffer, uint32_t attachmentCount,
                                                           const VkClearAttachment* pAttachments, uint32_t rectCount,
                                                           const VkClearRect* pRects) {
  vk::WindowSizeScale scale;
  if (vk::WindowSizePassActive() && pRects != nullptr && rectCount != 0 &&
      vk::WindowSizePassScale(commandBuffer, &scale)) {
    std::vector<VkClearRect> larger(pRects, pRects + rectCount);
    for (VkClearRect& rect : larger) rect.rect = vk::WindowSizeRect(scale, rect.rect);
    ELIXIR_VK_HOST(vkCmdClearAttachments)(commandBuffer, attachmentCount, pAttachments, rectCount, larger.data());
    return;
  }
  ELIXIR_VK_HOST(vkCmdClearAttachments)(commandBuffer, attachmentCount, pAttachments, rectCount, pRects);
}

ELIXIR_SYSV void elixir_vk_intercept_vkCmdBlitImage(VkCommandBuffer commandBuffer, VkImage srcImage,
                                                    VkImageLayout srcImageLayout, VkImage dstImage,
                                                    VkImageLayout dstImageLayout, uint32_t regionCount,
                                                    const VkImageBlit* pRegions, VkFilter filter) {
  if (vk::WindowSizePassActive()) {
    vk::NoteWindowSizeTransfer(srcImage, "copies from");
    vk::NoteWindowSizeTransfer(dstImage, "copies into");
  }
  ELIXIR_VK_HOST(vkCmdBlitImage)(commandBuffer, srcImage, srcImageLayout, dstImage, dstImageLayout, regionCount,
                                 pRegions, filter);
}

ELIXIR_SYSV void elixir_vk_intercept_vkCmdBlitImage2(VkCommandBuffer commandBuffer,
                                                     const VkBlitImageInfo2* pBlitImageInfo) {
  if (vk::WindowSizePassActive() && pBlitImageInfo != nullptr) {
    vk::NoteWindowSizeTransfer(pBlitImageInfo->srcImage, "copies from");
    vk::NoteWindowSizeTransfer(pBlitImageInfo->dstImage, "copies into");
  }
  ELIXIR_VK_HOST(vkCmdBlitImage2)(commandBuffer, pBlitImageInfo);
}

ELIXIR_SYSV void elixir_vk_intercept_vkCmdBlitImage2KHR(VkCommandBuffer commandBuffer,
                                                        const VkBlitImageInfo2* pBlitImageInfo) {
  if (vk::WindowSizePassActive() && pBlitImageInfo != nullptr) {
    vk::NoteWindowSizeTransfer(pBlitImageInfo->srcImage, "copies from");
    vk::NoteWindowSizeTransfer(pBlitImageInfo->dstImage, "copies into");
  }
  ELIXIR_VK_HOST(vkCmdBlitImage2KHR)(commandBuffer, pBlitImageInfo);
}

ELIXIR_SYSV void elixir_vk_intercept_vkCmdResolveImage(VkCommandBuffer commandBuffer, VkImage srcImage,
                                                       VkImageLayout srcImageLayout, VkImage dstImage,
                                                       VkImageLayout dstImageLayout, uint32_t regionCount,
                                                       const VkImageResolve* pRegions) {
  if (vk::WindowSizePassActive()) vk::NoteWindowSizeTransfer(dstImage, "resolves into");
  ELIXIR_VK_HOST(vkCmdResolveImage)(commandBuffer, srcImage, srcImageLayout, dstImage, dstImageLayout, regionCount,
                                    pRegions);
}

ELIXIR_SYSV void elixir_vk_intercept_vkCmdResolveImage2(VkCommandBuffer commandBuffer,
                                                        const VkResolveImageInfo2* pResolveImageInfo) {
  if (vk::WindowSizePassActive() && pResolveImageInfo != nullptr) {
    vk::NoteWindowSizeTransfer(pResolveImageInfo->dstImage, "resolves into");
  }
  ELIXIR_VK_HOST(vkCmdResolveImage2)(commandBuffer, pResolveImageInfo);
}

ELIXIR_SYSV void elixir_vk_intercept_vkCmdResolveImage2KHR(VkCommandBuffer commandBuffer,
                                                           const VkResolveImageInfo2* pResolveImageInfo) {
  if (vk::WindowSizePassActive() && pResolveImageInfo != nullptr) {
    vk::NoteWindowSizeTransfer(pResolveImageInfo->dstImage, "resolves into");
  }
  ELIXIR_VK_HOST(vkCmdResolveImage2KHR)(commandBuffer, pResolveImageInfo);
}

}
