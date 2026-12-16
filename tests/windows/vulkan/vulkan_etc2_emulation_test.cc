// Copyright 2026 Elixir Project Authors
// Licensed under the Apache License, Version 2.0
//
// Ported from Mocktail's tests/vulkan_etc2_emulation_test.cc (Apache-2.0).
// Modified by Elixir.
#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <memory>
#include <mutex>
#include <thread>
#include <type_traits>
#include <unordered_map>
#include <vector>

#include <gtest/gtest.h>

#include "abi/sysv_abi.h"
#include "graphics/vulkan/etc2_emulation.h"
#include "graphics/vulkan/etc2_gpu.h"
#include "graphics/vulkan/guest_vulkan.h"
#include "graphics/vulkan/generated/vk_sysv_thunks.h"
#include "graphics/vulkan/texture_override.h"

namespace {

namespace vk = elixir::vulkan;
namespace gen = elixir::vulkan::generated;
using vk::EtcFormat;

template <typename T>
T Handle(std::uintptr_t value) {
  if constexpr (std::is_pointer_v<T>) {
    return reinterpret_cast<T>(value);
  } else {
    return static_cast<T>(value);
  }
}

void SetEnv(const char* name, const char* value) { _putenv_s(name, value != nullptr ? value : ""); }

TEST(Etc2TranscodeTest, ParallelBcRowsMatchSerialRowsAtPartialBlockEdges) {
  constexpr std::uint32_t width = 157, height = 57;
  constexpr std::size_t columns = (width + 3) / 4, rows = (height + 3) / 4;
  for (const auto format : {EtcFormat::kEtc2Rgb8, EtcFormat::kEtc2Rgb8A1, EtcFormat::kEtc2Rgba8, EtcFormat::kEacR11,
                            EtcFormat::kEacR11Signed, EtcFormat::kEacRg11, EtcFormat::kEacRg11Signed}) {
    const auto input_stride = columns * vk::EtcBlockBytes(format);
    const auto output_stride = columns * vk::BcBlockBytes(format);
    std::vector<std::uint8_t> blocks(rows * input_stride);
    std::uint32_t seed = 654321;
    for (auto& b : blocks) {
      seed = 1664525u * seed + 1013904223u;
      b = static_cast<std::uint8_t>(seed >> 24);
    }
    std::vector<std::uint8_t> output(rows * output_stride, 0);
    auto reference = output;
    EXPECT_FALSE(vk::EncodeEtcImageToBc(format, blocks.data(), blocks.size() - 1, width, height, output.data(),
                                        output.size()));
    EXPECT_FALSE(vk::EncodeEtcImageToBc(format, blocks.data(), blocks.size(), width, height, output.data(),
                                        output.size() - 1));
    EXPECT_EQ(output, reference);
    ASSERT_TRUE(vk::EncodeEtcImageToBc(format, blocks.data(), blocks.size(), width, height, output.data(), output.size()));
    for (std::uint32_t row = 0; row < rows; ++row) {
      const auto valid = std::min(4u, height - 4 * row);
      ASSERT_TRUE(vk::EncodeEtcImageToBc(format, blocks.data() + input_stride * row, input_stride, width, valid,
                                         reference.data() + output_stride * row, output_stride));
    }
    EXPECT_EQ(output, reference);
  }
}

struct FakeDevice {
  inline static FakeDevice* active = nullptr;
  bool cached_memory_type = true;
  std::uint32_t memory_type_bits = 0;
  VkDeviceSize allocation_padding = 0;
  VkDeviceSize allocation_limit = VK_WHOLE_SIZE;
  std::size_t live_limit = SIZE_MAX;
  std::uint32_t exhausted_type = UINT32_MAX;
  std::uint32_t allocation_attempts = 0;
  std::atomic<std::uintptr_t> next{100};
  VkImageCreateInfo last_image{};
  std::vector<VkFormat> last_view_formats;
  VkFormat last_view_format = VK_FORMAT_UNDEFINED;
  std::uint32_t last_memory_type = UINT32_MAX;
  std::atomic<unsigned> map_calls{0};
  std::atomic<unsigned> unmap_calls{0};
  std::mutex mutex;
  std::unordered_map<VkBuffer, VkDeviceSize> sizes;
  std::unordered_map<VkBuffer, std::pair<VkDeviceMemory, VkDeviceSize>> bindings;
  std::unordered_map<VkDeviceMemory, std::vector<std::uint8_t>> memory_bytes;
  std::unordered_map<VkCommandBuffer, VkBuffer> recorded;
  std::unordered_map<VkCommandBuffer, std::vector<VkBufferImageCopy>> upload_regions;
  std::vector<VkImageCopy> image_copies;
  unsigned blit_calls = 0;
  unsigned copy2_calls = 0;

  static VkResult VKAPI_CALL CreateImage(VkDevice, const VkImageCreateInfo* info, const VkAllocationCallbacks*,
                                         VkImage* image) {
    active->last_image = *info;
    active->last_view_formats.clear();
    for (auto* node = static_cast<const VkBaseInStructure*>(info->pNext); node != nullptr; node = node->pNext) {
      if (node->sType == VK_STRUCTURE_TYPE_IMAGE_FORMAT_LIST_CREATE_INFO) {
        const auto* list = reinterpret_cast<const VkImageFormatListCreateInfo*>(node);
        active->last_view_formats.assign(list->pViewFormats, list->pViewFormats + list->viewFormatCount);
      }
    }
    active->last_image.pNext = nullptr;
    *image = Handle<VkImage>(active->next++);
    return VK_SUCCESS;
  }
  static void VKAPI_CALL DestroyImage(VkDevice, VkImage, const VkAllocationCallbacks*) {}
  static VkResult VKAPI_CALL CreateImageView(VkDevice, const VkImageViewCreateInfo* info,
                                             const VkAllocationCallbacks*, VkImageView* view) {
    active->last_view_format = info->format;
    *view = Handle<VkImageView>(active->next++);
    return VK_SUCCESS;
  }
  static VkResult VKAPI_CALL CreateBuffer(VkDevice, const VkBufferCreateInfo* info, const VkAllocationCallbacks*,
                                          VkBuffer* buffer) {
    std::lock_guard<std::mutex> lock(active->mutex);
    *buffer = Handle<VkBuffer>(active->next++);
    active->sizes[*buffer] = info->size;
    return VK_SUCCESS;
  }
  static void VKAPI_CALL Requirements(VkDevice, VkBuffer buffer, VkMemoryRequirements* requirements) {
    std::lock_guard<std::mutex> lock(active->mutex);
    *requirements = {active->sizes.at(buffer) + active->allocation_padding, 16,
                     active->memory_type_bits != 0 ? active->memory_type_bits : (active->cached_memory_type ? 3U : 1U)};
  }
  static VkResult VKAPI_CALL Allocate(VkDevice, const VkMemoryAllocateInfo* info, const VkAllocationCallbacks*,
                                      VkDeviceMemory* memory) {
    std::lock_guard<std::mutex> lock(active->mutex);
    ++active->allocation_attempts;
    if (info->allocationSize > active->allocation_limit || active->memory_bytes.size() >= active->live_limit ||
        info->memoryTypeIndex == active->exhausted_type) return VK_ERROR_OUT_OF_DEVICE_MEMORY;
    *memory = Handle<VkDeviceMemory>(active->next++);
    active->memory_bytes[*memory].resize(info->allocationSize, 0xa5);
    active->last_memory_type = info->memoryTypeIndex;
    return VK_SUCCESS;
  }
  static VkResult VKAPI_CALL Bind(VkDevice, VkBuffer buffer, VkDeviceMemory memory, VkDeviceSize offset) {
    std::lock_guard<std::mutex> lock(active->mutex);
    active->bindings[buffer] = {memory, offset};
    return VK_SUCCESS;
  }
  static VkResult VKAPI_CALL Map(VkDevice, VkDeviceMemory memory, VkDeviceSize offset, VkDeviceSize,
                                 VkMemoryMapFlags, void** data) {
    ++active->map_calls;
    std::lock_guard<std::mutex> lock(active->mutex);
    *data = active->memory_bytes.at(memory).data() + offset;
    return VK_SUCCESS;
  }
  static void VKAPI_CALL Unmap(VkDevice, VkDeviceMemory) { ++active->unmap_calls; }
  static void VKAPI_CALL Free(VkDevice, VkDeviceMemory memory, const VkAllocationCallbacks*) {
    std::lock_guard<std::mutex> lock(active->mutex);
    active->memory_bytes.erase(memory);
  }
  static void VKAPI_CALL DestroyBuffer(VkDevice, VkBuffer buffer, const VkAllocationCallbacks*) {
    std::lock_guard<std::mutex> lock(active->mutex);
    active->sizes.erase(buffer);
    active->bindings.erase(buffer);
  }
  static void VKAPI_CALL Copy(VkCommandBuffer command, VkBuffer buffer, VkImage, VkImageLayout, std::uint32_t count,
                              const VkBufferImageCopy* regions) {
    std::lock_guard<std::mutex> lock(active->mutex);
    active->recorded[command] = buffer;
    active->upload_regions[command] = {regions, regions + count};
  }
  static void VKAPI_CALL Copy2(VkCommandBuffer command, const VkCopyBufferToImageInfo2* info) {
    std::lock_guard<std::mutex> lock(active->mutex);
    ++active->copy2_calls;
    active->recorded[command] = info->srcBuffer;
    std::vector<VkBufferImageCopy> regions;
    for (std::uint32_t i = 0; i < info->regionCount; ++i) {
      const VkBufferImageCopy2& r = info->pRegions[i];
      regions.push_back({r.bufferOffset, r.bufferRowLength, r.bufferImageHeight, r.imageSubresource, r.imageOffset,
                         r.imageExtent});
    }
    active->upload_regions[command] = regions;
  }
  static void VKAPI_CALL CopyImage(VkCommandBuffer, VkImage, VkImageLayout, VkImage, VkImageLayout,
                                   std::uint32_t count, const VkImageCopy* regions) {
    active->image_copies.assign(regions, regions + count);
  }
  static void VKAPI_CALL BlitImage(VkCommandBuffer, VkImage, VkImageLayout, VkImage, VkImageLayout, std::uint32_t,
                                   const VkImageBlit*, VkFilter) {
    ++active->blit_calls;
  }
  static void VKAPI_CALL Execute(VkCommandBuffer, std::uint32_t, const VkCommandBuffer*) {}

  static PFN_vkVoidFunction VKAPI_CALL GetProc(VkDevice, const char* name) {
    const std::pair<const char*, PFN_vkVoidFunction> functions[] = {
        {"vkCreateImage", reinterpret_cast<PFN_vkVoidFunction>(CreateImage)},
        {"vkDestroyImage", reinterpret_cast<PFN_vkVoidFunction>(DestroyImage)},
        {"vkCreateImageView", reinterpret_cast<PFN_vkVoidFunction>(CreateImageView)},
        {"vkCreateBuffer", reinterpret_cast<PFN_vkVoidFunction>(CreateBuffer)},
        {"vkGetBufferMemoryRequirements", reinterpret_cast<PFN_vkVoidFunction>(Requirements)},
        {"vkAllocateMemory", reinterpret_cast<PFN_vkVoidFunction>(Allocate)},
        {"vkBindBufferMemory", reinterpret_cast<PFN_vkVoidFunction>(Bind)},
        {"vkMapMemory", reinterpret_cast<PFN_vkVoidFunction>(Map)},
        {"vkUnmapMemory", reinterpret_cast<PFN_vkVoidFunction>(Unmap)},
        {"vkFreeMemory", reinterpret_cast<PFN_vkVoidFunction>(Free)},
        {"vkDestroyBuffer", reinterpret_cast<PFN_vkVoidFunction>(DestroyBuffer)},
        {"vkCmdCopyBufferToImage", reinterpret_cast<PFN_vkVoidFunction>(Copy)},
        {"vkCmdCopyBufferToImage2", reinterpret_cast<PFN_vkVoidFunction>(Copy2)},
        {"vkCmdCopyImage", reinterpret_cast<PFN_vkVoidFunction>(CopyImage)},
        {"vkCmdBlitImage", reinterpret_cast<PFN_vkVoidFunction>(BlitImage)},
        {"vkCmdExecuteCommands", reinterpret_cast<PFN_vkVoidFunction>(Execute)},
    };
    for (const auto& entry : functions) {
      if (std::strcmp(name, entry.first) == 0) return entry.second;
    }
    return nullptr;
  }

  VkPhysicalDeviceMemoryProperties MemoryProperties() const {
    VkPhysicalDeviceMemoryProperties properties{};
    properties.memoryTypeCount = cached_memory_type ? 2 : 1;
    properties.memoryTypes[0].propertyFlags = VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT;
    properties.memoryTypes[1].propertyFlags =
        properties.memoryTypes[0].propertyFlags | VK_MEMORY_PROPERTY_HOST_CACHED_BIT;
    return properties;
  }
};

std::vector<std::uint8_t> DecodeRgba8(const std::uint8_t* source, std::uint32_t width, std::uint32_t height) {
  std::vector<std::uint8_t> result(static_cast<std::size_t>(width) * height * 4);
  EXPECT_TRUE(vk::DecodeEtcImage(EtcFormat::kEtc2Rgba8, source, ((width + 3) / 4) * ((height + 3) / 4) * 16, width,
                                 height, result.data(), result.size()));
  return result;
}

class VulkanEtc2Test : public ::testing::TestWithParam<bool> {
 protected:
  void SetUp() override {
    FakeDevice::active = &fake;
    SetEnv("ELIXIR_TEXTURE_OVERRIDE_DIR", nullptr);
    SetEnv("ELIXIR_TEXTURE_DUMP_DIR", nullptr);
    fake.cached_memory_type = GetParam();
    Start(true, "1");
  }

  void TearDown() override {
    emulation->DestroyDevice(device);
    emulation.reset();
    SetEnv("ELIXIR_SMALL_TEXTURE_UPSCALE", nullptr);
    FakeDevice::active = nullptr;
  }

  void Start(bool emulated, const char* upscale) {
    if (emulation) emulation->DestroyDevice(device);
    SetEnv("ELIXIR_SMALL_TEXTURE_UPSCALE", upscale);
    emulation = std::make_unique<vk::VulkanEtc2Emulation>();
    emulation->SetUploadChunkBytes(0);
    emulation->RegisterDevice(device, Handle<VkPhysicalDevice>(2), emulated, fake.MemoryProperties(),
                              &FakeDevice::GetProc);
  }

  struct Source {
    VkBuffer buffer;
    VkDeviceMemory memory;
    std::uint8_t* data;
  };

