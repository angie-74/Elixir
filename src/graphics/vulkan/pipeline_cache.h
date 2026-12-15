#pragma once

#include <filesystem>

#include "graphics/vulkan/vulkan_host_headers.h"

namespace elixir::vulkan {

void ConfigurePipelineCache(const std::filesystem::path& directory);
void RegisterPipelineCache(VkDevice device, VkPhysicalDevice physical, PFN_vkGetDeviceProcAddr resolver);
void ForgetPipelineCache(VkDevice device);

VkResult CreateGraphicsPipelinesCached(PFN_vkCreateGraphicsPipelines create, VkDevice device, VkPipelineCache supplied,
                                       uint32_t count, const VkGraphicsPipelineCreateInfo* infos, VkPipeline* pipelines);
VkResult CreateComputePipelinesCached(PFN_vkCreateComputePipelines create, VkDevice device, VkPipelineCache supplied,
                                       uint32_t count, const VkComputePipelineCreateInfo* infos, VkPipeline* pipelines);

}
