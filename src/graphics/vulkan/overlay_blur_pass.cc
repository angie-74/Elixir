#include "graphics/vulkan/overlay_blur.h"

#include <algorithm>

namespace elixir::vulkan {

void RecordOverlayBlur(VkCommandBuffer commands, VkImage scene, VkExtent2D extent, VkImage scratch,
                       unsigned levels, VkImageLayout layout, PFN_vkCmdPipelineBarrier barrier, PFN_vkCmdBlitImage blit) {
  if (!commands || !scene || !scratch || !barrier || !blit || levels == 0 || levels > 4 ||
      extent.width < 16 || extent.height < 16) return;
  constexpr auto read = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL;
  constexpr auto write = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
  constexpr auto transfer = VK_PIPELINE_STAGE_TRANSFER_BIT;
  const auto transition = [](VkImage image, unsigned mip, VkImageLayout before, VkImageLayout after) {
    VkImageMemoryBarrier change{VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER};
    change.srcQueueFamilyIndex = change.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    change.image = image;
    change.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, mip, 1, 0, 1};
    change.oldLayout = before;
    change.newLayout = after;
    change.srcAccessMask = before == read ? VK_ACCESS_TRANSFER_READ_BIT :
                           before == write ? VK_ACCESS_TRANSFER_WRITE_BIT :
                           before == VK_IMAGE_LAYOUT_UNDEFINED ? 0 : VK_ACCESS_MEMORY_WRITE_BIT;
    change.dstAccessMask = after == read ? VK_ACCESS_TRANSFER_READ_BIT :
                           after == write ? VK_ACCESS_TRANSFER_WRITE_BIT :
                           after == VK_IMAGE_LAYOUT_GENERAL ? VK_ACCESS_MEMORY_READ_BIT : 0;
    return change;
  };
  const auto image = [&](unsigned level) { return level == 0 ? scene : scratch; };
  const auto mip = [](unsigned level) { return level == 0 ? 0u : level - 1; };
  const auto corner = [&](unsigned level) {
    return VkOffset3D{static_cast<int>(extent.width >> level), static_cast<int>(extent.height >> level), 1};
  };
  const auto step = [&](unsigned from, unsigned to) {
    VkImageMemoryBarrier changes[] = {
        transition(image(from), mip(from), from == 0 ? layout : write, read),
        transition(image(to), mip(to), from < to ? VK_IMAGE_LAYOUT_UNDEFINED : read, write)};
    barrier(commands, from == 0 ? VK_PIPELINE_STAGE_ALL_COMMANDS_BIT : transfer, transfer, 0,
            0, nullptr, 0, nullptr, 2, changes);
    VkImageBlit region{};
    region.srcSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, mip(from), 0, 1};
    region.dstSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, mip(to), 0, 1};
    region.srcOffsets[1] = corner(from);
    region.dstOffsets[1] = corner(to);
    blit(commands, image(from), read, image(to), write, 1, &region, VK_FILTER_LINEAR);
  };
  for (unsigned i = 0; i < levels; ++i) step(i, i + 1);
  for (unsigned i = levels; i > 0; --i) step(i, i - 1);
  const auto finish = transition(scene, 0, write, layout);
  barrier(commands, transfer, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, 0, 0, nullptr, 0, nullptr, 1, &finish);
}

}