  Source CreateSource(std::size_t bytes, bool mapped = true) {
    const VkBuffer buffer = Handle<VkBuffer>(fake.next++);
    const VkDeviceMemory memory = Handle<VkDeviceMemory>(fake.next++);
    fake.sizes[buffer] = bytes;
    fake.memory_bytes[memory].resize(bytes);
    EXPECT_EQ(emulation->BindBufferMemory(device, buffer, memory, 0), VK_SUCCESS);
    void* data = fake.memory_bytes[memory].data();
    if (mapped) {
      EXPECT_EQ(emulation->MapMemory(device, memory, 0, bytes, 0, &data), VK_SUCCESS);
    }
    return {buffer, memory, static_cast<std::uint8_t*>(data)};
  }

  VkImage CreateImage(std::uint32_t width, std::uint32_t height, std::uint32_t layers = 1, std::uint32_t mips = 1,
                      VkFormat format = VK_FORMAT_ETC2_R8G8B8A8_UNORM_BLOCK) {
    VkImageCreateInfo info{};
    info.sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO;
    info.imageType = VK_IMAGE_TYPE_2D;
    info.format = format;
    info.extent = {width, height, 1};
    info.arrayLayers = layers;
    info.mipLevels = mips;
    info.samples = VK_SAMPLE_COUNT_1_BIT;
    VkImage image = VK_NULL_HANDLE;
    EXPECT_EQ(emulation->CreateImage(device, &info, nullptr, &image), VK_SUCCESS);
    return image;
  }

  void CopyBufferToImage(VkCommandBuffer command, VkBuffer buffer, VkImage image, std::uint32_t count,
                         const VkBufferImageCopy* regions) {
    if (!emulation->CmdCopyBufferToImage(command, buffer, image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, count,
                                         regions)) {
      FakeDevice::Copy(command, buffer, image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, count, regions);
    }
  }

  void Record(VkCommandBuffer command, const Source& source, VkImage image, std::uint32_t width,
              std::uint32_t height, std::uint32_t layers = 1, VkDeviceSize offset = 0, std::uint32_t row_length = 0,
              std::uint32_t image_height = 0) {
    VkBufferImageCopy region{};
    region.bufferOffset = offset;
    region.bufferRowLength = row_length;
    region.bufferImageHeight = image_height;
    region.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, layers};
    region.imageExtent = {width, height, 1};
    CopyBufferToImage(command, source.buffer, image, 1, &region);
  }

  const std::vector<std::uint8_t>& Output(VkCommandBuffer command) const {
    return fake.memory_bytes.at(fake.bindings.at(fake.recorded.at(command)).first);
  }

  FakeDevice fake;
  const VkDevice device = Handle<VkDevice>(1);
  std::unique_ptr<vk::VulkanEtc2Emulation> emulation;
};

TEST_P(VulkanEtc2Test, UsesCurrentSourceOnEverySubmission) {
  auto source = CreateSource(256 * 256);
  const auto image = CreateImage(256, 256);
  const auto command = Handle<VkCommandBuffer>(10);
  Record(command, source, image, 256, 256);
  EXPECT_EQ(fake.last_memory_type, GetParam() ? 1U : 0U);
  for (std::uint8_t value : {0x12, 0x3a}) {
    std::memset(source.data, value, 256 * 256);
    const auto expected = DecodeRgba8(source.data, 256, 256);
    emulation->PrepareSubmit(&command, 1);
    EXPECT_EQ(Output(command), expected);
  }
  emulation->ReleaseCommandBuffer(command);
  EXPECT_FALSE(emulation->HasPendingUploads());
}

TEST_P(VulkanEtc2Test, TheSessionReportCoversWhatWasDecodedSinceTheLastOne) {
  vk::Etc2DecodeReport();
  EXPECT_TRUE(vk::Etc2DecodeReport().empty());
  auto source = CreateSource(256 * 256);
  const auto image = CreateImage(256, 256);
  const auto command = Handle<VkCommandBuffer>(10);
  Record(command, source, image, 256, 256);
  std::memset(source.data, 0x12, 256 * 256);
  const auto before = emulation->Statistics();
  emulation->PrepareSubmit(&command, 1);
  EXPECT_EQ(emulation->Statistics().decoded_bytes, before.decoded_bytes + 256 * 256 * 4);
  const std::string report = vk::Etc2DecodeReport();
  EXPECT_EQ(report.rfind("texture decoding: 1 upload, 0.06 MB of ETC textures became 0.25 MB in ", 0), 0u) << report;
  EXPECT_NE(report.find(" ms, the longest submit took "), std::string::npos) << report;
  EXPECT_NE(report.find(" ms; upload buffers: 1 made, 0 used again"), std::string::npos) << report;
  EXPECT_TRUE(vk::Etc2DecodeReport().empty());
  emulation->PrepareSubmit(&command, 1);
  emulation->PrepareSubmit(&command, 1);
  EXPECT_EQ(vk::Etc2DecodeReport().rfind("texture decoding: 2 uploads, ", 0), 0u);
  emulation->ReleaseCommandBuffer(command);
}

TEST_P(VulkanEtc2Test, DecodesPaddedRowsAndArrayLayers) {
  auto source = CreateSource(16 + 288 * 3 * 2);
  for (unsigned i = 0; i < 16 + 288 * 3 * 2; ++i) source.data[i] = static_cast<std::uint8_t>(i * 29);
  const auto image = CreateImage(65, 5, 2);
  const auto command = Handle<VkCommandBuffer>(10);
  Record(command, source, image, 65, 5, 2, 16, 72, 12);
  std::vector<std::uint8_t> expected;
  for (unsigned layer = 0; layer < 2; ++layer) {
    std::vector<std::uint8_t> packed(272 * 2);
    for (unsigned row = 0; row < 2; ++row) {
      std::memcpy(packed.data() + row * 272, source.data + 16 + layer * 288 * 3 + row * 288, 272);
    }
    const auto decoded = DecodeRgba8(packed.data(), 65, 5);
    expected.insert(expected.end(), decoded.begin(), decoded.end());
  }
  emulation->PrepareSubmit(&command, 1);
  EXPECT_EQ(Output(command), expected);
}

TEST_P(VulkanEtc2Test, HandlesConcurrentSubmissionsOfUnmappedSources) {
  auto source = CreateSource(256 * 256, false);
  std::memset(source.data, 0x39, 256 * 256);
  const auto expected = DecodeRgba8(source.data, 256, 256);
  const auto image = CreateImage(256, 256);
  std::vector<VkCommandBuffer> commands;
  for (unsigned i = 0; i < 4; ++i) {
    commands.push_back(Handle<VkCommandBuffer>(10 + i));
    Record(commands.back(), source, image, 256, 256);
  }
  const unsigned mapped = fake.map_calls.load();
  const unsigned unmapped = fake.unmap_calls.load();
  std::vector<std::thread> callers;
  for (const auto command : commands) {
    callers.emplace_back([&, command] {
      emulation->PrepareSubmit(&command, 1);
      EXPECT_EQ(Output(command), expected);
    });
  }
  for (auto& caller : callers) caller.join();
  EXPECT_EQ(fake.map_calls.load() - mapped, commands.size());
  EXPECT_EQ(fake.unmap_calls.load() - unmapped, commands.size());
}

TEST_P(VulkanEtc2Test, RepeatedSecondaryIsDecodedOnce) {
  auto source = CreateSource(256 * 256, false);
  const auto image = CreateImage(256, 256);
  const auto primary = Handle<VkCommandBuffer>(10);
  const auto secondary = Handle<VkCommandBuffer>(11);
  Record(secondary, source, image, 256, 256);
  const VkCommandBuffer repeated[] = {secondary, secondary};
  emulation->CmdExecuteCommands(primary, 2, repeated);
  emulation->PrepareSubmit(&primary, 1);
  EXPECT_EQ(Output(secondary), DecodeRgba8(source.data, 256, 256));
  emulation->ReleaseCommandBuffer(primary);
  emulation->ReleaseCommandBuffer(secondary);
  EXPECT_FALSE(emulation->HasPendingUploads());
}

TEST_P(VulkanEtc2Test, SubmissionBatchesDeduplicateAcrossRecordsButNotAcrossCalls) {
  const auto source = CreateSource(16);
  const auto first = Handle<VkCommandBuffer>(21);
  const auto second = Handle<VkCommandBuffer>(22);
  const auto shared = Handle<VkCommandBuffer>(23);
  Record(shared, source, CreateImage(4, 4), 4, 4);
  Record(second, source, CreateImage(4, 4), 4, 4);
  emulation->CmdExecuteCommands(first, 1, &shared);
  emulation->CmdExecuteCommands(second, 1, &shared);
  const auto before = emulation->Statistics().decoded_uploads;
  const VkCommandBuffer commands[] = {first, second};
  VkSubmitInfo legacy[3]{};
  legacy[0].commandBufferCount = 2;
  legacy[0].pCommandBuffers = commands;
  legacy[2].commandBufferCount = 1;
  legacy[2].pCommandBuffers = &second;
  std::memset(source.data, 0x37, 16);
  emulation->PrepareSubmissions(legacy, 3);
  EXPECT_EQ(emulation->Statistics().decoded_uploads, before + 2);
  EXPECT_EQ(Output(shared), DecodeRgba8(source.data, 4, 4));

  VkCommandBufferSubmitInfo infos[2]{};
  infos[0].commandBuffer = first;
  infos[1].commandBuffer = second;
  VkSubmitInfo2 modern[3]{};
  modern[0].commandBufferInfoCount = 2;
  modern[0].pCommandBufferInfos = infos;
  modern[2].commandBufferInfoCount = 1;
  modern[2].pCommandBufferInfos = &infos[1];
  std::memset(source.data, 0x51, 16);
  emulation->PrepareSubmissions(modern, 3);
  EXPECT_EQ(emulation->Statistics().decoded_uploads, before + 4);
  EXPECT_EQ(Output(shared), DecodeRgba8(source.data, 4, 4));
  EXPECT_EQ(Output(second), DecodeRgba8(source.data, 4, 4));

  infos[0].commandBuffer = Handle<VkCommandBuffer>(99);
  modern[0].commandBufferInfoCount = 1;
  emulation->PrepareSubmissions(modern, 2);
  EXPECT_EQ(emulation->Statistics().decoded_uploads, before + 4);
}

TEST_P(VulkanEtc2Test, MixedSubmissionsShareOneTemporaryMappingAndDecodeEachCommandOnce) {
  const auto mapped = CreateSource(16);
  const auto unmapped = CreateSource(32, false);
  std::memset(mapped.data, 0x12, 16);
  std::memset(unmapped.data, 0x3a, 16);
  std::memset(unmapped.data + 16, 0x53, 16);
  const auto first = Handle<VkCommandBuffer>(10);
  const auto second = Handle<VkCommandBuffer>(11);
  const auto shared = Handle<VkCommandBuffer>(12);
  Record(first, mapped, CreateImage(4, 4), 4, 4);
  Record(second, unmapped, CreateImage(4, 4), 4, 4);
  Record(shared, unmapped, CreateImage(4, 4), 4, 4, 1, 16);
  emulation->CmdExecuteCommands(first, 1, &shared);
  emulation->CmdExecuteCommands(second, 1, &shared);
  const VkCommandBuffer commands[] = {first, second, first};
  const auto before = emulation->Statistics();
  const auto maps = fake.map_calls.load();
  const auto unmaps = fake.unmap_calls.load();
  emulation->PrepareSubmit(commands, 3);
  EXPECT_EQ(emulation->Statistics().decoded_uploads, before.decoded_uploads + 3);
  EXPECT_EQ(fake.map_calls.load(), maps + 1);
  EXPECT_EQ(fake.unmap_calls.load(), unmaps + 1);
  EXPECT_EQ(Output(first), DecodeRgba8(mapped.data, 4, 4));
  EXPECT_EQ(Output(second), DecodeRgba8(unmapped.data, 4, 4));
  EXPECT_EQ(Output(shared), DecodeRgba8(unmapped.data + 16, 4, 4));
}

TEST_P(VulkanEtc2Test, UpscalingStillProducesTheSamePixels) {
  Start(true, "4");
  auto source = CreateSource(4 * 4 * 16);
  std::memset(source.data, 0x53, 4 * 4 * 16);
  const auto image = CreateImage(16, 16);
  const auto command = Handle<VkCommandBuffer>(10);
  Record(command, source, image, 16, 16);
  std::vector<std::uint8_t> expected(64 * 64 * 4);
  const auto decoded = DecodeRgba8(source.data, 16, 16);
  vk::ResampleRgba(decoded.data(), 16, 16, 64, 64, expected.data());
  emulation->PrepareSubmit(&command, 1);
  EXPECT_EQ(Output(command), expected);
}

