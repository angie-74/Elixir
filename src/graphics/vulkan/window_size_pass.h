// Copyright 2026 Elixir Project Authors
// Licensed under the Apache License, Version 2.0
#ifndef ELIXIR_GRAPHICS_VULKAN_WINDOW_SIZE_PASS_H_
#define ELIXIR_GRAPHICS_VULKAN_WINDOW_SIZE_PASS_H_

#include <cstdint>
#include <string>

#include "graphics/vulkan/vulkan_host_headers.h"

namespace elixir::vulkan {

struct WindowSizeScale {
  VkExtent2D guest{};
  VkExtent2D window{};

  bool Usable() const { return guest.width != 0 && guest.height != 0 && window.width != 0 && window.height != 0; }
  bool Differs() const { return guest.width != window.width || guest.height != window.height; }
  float Across() const { return static_cast<float>(window.width) / static_cast<float>(guest.width); }
  float Down() const { return static_cast<float>(window.height) / static_cast<float>(guest.height); }
};

constexpr std::uint32_t kMostWindowSizeViewports = 8;

VkViewport WindowSizeViewport(const WindowSizeScale& scale, const VkViewport& viewport);
VkRect2D WindowSizeRect(const WindowSizeScale& scale, const VkRect2D& rect);

void SetWindowSizePassAllowed(bool allowed);
bool WindowSizePassUsable();
bool WindowSizePassActive();
void RefuseWindowSizePass(const std::string& why);
std::string WindowSizePassRefusal();
void RefuseWindowSizePassAfterFrames(std::uint32_t frames);
void ResetWindowSizePassForTest();

void RememberWindowSizeSwapchain(VkSwapchainKHR swapchain, VkSurfaceKHR surface, const WindowSizeScale& scale);
bool WindowSizeSwapchainIsStale(VkSwapchainKHR swapchain);
bool WindowSizeSurfaceIsStale(VkSurfaceKHR surface);
void NoteWindowSizePresent(VkSwapchainKHR swapchain);
void RememberWindowSizeView(VkImageView view, const VkImageViewCreateInfo& info);
void ForgetWindowSizeView(VkImageView view);

bool CreateWindowSizeFrame(VkDevice device, const VkFramebufferCreateInfo& info, VkFramebuffer* frame,
                           VkResult* result);
void ForgetWindowSizeFrame(VkFramebuffer frame);
bool WindowSizeFrameScale(VkFramebuffer frame, WindowSizeScale* scale);

bool BeginWindowSizePass(VkCommandBuffer commands, const VkRenderPassBeginInfo& begin, VkRenderPassBeginInfo* larger);
void WindowSizePassBegun(VkCommandBuffer commands);
void NoteWindowSizeRendering(const VkRenderingInfo& info);
void NoteWindowSizePipelines(std::uint32_t count, const VkGraphicsPipelineCreateInfo* infos,
                             const VkPipeline* pipelines);
void ForgetWindowSizePipeline(VkPipeline pipeline);
void NoteWindowSizeBind(VkCommandBuffer commands, VkPipeline pipeline);
void NoteWindowSizeTransfer(VkImage image, const char* what);
void NoteWindowSizeExecute(VkCommandBuffer commands);
void ForgetWindowSizeCommands(VkCommandBuffer commands);

}

#endif