TEST_P(VulkanEtc2Test, DefaultPreservesStreamedMipChain) {
  Start(true, nullptr);
  constexpr std::uint32_t kMips = 7;
  const auto image = CreateImage(64, 64, 1, kMips);
  EXPECT_EQ(fake.last_image.format, VK_FORMAT_R8G8B8A8_UNORM);
  EXPECT_EQ(fake.last_image.extent.width, 64U);
  EXPECT_EQ(fake.last_image.extent.height, 64U);
  EXPECT_EQ(fake.last_image.mipLevels, kMips);

  std::vector<VkBufferImageCopy> regions;
  VkDeviceSize compressed_bytes = 0;
  for (std::uint32_t mip = 0; mip < kMips; ++mip) {
    const std::uint32_t size = 64U >> mip;
    VkBufferImageCopy region{};
    region.bufferOffset = compressed_bytes;
    region.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, mip, 0, 1};
    region.imageExtent = {size, size, 1};
    regions.push_back(region);
    compressed_bytes += ((size + 3) / 4) * ((size + 3) / 4) * 16;
  }
  const auto source = CreateSource(compressed_bytes);
  std::vector<std::uint8_t> expected;
  for (std::uint32_t mip = 0; mip < kMips; ++mip) {
    const std::uint32_t size = regions[mip].imageExtent.width;
    auto* pixels = source.data + regions[mip].bufferOffset;
    std::memset(pixels, 0x12 + mip * 17, ((size + 3) / 4) * ((size + 3) / 4) * 16);
    const auto decoded = DecodeRgba8(pixels, size, size);
    expected.insert(expected.end(), decoded.begin(), decoded.end());
  }
  const auto command = Handle<VkCommandBuffer>(10);
  CopyBufferToImage(command, source.buffer, image, kMips, regions.data());
  emulation->PrepareSubmit(&command, 1);
  const auto& uploads = fake.upload_regions.at(command);
  ASSERT_EQ(uploads.size(), kMips);
  for (std::uint32_t mip = 0; mip < kMips; ++mip) {
    SCOPED_TRACE(mip);
    EXPECT_EQ(uploads[mip].imageSubresource.mipLevel, mip);
    EXPECT_EQ(uploads[mip].imageExtent.width, 64U >> mip);
    EXPECT_EQ(uploads[mip].imageExtent.height, 64U >> mip);
  }
  EXPECT_TRUE(Output(command) == expected);

  const auto larger = CreateImage(128, 128, 1, kMips + 1);
  std::vector<VkImageCopy> copies;
  for (std::uint32_t mip = 0; mip < kMips; ++mip) {
    VkImageCopy copy{};
    copy.srcSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, mip, 0, 1};
    copy.dstSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, mip + 1, 0, 1};
    copy.extent = regions[mip].imageExtent;
    copies.push_back(copy);
  }
  if (!emulation->CmdCopyImage(command, image, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, larger,
                               VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, kMips, copies.data())) {
    FakeDevice::CopyImage(command, image, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, larger,
                          VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, kMips, copies.data());
  }
  EXPECT_EQ(fake.blit_calls, 0U);
  ASSERT_EQ(fake.image_copies.size(), kMips);
  for (std::uint32_t mip = 0; mip < kMips; ++mip) {
    SCOPED_TRACE(mip);
    EXPECT_EQ(fake.image_copies[mip].srcSubresource.mipLevel, mip);
    EXPECT_EQ(fake.image_copies[mip].dstSubresource.mipLevel, mip + 1);
    EXPECT_EQ(fake.image_copies[mip].extent.width, 64U >> mip);
    EXPECT_EQ(fake.image_copies[mip].extent.height, 64U >> mip);
  }
}

TEST_P(VulkanEtc2Test, NativeSupportPassesThroughWithoutCpuUploads) {
  Start(false, "4");
  const auto source = CreateSource(16);
  const auto image = CreateImage(4, 4);
  const auto command = Handle<VkCommandBuffer>(10);
  Record(command, source, image, 4, 4);
  EXPECT_EQ(fake.last_image.format, VK_FORMAT_ETC2_R8G8B8A8_UNORM_BLOCK);
  EXPECT_EQ(fake.last_image.extent.width, 4U);
  EXPECT_EQ(fake.recorded.at(command), source.buffer);
  EXPECT_FALSE(emulation->HasPendingUploads());
}

TEST_P(VulkanEtc2Test, PoolResetFreeAndDestroyGiveUploadBuffersBackForTheNextUpload) {
  const VkCommandPool pool = Handle<VkCommandPool>(55);
  const VkCommandBuffer commands[2] = {Handle<VkCommandBuffer>(20), Handle<VkCommandBuffer>(21)};
  emulation->AllocateCommandBuffers(device, pool, 2, commands);
  auto source = CreateSource(16 * 16);
  const auto image = CreateImage(16, 16);
  const std::size_t buffers = fake.sizes.size();
  const auto before = emulation->Statistics();

  Record(commands[0], source, image, 16, 16);
  EXPECT_EQ(fake.sizes.size(), buffers + 1);
  EXPECT_TRUE(emulation->HasPendingUploads());
  EXPECT_EQ(emulation->Statistics().idle_upload_buffers, 0u);
  emulation->ReleaseCommandPool(device, pool, false);
  EXPECT_EQ(emulation->Statistics().idle_upload_buffers, 1u);
  EXPECT_EQ(emulation->Statistics().idle_upload_bytes, 16u * 16u * 4u);
  EXPECT_FALSE(emulation->HasPendingUploads());

  Record(commands[1], source, image, 16, 16);
  EXPECT_EQ(fake.sizes.size(), buffers + 1) << "the second upload takes the first one's buffer";
  EXPECT_EQ(emulation->Statistics().idle_upload_buffers, 0u);
  emulation->FreeCommandBuffers(1, &commands[1]);
  EXPECT_EQ(emulation->Statistics().idle_upload_buffers, 1u);
  EXPECT_FALSE(emulation->HasPendingUploads());

  Record(commands[0], source, image, 16, 16);
  emulation->ReleaseCommandPool(device, pool, true);
  EXPECT_EQ(fake.sizes.size(), buffers + 1);
  Record(commands[0], source, image, 16, 16);
  emulation->ReleaseCommandPool(device, pool, false);
  EXPECT_TRUE(emulation->HasPendingUploads());
  emulation->ReleaseCommandBuffer(commands[0]);
  EXPECT_FALSE(emulation->HasPendingUploads());
  const auto after = emulation->Statistics();
  EXPECT_EQ(after.upload_buffers_made - before.upload_buffers_made, 1u);
  EXPECT_EQ(after.upload_buffers_reused - before.upload_buffers_reused, 3u);

  emulation->DestroyDevice(device);
  EXPECT_EQ(fake.sizes.size(), buffers) << "an idle buffer goes with its device";
  EXPECT_EQ(emulation->Statistics().idle_upload_buffers, 0u);
}

TEST_P(VulkanEtc2Test, ResetOnlyReleasesPendingWorkInTheMatchingPool) {
  const auto first = Handle<VkCommandPool>(51);
  const auto second = Handle<VkCommandPool>(52);
  const auto draw = Handle<VkCommandBuffer>(60);
  const VkCommandBuffer upload[] = {Handle<VkCommandBuffer>(61), Handle<VkCommandBuffer>(62)};
  emulation->AllocateCommandBuffers(device, first, 1, &draw);
  emulation->AllocateCommandBuffers(device, second, 2, upload);
  emulation->ReleaseCommandPool(device, first, false);
  const auto source = CreateSource(16);
  std::memset(source.data, 0x47, 16);
  const auto image = CreateImage(4, 4);
  Record(draw, source, image, 4, 4);
  Record(upload[1], source, image, 4, 4);
  emulation->CmdExecuteCommands(upload[0], 1, &upload[1]);
  emulation->ReleaseCommandPool(device, first, false);
  emulation->ReleaseCommandPool(Handle<VkDevice>(2), second, false);
  EXPECT_TRUE(emulation->HasPendingUploads());
  EXPECT_EQ(emulation->Statistics().idle_upload_buffers, 1u);
  emulation->PrepareSubmit(upload, 1);
  EXPECT_EQ(Output(upload[1]), DecodeRgba8(source.data, 4, 4));
  emulation->ReleaseCommandPool(device, second, false);
  EXPECT_EQ(emulation->Statistics().idle_upload_buffers, 2u);
  EXPECT_FALSE(emulation->HasPendingUploads());
}

TEST_P(VulkanEtc2Test, DeviceDestructionAlsoDropsPrimaryCommandsThatOnlyReferenceUploads) {
  const auto pool = Handle<VkCommandPool>(51);
  const VkCommandBuffer commands[] = {Handle<VkCommandBuffer>(61), Handle<VkCommandBuffer>(62)};
  emulation->AllocateCommandBuffers(device, pool, 2, commands);
  const auto source = CreateSource(16);
  Record(commands[1], source, CreateImage(4, 4), 4, 4);
  emulation->CmdExecuteCommands(commands[0], 1, &commands[1]);
  ASSERT_TRUE(emulation->HasPendingUploads());
  emulation->DestroyDevice(device);
  EXPECT_FALSE(emulation->HasPendingUploads());
  EXPECT_EQ(emulation->Statistics().idle_upload_buffers, 0u);
}

TEST_P(VulkanEtc2Test, AnUploadBufferIsOnlyReusedForAnUploadOfAboutItsSize) {
  auto large = CreateSource(64 * 64);
  auto small = CreateSource(16 * 16);
  const auto large_image = CreateImage(64, 64);
  const auto small_image = CreateImage(16, 16);
  const auto command = Handle<VkCommandBuffer>(30);
  const std::size_t buffers = fake.sizes.size();
  const auto before = emulation->Statistics();

  Record(command, large, large_image, 64, 64);
  emulation->ReleaseCommandBuffer(command);
  EXPECT_EQ(emulation->Statistics().idle_upload_buffers, 1u);

  Record(command, small, small_image, 16, 16);
  EXPECT_EQ(emulation->Statistics().idle_upload_buffers, 1u) << "a buffer sixteen times too large stays idle";
  EXPECT_EQ(fake.sizes.size(), buffers + 2);
  std::memset(small.data, 0x31, 16 * 16);
  emulation->PrepareSubmit(&command, 1);
  EXPECT_EQ(Output(command), DecodeRgba8(small.data, 16, 16));
  emulation->ReleaseCommandBuffer(command);
  EXPECT_EQ(emulation->Statistics().idle_upload_buffers, 2u);

  Record(command, large, large_image, 64, 64);
  EXPECT_EQ(fake.sizes.size(), buffers + 2);
  EXPECT_EQ(emulation->Statistics().idle_upload_buffers, 1u);
  std::memset(large.data, 0x47, 64 * 64);
  emulation->PrepareSubmit(&command, 1);
  EXPECT_EQ(Output(command), DecodeRgba8(large.data, 64, 64)) << "a reused buffer holds the new picture";
  emulation->ReleaseCommandBuffer(command);
  const auto after = emulation->Statistics();
  EXPECT_EQ(after.upload_buffers_made - before.upload_buffers_made, 2u);
  EXPECT_EQ(after.upload_buffers_reused - before.upload_buffers_reused, 1u);
}

TEST_P(VulkanEtc2Test, UploadsInOneCommandBufferShareOneBuffer) {
  emulation->SetUploadChunkBytes(vk::kDefaultUploadChunkBytes);
  auto red = CreateSource(16);
  auto large = CreateSource(64 * 64);
  auto small = CreateSource(16 * 16);
  const auto red_image = CreateImage(5, 3, 1, 1, VK_FORMAT_EAC_R11_UNORM_BLOCK);
  const auto large_image = CreateImage(64, 64);
  const auto small_image = CreateImage(16, 16);
  for (int i = 0; i < 16; ++i) red.data[i] = static_cast<std::uint8_t>(i * 29 + 5);
  for (int i = 0; i < 64 * 64; ++i) large.data[i] = static_cast<std::uint8_t>(i * 7 + 1);
  for (int i = 0; i < 16 * 16; ++i) small.data[i] = static_cast<std::uint8_t>(i * 13 + 2);
  const auto command = Handle<VkCommandBuffer>(40);
  const std::size_t buffers = fake.sizes.size();
  const auto before = emulation->Statistics();

  Record(command, red, red_image, 5, 3);
  const VkBuffer shared = fake.recorded.at(command);
  EXPECT_EQ(fake.sizes.at(shared), vk::kDefaultUploadChunkBytes);
  EXPECT_EQ(fake.upload_regions.at(command)[0].bufferOffset, 0u);
  Record(command, large, large_image, 64, 64);
  EXPECT_EQ(fake.recorded.at(command), shared);
  const VkDeviceSize large_offset = fake.upload_regions.at(command)[0].bufferOffset;
  EXPECT_EQ(large_offset, 32u) << "5x3 texels of two bytes end at 30; the next upload starts on a multiple of 16";
  Record(command, small, small_image, 16, 16);
  EXPECT_EQ(fake.recorded.at(command), shared);
  const VkDeviceSize small_offset = fake.upload_regions.at(command)[0].bufferOffset;
  EXPECT_EQ(small_offset, 32u + 64u * 64u * 4u);
  EXPECT_EQ(fake.sizes.size(), buffers + 1);

  emulation->PrepareSubmit(&command, 1);
  const auto& bytes = fake.memory_bytes.at(fake.bindings.at(shared).first);
  std::vector<std::uint8_t> expected_red(5 * 3 * 2);
  ASSERT_TRUE(vk::DecodeEtcImage(EtcFormat::kEacR11, red.data, 16, 5, 3, expected_red.data(), expected_red.size()));
  EXPECT_EQ(std::vector<std::uint8_t>(bytes.begin(), bytes.begin() + 30), expected_red);
  const auto expected_large = DecodeRgba8(large.data, 64, 64);
  EXPECT_EQ(std::vector<std::uint8_t>(bytes.begin() + large_offset, bytes.begin() + large_offset + expected_large.size()),
            expected_large);
  const auto expected_small = DecodeRgba8(small.data, 16, 16);
  EXPECT_EQ(std::vector<std::uint8_t>(bytes.begin() + small_offset, bytes.begin() + small_offset + expected_small.size()),
            expected_small);

  auto after = emulation->Statistics();
  EXPECT_EQ(after.upload_buffers_made - before.upload_buffers_made, 1u);
  EXPECT_EQ(after.uploads_sharing_a_buffer - before.uploads_sharing_a_buffer, 2u);
  emulation->ReleaseCommandBuffer(command);
  EXPECT_EQ(emulation->Statistics().idle_upload_buffers, 1u);

  const auto other = Handle<VkCommandBuffer>(41);
  Record(other, small, small_image, 16, 16);
  EXPECT_EQ(fake.recorded.at(other), shared) << "another command buffer takes the idle buffer";
  EXPECT_EQ(fake.sizes.size(), buffers + 1);
  after = emulation->Statistics();
  EXPECT_EQ(after.upload_buffers_reused - before.upload_buffers_reused, 1u);
  emulation->ReleaseCommandBuffer(other);
}

TEST_P(VulkanEtc2Test, MixedSingleAndBatchCopiesKeepOffsetsAndRejectIncompletePlans) {
  emulation->SetUploadChunkBytes(256);
  const auto source = CreateSource(64);
  const auto image = CreateImage(4, 4, 4);
  const auto command = Handle<VkCommandBuffer>(42);
  Record(command, source, image, 4, 4);
  const auto shared = fake.recorded.at(command);
  VkBufferImageCopy2 regions[2]{};
  for (unsigned i = 0; i < 2; ++i) {
    regions[i].sType = VK_STRUCTURE_TYPE_BUFFER_IMAGE_COPY_2;
    regions[i].bufferOffset = 16 * (i + 1);
    regions[i].imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, i + 1, 1};
    regions[i].imageExtent = {4, 4, 1};
  }
  VkCopyBufferToImageInfo2 info{};
  info.sType = VK_STRUCTURE_TYPE_COPY_BUFFER_TO_IMAGE_INFO_2;
  info.srcBuffer = source.buffer;
  info.dstImage = image;
  info.dstImageLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
  info.regionCount = 2;
  info.pRegions = regions;
  regions[1].bufferRowLength = 1;
  ASSERT_TRUE(emulation->CmdCopyBufferToImage2(command, &info));
  EXPECT_EQ(fake.copy2_calls, 0u);
  regions[1].bufferRowLength = 0;
  ASSERT_TRUE(emulation->CmdCopyBufferToImage2(command, &info));
  ASSERT_EQ(fake.upload_regions.at(command).size(), 2u);
  EXPECT_EQ(fake.upload_regions.at(command)[0].bufferOffset, 64u);
  EXPECT_EQ(fake.upload_regions.at(command)[1].bufferOffset, 128u);
  EXPECT_EQ(regions[0].bufferOffset, 16u);
  EXPECT_EQ(regions[1].bufferOffset, 32u);
  info.regionCount = 1;
  regions[0].imageSubresource.baseArrayLayer = 3;
  regions[0].bufferOffset = 48;
  ASSERT_TRUE(emulation->CmdCopyBufferToImage2(command, &info));
  EXPECT_EQ(fake.recorded.at(command), shared);
  EXPECT_EQ(fake.upload_regions.at(command)[0].bufferOffset, 192u);
  for (unsigned i = 0; i < 64; ++i) source.data[i] = static_cast<std::uint8_t>(i * 3);
  emulation->PrepareSubmit(&command, 1);
  const auto& output = Output(command);
  ASSERT_GE(output.size(), 256u);
  for (unsigned i = 0; i < 4; ++i) {
    const auto expected = DecodeRgba8(source.data + 16 * i, 4, 4);
    EXPECT_TRUE(std::equal(expected.begin(), expected.end(), output.begin() + 64 * i));
  }
}

TEST_P(VulkanEtc2Test, AnUploadLargerThanTheSharedBufferGetsItsOwn) {
  emulation->SetUploadChunkBytes(8192);
  auto small = CreateSource(16 * 16);
  auto large = CreateSource(64 * 64);
  const auto small_image = CreateImage(16, 16);
  const auto large_image = CreateImage(64, 64);
  std::memset(small.data, 0x21, 16 * 16);
  std::memset(large.data, 0x63, 64 * 64);
  const auto command = Handle<VkCommandBuffer>(42);
  const std::size_t buffers = fake.sizes.size();
  Record(command, small, small_image, 16, 16);
  const VkBuffer first = fake.recorded.at(command);
  EXPECT_EQ(fake.sizes.at(first), 8192u);
  Record(command, large, large_image, 64, 64);
  const VkBuffer second = fake.recorded.at(command);
  EXPECT_NE(second, first);
  EXPECT_EQ(fake.sizes.at(second), 64u * 64u * 4u);
  EXPECT_EQ(fake.upload_regions.at(command)[0].bufferOffset, 0u);
  EXPECT_EQ(fake.sizes.size(), buffers + 2);
  emulation->PrepareSubmit(&command, 1);
  EXPECT_EQ(Output(command), DecodeRgba8(large.data, 64, 64));
  const auto& first_bytes = fake.memory_bytes.at(fake.bindings.at(first).first);
  const auto expected_small = DecodeRgba8(small.data, 16, 16);
  EXPECT_EQ(std::vector<std::uint8_t>(first_bytes.begin(), first_bytes.begin() + expected_small.size()),
            expected_small);
  emulation->ReleaseCommandBuffer(command);
  EXPECT_EQ(emulation->Statistics().idle_upload_buffers, 2u);
}

TEST_P(VulkanEtc2Test, AnUploadBufferIdleForThirtySecondsIsDestroyed) {
  auto large = CreateSource(64 * 64);
  auto small = CreateSource(16 * 16);
  const auto large_image = CreateImage(64, 64);
  const auto small_image = CreateImage(16, 16);
  const auto command = Handle<VkCommandBuffer>(50);
  const std::size_t buffers = fake.sizes.size();

  Record(command, large, large_image, 64, 64);
  emulation->ReleaseCommandBuffer(command);
  EXPECT_EQ(emulation->Statistics().idle_upload_buffers, 1u);
  EXPECT_EQ(fake.sizes.size(), buffers + 1);

  emulation->AgeIdleUploadBuffers(29000);
  Record(command, small, small_image, 16, 16);
  EXPECT_EQ(fake.sizes.size(), buffers + 2) << "29 s idle is not long enough to lose the first buffer";
  emulation->ReleaseCommandBuffer(command);
  EXPECT_EQ(emulation->Statistics().idle_upload_buffers, 2u);

  emulation->AgeIdleUploadBuffers(2000);
  Record(command, small, small_image, 16, 16);
  EXPECT_EQ(emulation->Statistics().idle_upload_buffers, 0u)
      << "the small one is in use again and the large one, 31 s idle, is gone";
  EXPECT_EQ(fake.sizes.size(), buffers + 1);
  emulation->ReleaseCommandBuffer(command);
  EXPECT_EQ(emulation->Statistics().idle_upload_buffers, 1u);

  emulation->AgeIdleUploadBuffers(31000);
  emulation->ReleaseCommandBuffer(command);
  Record(command, large, large_image, 64, 64);
  EXPECT_EQ(fake.sizes.size(), buffers + 1) << "making a new buffer also clears out the expired one";
  emulation->ReleaseCommandBuffer(command);
}

TEST_P(VulkanEtc2Test, ResumingTextureStreamingReusesStagingAndTrimsOnlyOneExpiredBuffer) {
  auto source = CreateSource(16 * 16);
  const auto image = CreateImage(16, 16);
  std::vector<VkCommandBuffer> commands;
  for (std::uintptr_t i = 0; i < 8; ++i) {
    commands.push_back(Handle<VkCommandBuffer>(0x800 + i));
    Record(commands.back(), source, image, 16, 16);
  }
  for (auto command : commands) emulation->ReleaseCommandBuffer(command);
  const auto before = emulation->Statistics();
  ASSERT_EQ(before.idle_upload_buffers, 8u);
  emulation->AgeIdleUploadBuffers(31000);
  Record(commands[0], source, image, 16, 16);
  const auto after = emulation->Statistics();
  EXPECT_EQ(after.idle_upload_buffers, 6u);
  EXPECT_EQ(after.idle_upload_bytes, 6u * 16 * 16 * 4);
  EXPECT_EQ(after.upload_buffers_reused, before.upload_buffers_reused + 1);
  EXPECT_EQ(after.upload_buffers_made, before.upload_buffers_made);
  std::memset(source.data, 0xa1, 16 * 16);
  emulation->PrepareSubmit(commands.data(), 1);
  EXPECT_EQ(Output(commands[0]), DecodeRgba8(source.data, 16, 16));
  emulation->ReleaseCommandBuffer(commands[0]);
}

TEST_P(VulkanEtc2Test, PressureOnlyReleasesIdleStorageAndPreservesResubmission) {
  auto source = CreateSource(256);
  const auto image = CreateImage(16, 16);
  const auto idle = Handle<VkCommandBuffer>(0x991);
  const auto live = Handle<VkCommandBuffer>(0x992);
  const auto baseline = fake.memory_bytes.size();
  fake.allocation_padding = 4096;
  Record(idle, source, image, 16, 16);
  fake.allocation_padding = 0;
  Record(live, source, image, 16, 16);
  emulation->ReleaseCommandBuffer(idle);
  EXPECT_EQ(emulation->Statistics().idle_upload_bytes, 5120u);
  EXPECT_EQ(emulation->TrimIdleMemory(Handle<VkDevice>(33)), 0u);
  EXPECT_EQ(emulation->TrimIdleMemory(device), 5120u);
  EXPECT_EQ(emulation->TrimIdleMemory(device), 0u);
  EXPECT_EQ(emulation->Statistics().idle_upload_bytes, 0u);
  EXPECT_EQ(fake.memory_bytes.size(), baseline + 1);
  for (auto value : {0x2b, 0xa3}) {
    std::memset(source.data, value, 256);
    emulation->PrepareSubmit(&live, 1);
    EXPECT_EQ(Output(live), DecodeRgba8(source.data, 16, 16));
  }
  emulation->ReleaseCommandBuffer(live);
  EXPECT_EQ(emulation->TrimIdleMemory(device), 1024u);
  EXPECT_EQ(fake.memory_bytes.size(), baseline);
}

TEST_P(VulkanEtc2Test, PressureRecyclesIdleStorageForANonMatchingAllocation) {
  auto source = CreateSource(4096);
  const auto image = CreateImage(64, 64);
  const auto command = Handle<VkCommandBuffer>(0x993);
  Record(command, source, image, 16, 16);
  emulation->ReleaseCommandBuffer(command);
  fake.live_limit = fake.memory_bytes.size();
  Record(command, source, image, 64, 64);
  EXPECT_EQ(fake.allocation_attempts, GetParam() ? 4u : 3u);
  EXPECT_EQ(emulation->Statistics().idle_upload_buffers, 0u);
  EXPECT_EQ(fake.memory_bytes.size(), fake.live_limit);
  ASSERT_TRUE(emulation->HasPendingUploads());
  emulation->PrepareSubmit(&command, 1);
  EXPECT_EQ(Output(command), DecodeRgba8(source.data, 64, 64));
}

TEST_P(VulkanEtc2Test, PressureFallsBackFromChunkToExactUploadSize) {
  emulation->SetUploadChunkBytes(vk::kDefaultUploadChunkBytes);
  auto source = CreateSource(16 * 16);
  const auto image = CreateImage(16, 16);
  const auto command = Handle<VkCommandBuffer>(0x994);
  fake.allocation_limit = 1024;
  Record(command, source, image, 16, 16);
  ASSERT_TRUE(emulation->HasPendingUploads());
  EXPECT_EQ(fake.sizes.at(fake.recorded.at(command)), fake.allocation_limit);
  emulation->PrepareSubmit(&command, 1);
  EXPECT_EQ(Output(command), DecodeRgba8(source.data, 16, 16));
  emulation->ReleaseCommandBuffer(command);
  EXPECT_EQ(emulation->TrimIdleMemory(device), fake.allocation_limit);
  EXPECT_EQ(fake.sizes.size(), 1u);
}

TEST_P(VulkanEtc2Test, PrefersSystemRamForStagingAndCanRetryOnLocalMemory) {
  VkPhysicalDeviceMemoryProperties memory{};
  const auto host = VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT;
  memory.memoryTypeCount = 2;
  memory.memoryTypes[0].propertyFlags = host | VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT | VK_MEMORY_PROPERTY_HOST_CACHED_BIT;
  memory.memoryTypes[1].propertyFlags = host;
  fake.memory_type_bits = 3;
  if (GetParam()) fake.exhausted_type = 1;
  emulation->DestroyDevice(device);
  emulation->RegisterDevice(device, Handle<VkPhysicalDevice>(2), true, memory, &FakeDevice::GetProc);
  auto source = CreateSource(256);
  const auto image = CreateImage(16, 16);
  const auto command = Handle<VkCommandBuffer>(0x995);
  Record(command, source, image, 16, 16);
  EXPECT_EQ(fake.last_memory_type, GetParam() ? 0u : 1u);
  EXPECT_EQ(fake.allocation_attempts, GetParam() ? 2u : 1u);
  emulation->PrepareSubmit(&command, 1);
  EXPECT_EQ(Output(command), DecodeRgba8(source.data, 16, 16));
}

TEST_P(VulkanEtc2Test, NoMoreThanThirtyTwoUploadBuffersWaitForReuse) {
  auto source = CreateSource(16 * 16);
  const auto image = CreateImage(16, 16);
  const std::size_t buffers = fake.sizes.size();
  std::vector<VkCommandBuffer> commands;
  for (std::uintptr_t index = 0; index < 40; ++index) {
    commands.push_back(Handle<VkCommandBuffer>(0x900 + index));
    Record(commands.back(), source, image, 16, 16);
  }
  EXPECT_EQ(fake.sizes.size(), buffers + 40);
  for (const VkCommandBuffer command : commands) emulation->ReleaseCommandBuffer(command);
  EXPECT_EQ(emulation->Statistics().idle_upload_buffers, 32u);
  EXPECT_EQ(fake.sizes.size(), buffers + 32);
  EXPECT_FALSE(emulation->HasPendingUploads());
}

TEST_P(VulkanEtc2Test, ReadbacksOfEmulatedImagesAreDropped) {
  const auto image = CreateImage(8, 8);
  const std::uint64_t before = emulation->Statistics().dropped_readbacks;
  EXPECT_TRUE(emulation->DropImageToBufferCopy(image));
  EXPECT_FALSE(emulation->DropImageToBufferCopy(Handle<VkImage>(0xdead)));
  EXPECT_EQ(emulation->Statistics().dropped_readbacks, before + 1);
  EXPECT_TRUE(emulation->IsEmulatedImage(image));
  emulation->DestroyImage(device, image, nullptr);
  EXPECT_FALSE(emulation->IsEmulatedImage(image));
}

TEST_P(VulkanEtc2Test, HostCreateInfoAndImageViewsUseTheHostFormat) {
  Start(true, "4");
  VkImageCreateInfo info{};
  info.sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO;
  info.flags = VK_IMAGE_CREATE_BLOCK_TEXEL_VIEW_COMPATIBLE_BIT | VK_IMAGE_CREATE_MUTABLE_FORMAT_BIT;
  info.imageType = VK_IMAGE_TYPE_2D;
  info.format = VK_FORMAT_ETC2_R8G8B8_SRGB_BLOCK;
  info.extent = {16, 8, 1};
  info.mipLevels = 1;
  info.arrayLayers = 1;
  VkImageCreateInfo host{};
  std::uint32_t scale = 0;
  ASSERT_TRUE(emulation->HostImageCreateInfo(device, info, &host, &scale));
  EXPECT_EQ(host.format, VK_FORMAT_R8G8B8A8_SRGB);
  EXPECT_EQ(host.flags, static_cast<VkImageCreateFlags>(VK_IMAGE_CREATE_MUTABLE_FORMAT_BIT));
  EXPECT_EQ(scale, 4u);
  EXPECT_EQ(host.extent.width, 64u);
  EXPECT_EQ(host.extent.height, 32u);
  info.format = VK_FORMAT_EAC_R11_UNORM_BLOCK;
  ASSERT_TRUE(emulation->HostImageCreateInfo(device, info, &host, &scale));
  EXPECT_EQ(scale, 1u);
  EXPECT_EQ(host.format, VK_FORMAT_R16_UNORM);
  info.format = VK_FORMAT_R8G8B8A8_UNORM;
  EXPECT_FALSE(emulation->HostImageCreateInfo(device, info, &host));
  info.format = VK_FORMAT_ETC2_R8G8B8_UNORM_BLOCK;
  EXPECT_FALSE(emulation->HostImageCreateInfo(Handle<VkDevice>(77), info, &host));

  VkImageViewCreateInfo view{};
  view.sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO;
  view.format = VK_FORMAT_EAC_R11G11_SNORM_BLOCK;
  VkImageView handle = VK_NULL_HANDLE;
  EXPECT_EQ(emulation->CreateImageView(device, &view, nullptr, &handle), VK_SUCCESS);
  EXPECT_EQ(fake.last_view_format, VK_FORMAT_R16G16_SNORM);
}

TEST_P(VulkanEtc2Test, CopyBufferToImage2RecordsTheSameUpload) {
  auto source = CreateSource(64 + 128);
  for (std::size_t i = 0; i < 64 + 128; ++i) source.data[i] = static_cast<std::uint8_t>(i * 37 + 5);
  const auto image = CreateImage(32, 8, 1, 1, VK_FORMAT_EAC_R11_UNORM_BLOCK);
  EXPECT_EQ(fake.last_image.format, VK_FORMAT_R16_UNORM);
  VkBufferImageCopy2 region{};
  region.sType = VK_STRUCTURE_TYPE_BUFFER_IMAGE_COPY_2;
  region.bufferOffset = 64;
  region.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
  region.imageExtent = {32, 8, 1};
  VkCopyBufferToImageInfo2 info{};
  info.sType = VK_STRUCTURE_TYPE_COPY_BUFFER_TO_IMAGE_INFO_2;
  info.srcBuffer = source.buffer;
  info.dstImage = image;
  info.dstImageLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
  info.regionCount = 1;
  info.pRegions = &region;
  const auto command = Handle<VkCommandBuffer>(30);
  ASSERT_TRUE(emulation->CmdCopyBufferToImage2(command, &info));
  EXPECT_EQ(fake.copy2_calls, 1u);
  EXPECT_NE(fake.recorded.at(command), source.buffer);
  EXPECT_EQ(fake.upload_regions.at(command)[0].bufferOffset, 0u);
  emulation->PrepareSubmit(&command, 1);
  std::vector<std::uint8_t> expected(32 * 8 * 2);
  ASSERT_TRUE(vk::DecodeEtcImage(EtcFormat::kEacR11, source.data + 64, 128, 32, 8, expected.data(), expected.size()));
  const auto& output = Output(command);
  EXPECT_EQ(std::vector<std::uint8_t>(output.begin(), output.begin() + expected.size()), expected);
}

TEST_P(VulkanEtc2Test, UntrackedSourceIsSkippedAndCounted) {
  const auto image = CreateImage(8, 8);
  VkBufferImageCopy region{};
  region.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
  region.imageExtent = {8, 8, 1};
  const auto command = Handle<VkCommandBuffer>(31);
  CopyBufferToImage(command, Handle<VkBuffer>(0xbad), image, 1, &region);
  const std::uint64_t failures = emulation->Statistics().failures;
  emulation->PrepareSubmit(&command, 1);
  EXPECT_EQ(emulation->Statistics().failures, failures + 1);
}

TEST_P(VulkanEtc2Test, StagingRegionsStayAlignedAfterOddSizedR16Levels) {
  constexpr std::uint32_t kLayers = 2;
  constexpr std::uint32_t kMips = 3;
  auto source = CreateSource(kLayers * kMips * 8);
  for (std::uint32_t i = 0; i < kLayers * kMips * 8; ++i) source.data[i] = static_cast<std::uint8_t>(i * 53 + 7);
  const auto image = CreateImage(4, 4, kLayers, kMips, VK_FORMAT_EAC_R11_UNORM_BLOCK);
  std::vector<VkBufferImageCopy> regions;
  std::vector<VkBufferImageCopy2> regions2;
  for (std::uint32_t layer = 0; layer < kLayers; ++layer) {
    for (std::uint32_t mip = 0; mip < kMips; ++mip) {
      VkBufferImageCopy region{};
      region.bufferOffset = regions.size() * 8;
      region.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, mip, layer, 1};
      region.imageExtent = {4u >> mip, 4u >> mip, 1};
      regions.push_back(region);
      VkBufferImageCopy2 region2{};
      region2.sType = VK_STRUCTURE_TYPE_BUFFER_IMAGE_COPY_2;
      region2.bufferOffset = region.bufferOffset;
      region2.imageSubresource = region.imageSubresource;
      region2.imageExtent = region.imageExtent;
      regions2.push_back(region2);
    }
  }
  const auto command = Handle<VkCommandBuffer>(40);
  CopyBufferToImage(command, source.buffer, image, static_cast<std::uint32_t>(regions.size()), regions.data());
  const auto command2 = Handle<VkCommandBuffer>(41);
  VkCopyBufferToImageInfo2 info{};
  info.sType = VK_STRUCTURE_TYPE_COPY_BUFFER_TO_IMAGE_INFO_2;
  info.srcBuffer = source.buffer;
  info.dstImage = image;
  info.dstImageLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
  info.regionCount = static_cast<std::uint32_t>(regions2.size());
  info.pRegions = regions2.data();
  ASSERT_TRUE(emulation->CmdCopyBufferToImage2(command2, &info));
  emulation->PrepareSubmit(&command, 1);
  emulation->PrepareSubmit(&command2, 1);
  for (const VkCommandBuffer recorded : {command, command2}) {
    const auto& rewritten = fake.upload_regions.at(recorded);
    ASSERT_EQ(rewritten.size(), regions.size());
    const auto& output = Output(recorded);
    for (std::size_t i = 0; i < regions.size(); ++i) {
      SCOPED_TRACE(i);
      EXPECT_EQ(rewritten[i].bufferOffset % 16, 0u) << "staging offset " << rewritten[i].bufferOffset;
      EXPECT_EQ(rewritten[i].bufferRowLength, 0u);
      EXPECT_EQ(rewritten[i].bufferImageHeight, 0u);
      EXPECT_EQ(rewritten[i].imageSubresource.baseArrayLayer, regions[i].imageSubresource.baseArrayLayer);
      EXPECT_EQ(rewritten[i].imageSubresource.mipLevel, regions[i].imageSubresource.mipLevel);
      const std::uint32_t size = regions[i].imageExtent.width;
      std::vector<std::uint8_t> expected(size * size * 2);
      ASSERT_TRUE(vk::DecodeEtcImage(EtcFormat::kEacR11, source.data + regions[i].bufferOffset, 8, size, size,
                                     expected.data(), expected.size()));
      ASSERT_LE(rewritten[i].bufferOffset + expected.size(), output.size());
      EXPECT_TRUE(std::equal(expected.begin(), expected.end(), output.begin() + rewritten[i].bufferOffset));
    }
  }
}

TEST_P(VulkanEtc2Test, SubRectangleRegionsKeepTheirOffsetsAndRows) {
  constexpr std::uint32_t kWidth = 12;
  constexpr std::uint32_t kHeight = 10;
  constexpr std::uint32_t kBlocksWide = 3;
  constexpr std::uint32_t kBlocksHigh = 3;
  auto source = CreateSource(kBlocksWide * kBlocksHigh * 16);
  for (std::uint32_t i = 0; i < kBlocksWide * kBlocksHigh * 16; ++i) {
    source.data[i] = static_cast<std::uint8_t>(i * 97 + 11);
  }
  const auto image = CreateImage(kWidth, kHeight);
  const auto full = DecodeRgba8(source.data, kWidth, kHeight);
  struct Rect {
    std::uint32_t x, y, w, h;
  };
  const Rect rects[] = {{8, 8, 4, 2}, {0, 0, 8, 8}, {8, 0, 4, 8}, {0, 8, 8, 2}};
  std::vector<VkBufferImageCopy> regions;
  for (const Rect& r : rects) {
    VkBufferImageCopy region{};
    region.bufferOffset = ((r.y / 4) * kBlocksWide + r.x / 4) * 16;
    region.bufferRowLength = kWidth;
    region.bufferImageHeight = kHeight;
    region.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
    region.imageOffset = {static_cast<std::int32_t>(r.x), static_cast<std::int32_t>(r.y), 0};
    region.imageExtent = {r.w, r.h, 1};
    regions.push_back(region);
  }
  const auto command = Handle<VkCommandBuffer>(42);
  CopyBufferToImage(command, source.buffer, image, static_cast<std::uint32_t>(regions.size()), regions.data());
  emulation->PrepareSubmit(&command, 1);
  const auto& rewritten = fake.upload_regions.at(command);
  ASSERT_EQ(rewritten.size(), regions.size());
  const auto& output = Output(command);
  for (std::size_t i = 0; i < regions.size(); ++i) {
    SCOPED_TRACE(i);
    const Rect& r = rects[i];
    EXPECT_EQ(rewritten[i].imageOffset.x, static_cast<std::int32_t>(r.x));
    EXPECT_EQ(rewritten[i].imageOffset.y, static_cast<std::int32_t>(r.y));
    EXPECT_EQ(rewritten[i].imageExtent.width, r.w);
    EXPECT_EQ(rewritten[i].imageExtent.height, r.h);
    EXPECT_EQ(rewritten[i].bufferRowLength, 0u);
    for (std::uint32_t y = 0; y < r.h; ++y) {
      const auto* expected = full.data() + ((r.y + y) * kWidth + r.x) * 4;
      const std::size_t offset = rewritten[i].bufferOffset + static_cast<std::size_t>(y) * r.w * 4;
      ASSERT_LE(offset + r.w * 4, output.size());
      EXPECT_TRUE(std::equal(expected, expected + r.w * 4, output.begin() + offset)) << "row " << y;
    }
  }
}

TEST_P(VulkanEtc2Test, ConcurrentCommandBuffersDecodeAndReleaseEverything) {
  constexpr unsigned kThreads = 4;
  constexpr unsigned kIterations = 24;
  const std::size_t buffers_before = fake.sizes.size();
  const std::size_t memories_before = fake.memory_bytes.size();
  std::vector<Source> sources;
  std::vector<VkImage> images;
  std::vector<std::vector<std::uint8_t>> expected;
  for (unsigned t = 0; t < kThreads; ++t) {
    const std::uint32_t size = t % 2 == 0 ? 256 : 64;
    sources.push_back(CreateSource(size * size));
    for (std::uint32_t i = 0; i < size * size; ++i) sources.back().data[i] = static_cast<std::uint8_t>(i * (t + 3));
    images.push_back(CreateImage(size, size));
    expected.push_back(DecodeRgba8(sources.back().data, size, size));
  }
  const std::size_t buffers_with_sources = fake.sizes.size();
  const std::size_t memories_with_sources = fake.memory_bytes.size();
  EXPECT_EQ(buffers_with_sources, buffers_before + kThreads);
  EXPECT_EQ(memories_with_sources, memories_before + kThreads);
  std::atomic<unsigned> mismatches{0};
  std::vector<std::thread> threads;
  for (unsigned t = 0; t < kThreads; ++t) {
    threads.emplace_back([&, t] {
      const std::uint32_t size = t % 2 == 0 ? 256 : 64;
      const VkCommandPool pool = Handle<VkCommandPool>(0x700 + t);
      const VkCommandBuffer command = Handle<VkCommandBuffer>(0x7100 + t);
      emulation->AllocateCommandBuffers(device, pool, 1, &command);
      for (unsigned iteration = 0; iteration < kIterations; ++iteration) {
        Record(command, sources[t], images[t], size, size);
        emulation->PrepareSubmit(&command, 1);
        std::vector<std::uint8_t> output;
        {
          std::lock_guard<std::mutex> lock(fake.mutex);
          const auto& bytes = fake.memory_bytes.at(fake.bindings.at(fake.recorded.at(command)).first);
          output.assign(bytes.begin(), bytes.begin() + expected[t].size());
        }
        if (output != expected[t]) ++mismatches;
        switch (iteration % 3) {
          case 0:
            emulation->ReleaseCommandBuffer(command);
            break;
          case 1:
            emulation->ReleaseCommandPool(device, pool, false);
            break;
          default:
            emulation->FreeCommandBuffers(1, &command);
            emulation->AllocateCommandBuffers(device, pool, 1, &command);
            break;
        }
      }
      emulation->ReleaseCommandPool(device, pool, true);
    });
  }
  for (auto& thread : threads) thread.join();
  EXPECT_EQ(mismatches.load(), 0u);
  EXPECT_FALSE(emulation->HasPendingUploads());
  const std::size_t idle = emulation->Statistics().idle_upload_buffers;
  EXPECT_LE(idle, kThreads);
  EXPECT_EQ(fake.sizes.size(), buffers_with_sources + idle) << "staging buffers leaked";
  EXPECT_EQ(fake.memory_bytes.size(), memories_with_sources + idle) << "staging memory leaked";
  emulation->DestroyDevice(device);
  EXPECT_EQ(fake.sizes.size(), buffers_with_sources);
  EXPECT_EQ(fake.memory_bytes.size(), memories_with_sources);
}

TEST_P(VulkanEtc2Test, StagingSkipsDeviceCoherentAndProtectedMemoryTypes) {
  VkPhysicalDeviceMemoryProperties memory{};
  memory.memoryTypeCount = 4;
  const VkMemoryPropertyFlags host = VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT;
  memory.memoryTypes[0].propertyFlags = host | VK_MEMORY_PROPERTY_HOST_CACHED_BIT |
                                        VK_MEMORY_PROPERTY_DEVICE_COHERENT_BIT_AMD |
                                        VK_MEMORY_PROPERTY_DEVICE_UNCACHED_BIT_AMD;
  memory.memoryTypes[1].propertyFlags = host | VK_MEMORY_PROPERTY_PROTECTED_BIT;
  memory.memoryTypes[2].propertyFlags = host;
  memory.memoryTypes[3].propertyFlags = host | VK_MEMORY_PROPERTY_HOST_CACHED_BIT;
  fake.memory_type_bits = GetParam() ? 0xfu : 0x7u;
  emulation->DestroyDevice(device);
  emulation->RegisterDevice(device, Handle<VkPhysicalDevice>(2), true, memory, &FakeDevice::GetProc);
  auto source = CreateSource(16);
  const auto image = CreateImage(4, 4);
  const auto command = Handle<VkCommandBuffer>(43);
  Record(command, source, image, 4, 4);
  EXPECT_EQ(fake.last_memory_type, GetParam() ? 3u : 2u);
  emulation->PrepareSubmit(&command, 1);
  EXPECT_EQ(Output(command), DecodeRgba8(source.data, 4, 4));
  fake.memory_type_bits = 0;
}

INSTANTIATE_TEST_SUITE_P(HostMemory, VulkanEtc2Test, ::testing::Bool());

TEST(VulkanEtc2PhysicalDeviceTest, ForgottenHandlesAreQueriedAgain) {
  struct Host {
    static void VKAPI_CALL NoEtc2(VkPhysicalDevice, VkPhysicalDeviceFeatures* features) {
      *features = {};
      features->textureCompressionETC2 = VK_FALSE;
    }
    static void VKAPI_CALL Etc2(VkPhysicalDevice, VkPhysicalDeviceFeatures* features) {
      *features = {};
      features->textureCompressionETC2 = VK_TRUE;
    }
  };
  vk::VulkanEtc2Emulation emulation;
  const VkPhysicalDevice handle = Handle<VkPhysicalDevice>(0x4400);
  EXPECT_TRUE(emulation.PhysicalDeviceNeedsEmulation(handle, &Host::NoEtc2));
  EXPECT_TRUE(emulation.PhysicalDeviceNeedsEmulation(handle, &Host::Etc2));
  emulation.ForgetPhysicalDevices(&handle, 1);
  EXPECT_FALSE(emulation.PhysicalDeviceNeedsEmulation(handle, &Host::Etc2));
  emulation.ForgetPhysicalDevices(nullptr, 3);
}

class ScopedHostSlot {
 public:
  ScopedHostSlot(const char* name, PFN_vkVoidFunction replacement) {
    const gen::CommandInfo* info = gen::FindCommand(name);
    EXPECT_NE(info, nullptr) << name;
    index_ = gen::CommandIndex(info);
    previous_ = gen::ExchangeHostSlot(index_, replacement);
  }
  ~ScopedHostSlot() { gen::SetHostSlot(index_, previous_); }

 private:
  std::size_t index_ = 0;
  PFN_vkVoidFunction previous_ = nullptr;
};

template <typename Fn>
PFN_vkVoidFunction AsHost(Fn fn) {
  return reinterpret_cast<PFN_vkVoidFunction>(fn);
}

VkResult VKAPI_CALL FailCommandReset(VkCommandBuffer, VkCommandBufferResetFlags) {
  return VK_ERROR_OUT_OF_DEVICE_MEMORY;
}

TEST_P(VulkanEtc2Test, GuestAllocationRecoversFromAnExhaustedTextureHeap) {
  auto& shared = vk::Etc2Emulation();
  const auto adapter = Handle<VkPhysicalDevice>(0x6201);
  const auto gpu = Handle<VkDevice>(0x6202);
  const auto idle = Handle<VkCommandBuffer>(0x6203);
  const auto live = Handle<VkCommandBuffer>(0x6204);
  struct Cleanup {
    VkDevice device;
    ~Cleanup() { vk::Etc2Emulation().DestroyDevice(device); }
  } cleanup{gpu};
  shared.RegisterDevice(gpu, adapter, true, fake.MemoryProperties(), &FakeDevice::GetProc);
  VkImageCreateInfo info{VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO};
  info.format = VK_FORMAT_ETC2_R8G8B8A8_UNORM_BLOCK;
  info.imageType = VK_IMAGE_TYPE_2D;
  info.extent = {256, 256, 1};
  info.arrayLayers = 1;
  info.mipLevels = 9;
  info.samples = VK_SAMPLE_COUNT_1_BIT;
  info.usage = VK_IMAGE_USAGE_TRANSFER_DST_BIT | VK_IMAGE_USAGE_SAMPLED_BIT;
  VkImage image{};
  ASSERT_EQ(elixir_vk_intercept_vkCreateImage(gpu, &info, nullptr, &image), VK_SUCCESS);
  VkBufferImageCopy region{};
  region.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
  region.imageExtent = info.extent;
  const auto source = Handle<VkBuffer>(0x6205);
  for (auto command : {idle, live}) {
    ASSERT_TRUE(shared.CmdCopyBufferToImage(command, source, image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &region));
  }
  shared.ReleaseCommandBuffer(idle);
  ASSERT_GT(shared.Statistics().idle_upload_bytes, 0u);
  ScopedHostSlot reset("vkResetCommandBuffer", AsHost(&FailCommandReset));
  ASSERT_EQ(elixir_vk_intercept_vkResetCommandBuffer(live, 0), VK_ERROR_OUT_OF_DEVICE_MEMORY);
  const auto before = fake.allocation_attempts;
  fake.live_limit = fake.memory_bytes.size();
  const auto active = fake.recorded.at(live);
  ScopedHostSlot allocation("vkAllocateMemory", AsHost(&FakeDevice::Allocate));
  VkMemoryAllocateInfo request{VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO};
  request.allocationSize = 393216;
  request.memoryTypeIndex = 0;
  VkDeviceMemory block{};
  ASSERT_EQ(elixir_vk_intercept_vkAllocateMemory(gpu, &request, nullptr, &block), VK_SUCCESS);
  EXPECT_EQ(fake.allocation_attempts, before + 2);
  EXPECT_EQ(fake.memory_bytes.at(block).size(), request.allocationSize);
  EXPECT_NE(fake.sizes.find(active), fake.sizes.end());
  EXPECT_EQ(shared.Statistics().idle_upload_bytes, 0u);
  elixir_vk_intercept_vkFreeMemory(gpu, block, nullptr);
  shared.DestroyImage(gpu, image, nullptr);
}

const VkPhysicalDevice kNoEtc2 = Handle<VkPhysicalDevice>(0x5100);
const VkPhysicalDevice kNativeEtc2 = Handle<VkPhysicalDevice>(0x5200);

struct HostQueries {
  VkFormat format = VK_FORMAT_UNDEFINED;
  VkImageCreateFlags flags = 0;
  int calls = 0;
  VkBool32 device_etc2 = VK_TRUE;
  VkBool32 device_features2_etc2 = VK_TRUE;
  VkBool32 device_anisotropy = VK_FALSE;
  bool device_had_features2 = false;
  std::vector<VkFormat> view_formats;
} g_host;

void VKAPI_CALL FakeFeatures(VkPhysicalDevice device, VkPhysicalDeviceFeatures* features) {
  *features = {};
  features->samplerAnisotropy = VK_TRUE;
  features->textureCompressionETC2 = device == kNativeEtc2 ? VK_TRUE : VK_FALSE;
}

void VKAPI_CALL FakeFeatures2(VkPhysicalDevice device, VkPhysicalDeviceFeatures2* features) {
  FakeFeatures(device, &features->features);
}

constexpr VkFormatFeatureFlags kAllFeatures = 0x7fffffffu;

void VKAPI_CALL FakeFormatProperties(VkPhysicalDevice, VkFormat format, VkFormatProperties* properties) {
  g_host.format = format;
  ++g_host.calls;
  *properties = {kAllFeatures, kAllFeatures, kAllFeatures};
}

void VKAPI_CALL FakeFormatProperties2(VkPhysicalDevice device, VkFormat format, VkFormatProperties2* properties) {
  FakeFormatProperties(device, format, &properties->formatProperties);
  for (auto* node = static_cast<VkBaseOutStructure*>(properties->pNext); node != nullptr; node = node->pNext) {
    if (node->sType == VK_STRUCTURE_TYPE_FORMAT_PROPERTIES_3) {
      auto* three = reinterpret_cast<VkFormatProperties3*>(node);
      three->linearTilingFeatures = ~0ull;
      three->optimalTilingFeatures = ~0ull;
      three->bufferFeatures = ~0ull;
    }
  }
}

VkResult VKAPI_CALL FakeImageFormatProperties(VkPhysicalDevice, VkFormat format, VkImageType, VkImageTiling,
                                              VkImageUsageFlags, VkImageCreateFlags flags,
                                              VkImageFormatProperties* properties) {
  g_host.format = format;
  g_host.flags = flags;
  ++g_host.calls;
  *properties = {};
  properties->maxMipLevels = 12;
  properties->sampleCounts = 0xf;
  return VK_SUCCESS;
}

VkResult VKAPI_CALL FakeImageFormatProperties2(VkPhysicalDevice, const VkPhysicalDeviceImageFormatInfo2* info,
                                               VkImageFormatProperties2* properties) {
  g_host.format = info->format;
  g_host.flags = info->flags;
  ++g_host.calls;
  g_host.view_formats.clear();
  for (auto* node = static_cast<const VkBaseInStructure*>(info->pNext); node != nullptr; node = node->pNext) {
    if (node->sType == VK_STRUCTURE_TYPE_IMAGE_FORMAT_LIST_CREATE_INFO) {
      const auto* list = reinterpret_cast<const VkImageFormatListCreateInfo*>(node);
      g_host.view_formats.assign(list->pViewFormats, list->pViewFormats + list->viewFormatCount);
    }
  }
  properties->imageFormatProperties = {};
  properties->imageFormatProperties.maxMipLevels = 12;
  properties->imageFormatProperties.sampleCounts = 0xf;
  return VK_SUCCESS;
}

TEST(VulkanEtc2InterceptorTest, FeatureIsAdvertisedOnlyWhenTheHostLacksIt) {
  ScopedHostSlot features("vkGetPhysicalDeviceFeatures", AsHost(&FakeFeatures));
  ScopedHostSlot features2("vkGetPhysicalDeviceFeatures2", AsHost(&FakeFeatures2));
  VkPhysicalDeviceFeatures f{};
  elixir_vk_intercept_vkGetPhysicalDeviceFeatures(kNoEtc2, &f);
  EXPECT_EQ(f.textureCompressionETC2, VK_TRUE);
  EXPECT_EQ(f.samplerAnisotropy, VK_TRUE);
  VkPhysicalDeviceFeatures2 f2{};
  f2.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2;
  elixir_vk_intercept_vkGetPhysicalDeviceFeatures2(kNoEtc2, &f2);
  EXPECT_EQ(f2.features.textureCompressionETC2, VK_TRUE);
  VkPhysicalDeviceFeatures2 khr{};
  khr.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2;
  {
    ScopedHostSlot empty("vkGetPhysicalDeviceFeatures2KHR", nullptr);
    elixir_vk_intercept_vkGetPhysicalDeviceFeatures2KHR(kNoEtc2, &khr);
  }
  EXPECT_EQ(khr.features.textureCompressionETC2, VK_TRUE);
  elixir_vk_intercept_vkGetPhysicalDeviceFeatures(kNativeEtc2, &f);
  EXPECT_EQ(f.textureCompressionETC2, VK_TRUE);
}

TEST(VulkanEtc2InterceptorTest, FormatQueriesDescribeTheHostFormat) {
  ScopedHostSlot features("vkGetPhysicalDeviceFeatures", AsHost(&FakeFeatures));
  ScopedHostSlot format("vkGetPhysicalDeviceFormatProperties", AsHost(&FakeFormatProperties));
  ScopedHostSlot format2("vkGetPhysicalDeviceFormatProperties2", AsHost(&FakeFormatProperties2));
  ScopedHostSlot image("vkGetPhysicalDeviceImageFormatProperties", AsHost(&FakeImageFormatProperties));
  ScopedHostSlot image2("vkGetPhysicalDeviceImageFormatProperties2", AsHost(&FakeImageFormatProperties2));
  const VkFormatFeatureFlags compressed = vk::EmulatedEtc2FormatFeatures(kAllFeatures);

  VkFormatProperties properties{};
  elixir_vk_intercept_vkGetPhysicalDeviceFormatProperties(kNoEtc2, VK_FORMAT_ETC2_R8G8B8_SRGB_BLOCK, &properties);
  EXPECT_EQ(g_host.format, VK_FORMAT_R8G8B8A8_SRGB);
  EXPECT_EQ(properties.linearTilingFeatures, 0u);
  EXPECT_EQ(properties.optimalTilingFeatures, compressed);
  EXPECT_EQ(properties.bufferFeatures, 0u);
  elixir_vk_intercept_vkGetPhysicalDeviceFormatProperties(kNativeEtc2, VK_FORMAT_ETC2_R8G8B8_SRGB_BLOCK, &properties);
  EXPECT_EQ(g_host.format, VK_FORMAT_ETC2_R8G8B8_SRGB_BLOCK);
  EXPECT_EQ(properties.optimalTilingFeatures, kAllFeatures);
  elixir_vk_intercept_vkGetPhysicalDeviceFormatProperties(kNoEtc2, VK_FORMAT_R8G8B8A8_UNORM, &properties);
  EXPECT_EQ(properties.linearTilingFeatures, kAllFeatures);

  VkFormatProperties3 three{};
  three.sType = VK_STRUCTURE_TYPE_FORMAT_PROPERTIES_3;
  VkFormatProperties2 two{};
  two.sType = VK_STRUCTURE_TYPE_FORMAT_PROPERTIES_2;
  two.pNext = &three;
  elixir_vk_intercept_vkGetPhysicalDeviceFormatProperties2(kNoEtc2, VK_FORMAT_EAC_R11G11_SNORM_BLOCK, &two);
  EXPECT_EQ(g_host.format, VK_FORMAT_R16G16_SNORM);
  EXPECT_EQ(two.formatProperties.optimalTilingFeatures, compressed);
  EXPECT_EQ(three.optimalTilingFeatures, static_cast<VkFormatFeatureFlags2>(compressed));
  EXPECT_EQ(three.linearTilingFeatures, 0u);
  EXPECT_EQ(three.bufferFeatures, 0u);

  VkImageFormatProperties limits{};
  g_host.calls = 0;
  EXPECT_EQ(elixir_vk_intercept_vkGetPhysicalDeviceImageFormatProperties(
                kNoEtc2, VK_FORMAT_ETC2_R8G8B8A8_UNORM_BLOCK, VK_IMAGE_TYPE_2D, VK_IMAGE_TILING_LINEAR,
                VK_IMAGE_USAGE_SAMPLED_BIT, 0, &limits),
            VK_ERROR_FORMAT_NOT_SUPPORTED);
  EXPECT_EQ(elixir_vk_intercept_vkGetPhysicalDeviceImageFormatProperties(
                kNoEtc2, VK_FORMAT_ETC2_R8G8B8A8_UNORM_BLOCK, VK_IMAGE_TYPE_3D, VK_IMAGE_TILING_OPTIMAL,
                VK_IMAGE_USAGE_SAMPLED_BIT, 0, &limits),
            VK_ERROR_FORMAT_NOT_SUPPORTED);
  EXPECT_EQ(g_host.calls, 0);
  EXPECT_EQ(elixir_vk_intercept_vkGetPhysicalDeviceImageFormatProperties(
                kNoEtc2, VK_FORMAT_ETC2_R8G8B8A8_UNORM_BLOCK, VK_IMAGE_TYPE_2D, VK_IMAGE_TILING_OPTIMAL,
                VK_IMAGE_USAGE_SAMPLED_BIT,
                VK_IMAGE_CREATE_BLOCK_TEXEL_VIEW_COMPATIBLE_BIT | VK_IMAGE_CREATE_MUTABLE_FORMAT_BIT, &limits),
            VK_SUCCESS);
  EXPECT_EQ(g_host.format, VK_FORMAT_R8G8B8A8_UNORM);
  EXPECT_EQ(g_host.flags, static_cast<VkImageCreateFlags>(VK_IMAGE_CREATE_MUTABLE_FORMAT_BIT));
  EXPECT_EQ(limits.maxMipLevels, 12u);

  VkPhysicalDeviceImageFormatInfo2 info{};
  info.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_IMAGE_FORMAT_INFO_2;
  info.format = VK_FORMAT_EAC_R11_SNORM_BLOCK;
  info.type = VK_IMAGE_TYPE_2D;
  info.tiling = VK_IMAGE_TILING_OPTIMAL;
  info.usage = VK_IMAGE_USAGE_SAMPLED_BIT;
  VkImageFormatProperties2 out{};
  out.sType = VK_STRUCTURE_TYPE_IMAGE_FORMAT_PROPERTIES_2;
  EXPECT_EQ(elixir_vk_intercept_vkGetPhysicalDeviceImageFormatProperties2(kNoEtc2, &info, &out), VK_SUCCESS);
  EXPECT_EQ(g_host.format, VK_FORMAT_R16_SNORM);
  EXPECT_EQ(info.format, VK_FORMAT_EAC_R11_SNORM_BLOCK);
}

TEST(VulkanEtc2InterceptorTest, ImageFormatQueriesMatchTheEmulatedFeatures) {
  ScopedHostSlot features("vkGetPhysicalDeviceFeatures", AsHost(&FakeFeatures));
  ScopedHostSlot image("vkGetPhysicalDeviceImageFormatProperties", AsHost(&FakeImageFormatProperties));
  ScopedHostSlot image2("vkGetPhysicalDeviceImageFormatProperties2", AsHost(&FakeImageFormatProperties2));
  const auto query = [](VkPhysicalDevice device, VkImageUsageFlags usage, VkImageCreateFlags flags,
                        VkImageFormatProperties* limits) {
    std::memset(limits, 0xcd, sizeof(*limits));
    return elixir_vk_intercept_vkGetPhysicalDeviceImageFormatProperties(
        device, VK_FORMAT_ETC2_R8G8B8_UNORM_BLOCK, VK_IMAGE_TYPE_2D, VK_IMAGE_TILING_OPTIMAL, usage, flags, limits);
  };
  const VkImageFormatProperties zero{};
  VkImageFormatProperties limits{};
  g_host.calls = 0;
  for (const VkImageUsageFlags usage : std::vector<VkImageUsageFlags>{
           VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_STORAGE_BIT, VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT,
           VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_INPUT_ATTACHMENT_BIT, VK_IMAGE_USAGE_HOST_TRANSFER_BIT}) {
    SCOPED_TRACE(usage);
    EXPECT_EQ(query(kNoEtc2, usage, 0, &limits), VK_ERROR_FORMAT_NOT_SUPPORTED);
    EXPECT_EQ(std::memcmp(&limits, &zero, sizeof(zero)), 0);
  }
  EXPECT_EQ(query(kNoEtc2, VK_IMAGE_USAGE_SAMPLED_BIT, VK_IMAGE_CREATE_SPARSE_BINDING_BIT, &limits),
            VK_ERROR_FORMAT_NOT_SUPPORTED);
  EXPECT_EQ(g_host.calls, 0);
  EXPECT_EQ(query(kNoEtc2,
                  VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT,
                  VK_IMAGE_CREATE_MUTABLE_FORMAT_BIT, &limits),
            VK_SUCCESS);
  EXPECT_EQ(limits.sampleCounts, static_cast<VkSampleCountFlags>(VK_SAMPLE_COUNT_1_BIT));
  EXPECT_EQ(limits.maxMipLevels, 12u);
  EXPECT_EQ(query(kNativeEtc2, VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_STORAGE_BIT, 0, &limits), VK_SUCCESS);
  EXPECT_EQ(limits.sampleCounts, 0xfu);
  EXPECT_EQ(g_host.format, VK_FORMAT_ETC2_R8G8B8_UNORM_BLOCK);

  const VkFormat view_formats[] = {VK_FORMAT_ETC2_R8G8B8_SRGB_BLOCK, VK_FORMAT_ETC2_R8G8B8_UNORM_BLOCK};
  VkImageFormatListCreateInfo list{};
  list.sType = VK_STRUCTURE_TYPE_IMAGE_FORMAT_LIST_CREATE_INFO;
  list.viewFormatCount = 2;
  list.pViewFormats = view_formats;
  VkPhysicalDeviceImageFormatInfo2 info{};
  info.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_IMAGE_FORMAT_INFO_2;
  info.pNext = &list;
  info.format = VK_FORMAT_ETC2_R8G8B8_SRGB_BLOCK;
  info.type = VK_IMAGE_TYPE_2D;
  info.tiling = VK_IMAGE_TILING_OPTIMAL;
  info.usage = VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT;
  info.flags = VK_IMAGE_CREATE_MUTABLE_FORMAT_BIT;
  VkImageFormatProperties2 out{};
  out.sType = VK_STRUCTURE_TYPE_IMAGE_FORMAT_PROPERTIES_2;
  EXPECT_EQ(elixir_vk_intercept_vkGetPhysicalDeviceImageFormatProperties2(kNoEtc2, &info, &out), VK_SUCCESS);
  EXPECT_EQ(g_host.format, VK_FORMAT_R8G8B8A8_SRGB);
  EXPECT_EQ(g_host.view_formats, (std::vector<VkFormat>{VK_FORMAT_R8G8B8A8_SRGB, VK_FORMAT_R8G8B8A8_UNORM}));
  EXPECT_EQ(view_formats[0], VK_FORMAT_ETC2_R8G8B8_SRGB_BLOCK);
  EXPECT_EQ(out.imageFormatProperties.sampleCounts, static_cast<VkSampleCountFlags>(VK_SAMPLE_COUNT_1_BIT));
  info.usage = VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT;
  std::memset(&out.imageFormatProperties, 0xcd, sizeof(out.imageFormatProperties));
  EXPECT_EQ(elixir_vk_intercept_vkGetPhysicalDeviceImageFormatProperties2(kNoEtc2, &info, &out),
            VK_ERROR_FORMAT_NOT_SUPPORTED);
  EXPECT_EQ(std::memcmp(&out.imageFormatProperties, &zero, sizeof(zero)), 0);
  EXPECT_EQ(out.sType, VK_STRUCTURE_TYPE_IMAGE_FORMAT_PROPERTIES_2);
}

VkResult VKAPI_CALL FakeEnumeratePhysicalDevices(VkInstance, std::uint32_t* count, VkPhysicalDevice* devices) {
  if (devices != nullptr && *count >= 1) devices[0] = Handle<VkPhysicalDevice>(0x5300);
  *count = 1;
  return VK_SUCCESS;
}
void VKAPI_CALL FakeDestroyInstance(VkInstance, const VkAllocationCallbacks*) {}
bool g_recycled_has_etc2 = false;
void VKAPI_CALL FakeRecycledFeatures(VkPhysicalDevice, VkPhysicalDeviceFeatures* features) {
  *features = {};
  features->textureCompressionETC2 = g_recycled_has_etc2 ? VK_TRUE : VK_FALSE;
}

TEST(VulkanEtc2InterceptorTest, DestroyInstanceForgetsTheEmulationDecision) {
  ScopedHostSlot enumerate("vkEnumeratePhysicalDevices", AsHost(&FakeEnumeratePhysicalDevices));
  ScopedHostSlot destroy("vkDestroyInstance", AsHost(&FakeDestroyInstance));
  ScopedHostSlot features("vkGetPhysicalDeviceFeatures", AsHost(&FakeRecycledFeatures));
  ScopedHostSlot format("vkGetPhysicalDeviceFormatProperties", AsHost(&FakeFormatProperties));
  const VkInstance instance = Handle<VkInstance>(0x5310);
  VkPhysicalDevice physical = VK_NULL_HANDLE;
  std::uint32_t count = 1;
  g_recycled_has_etc2 = false;
  ASSERT_EQ(elixir_vk_intercept_vkEnumeratePhysicalDevices(instance, &count, &physical), VK_SUCCESS);
  VkFormatProperties properties{};
  elixir_vk_intercept_vkGetPhysicalDeviceFormatProperties(physical, VK_FORMAT_EAC_R11_UNORM_BLOCK, &properties);
  EXPECT_EQ(g_host.format, VK_FORMAT_R16_UNORM);
  g_recycled_has_etc2 = true;
  elixir_vk_intercept_vkGetPhysicalDeviceFormatProperties(physical, VK_FORMAT_EAC_R11_UNORM_BLOCK, &properties);
  EXPECT_EQ(g_host.format, VK_FORMAT_R16_UNORM);
  elixir_vk_intercept_vkDestroyInstance(instance, nullptr);
  elixir_vk_intercept_vkGetPhysicalDeviceFormatProperties(physical, VK_FORMAT_EAC_R11_UNORM_BLOCK, &properties);
  EXPECT_EQ(g_host.format, VK_FORMAT_EAC_R11_UNORM_BLOCK);
  vk::Etc2Emulation().ForgetPhysicalDevices(&physical, 1);
}

VkResult VKAPI_CALL FakeCreateDevice(VkPhysicalDevice, const VkDeviceCreateInfo* info, const VkAllocationCallbacks*,
                                     VkDevice*) {
  g_host.device_etc2 = info->pEnabledFeatures != nullptr ? info->pEnabledFeatures->textureCompressionETC2 : 2;
  g_host.device_had_features2 = false;
  for (auto* node = static_cast<const VkBaseInStructure*>(info->pNext); node != nullptr; node = node->pNext) {
    if (node->sType == VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2) {
      const auto* features = reinterpret_cast<const VkPhysicalDeviceFeatures2*>(node);
      g_host.device_had_features2 = true;
      g_host.device_features2_etc2 = features->features.textureCompressionETC2;
      g_host.device_anisotropy = features->features.samplerAnisotropy;
    }
  }
  return VK_ERROR_INITIALIZATION_FAILED;
}

const VkPhysicalDeviceFeatures2 kGuestFeatures2 = [] {
  VkPhysicalDeviceFeatures2 features{};
  features.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2;
  features.features.textureCompressionETC2 = VK_TRUE;
  features.features.samplerAnisotropy = VK_TRUE;
  return features;
}();

TEST(VulkanEtc2InterceptorTest, CreateDeviceHidesTheFeatureFromTheHost) {
  ScopedHostSlot features("vkGetPhysicalDeviceFeatures", AsHost(&FakeFeatures));
  ScopedHostSlot create("vkCreateDevice", AsHost(&FakeCreateDevice));
  VkPhysicalDeviceFeatures enabled{};
  enabled.textureCompressionETC2 = VK_TRUE;
  VkDeviceCreateInfo info{};
  info.sType = VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO;
  info.pEnabledFeatures = &enabled;
  VkDevice device = VK_NULL_HANDLE;
  EXPECT_EQ(elixir_vk_intercept_vkCreateDevice(kNoEtc2, &info, nullptr, &device), VK_ERROR_INITIALIZATION_FAILED);
  EXPECT_EQ(g_host.device_etc2, VK_FALSE);
  EXPECT_EQ(enabled.textureCompressionETC2, VK_TRUE);

  VkDeviceCreateInfo chained{};
  chained.sType = VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO;
  chained.pNext = &kGuestFeatures2;
  EXPECT_EQ(elixir_vk_intercept_vkCreateDevice(kNoEtc2, &chained, nullptr, &device), VK_ERROR_INITIALIZATION_FAILED);
  EXPECT_TRUE(g_host.device_had_features2);
  EXPECT_EQ(g_host.device_features2_etc2, VK_FALSE);
  EXPECT_EQ(g_host.device_anisotropy, VK_TRUE);
  EXPECT_EQ(kGuestFeatures2.features.textureCompressionETC2, VK_TRUE);

  EXPECT_EQ(elixir_vk_intercept_vkCreateDevice(kNativeEtc2, &info, nullptr, &device), VK_ERROR_INITIALIZATION_FAILED);
  EXPECT_EQ(g_host.device_etc2, VK_TRUE);
  EXPECT_EQ(elixir_vk_intercept_vkCreateDevice(kNativeEtc2, &chained, nullptr, &device),
            VK_ERROR_INITIALIZATION_FAILED);
  EXPECT_EQ(g_host.device_features2_etc2, VK_TRUE);
}

struct Forwarded {
  VkCommandBuffer command = VK_NULL_HANDLE;
  VkBuffer buffer = VK_NULL_HANDLE;
  VkImage image = VK_NULL_HANDLE;
  VkImageLayout layout = VK_IMAGE_LAYOUT_UNDEFINED;
  std::uint32_t count = 0;
  const void* regions = nullptr;
  int calls = 0;
} g_forwarded;

void VKAPI_CALL SlotCopyBufferToImage(VkCommandBuffer command, VkBuffer buffer, VkImage image, VkImageLayout layout,
                                      std::uint32_t count, const VkBufferImageCopy* regions) {
  g_forwarded = {command, buffer, image, layout, count, regions, g_forwarded.calls + 1};
}

void VKAPI_CALL SlotCopyImageToBuffer(VkCommandBuffer command, VkImage image, VkImageLayout layout, VkBuffer buffer,
                                      std::uint32_t count, const VkBufferImageCopy* regions) {
  g_forwarded = {command, buffer, image, layout, count, regions, g_forwarded.calls + 1};
}

VkResult VKAPI_CALL SlotQueueSubmit(VkQueue, std::uint32_t count, const VkSubmitInfo*, VkFence) {
  g_forwarded.count = count;
  ++g_forwarded.calls;
  return VK_SUBOPTIMAL_KHR;
}

VkResult VKAPI_CALL SlotBegin(VkCommandBuffer command, const VkCommandBufferBeginInfo*) {
  g_forwarded.command = command;
  ++g_forwarded.calls;
  return VK_SUCCESS;
}

void VKAPI_CALL SlotDeviceImageRequirements(VkDevice, const VkDeviceImageMemoryRequirements* info,
                                            VkMemoryRequirements2* requirements) {
  g_host.format = info->pCreateInfo->format;
  g_host.flags = info->pCreateInfo->flags;
  requirements->memoryRequirements.size = 4096;
}

TEST(VulkanEtc2InterceptorTest, CommandsWithoutAnEmulatedImageAreForwardedUnchanged) {
  ScopedHostSlot copy("vkCmdCopyBufferToImage", AsHost(&SlotCopyBufferToImage));
  ScopedHostSlot submit("vkQueueSubmit", AsHost(&SlotQueueSubmit));
  g_forwarded = {};
  const VkBufferImageCopy regions[3] = {};
  elixir_vk_intercept_vkCmdCopyBufferToImage(Handle<VkCommandBuffer>(0xc0), Handle<VkBuffer>(0xb0),
                                             Handle<VkImage>(0x1a), VK_IMAGE_LAYOUT_GENERAL, 3, regions);
  EXPECT_EQ(g_forwarded.calls, 1);
  EXPECT_EQ(g_forwarded.command, Handle<VkCommandBuffer>(0xc0));
  EXPECT_EQ(g_forwarded.buffer, Handle<VkBuffer>(0xb0));
  EXPECT_EQ(g_forwarded.image, Handle<VkImage>(0x1a));
  EXPECT_EQ(g_forwarded.layout, VK_IMAGE_LAYOUT_GENERAL);
  EXPECT_EQ(g_forwarded.count, 3u);
  EXPECT_EQ(g_forwarded.regions, regions);
  VkSubmitInfo submit_info{};
  submit_info.sType = VK_STRUCTURE_TYPE_SUBMIT_INFO;
  EXPECT_EQ(elixir_vk_intercept_vkQueueSubmit(Handle<VkQueue>(0x9), 1, &submit_info, VK_NULL_HANDLE),
            VK_SUBOPTIMAL_KHR);
  EXPECT_EQ(g_forwarded.calls, 2);
}

void VKAPI_CALL NoopExecuteCommands(VkCommandBuffer, std::uint32_t, const VkCommandBuffer*) {}
void VKAPI_CALL NoopSetLineWidth(VkCommandBuffer, float) {}

VkResult VKAPI_CALL SlowWaitForFences(VkDevice, std::uint32_t, const VkFence*, VkBool32, std::uint64_t) {
  std::this_thread::sleep_for(std::chrono::milliseconds(3));
  return VK_SUCCESS;
}
VkResult VKAPI_CALL QuickQueueWaitIdle(VkQueue) { return VK_SUCCESS; }
VkResult VKAPI_CALL QuickDeviceWaitIdle(VkDevice) { return VK_SUCCESS; }
VkResult VKAPI_CALL QuickSubmit(VkQueue, std::uint32_t, const VkSubmitInfo*, VkFence) { return VK_SUCCESS; }

TEST(VulkanCallTimes, TheReportNamesWhatWasCalledSinceTheLastOne) {
  vk::CallTimesReport();
  EXPECT_TRUE(vk::CallTimesReport().empty());
  ScopedHostSlot wait("vkWaitForFences", AsHost(&SlowWaitForFences));
  ScopedHostSlot queue_idle("vkQueueWaitIdle", AsHost(&QuickQueueWaitIdle));
  ScopedHostSlot device_idle("vkDeviceWaitIdle", AsHost(&QuickDeviceWaitIdle));
  ScopedHostSlot submit("vkQueueSubmit", AsHost(&QuickSubmit));
  const VkDevice device = Handle<VkDevice>(0x31);
  const VkQueue queue = Handle<VkQueue>(0x32);
  EXPECT_EQ(elixir_vk_intercept_vkWaitForFences(device, 0, nullptr, VK_TRUE, 0), VK_SUCCESS);
  EXPECT_EQ(elixir_vk_intercept_vkWaitForFences(device, 0, nullptr, VK_TRUE, 0), VK_SUCCESS);
  EXPECT_EQ(elixir_vk_intercept_vkQueueWaitIdle(queue), VK_SUCCESS);
  EXPECT_EQ(elixir_vk_intercept_vkDeviceWaitIdle(device), VK_SUCCESS);
  EXPECT_EQ(elixir_vk_intercept_vkQueueSubmit(queue, 0, nullptr, VK_NULL_HANDLE), VK_SUCCESS);
  const std::string report = vk::CallTimesReport();
  EXPECT_EQ(report.rfind("vulkan calls: 1 submit in ", 0), 0u) << report;
  const std::size_t waits = report.find(", 2 fence waits in ");
  ASSERT_NE(waits, std::string::npos) << report;
  EXPECT_GE(std::atof(report.c_str() + waits + 19), 5.0) << report;
  EXPECT_NE(report.find(", 1 wait for the queue in "), std::string::npos) << report;
  EXPECT_NE(report.find(", 1 wait for the device in "), std::string::npos) << report;
  EXPECT_EQ(report.find("present"), std::string::npos) << report;
  EXPECT_TRUE(vk::CallTimesReport().empty());
}

TEST(VulkanEtc2InterceptorTest, PassThroughOverheadWithoutEmulation) {
  ASSERT_FALSE(vk::Etc2EmulationActive());
  ScopedHostSlot execute("vkCmdExecuteCommands", AsHost(&NoopExecuteCommands));
  ScopedHostSlot line("vkCmdSetLineWidth", AsHost(&NoopSetLineWidth));
  using HostFn = void(VKAPI_PTR*)(VkCommandBuffer, std::uint32_t, const VkCommandBuffer*);
  HostFn volatile direct = &NoopExecuteCommands;
  auto volatile intercepted = reinterpret_cast<elixir::abi::SysvFn<void(VkCommandBuffer, std::uint32_t,
                                                                        const VkCommandBuffer*)>>(
      gen::FindCommand("vkCmdExecuteCommands")->guest_proc);
  auto volatile wrapper = reinterpret_cast<elixir::abi::SysvFn<void(VkCommandBuffer, float)>>(
      gen::FindCommand("vkCmdSetLineWidth")->guest_proc);
  ASSERT_EQ(reinterpret_cast<void*>(intercepted), reinterpret_cast<void*>(&elixir_vk_intercept_vkCmdExecuteCommands));
  constexpr int kIterations = 20'000'000;
  const VkCommandBuffer cb = Handle<VkCommandBuffer>(0x77);
  const auto time = [&](auto&& body) {
    double best = 1e9;
    for (int round = 0; round < 3; ++round) {
      const auto start = std::chrono::steady_clock::now();
      body();
      best = std::min(best, std::chrono::duration<double, std::nano>(std::chrono::steady_clock::now() - start).count() /
                                kIterations);
    }
    return best;
  };
  const double direct_ns = time([&] {
    for (int i = 0; i < kIterations; ++i) direct(cb, 0, nullptr);
  });
  const double intercepted_ns = time([&] {
    for (int i = 0; i < kIterations; ++i) intercepted(cb, 0, nullptr);
  });
  const double wrapper_ns = time([&] {
    for (int i = 0; i < kIterations; ++i) wrapper(cb, 1.0f);
  });
  std::printf("[ perf ] no-op host function: direct %.2f ns, generated wrapper %.2f ns, ETC2 interceptor without an "
              "emulated device %.2f ns\n",
              direct_ns, wrapper_ns, intercepted_ns);
  EXPECT_LT(intercepted_ns, direct_ns + 10.0);
}

TEST(VulkanEtc2InterceptorTest, EmulatedDeviceThroughTheGuestEntryPoints) {
  FakeDevice fake;
  FakeDevice::active = &fake;
  const VkDevice device = Handle<VkDevice>(0xde0);
  vk::VulkanEtc2Emulation& etc2 = vk::Etc2Emulation();
  etc2.RegisterDevice(device, kNoEtc2, true, fake.MemoryProperties(), &FakeDevice::GetProc);
  ASSERT_TRUE(vk::Etc2EmulationActive());
  ASSERT_TRUE(etc2.Emulates(device));
  const vk::Etc2Statistics before = etc2.Statistics();

  const VkFormat view_formats[] = {VK_FORMAT_ETC2_R8G8B8A8_SRGB_BLOCK, VK_FORMAT_ETC2_R8G8B8A8_UNORM_BLOCK};
  VkImageFormatListCreateInfo list{};
  list.sType = VK_STRUCTURE_TYPE_IMAGE_FORMAT_LIST_CREATE_INFO;
  list.viewFormatCount = 2;
  list.pViewFormats = view_formats;
  VkImageCreateInfo info{};
  info.sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO;
  info.pNext = &list;
  info.flags = VK_IMAGE_CREATE_MUTABLE_FORMAT_BIT;
  info.imageType = VK_IMAGE_TYPE_2D;
  info.format = VK_FORMAT_ETC2_R8G8B8A8_SRGB_BLOCK;
  info.extent = {8, 8, 1};
  info.mipLevels = 1;
  info.arrayLayers = 1;
  info.samples = VK_SAMPLE_COUNT_1_BIT;
  VkImage image = VK_NULL_HANDLE;
  ASSERT_EQ(elixir_vk_intercept_vkCreateImage(device, &info, nullptr, &image), VK_SUCCESS);
  EXPECT_EQ(fake.last_image.format, VK_FORMAT_R8G8B8A8_SRGB);
  EXPECT_EQ(fake.last_view_formats, (std::vector<VkFormat>{VK_FORMAT_R8G8B8A8_SRGB, VK_FORMAT_R8G8B8A8_UNORM}));
  EXPECT_EQ(view_formats[0], VK_FORMAT_ETC2_R8G8B8A8_SRGB_BLOCK);
  EXPECT_TRUE(etc2.IsEmulatedImage(image));
  EXPECT_EQ(etc2.Statistics().images, before.images + 1);

  {
    ScopedHostSlot requirements("vkGetDeviceImageMemoryRequirements", AsHost(&SlotDeviceImageRequirements));
    VkDeviceImageMemoryRequirements query{};
    query.sType = VK_STRUCTURE_TYPE_DEVICE_IMAGE_MEMORY_REQUIREMENTS;
    query.pCreateInfo = &info;
    VkMemoryRequirements2 result{};
    result.sType = VK_STRUCTURE_TYPE_MEMORY_REQUIREMENTS_2;
    elixir_vk_intercept_vkGetDeviceImageMemoryRequirements(device, &query, &result);
    EXPECT_EQ(g_host.format, VK_FORMAT_R8G8B8A8_SRGB);
    EXPECT_EQ(result.memoryRequirements.size, 4096u);
  }

  const VkBuffer staging = Handle<VkBuffer>(fake.next++);
  const VkDeviceMemory memory = Handle<VkDeviceMemory>(fake.next++);
  fake.sizes[staging] = 64;
  fake.memory_bytes[memory].resize(64);
  ASSERT_EQ(elixir_vk_intercept_vkBindBufferMemory(device, staging, memory, 0), VK_SUCCESS);
  void* mapped = nullptr;
  ASSERT_EQ(elixir_vk_intercept_vkMapMemory(device, memory, 0, VK_WHOLE_SIZE, 0, &mapped), VK_SUCCESS);
  auto* bytes = static_cast<std::uint8_t*>(mapped);
  for (int i = 0; i < 64; ++i) bytes[i] = static_cast<std::uint8_t>(i * 11 + 3);

  const VkCommandPool pool = Handle<VkCommandPool>(0x900);
  VkCommandBuffer command = Handle<VkCommandBuffer>(0x910);
  VkBuffer decoded_buffer_after_release = VK_NULL_HANDLE;
  {
    ScopedHostSlot copy("vkCmdCopyBufferToImage", AsHost(&SlotCopyBufferToImage));
    ScopedHostSlot submit("vkQueueSubmit", AsHost(&SlotQueueSubmit));
    ScopedHostSlot begin("vkBeginCommandBuffer", AsHost(&SlotBegin));
    ScopedHostSlot readback("vkCmdCopyImageToBuffer", AsHost(&SlotCopyImageToBuffer));
    etc2.AllocateCommandBuffers(device, pool, 1, &command);
    g_forwarded = {};
    VkBufferImageCopy region{};
    region.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
    region.imageExtent = {8, 8, 1};
    elixir_vk_intercept_vkCmdCopyBufferToImage(command, staging, image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1,
                                               &region);
    EXPECT_EQ(g_forwarded.calls, 0);
    ASSERT_NE(fake.recorded.count(command), 0u);
    const VkBuffer decoded_buffer = fake.recorded.at(command);
    EXPECT_NE(decoded_buffer, staging);
    EXPECT_TRUE(etc2.HasPendingUploads());

    elixir_vk_intercept_vkCmdCopyImageToBuffer(command, image, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, staging, 1,
                                               &region);
    EXPECT_EQ(g_forwarded.calls, 0);
    elixir_vk_intercept_vkCmdCopyImageToBuffer(command, Handle<VkImage>(0x77), VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
                                               staging, 1, &region);
    EXPECT_EQ(g_forwarded.calls, 1);

    VkSubmitInfo submit_info{};
    submit_info.sType = VK_STRUCTURE_TYPE_SUBMIT_INFO;
    submit_info.commandBufferCount = 1;
    submit_info.pCommandBuffers = &command;
    EXPECT_EQ(elixir_vk_intercept_vkQueueSubmit(Handle<VkQueue>(0x9), 1, &submit_info, VK_NULL_HANDLE),
              VK_SUBOPTIMAL_KHR);
    const auto& output = fake.memory_bytes.at(fake.bindings.at(decoded_buffer).first);
    const auto expected = DecodeRgba8(bytes, 8, 8);
    EXPECT_EQ(std::vector<std::uint8_t>(output.begin(), output.begin() + expected.size()), expected);
    EXPECT_EQ(etc2.Statistics().decoded_uploads, before.decoded_uploads + 1);
    EXPECT_EQ(etc2.Statistics().compressed_bytes, before.compressed_bytes + 64);

    g_forwarded = {};
    EXPECT_EQ(elixir_vk_intercept_vkBeginCommandBuffer(command, nullptr), VK_SUCCESS);
    EXPECT_EQ(g_forwarded.calls, 1);
    EXPECT_EQ(fake.sizes.count(decoded_buffer), 1u) << "kept for the next upload";
    EXPECT_FALSE(etc2.HasPendingUploads());
    decoded_buffer_after_release = decoded_buffer;
  }

  elixir_vk_intercept_vkUnmapMemory(device, memory);
  EXPECT_EQ(fake.unmap_calls.load(), 1u);
  elixir_vk_intercept_vkDestroyImage(device, image, nullptr);
  EXPECT_FALSE(etc2.IsEmulatedImage(image));
  etc2.DestroyDevice(device);
  EXPECT_FALSE(etc2.Emulates(device));
  EXPECT_EQ(fake.sizes.count(decoded_buffer_after_release), 0u);
  FakeDevice::active = nullptr;
}

}
