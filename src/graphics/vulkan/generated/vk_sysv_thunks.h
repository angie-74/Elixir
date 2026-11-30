// Copyright 2026 Elixir Project Authors
// Licensed under the Apache License, Version 2.0
//
// GENERATED - do not edit. Produced by tools/gen_vulkan_thunks.py from
// third_party/Vulkan-Headers/registry/vk.xml (VK_HEADER_VERSION 356).
// Regenerate with:  python tools/gen_vulkan_thunks.py
#ifndef ELIXIR_GRAPHICS_VULKAN_GENERATED_VK_SYSV_THUNKS_H_
#define ELIXIR_GRAPHICS_VULKAN_GENERATED_VK_SYSV_THUNKS_H_

#include <cstddef>
#include <cstdint>
#include <string_view>

#include "abi/sysv_abi.h"
#include "graphics/vulkan/vulkan_host_headers.h"

namespace elixir::vulkan::generated {

inline constexpr std::uint32_t kRegistryHeaderVersion = 356;
inline constexpr std::uint32_t kMaxApiVersion = VK_MAKE_API_VERSION(0, 1, 4, 356);

enum class CommandLevel : std::uint8_t {
  kGlobal,
  kInstance,
  kDevice,
};

enum CommandFlag : std::uint8_t {
  kCommandCore = 1 << 0,
  kCommandIntercepted = 1 << 1,
  kCommandHostOnly = 1 << 2,
  kCommandAndroid = 1 << 3,
  kCommandAlias = 1 << 4,
  kCommandProvisional = 1 << 5,
  kCommandLibvulkanExport = 1 << 6,
};

struct CommandInfo {
  const char* name;
  void* guest_proc;
  std::uint32_t core_version;
  const char* extensions;
  CommandLevel level;
  std::uint8_t flags;
};

inline constexpr std::size_t kCommandCount = 798;
extern const CommandInfo kCommands[kCommandCount];

extern PFN_vkVoidFunction g_host_dispatch[kCommandCount];

[[gnu::always_inline]] inline PFN_vkVoidFunction HostSlot(std::size_t index) noexcept {
  return __atomic_load_n(&g_host_dispatch[index], __ATOMIC_RELAXED);
}
[[gnu::always_inline]] inline void SetHostSlot(std::size_t index, PFN_vkVoidFunction entry) noexcept {
  __atomic_store_n(&g_host_dispatch[index], entry, __ATOMIC_RELAXED);
}
[[gnu::always_inline]] inline PFN_vkVoidFunction ExchangeHostSlot(std::size_t index,
                                                                  PFN_vkVoidFunction entry) noexcept {
  return __atomic_exchange_n(&g_host_dispatch[index], entry, __ATOMIC_RELAXED);
}

const CommandInfo* FindCommand(const char* name) noexcept;
inline std::size_t CommandIndex(const CommandInfo* info) noexcept {
  return static_cast<std::size_t>(info - kCommands);
}

std::size_t StructSizeForSType(VkStructureType type) noexcept;

inline constexpr std::size_t kLibvulkanExportCount = 251;
extern const char* const kLibvulkanExports[kLibvulkanExportCount];

inline constexpr std::size_t kGuestExtensionCount = 437;
extern const char* const kGuestExtensions[kGuestExtensionCount];
bool IsGuestExtension(std::string_view name) noexcept;

inline constexpr std::size_t kHostOnlyExtensionCount = 9;
extern const char* const kHostOnlyExtensions[kHostOnlyExtensionCount];
inline constexpr std::size_t kAndroidExtensionCount = 4;
extern const char* const kAndroidExtensions[kAndroidExtensionCount];

enum CommandIndexValue : std::uint16_t {
  kCmd_vkAcquireDrmDisplayEXT = 0,
  kCmd_vkAcquireFullScreenExclusiveModeEXT = 1,
  kCmd_vkAcquireNextImage2KHR = 2,
  kCmd_vkAcquireNextImageKHR = 3,
  kCmd_vkAcquirePerformanceConfigurationINTEL = 4,
  kCmd_vkAcquireProfilingLockKHR = 5,
  kCmd_vkAcquireWinrtDisplayNV = 6,
  kCmd_vkAllocateCommandBuffers = 7,
  kCmd_vkAllocateDescriptorSets = 8,
  kCmd_vkAllocateMemory = 9,
  kCmd_vkAntiLagUpdateAMD = 10,
  kCmd_vkBeginCommandBuffer = 11,
  kCmd_vkBindAccelerationStructureMemoryNV = 12,
  kCmd_vkBindBufferMemory = 13,
  kCmd_vkBindBufferMemory2 = 14,
  kCmd_vkBindBufferMemory2KHR = 15,
  kCmd_vkBindDataGraphPipelineSessionMemoryARM = 16,
  kCmd_vkBindImageMemory = 17,
  kCmd_vkBindImageMemory2 = 18,
  kCmd_vkBindImageMemory2KHR = 19,
  kCmd_vkBindOpticalFlowSessionImageNV = 20,
  kCmd_vkBindTensorMemoryARM = 21,
  kCmd_vkBindVideoSessionMemoryKHR = 22,
  kCmd_vkBuildAccelerationStructuresKHR = 23,
  kCmd_vkBuildMicromapsEXT = 24,
  kCmd_vkClearShaderInstrumentationMetricsARM = 25,
  kCmd_vkCmdBeginConditionalRendering2EXT = 26,
  kCmd_vkCmdBeginConditionalRenderingEXT = 27,
  kCmd_vkCmdBeginCustomResolveEXT = 28,
  kCmd_vkCmdBeginDebugUtilsLabelEXT = 29,
  kCmd_vkCmdBeginGpaSampleAMD = 30,
  kCmd_vkCmdBeginGpaSessionAMD = 31,
  kCmd_vkCmdBeginPerTileExecutionQCOM = 32,
  kCmd_vkCmdBeginQuery = 33,
  kCmd_vkCmdBeginQueryIndexedEXT = 34,
  kCmd_vkCmdBeginRenderPass = 35,
  kCmd_vkCmdBeginRenderPass2 = 36,
  kCmd_vkCmdBeginRenderPass2KHR = 37,
  kCmd_vkCmdBeginRendering = 38,
  kCmd_vkCmdBeginRenderingKHR = 39,
  kCmd_vkCmdBeginShaderInstrumentationARM = 40,
  kCmd_vkCmdBeginTransformFeedback2EXT = 41,
  kCmd_vkCmdBeginTransformFeedbackEXT = 42,
  kCmd_vkCmdBeginVideoCodingKHR = 43,
  kCmd_vkCmdBindDescriptorBufferEmbeddedSamplers2EXT = 44,
  kCmd_vkCmdBindDescriptorBufferEmbeddedSamplersEXT = 45,
  kCmd_vkCmdBindDescriptorBuffersEXT = 46,
  kCmd_vkCmdBindDescriptorSets = 47,
  kCmd_vkCmdBindDescriptorSets2 = 48,
  kCmd_vkCmdBindDescriptorSets2KHR = 49,
  kCmd_vkCmdBindIndexBuffer = 50,
  kCmd_vkCmdBindIndexBuffer2 = 51,
  kCmd_vkCmdBindIndexBuffer2KHR = 52,
  kCmd_vkCmdBindIndexBuffer3KHR = 53,
  kCmd_vkCmdBindInvocationMaskHUAWEI = 54,
  kCmd_vkCmdBindPipeline = 55,
  kCmd_vkCmdBindPipelineShaderGroupNV = 56,
  kCmd_vkCmdBindResourceHeapEXT = 57,
  kCmd_vkCmdBindSamplerHeapEXT = 58,
  kCmd_vkCmdBindShadersEXT = 59,
  kCmd_vkCmdBindShadingRateImageNV = 60,
  kCmd_vkCmdBindTileMemoryQCOM = 61,
  kCmd_vkCmdBindTransformFeedbackBuffers2EXT = 62,
  kCmd_vkCmdBindTransformFeedbackBuffersEXT = 63,
  kCmd_vkCmdBindVertexBuffers = 64,
  kCmd_vkCmdBindVertexBuffers2 = 65,
  kCmd_vkCmdBindVertexBuffers2EXT = 66,
  kCmd_vkCmdBindVertexBuffers3KHR = 67,
  kCmd_vkCmdBlitImage = 68,
  kCmd_vkCmdBlitImage2 = 69,
  kCmd_vkCmdBlitImage2KHR = 70,
  kCmd_vkCmdBuildAccelerationStructureNV = 71,
  kCmd_vkCmdBuildAccelerationStructuresIndirectKHR = 72,
  kCmd_vkCmdBuildAccelerationStructuresKHR = 73,
  kCmd_vkCmdBuildClusterAccelerationStructureIndirectNV = 74,
  kCmd_vkCmdBuildMicromapsEXT = 75,
  kCmd_vkCmdBuildPartitionedAccelerationStructuresNV = 76,
  kCmd_vkCmdClearAttachments = 77,
  kCmd_vkCmdClearColorImage = 78,
  kCmd_vkCmdClearDepthStencilImage = 79,
  kCmd_vkCmdControlVideoCodingKHR = 80,
  kCmd_vkCmdConvertCooperativeVectorMatrixNV = 81,
  kCmd_vkCmdCopyAccelerationStructureKHR = 82,
  kCmd_vkCmdCopyAccelerationStructureNV = 83,
  kCmd_vkCmdCopyAccelerationStructureToMemoryKHR = 84,
  kCmd_vkCmdCopyBuffer = 85,
  kCmd_vkCmdCopyBuffer2 = 86,
  kCmd_vkCmdCopyBuffer2KHR = 87,
  kCmd_vkCmdCopyBufferToImage = 88,
  kCmd_vkCmdCopyBufferToImage2 = 89,
  kCmd_vkCmdCopyBufferToImage2KHR = 90,
  kCmd_vkCmdCopyGpaSessionResultsAMD = 91,
  kCmd_vkCmdCopyImage = 92,
  kCmd_vkCmdCopyImage2 = 93,
  kCmd_vkCmdCopyImage2KHR = 94,
  kCmd_vkCmdCopyImageToBuffer = 95,
  kCmd_vkCmdCopyImageToBuffer2 = 96,
  kCmd_vkCmdCopyImageToBuffer2KHR = 97,
  kCmd_vkCmdCopyImageToMemoryKHR = 98,
  kCmd_vkCmdCopyMemoryIndirectKHR = 99,
  kCmd_vkCmdCopyMemoryIndirectNV = 100,
  kCmd_vkCmdCopyMemoryKHR = 101,
  kCmd_vkCmdCopyMemoryToAccelerationStructureKHR = 102,
  kCmd_vkCmdCopyMemoryToImageIndirectKHR = 103,
  kCmd_vkCmdCopyMemoryToImageIndirectNV = 104,
  kCmd_vkCmdCopyMemoryToImageKHR = 105,
  kCmd_vkCmdCopyMemoryToMicromapEXT = 106,
  kCmd_vkCmdCopyMicromapEXT = 107,
  kCmd_vkCmdCopyMicromapToMemoryEXT = 108,
  kCmd_vkCmdCopyQueryPoolResults = 109,
  kCmd_vkCmdCopyQueryPoolResultsToMemoryKHR = 110,
  kCmd_vkCmdCopyTensorARM = 111,
  kCmd_vkCmdCuLaunchKernelNVX = 112,
  kCmd_vkCmdCudaLaunchKernelNV = 113,
  kCmd_vkCmdDebugMarkerBeginEXT = 114,
  kCmd_vkCmdDebugMarkerEndEXT = 115,
  kCmd_vkCmdDebugMarkerInsertEXT = 116,
  kCmd_vkCmdDecodeVideoKHR = 117,
  kCmd_vkCmdDecompressMemoryEXT = 118,
  kCmd_vkCmdDecompressMemoryIndirectCountEXT = 119,
  kCmd_vkCmdDecompressMemoryIndirectCountNV = 120,
  kCmd_vkCmdDecompressMemoryNV = 121,
  kCmd_vkCmdDispatch = 122,
  kCmd_vkCmdDispatchBase = 123,
  kCmd_vkCmdDispatchBaseKHR = 124,
  kCmd_vkCmdDispatchDataGraphARM = 125,
  kCmd_vkCmdDispatchGraphAMDX = 126,
  kCmd_vkCmdDispatchGraphIndirectAMDX = 127,
  kCmd_vkCmdDispatchGraphIndirectCountAMDX = 128,
  kCmd_vkCmdDispatchIndirect = 129,
  kCmd_vkCmdDispatchIndirect2KHR = 130,
  kCmd_vkCmdDispatchTileQCOM = 131,
  kCmd_vkCmdDraw = 132,
  kCmd_vkCmdDrawClusterHUAWEI = 133,
  kCmd_vkCmdDrawClusterIndirectHUAWEI = 134,
  kCmd_vkCmdDrawIndexed = 135,
  kCmd_vkCmdDrawIndexedIndirect = 136,
  kCmd_vkCmdDrawIndexedIndirect2KHR = 137,
  kCmd_vkCmdDrawIndexedIndirectCount = 138,
  kCmd_vkCmdDrawIndexedIndirectCount2KHR = 139,
  kCmd_vkCmdDrawIndexedIndirectCountAMD = 140,
  kCmd_vkCmdDrawIndexedIndirectCountKHR = 141,
  kCmd_vkCmdDrawIndirect = 142,
  kCmd_vkCmdDrawIndirect2KHR = 143,
  kCmd_vkCmdDrawIndirectByteCount2EXT = 144,
  kCmd_vkCmdDrawIndirectByteCountEXT = 145,
  kCmd_vkCmdDrawIndirectCount = 146,
  kCmd_vkCmdDrawIndirectCount2KHR = 147,
  kCmd_vkCmdDrawIndirectCountAMD = 148,
  kCmd_vkCmdDrawIndirectCountKHR = 149,
  kCmd_vkCmdDrawMeshTasksEXT = 150,
  kCmd_vkCmdDrawMeshTasksIndirect2EXT = 151,
  kCmd_vkCmdDrawMeshTasksIndirectCount2EXT = 152,
  kCmd_vkCmdDrawMeshTasksIndirectCountEXT = 153,
  kCmd_vkCmdDrawMeshTasksIndirectCountNV = 154,
  kCmd_vkCmdDrawMeshTasksIndirectEXT = 155,
  kCmd_vkCmdDrawMeshTasksIndirectNV = 156,
  kCmd_vkCmdDrawMeshTasksNV = 157,
  kCmd_vkCmdDrawMultiEXT = 158,
  kCmd_vkCmdDrawMultiIndexedEXT = 159,
  kCmd_vkCmdEncodeVideoKHR = 160,
  kCmd_vkCmdEndConditionalRenderingEXT = 161,
  kCmd_vkCmdEndDebugUtilsLabelEXT = 162,
  kCmd_vkCmdEndGpaSampleAMD = 163,
  kCmd_vkCmdEndGpaSessionAMD = 164,
  kCmd_vkCmdEndPerTileExecutionQCOM = 165,
  kCmd_vkCmdEndQuery = 166,
  kCmd_vkCmdEndQueryIndexedEXT = 167,
  kCmd_vkCmdEndRenderPass = 168,
  kCmd_vkCmdEndRenderPass2 = 169,
  kCmd_vkCmdEndRenderPass2KHR = 170,
  kCmd_vkCmdEndRendering = 171,
  kCmd_vkCmdEndRendering2EXT = 172,
  kCmd_vkCmdEndRendering2KHR = 173,
  kCmd_vkCmdEndRenderingKHR = 174,
  kCmd_vkCmdEndShaderInstrumentationARM = 175,
  kCmd_vkCmdEndTransformFeedback2EXT = 176,
  kCmd_vkCmdEndTransformFeedbackEXT = 177,
  kCmd_vkCmdEndVideoCodingKHR = 178,
  kCmd_vkCmdExecuteCommands = 179,
  kCmd_vkCmdExecuteGeneratedCommandsEXT = 180,
  kCmd_vkCmdExecuteGeneratedCommandsNV = 181,
  kCmd_vkCmdFillBuffer = 182,
  kCmd_vkCmdFillMemoryKHR = 183,
  kCmd_vkCmdInitializeGraphScratchMemoryAMDX = 184,
  kCmd_vkCmdInsertDebugUtilsLabelEXT = 185,
  kCmd_vkCmdNextSubpass = 186,
  kCmd_vkCmdNextSubpass2 = 187,
  kCmd_vkCmdNextSubpass2KHR = 188,
  kCmd_vkCmdOpticalFlowExecuteNV = 189,
  kCmd_vkCmdPipelineBarrier = 190,
  kCmd_vkCmdPipelineBarrier2 = 191,
  kCmd_vkCmdPipelineBarrier2KHR = 192,
  kCmd_vkCmdPreprocessGeneratedCommandsEXT = 193,
  kCmd_vkCmdPreprocessGeneratedCommandsNV = 194,
  kCmd_vkCmdPushConstants = 195,
  kCmd_vkCmdPushConstants2 = 196,
  kCmd_vkCmdPushConstants2KHR = 197,
  kCmd_vkCmdPushDataEXT = 198,
  kCmd_vkCmdPushDescriptorSet = 199,
  kCmd_vkCmdPushDescriptorSet2 = 200,
  kCmd_vkCmdPushDescriptorSet2KHR = 201,
  kCmd_vkCmdPushDescriptorSetKHR = 202,
  kCmd_vkCmdPushDescriptorSetWithTemplate = 203,
  kCmd_vkCmdPushDescriptorSetWithTemplate2 = 204,
  kCmd_vkCmdPushDescriptorSetWithTemplate2KHR = 205,
  kCmd_vkCmdPushDescriptorSetWithTemplateKHR = 206,
  kCmd_vkCmdResetEvent = 207,
  kCmd_vkCmdResetEvent2 = 208,
  kCmd_vkCmdResetEvent2KHR = 209,
  kCmd_vkCmdResetQueryPool = 210,
  kCmd_vkCmdResolveImage = 211,
  kCmd_vkCmdResolveImage2 = 212,
  kCmd_vkCmdResolveImage2KHR = 213,
  kCmd_vkCmdSetAlphaToCoverageEnableEXT = 214,
  kCmd_vkCmdSetAlphaToOneEnableEXT = 215,
  kCmd_vkCmdSetAttachmentFeedbackLoopEnableEXT = 216,
  kCmd_vkCmdSetBlendConstants = 217,
  kCmd_vkCmdSetCheckpointNV = 218,
  kCmd_vkCmdSetCoarseSampleOrderNV = 219,
  kCmd_vkCmdSetColorBlendAdvancedEXT = 220,
  kCmd_vkCmdSetColorBlendEnableEXT = 221,
  kCmd_vkCmdSetColorBlendEquationEXT = 222,
  kCmd_vkCmdSetColorWriteEnableEXT = 223,
  kCmd_vkCmdSetColorWriteMaskEXT = 224,
  kCmd_vkCmdSetComputeOccupancyPriorityNV = 225,
  kCmd_vkCmdSetConservativeRasterizationModeEXT = 226,
  kCmd_vkCmdSetCoverageModulationModeNV = 227,
  kCmd_vkCmdSetCoverageModulationTableEnableNV = 228,
  kCmd_vkCmdSetCoverageModulationTableNV = 229,
  kCmd_vkCmdSetCoverageReductionModeNV = 230,
  kCmd_vkCmdSetCoverageToColorEnableNV = 231,
  kCmd_vkCmdSetCoverageToColorLocationNV = 232,
  kCmd_vkCmdSetCullMode = 233,
  kCmd_vkCmdSetCullModeEXT = 234,
  kCmd_vkCmdSetDepthBias = 235,
  kCmd_vkCmdSetDepthBias2EXT = 236,
  kCmd_vkCmdSetDepthBiasEnable = 237,
  kCmd_vkCmdSetDepthBiasEnableEXT = 238,
  kCmd_vkCmdSetDepthBounds = 239,
  kCmd_vkCmdSetDepthBoundsTestEnable = 240,
  kCmd_vkCmdSetDepthBoundsTestEnableEXT = 241,
  kCmd_vkCmdSetDepthClampEnableEXT = 242,
  kCmd_vkCmdSetDepthClampRangeEXT = 243,
  kCmd_vkCmdSetDepthClipEnableEXT = 244,
  kCmd_vkCmdSetDepthClipNegativeOneToOneEXT = 245,
  kCmd_vkCmdSetDepthCompareOp = 246,
  kCmd_vkCmdSetDepthCompareOpEXT = 247,
  kCmd_vkCmdSetDepthTestEnable = 248,
  kCmd_vkCmdSetDepthTestEnableEXT = 249,
  kCmd_vkCmdSetDepthWriteEnable = 250,
  kCmd_vkCmdSetDepthWriteEnableEXT = 251,
  kCmd_vkCmdSetDescriptorBufferOffsets2EXT = 252,
  kCmd_vkCmdSetDescriptorBufferOffsetsEXT = 253,
  kCmd_vkCmdSetDeviceMask = 254,
  kCmd_vkCmdSetDeviceMaskKHR = 255,
  kCmd_vkCmdSetDiscardRectangleEXT = 256,
  kCmd_vkCmdSetDiscardRectangleEnableEXT = 257,
  kCmd_vkCmdSetDiscardRectangleModeEXT = 258,
  kCmd_vkCmdSetDispatchParametersARM = 259,
  kCmd_vkCmdSetEvent = 260,
  kCmd_vkCmdSetEvent2 = 261,
  kCmd_vkCmdSetEvent2KHR = 262,
  kCmd_vkCmdSetExclusiveScissorEnableNV = 263,
  kCmd_vkCmdSetExclusiveScissorNV = 264,
  kCmd_vkCmdSetExtraPrimitiveOverestimationSizeEXT = 265,
  kCmd_vkCmdSetFragmentShadingRateEnumNV = 266,
  kCmd_vkCmdSetFragmentShadingRateKHR = 267,
  kCmd_vkCmdSetFrontFace = 268,
  kCmd_vkCmdSetFrontFaceEXT = 269,
  kCmd_vkCmdSetLineRasterizationModeEXT = 270,
  kCmd_vkCmdSetLineStipple = 271,
  kCmd_vkCmdSetLineStippleEXT = 272,
  kCmd_vkCmdSetLineStippleEnableEXT = 273,
  kCmd_vkCmdSetLineStippleKHR = 274,
  kCmd_vkCmdSetLineWidth = 275,
  kCmd_vkCmdSetLogicOpEXT = 276,
  kCmd_vkCmdSetLogicOpEnableEXT = 277,
  kCmd_vkCmdSetPatchControlPointsEXT = 278,
  kCmd_vkCmdSetPerformanceMarkerINTEL = 279,
  kCmd_vkCmdSetPerformanceOverrideINTEL = 280,
  kCmd_vkCmdSetPerformanceStreamMarkerINTEL = 281,
  kCmd_vkCmdSetPolygonModeEXT = 282,
  kCmd_vkCmdSetPrimitiveRestartEnable = 283,
  kCmd_vkCmdSetPrimitiveRestartEnableEXT = 284,
  kCmd_vkCmdSetPrimitiveRestartIndexEXT = 285,
  kCmd_vkCmdSetPrimitiveTopology = 286,
  kCmd_vkCmdSetPrimitiveTopologyEXT = 287,
  kCmd_vkCmdSetProvokingVertexModeEXT = 288,
  kCmd_vkCmdSetRasterizationSamplesEXT = 289,
  kCmd_vkCmdSetRasterizationStreamEXT = 290,
  kCmd_vkCmdSetRasterizerDiscardEnable = 291,
  kCmd_vkCmdSetRasterizerDiscardEnableEXT = 292,
  kCmd_vkCmdSetRayTracingPipelineStackSizeKHR = 293,
  kCmd_vkCmdSetRenderingAttachmentLocations = 294,
  kCmd_vkCmdSetRenderingAttachmentLocationsKHR = 295,
  kCmd_vkCmdSetRenderingInputAttachmentIndices = 296,
  kCmd_vkCmdSetRenderingInputAttachmentIndicesKHR = 297,
  kCmd_vkCmdSetRepresentativeFragmentTestEnableNV = 298,
  kCmd_vkCmdSetSampleLocationsEXT = 299,
  kCmd_vkCmdSetSampleLocationsEnableEXT = 300,
  kCmd_vkCmdSetSampleMaskEXT = 301,
  kCmd_vkCmdSetScissor = 302,
  kCmd_vkCmdSetScissorWithCount = 303,
  kCmd_vkCmdSetScissorWithCountEXT = 304,
  kCmd_vkCmdSetShadingRateImageEnableNV = 305,
  kCmd_vkCmdSetStencilCompareMask = 306,
  kCmd_vkCmdSetStencilOp = 307,
  kCmd_vkCmdSetStencilOpEXT = 308,
  kCmd_vkCmdSetStencilReference = 309,
  kCmd_vkCmdSetStencilTestEnable = 310,
  kCmd_vkCmdSetStencilTestEnableEXT = 311,
  kCmd_vkCmdSetStencilWriteMask = 312,
  kCmd_vkCmdSetTessellationDomainOriginEXT = 313,
  kCmd_vkCmdSetVertexInputEXT = 314,
  kCmd_vkCmdSetViewport = 315,
  kCmd_vkCmdSetViewportShadingRatePaletteNV = 316,
  kCmd_vkCmdSetViewportSwizzleNV = 317,
  kCmd_vkCmdSetViewportWScalingEnableNV = 318,
  kCmd_vkCmdSetViewportWScalingNV = 319,
  kCmd_vkCmdSetViewportWithCount = 320,
  kCmd_vkCmdSetViewportWithCountEXT = 321,
  kCmd_vkCmdSubpassShadingHUAWEI = 322,
  kCmd_vkCmdTraceRaysIndirect2KHR = 323,
  kCmd_vkCmdTraceRaysIndirectKHR = 324,
  kCmd_vkCmdTraceRaysKHR = 325,
  kCmd_vkCmdTraceRaysNV = 326,
  kCmd_vkCmdUpdateBuffer = 327,
  kCmd_vkCmdUpdateMemoryKHR = 328,
  kCmd_vkCmdUpdatePipelineIndirectBufferNV = 329,
  kCmd_vkCmdWaitEvents = 330,
  kCmd_vkCmdWaitEvents2 = 331,
  kCmd_vkCmdWaitEvents2KHR = 332,
  kCmd_vkCmdWriteAccelerationStructuresPropertiesKHR = 333,
  kCmd_vkCmdWriteAccelerationStructuresPropertiesNV = 334,
  kCmd_vkCmdWriteBufferMarker2AMD = 335,
  kCmd_vkCmdWriteBufferMarkerAMD = 336,
  kCmd_vkCmdWriteMarkerToMemoryAMD = 337,
  kCmd_vkCmdWriteMicromapsPropertiesEXT = 338,
  kCmd_vkCmdWriteTimestamp = 339,
  kCmd_vkCmdWriteTimestamp2 = 340,
  kCmd_vkCmdWriteTimestamp2KHR = 341,
  kCmd_vkCompileDeferredNV = 342,
  kCmd_vkConvertCooperativeVectorMatrixNV = 343,
  kCmd_vkCopyAccelerationStructureKHR = 344,
  kCmd_vkCopyAccelerationStructureToMemoryKHR = 345,
  kCmd_vkCopyImageToImage = 346,
  kCmd_vkCopyImageToImageEXT = 347,
  kCmd_vkCopyImageToMemory = 348,
  kCmd_vkCopyImageToMemoryEXT = 349,
  kCmd_vkCopyMemoryToAccelerationStructureKHR = 350,
  kCmd_vkCopyMemoryToImage = 351,
  kCmd_vkCopyMemoryToImageEXT = 352,
  kCmd_vkCopyMemoryToMicromapEXT = 353,
  kCmd_vkCopyMicromapEXT = 354,
  kCmd_vkCopyMicromapToMemoryEXT = 355,
  kCmd_vkCreateAccelerationStructure2KHR = 356,
  kCmd_vkCreateAccelerationStructureKHR = 357,
  kCmd_vkCreateAccelerationStructureNV = 358,
  kCmd_vkCreateAndroidSurfaceKHR = 359,
  kCmd_vkCreateBuffer = 360,
  kCmd_vkCreateBufferView = 361,
  kCmd_vkCreateCommandPool = 362,
  kCmd_vkCreateComputePipelines = 363,
  kCmd_vkCreateCuFunctionNVX = 364,
  kCmd_vkCreateCuModuleNVX = 365,
  kCmd_vkCreateCudaFunctionNV = 366,
  kCmd_vkCreateCudaModuleNV = 367,
  kCmd_vkCreateDataGraphPipelineSessionARM = 368,
  kCmd_vkCreateDataGraphPipelinesARM = 369,
  kCmd_vkCreateDebugReportCallbackEXT = 370,
  kCmd_vkCreateDebugUtilsMessengerEXT = 371,
  kCmd_vkCreateDeferredOperationKHR = 372,
  kCmd_vkCreateDescriptorPool = 373,
  kCmd_vkCreateDescriptorSetLayout = 374,
  kCmd_vkCreateDescriptorUpdateTemplate = 375,
  kCmd_vkCreateDescriptorUpdateTemplateKHR = 376,
  kCmd_vkCreateDevice = 377,
  kCmd_vkCreateDisplayModeKHR = 378,
  kCmd_vkCreateDisplayPlaneSurfaceKHR = 379,
  kCmd_vkCreateEvent = 380,
  kCmd_vkCreateExecutionGraphPipelinesAMDX = 381,
  kCmd_vkCreateExternalComputeQueueNV = 382,
  kCmd_vkCreateFence = 383,
  kCmd_vkCreateFramebuffer = 384,
  kCmd_vkCreateGpaSessionAMD = 385,
  kCmd_vkCreateGraphicsPipelines = 386,
  kCmd_vkCreateHeadlessSurfaceEXT = 387,
  kCmd_vkCreateImage = 388,
  kCmd_vkCreateImageView = 389,
  kCmd_vkCreateIndirectCommandsLayoutEXT = 390,
  kCmd_vkCreateIndirectCommandsLayoutNV = 391,
  kCmd_vkCreateIndirectExecutionSetEXT = 392,
  kCmd_vkCreateInstance = 393,
  kCmd_vkCreateMicromapEXT = 394,
  kCmd_vkCreateOpticalFlowSessionNV = 395,
  kCmd_vkCreatePipelineBinariesKHR = 396,
  kCmd_vkCreatePipelineCache = 397,
  kCmd_vkCreatePipelineLayout = 398,
  kCmd_vkCreatePrivateDataSlot = 399,
  kCmd_vkCreatePrivateDataSlotEXT = 400,
  kCmd_vkCreateQueryPool = 401,
  kCmd_vkCreateRayTracingPipelinesKHR = 402,
  kCmd_vkCreateRayTracingPipelinesNV = 403,
  kCmd_vkCreateRenderPass = 404,
  kCmd_vkCreateRenderPass2 = 405,
  kCmd_vkCreateRenderPass2KHR = 406,
  kCmd_vkCreateSampler = 407,
  kCmd_vkCreateSamplerYcbcrConversion = 408,
  kCmd_vkCreateSamplerYcbcrConversionKHR = 409,
  kCmd_vkCreateSemaphore = 410,
  kCmd_vkCreateShaderInstrumentationARM = 411,
  kCmd_vkCreateShaderModule = 412,
  kCmd_vkCreateShadersEXT = 413,
  kCmd_vkCreateSharedSwapchainsKHR = 414,
  kCmd_vkCreateSwapchainKHR = 415,
  kCmd_vkCreateTensorARM = 416,
  kCmd_vkCreateTensorViewARM = 417,
  kCmd_vkCreateValidationCacheEXT = 418,
  kCmd_vkCreateVideoSessionKHR = 419,
  kCmd_vkCreateVideoSessionParametersKHR = 420,
  kCmd_vkCreateWin32SurfaceKHR = 421,
  kCmd_vkDebugMarkerSetObjectNameEXT = 422,
  kCmd_vkDebugMarkerSetObjectTagEXT = 423,
  kCmd_vkDebugReportMessageEXT = 424,
  kCmd_vkDeferredOperationJoinKHR = 425,
  kCmd_vkDestroyAccelerationStructureKHR = 426,
  kCmd_vkDestroyAccelerationStructureNV = 427,
  kCmd_vkDestroyBuffer = 428,
  kCmd_vkDestroyBufferView = 429,
  kCmd_vkDestroyCommandPool = 430,
  kCmd_vkDestroyCuFunctionNVX = 431,
  kCmd_vkDestroyCuModuleNVX = 432,
  kCmd_vkDestroyCudaFunctionNV = 433,
  kCmd_vkDestroyCudaModuleNV = 434,
  kCmd_vkDestroyDataGraphPipelineSessionARM = 435,
  kCmd_vkDestroyDebugReportCallbackEXT = 436,
  kCmd_vkDestroyDebugUtilsMessengerEXT = 437,
  kCmd_vkDestroyDeferredOperationKHR = 438,
  kCmd_vkDestroyDescriptorPool = 439,
  kCmd_vkDestroyDescriptorSetLayout = 440,
  kCmd_vkDestroyDescriptorUpdateTemplate = 441,
  kCmd_vkDestroyDescriptorUpdateTemplateKHR = 442,
  kCmd_vkDestroyDevice = 443,
  kCmd_vkDestroyEvent = 444,
  kCmd_vkDestroyExternalComputeQueueNV = 445,
  kCmd_vkDestroyFence = 446,
  kCmd_vkDestroyFramebuffer = 447,
  kCmd_vkDestroyGpaSessionAMD = 448,
  kCmd_vkDestroyImage = 449,
  kCmd_vkDestroyImageView = 450,
  kCmd_vkDestroyIndirectCommandsLayoutEXT = 451,
  kCmd_vkDestroyIndirectCommandsLayoutNV = 452,
  kCmd_vkDestroyIndirectExecutionSetEXT = 453,
  kCmd_vkDestroyInstance = 454,
  kCmd_vkDestroyMicromapEXT = 455,
  kCmd_vkDestroyOpticalFlowSessionNV = 456,
  kCmd_vkDestroyPipeline = 457,
  kCmd_vkDestroyPipelineBinaryKHR = 458,
  kCmd_vkDestroyPipelineCache = 459,
  kCmd_vkDestroyPipelineLayout = 460,
  kCmd_vkDestroyPrivateDataSlot = 461,
  kCmd_vkDestroyPrivateDataSlotEXT = 462,
  kCmd_vkDestroyQueryPool = 463,
  kCmd_vkDestroyRenderPass = 464,
  kCmd_vkDestroySampler = 465,
  kCmd_vkDestroySamplerYcbcrConversion = 466,
  kCmd_vkDestroySamplerYcbcrConversionKHR = 467,
  kCmd_vkDestroySemaphore = 468,
  kCmd_vkDestroyShaderEXT = 469,
  kCmd_vkDestroyShaderInstrumentationARM = 470,
  kCmd_vkDestroyShaderModule = 471,
  kCmd_vkDestroySurfaceKHR = 472,
  kCmd_vkDestroySwapchainKHR = 473,
  kCmd_vkDestroyTensorARM = 474,
  kCmd_vkDestroyTensorViewARM = 475,
  kCmd_vkDestroyValidationCacheEXT = 476,
  kCmd_vkDestroyVideoSessionKHR = 477,
  kCmd_vkDestroyVideoSessionParametersKHR = 478,
  kCmd_vkDeviceWaitIdle = 479,
  kCmd_vkDisplayPowerControlEXT = 480,
  kCmd_vkEndCommandBuffer = 481,
  kCmd_vkEnumerateDeviceExtensionProperties = 482,
  kCmd_vkEnumerateDeviceLayerProperties = 483,
  kCmd_vkEnumerateInstanceExtensionProperties = 484,
  kCmd_vkEnumerateInstanceLayerProperties = 485,
  kCmd_vkEnumerateInstanceVersion = 486,
  kCmd_vkEnumeratePhysicalDeviceGroups = 487,
  kCmd_vkEnumeratePhysicalDeviceGroupsKHR = 488,
  kCmd_vkEnumeratePhysicalDeviceQueueFamilyPerformanceCountersByRegionARM = 489,
  kCmd_vkEnumeratePhysicalDeviceQueueFamilyPerformanceQueryCountersKHR = 490,
  kCmd_vkEnumeratePhysicalDeviceShaderInstrumentationMetricsARM = 491,
  kCmd_vkEnumeratePhysicalDevices = 492,
  kCmd_vkFlushMappedMemoryRanges = 493,
  kCmd_vkFreeCommandBuffers = 494,
  kCmd_vkFreeDescriptorSets = 495,
  kCmd_vkFreeMemory = 496,
  kCmd_vkGetAccelerationStructureBuildSizesKHR = 497,
  kCmd_vkGetAccelerationStructureDeviceAddressKHR = 498,
  kCmd_vkGetAccelerationStructureHandleNV = 499,
  kCmd_vkGetAccelerationStructureMemoryRequirementsNV = 500,
  kCmd_vkGetAccelerationStructureOpaqueCaptureDescriptorDataEXT = 501,
  kCmd_vkGetAndroidHardwareBufferPropertiesANDROID = 502,
  kCmd_vkGetBufferDeviceAddress = 503,
  kCmd_vkGetBufferDeviceAddressEXT = 504,
  kCmd_vkGetBufferDeviceAddressKHR = 505,
  kCmd_vkGetBufferMemoryRequirements = 506,
  kCmd_vkGetBufferMemoryRequirements2 = 507,
  kCmd_vkGetBufferMemoryRequirements2KHR = 508,
  kCmd_vkGetBufferOpaqueCaptureAddress = 509,
  kCmd_vkGetBufferOpaqueCaptureAddressKHR = 510,
  kCmd_vkGetBufferOpaqueCaptureDescriptorDataEXT = 511,
  kCmd_vkGetCalibratedTimestampsEXT = 512,
  kCmd_vkGetCalibratedTimestampsKHR = 513,
  kCmd_vkGetClusterAccelerationStructureBuildSizesNV = 514,
  kCmd_vkGetCudaModuleCacheNV = 515,
  kCmd_vkGetDataGraphPipelineAvailablePropertiesARM = 516,
  kCmd_vkGetDataGraphPipelinePropertiesARM = 517,
  kCmd_vkGetDataGraphPipelineSessionBindPointRequirementsARM = 518,
  kCmd_vkGetDataGraphPipelineSessionMemoryRequirementsARM = 519,
  kCmd_vkGetDeferredOperationMaxConcurrencyKHR = 520,
  kCmd_vkGetDeferredOperationResultKHR = 521,
  kCmd_vkGetDescriptorEXT = 522,
  kCmd_vkGetDescriptorSetHostMappingVALVE = 523,
  kCmd_vkGetDescriptorSetLayoutBindingOffsetEXT = 524,
  kCmd_vkGetDescriptorSetLayoutHostMappingInfoVALVE = 525,
  kCmd_vkGetDescriptorSetLayoutSizeEXT = 526,
  kCmd_vkGetDescriptorSetLayoutSupport = 527,
  kCmd_vkGetDescriptorSetLayoutSupportKHR = 528,
  kCmd_vkGetDeviceAccelerationStructureCompatibilityKHR = 529,
  kCmd_vkGetDeviceBufferMemoryRequirements = 530,
  kCmd_vkGetDeviceBufferMemoryRequirementsKHR = 531,
  kCmd_vkGetDeviceCombinedImageSamplerIndexNVX = 532,
  kCmd_vkGetDeviceFaultDebugInfoKHR = 533,
  kCmd_vkGetDeviceFaultInfoEXT = 534,
  kCmd_vkGetDeviceFaultReportsKHR = 535,
  kCmd_vkGetDeviceGroupPeerMemoryFeatures = 536,
  kCmd_vkGetDeviceGroupPeerMemoryFeaturesKHR = 537,
  kCmd_vkGetDeviceGroupPresentCapabilitiesKHR = 538,
  kCmd_vkGetDeviceGroupSurfacePresentModes2EXT = 539,
  kCmd_vkGetDeviceGroupSurfacePresentModesKHR = 540,
  kCmd_vkGetDeviceImageMemoryRequirements = 541,
  kCmd_vkGetDeviceImageMemoryRequirementsKHR = 542,
  kCmd_vkGetDeviceImageSparseMemoryRequirements = 543,
  kCmd_vkGetDeviceImageSparseMemoryRequirementsKHR = 544,
  kCmd_vkGetDeviceImageSubresourceLayout = 545,
  kCmd_vkGetDeviceImageSubresourceLayoutKHR = 546,
  kCmd_vkGetDeviceMemoryCommitment = 547,
  kCmd_vkGetDeviceMemoryOpaqueCaptureAddress = 548,
  kCmd_vkGetDeviceMemoryOpaqueCaptureAddressKHR = 549,
  kCmd_vkGetDeviceMicromapCompatibilityEXT = 550,
  kCmd_vkGetDeviceProcAddr = 551,
  kCmd_vkGetDeviceQueue = 552,
  kCmd_vkGetDeviceQueue2 = 553,
  kCmd_vkGetDeviceSubpassShadingMaxWorkgroupSizeHUAWEI = 554,
  kCmd_vkGetDeviceTensorMemoryRequirementsARM = 555,
  kCmd_vkGetDisplayModeProperties2KHR = 556,
  kCmd_vkGetDisplayModePropertiesKHR = 557,
  kCmd_vkGetDisplayPlaneCapabilities2KHR = 558,
  kCmd_vkGetDisplayPlaneCapabilitiesKHR = 559,
  kCmd_vkGetDisplayPlaneSupportedDisplaysKHR = 560,
  kCmd_vkGetDrmDisplayEXT = 561,
  kCmd_vkGetDynamicRenderingTilePropertiesQCOM = 562,
  kCmd_vkGetEncodedVideoSessionParametersKHR = 563,
  kCmd_vkGetEventStatus = 564,
  kCmd_vkGetExecutionGraphPipelineNodeIndexAMDX = 565,
  kCmd_vkGetExecutionGraphPipelineScratchSizeAMDX = 566,
  kCmd_vkGetExternalComputeQueueDataNV = 567,
  kCmd_vkGetFenceFdKHR = 568,
  kCmd_vkGetFenceStatus = 569,
  kCmd_vkGetFenceWin32HandleKHR = 570,
  kCmd_vkGetFramebufferTilePropertiesQCOM = 571,
  kCmd_vkGetGeneratedCommandsMemoryRequirementsEXT = 572,
  kCmd_vkGetGeneratedCommandsMemoryRequirementsNV = 573,
  kCmd_vkGetGpaDeviceClockInfoAMD = 574,
  kCmd_vkGetGpaSessionResultsAMD = 575,
  kCmd_vkGetGpaSessionStatusAMD = 576,
  kCmd_vkGetImageDrmFormatModifierPropertiesEXT = 577,
  kCmd_vkGetImageMemoryRequirements = 578,
  kCmd_vkGetImageMemoryRequirements2 = 579,
  kCmd_vkGetImageMemoryRequirements2KHR = 580,
  kCmd_vkGetImageOpaqueCaptureDataEXT = 581,
  kCmd_vkGetImageOpaqueCaptureDescriptorDataEXT = 582,
  kCmd_vkGetImageSparseMemoryRequirements = 583,
  kCmd_vkGetImageSparseMemoryRequirements2 = 584,
  kCmd_vkGetImageSparseMemoryRequirements2KHR = 585,
  kCmd_vkGetImageSubresourceLayout = 586,
  kCmd_vkGetImageSubresourceLayout2 = 587,
  kCmd_vkGetImageSubresourceLayout2EXT = 588,
  kCmd_vkGetImageSubresourceLayout2KHR = 589,
  kCmd_vkGetImageViewAddressNVX = 590,
  kCmd_vkGetImageViewHandle64NVX = 591,
  kCmd_vkGetImageViewHandleNVX = 592,
  kCmd_vkGetImageViewOpaqueCaptureDescriptorDataEXT = 593,
  kCmd_vkGetInstanceProcAddr = 594,
  kCmd_vkGetLatencyTimingsNV = 595,
  kCmd_vkGetMemoryAndroidHardwareBufferANDROID = 596,
  kCmd_vkGetMemoryFdKHR = 597,
  kCmd_vkGetMemoryFdPropertiesKHR = 598,
  kCmd_vkGetMemoryHostPointerPropertiesEXT = 599,
  kCmd_vkGetMemoryRemoteAddressNV = 600,
  kCmd_vkGetMemoryWin32HandleKHR = 601,
  kCmd_vkGetMemoryWin32HandleNV = 602,
  kCmd_vkGetMemoryWin32HandlePropertiesKHR = 603,
  kCmd_vkGetMicromapBuildSizesEXT = 604,
  kCmd_vkGetPartitionedAccelerationStructuresBuildSizesNV = 605,
  kCmd_vkGetPastPresentationTimingEXT = 606,
  kCmd_vkGetPastPresentationTimingGOOGLE = 607,
  kCmd_vkGetPerformanceParameterINTEL = 608,
  kCmd_vkGetPhysicalDeviceCalibrateableTimeDomainsEXT = 609,
  kCmd_vkGetPhysicalDeviceCalibrateableTimeDomainsKHR = 610,
  kCmd_vkGetPhysicalDeviceCooperativeMatrixFlexibleDimensionsPropertiesNV = 611,
  kCmd_vkGetPhysicalDeviceCooperativeMatrixPropertiesKHR = 612,
  kCmd_vkGetPhysicalDeviceCooperativeMatrixPropertiesNV = 613,
  kCmd_vkGetPhysicalDeviceCooperativeVectorPropertiesNV = 614,
  kCmd_vkGetPhysicalDeviceDescriptorSizeEXT = 615,
  kCmd_vkGetPhysicalDeviceDisplayPlaneProperties2KHR = 616,
  kCmd_vkGetPhysicalDeviceDisplayPlanePropertiesKHR = 617,
  kCmd_vkGetPhysicalDeviceDisplayProperties2KHR = 618,
  kCmd_vkGetPhysicalDeviceDisplayPropertiesKHR = 619,
  kCmd_vkGetPhysicalDeviceExternalBufferProperties = 620,
  kCmd_vkGetPhysicalDeviceExternalBufferPropertiesKHR = 621,
  kCmd_vkGetPhysicalDeviceExternalFenceProperties = 622,
  kCmd_vkGetPhysicalDeviceExternalFencePropertiesKHR = 623,
  kCmd_vkGetPhysicalDeviceExternalImageFormatPropertiesNV = 624,
  kCmd_vkGetPhysicalDeviceExternalSemaphoreProperties = 625,
  kCmd_vkGetPhysicalDeviceExternalSemaphorePropertiesKHR = 626,
  kCmd_vkGetPhysicalDeviceExternalTensorPropertiesARM = 627,
  kCmd_vkGetPhysicalDeviceFeatures = 628,
  kCmd_vkGetPhysicalDeviceFeatures2 = 629,
  kCmd_vkGetPhysicalDeviceFeatures2KHR = 630,
  kCmd_vkGetPhysicalDeviceFormatProperties = 631,
  kCmd_vkGetPhysicalDeviceFormatProperties2 = 632,
  kCmd_vkGetPhysicalDeviceFormatProperties2KHR = 633,
  kCmd_vkGetPhysicalDeviceFragmentShadingRatesKHR = 634,
  kCmd_vkGetPhysicalDeviceImageFormatProperties = 635,
  kCmd_vkGetPhysicalDeviceImageFormatProperties2 = 636,
  kCmd_vkGetPhysicalDeviceImageFormatProperties2KHR = 637,
  kCmd_vkGetPhysicalDeviceMemoryProperties = 638,
  kCmd_vkGetPhysicalDeviceMemoryProperties2 = 639,
  kCmd_vkGetPhysicalDeviceMemoryProperties2KHR = 640,
  kCmd_vkGetPhysicalDeviceMultisamplePropertiesEXT = 641,
  kCmd_vkGetPhysicalDeviceOpticalFlowImageFormatsNV = 642,
  kCmd_vkGetPhysicalDevicePresentRectanglesKHR = 643,
  kCmd_vkGetPhysicalDeviceProperties = 644,
  kCmd_vkGetPhysicalDeviceProperties2 = 645,
  kCmd_vkGetPhysicalDeviceProperties2KHR = 646,
  kCmd_vkGetPhysicalDeviceQueueFamilyDataGraphEngineOperationPropertiesARM = 647,
  kCmd_vkGetPhysicalDeviceQueueFamilyDataGraphOpticalFlowImageFormatsARM = 648,
  kCmd_vkGetPhysicalDeviceQueueFamilyDataGraphProcessingEnginePropertiesARM = 649,
  kCmd_vkGetPhysicalDeviceQueueFamilyDataGraphPropertiesARM = 650,
  kCmd_vkGetPhysicalDeviceQueueFamilyPerformanceQueryPassesKHR = 651,
  kCmd_vkGetPhysicalDeviceQueueFamilyProperties = 652,
  kCmd_vkGetPhysicalDeviceQueueFamilyProperties2 = 653,
  kCmd_vkGetPhysicalDeviceQueueFamilyProperties2KHR = 654,
  kCmd_vkGetPhysicalDeviceSparseImageFormatProperties = 655,
  kCmd_vkGetPhysicalDeviceSparseImageFormatProperties2 = 656,
  kCmd_vkGetPhysicalDeviceSparseImageFormatProperties2KHR = 657,
  kCmd_vkGetPhysicalDeviceSupportedFramebufferMixedSamplesCombinationsNV = 658,
  kCmd_vkGetPhysicalDeviceSurfaceCapabilities2EXT = 659,
  kCmd_vkGetPhysicalDeviceSurfaceCapabilities2KHR = 660,
  kCmd_vkGetPhysicalDeviceSurfaceCapabilitiesKHR = 661,
  kCmd_vkGetPhysicalDeviceSurfaceFormats2KHR = 662,
  kCmd_vkGetPhysicalDeviceSurfaceFormatsKHR = 663,
  kCmd_vkGetPhysicalDeviceSurfacePresentModes2EXT = 664,
  kCmd_vkGetPhysicalDeviceSurfacePresentModesKHR = 665,
  kCmd_vkGetPhysicalDeviceSurfaceSupportKHR = 666,
  kCmd_vkGetPhysicalDeviceToolProperties = 667,
  kCmd_vkGetPhysicalDeviceToolPropertiesEXT = 668,
  kCmd_vkGetPhysicalDeviceVideoCapabilitiesKHR = 669,
  kCmd_vkGetPhysicalDeviceVideoEncodeQualityLevelPropertiesKHR = 670,
  kCmd_vkGetPhysicalDeviceVideoFormatPropertiesKHR = 671,
  kCmd_vkGetPhysicalDeviceWin32PresentationSupportKHR = 672,
  kCmd_vkGetPipelineBinaryDataKHR = 673,
  kCmd_vkGetPipelineCacheData = 674,
  kCmd_vkGetPipelineExecutableInternalRepresentationsKHR = 675,
  kCmd_vkGetPipelineExecutablePropertiesKHR = 676,
  kCmd_vkGetPipelineExecutableStatisticsKHR = 677,
  kCmd_vkGetPipelineIndirectDeviceAddressNV = 678,
  kCmd_vkGetPipelineIndirectMemoryRequirementsNV = 679,
  kCmd_vkGetPipelineKeyKHR = 680,
  kCmd_vkGetPipelinePropertiesEXT = 681,
  kCmd_vkGetPrivateData = 682,
  kCmd_vkGetPrivateDataEXT = 683,
  kCmd_vkGetQueryPoolResults = 684,
  kCmd_vkGetQueueCheckpointData2NV = 685,
  kCmd_vkGetQueueCheckpointDataNV = 686,
  kCmd_vkGetRayTracingCaptureReplayShaderGroupHandlesKHR = 687,
  kCmd_vkGetRayTracingShaderGroupHandlesKHR = 688,
  kCmd_vkGetRayTracingShaderGroupHandlesNV = 689,
  kCmd_vkGetRayTracingShaderGroupStackSizeKHR = 690,
  kCmd_vkGetRefreshCycleDurationGOOGLE = 691,
  kCmd_vkGetRenderAreaGranularity = 692,
  kCmd_vkGetRenderingAreaGranularity = 693,
  kCmd_vkGetRenderingAreaGranularityKHR = 694,
  kCmd_vkGetSamplerOpaqueCaptureDescriptorDataEXT = 695,
  kCmd_vkGetSemaphoreCounterValue = 696,
  kCmd_vkGetSemaphoreCounterValueKHR = 697,
  kCmd_vkGetSemaphoreFdKHR = 698,
  kCmd_vkGetSemaphoreWin32HandleKHR = 699,
  kCmd_vkGetShaderBinaryDataEXT = 700,
  kCmd_vkGetShaderInfoAMD = 701,
  kCmd_vkGetShaderInstrumentationValuesARM = 702,
  kCmd_vkGetShaderModuleCreateInfoIdentifierEXT = 703,
  kCmd_vkGetShaderModuleIdentifierEXT = 704,
  kCmd_vkGetSwapchainCounterEXT = 705,
  kCmd_vkGetSwapchainImagesKHR = 706,
  kCmd_vkGetSwapchainStatusKHR = 707,
  kCmd_vkGetSwapchainTimeDomainPropertiesEXT = 708,
  kCmd_vkGetSwapchainTimingPropertiesEXT = 709,
  kCmd_vkGetTensorMemoryRequirementsARM = 710,
  kCmd_vkGetTensorOpaqueCaptureDataARM = 711,
  kCmd_vkGetTensorOpaqueCaptureDescriptorDataARM = 712,
  kCmd_vkGetTensorViewOpaqueCaptureDescriptorDataARM = 713,
  kCmd_vkGetValidationCacheDataEXT = 714,
  kCmd_vkGetVideoSessionMemoryRequirementsKHR = 715,
  kCmd_vkGetWinrtDisplayNV = 716,
  kCmd_vkImportFenceFdKHR = 717,
  kCmd_vkImportFenceWin32HandleKHR = 718,
  kCmd_vkImportSemaphoreFdKHR = 719,
  kCmd_vkImportSemaphoreWin32HandleKHR = 720,
  kCmd_vkInitializePerformanceApiINTEL = 721,
  kCmd_vkInvalidateMappedMemoryRanges = 722,
  kCmd_vkLatencySleepNV = 723,
  kCmd_vkMapMemory = 724,
  kCmd_vkMapMemory2 = 725,
  kCmd_vkMapMemory2KHR = 726,
  kCmd_vkMergePipelineCaches = 727,
  kCmd_vkMergeValidationCachesEXT = 728,
  kCmd_vkQueueBeginDebugUtilsLabelEXT = 729,
  kCmd_vkQueueBindSparse = 730,
  kCmd_vkQueueEndDebugUtilsLabelEXT = 731,
  kCmd_vkQueueInsertDebugUtilsLabelEXT = 732,
  kCmd_vkQueueNotifyOutOfBandNV = 733,
  kCmd_vkQueuePresentKHR = 734,
  kCmd_vkQueueSetPerfHintQCOM = 735,
  kCmd_vkQueueSetPerformanceConfigurationINTEL = 736,
  kCmd_vkQueueSubmit = 737,
  kCmd_vkQueueSubmit2 = 738,
  kCmd_vkQueueSubmit2KHR = 739,
  kCmd_vkQueueWaitIdle = 740,
  kCmd_vkRegisterCustomBorderColorEXT = 741,
  kCmd_vkRegisterDeviceEventEXT = 742,
  kCmd_vkRegisterDisplayEventEXT = 743,
  kCmd_vkReleaseCapturedPipelineDataKHR = 744,
  kCmd_vkReleaseDisplayEXT = 745,
  kCmd_vkReleaseFullScreenExclusiveModeEXT = 746,
  kCmd_vkReleasePerformanceConfigurationINTEL = 747,
  kCmd_vkReleaseProfilingLockKHR = 748,
  kCmd_vkReleaseSwapchainImagesEXT = 749,
  kCmd_vkReleaseSwapchainImagesKHR = 750,
  kCmd_vkResetCommandBuffer = 751,
  kCmd_vkResetCommandPool = 752,
  kCmd_vkResetDescriptorPool = 753,
  kCmd_vkResetEvent = 754,
  kCmd_vkResetFences = 755,
  kCmd_vkResetGpaSessionAMD = 756,
  kCmd_vkResetQueryPool = 757,
  kCmd_vkResetQueryPoolEXT = 758,
  kCmd_vkSetDebugUtilsObjectNameEXT = 759,
  kCmd_vkSetDebugUtilsObjectTagEXT = 760,
  kCmd_vkSetDeviceMemoryPriorityEXT = 761,
  kCmd_vkSetEvent = 762,
  kCmd_vkSetGpaDeviceClockModeAMD = 763,
  kCmd_vkSetHdrMetadataEXT = 764,
  kCmd_vkSetLatencyMarkerNV = 765,
  kCmd_vkSetLatencySleepModeNV = 766,
  kCmd_vkSetLocalDimmingAMD = 767,
  kCmd_vkSetPrivateData = 768,
  kCmd_vkSetPrivateDataEXT = 769,
  kCmd_vkSetSwapchainPresentTimingQueueSizeEXT = 770,
  kCmd_vkSignalSemaphore = 771,
  kCmd_vkSignalSemaphoreKHR = 772,
  kCmd_vkSubmitDebugUtilsMessageEXT = 773,
  kCmd_vkTransitionImageLayout = 774,
  kCmd_vkTransitionImageLayoutEXT = 775,
  kCmd_vkTrimCommandPool = 776,
  kCmd_vkTrimCommandPoolKHR = 777,
  kCmd_vkUninitializePerformanceApiINTEL = 778,
  kCmd_vkUnmapMemory = 779,
  kCmd_vkUnmapMemory2 = 780,
  kCmd_vkUnmapMemory2KHR = 781,
  kCmd_vkUnregisterCustomBorderColorEXT = 782,
  kCmd_vkUpdateDescriptorSetWithTemplate = 783,
  kCmd_vkUpdateDescriptorSetWithTemplateKHR = 784,
  kCmd_vkUpdateDescriptorSets = 785,
  kCmd_vkUpdateIndirectExecutionSetPipelineEXT = 786,
  kCmd_vkUpdateIndirectExecutionSetShaderEXT = 787,
  kCmd_vkUpdateVideoSessionParametersKHR = 788,
  kCmd_vkWaitForFences = 789,
  kCmd_vkWaitForPresent2KHR = 790,
  kCmd_vkWaitForPresentKHR = 791,
  kCmd_vkWaitSemaphores = 792,
  kCmd_vkWaitSemaphoresKHR = 793,
  kCmd_vkWriteAccelerationStructuresPropertiesKHR = 794,
  kCmd_vkWriteMicromapsPropertiesEXT = 795,
  kCmd_vkWriteResourceDescriptorsEXT = 796,
  kCmd_vkWriteSamplerDescriptorsEXT = 797,
};

}

#define ELIXIR_VK_HOST(cmd)                                                   \
  (reinterpret_cast<PFN_##cmd>(__atomic_load_n(                              \
      &::elixir::vulkan::generated::g_host_dispatch                           \
           [::elixir::vulkan::generated::kCmd_##cmd],                         \
      __ATOMIC_RELAXED)))

extern "C" {
ELIXIR_SYSV VkResult elixir_vk_intercept_vkAcquireNextImage2KHR(VkDevice device, const VkAcquireNextImageInfoKHR* pAcquireInfo, uint32_t* pImageIndex);
ELIXIR_SYSV VkResult elixir_vk_intercept_vkAcquireNextImageKHR(VkDevice device, VkSwapchainKHR swapchain, uint64_t timeout, VkSemaphore semaphore, VkFence fence, uint32_t* pImageIndex);
ELIXIR_SYSV VkResult elixir_vk_intercept_vkAllocateCommandBuffers(VkDevice device, const VkCommandBufferAllocateInfo* pAllocateInfo, VkCommandBuffer* pCommandBuffers);
ELIXIR_SYSV VkResult elixir_vk_intercept_vkBeginCommandBuffer(VkCommandBuffer commandBuffer, const VkCommandBufferBeginInfo* pBeginInfo);
ELIXIR_SYSV VkResult elixir_vk_intercept_vkBindBufferMemory(VkDevice device, VkBuffer buffer, VkDeviceMemory memory, VkDeviceSize memoryOffset);
ELIXIR_SYSV VkResult elixir_vk_intercept_vkBindBufferMemory2(VkDevice device, uint32_t bindInfoCount, const VkBindBufferMemoryInfo* pBindInfos);
ELIXIR_SYSV VkResult elixir_vk_intercept_vkBindBufferMemory2KHR(VkDevice device, uint32_t bindInfoCount, const VkBindBufferMemoryInfo* pBindInfos);
ELIXIR_SYSV void elixir_vk_intercept_vkCmdBeginRenderPass(VkCommandBuffer commandBuffer, const VkRenderPassBeginInfo* pRenderPassBegin, VkSubpassContents contents);
ELIXIR_SYSV void elixir_vk_intercept_vkCmdBeginRenderPass2(VkCommandBuffer commandBuffer, const VkRenderPassBeginInfo* pRenderPassBegin, const VkSubpassBeginInfo* pSubpassBeginInfo);
ELIXIR_SYSV void elixir_vk_intercept_vkCmdBeginRenderPass2KHR(VkCommandBuffer commandBuffer, const VkRenderPassBeginInfo* pRenderPassBegin, const VkSubpassBeginInfo* pSubpassBeginInfo);
ELIXIR_SYSV void elixir_vk_intercept_vkCmdBeginRendering(VkCommandBuffer commandBuffer, const VkRenderingInfo* pRenderingInfo);
ELIXIR_SYSV void elixir_vk_intercept_vkCmdBeginRenderingKHR(VkCommandBuffer commandBuffer, const VkRenderingInfo* pRenderingInfo);
ELIXIR_SYSV void elixir_vk_intercept_vkCmdBindDescriptorSets(VkCommandBuffer commandBuffer, VkPipelineBindPoint pipelineBindPoint, VkPipelineLayout layout, uint32_t firstSet, uint32_t descriptorSetCount, const VkDescriptorSet* pDescriptorSets, uint32_t dynamicOffsetCount, const uint32_t* pDynamicOffsets);
ELIXIR_SYSV void elixir_vk_intercept_vkCmdBindPipeline(VkCommandBuffer commandBuffer, VkPipelineBindPoint pipelineBindPoint, VkPipeline pipeline);
ELIXIR_SYSV void elixir_vk_intercept_vkCmdBlitImage(VkCommandBuffer commandBuffer, VkImage srcImage, VkImageLayout srcImageLayout, VkImage dstImage, VkImageLayout dstImageLayout, uint32_t regionCount, const VkImageBlit* pRegions, VkFilter filter);
ELIXIR_SYSV void elixir_vk_intercept_vkCmdBlitImage2(VkCommandBuffer commandBuffer, const VkBlitImageInfo2* pBlitImageInfo);
ELIXIR_SYSV void elixir_vk_intercept_vkCmdBlitImage2KHR(VkCommandBuffer commandBuffer, const VkBlitImageInfo2* pBlitImageInfo);
ELIXIR_SYSV void elixir_vk_intercept_vkCmdClearAttachments(VkCommandBuffer commandBuffer, uint32_t attachmentCount, const VkClearAttachment* pAttachments, uint32_t rectCount, const VkClearRect* pRects);
ELIXIR_SYSV void elixir_vk_intercept_vkCmdCopyBufferToImage(VkCommandBuffer commandBuffer, VkBuffer srcBuffer, VkImage dstImage, VkImageLayout dstImageLayout, uint32_t regionCount, const VkBufferImageCopy* pRegions);
ELIXIR_SYSV void elixir_vk_intercept_vkCmdCopyBufferToImage2(VkCommandBuffer commandBuffer, const VkCopyBufferToImageInfo2* pCopyBufferToImageInfo);
ELIXIR_SYSV void elixir_vk_intercept_vkCmdCopyBufferToImage2KHR(VkCommandBuffer commandBuffer, const VkCopyBufferToImageInfo2* pCopyBufferToImageInfo);
ELIXIR_SYSV void elixir_vk_intercept_vkCmdCopyImage(VkCommandBuffer commandBuffer, VkImage srcImage, VkImageLayout srcImageLayout, VkImage dstImage, VkImageLayout dstImageLayout, uint32_t regionCount, const VkImageCopy* pRegions);
ELIXIR_SYSV void elixir_vk_intercept_vkCmdCopyImage2(VkCommandBuffer commandBuffer, const VkCopyImageInfo2* pCopyImageInfo);
ELIXIR_SYSV void elixir_vk_intercept_vkCmdCopyImage2KHR(VkCommandBuffer commandBuffer, const VkCopyImageInfo2* pCopyImageInfo);
ELIXIR_SYSV void elixir_vk_intercept_vkCmdCopyImageToBuffer(VkCommandBuffer commandBuffer, VkImage srcImage, VkImageLayout srcImageLayout, VkBuffer dstBuffer, uint32_t regionCount, const VkBufferImageCopy* pRegions);
ELIXIR_SYSV void elixir_vk_intercept_vkCmdCopyImageToBuffer2(VkCommandBuffer commandBuffer, const VkCopyImageToBufferInfo2* pCopyImageToBufferInfo);
ELIXIR_SYSV void elixir_vk_intercept_vkCmdCopyImageToBuffer2KHR(VkCommandBuffer commandBuffer, const VkCopyImageToBufferInfo2* pCopyImageToBufferInfo);
ELIXIR_SYSV void elixir_vk_intercept_vkCmdDraw(VkCommandBuffer commandBuffer, uint32_t vertexCount, uint32_t instanceCount, uint32_t firstVertex, uint32_t firstInstance);
ELIXIR_SYSV void elixir_vk_intercept_vkCmdDrawIndexed(VkCommandBuffer commandBuffer, uint32_t indexCount, uint32_t instanceCount, uint32_t firstIndex, int32_t vertexOffset, uint32_t firstInstance);
ELIXIR_SYSV void elixir_vk_intercept_vkCmdEndRenderPass(VkCommandBuffer commandBuffer);
ELIXIR_SYSV void elixir_vk_intercept_vkCmdEndRenderPass2(VkCommandBuffer commandBuffer, const VkSubpassEndInfo* pSubpassEndInfo);
ELIXIR_SYSV void elixir_vk_intercept_vkCmdEndRenderPass2KHR(VkCommandBuffer commandBuffer, const VkSubpassEndInfo* pSubpassEndInfo);
ELIXIR_SYSV void elixir_vk_intercept_vkCmdExecuteCommands(VkCommandBuffer commandBuffer, uint32_t commandBufferCount, const VkCommandBuffer* pCommandBuffers);
ELIXIR_SYSV void elixir_vk_intercept_vkCmdPipelineBarrier(VkCommandBuffer commandBuffer, VkPipelineStageFlags srcStageMask, VkPipelineStageFlags dstStageMask, VkDependencyFlags dependencyFlags, uint32_t memoryBarrierCount, const VkMemoryBarrier* pMemoryBarriers, uint32_t bufferMemoryBarrierCount, const VkBufferMemoryBarrier* pBufferMemoryBarriers, uint32_t imageMemoryBarrierCount, const VkImageMemoryBarrier* pImageMemoryBarriers);
ELIXIR_SYSV void elixir_vk_intercept_vkCmdPipelineBarrier2(VkCommandBuffer commandBuffer, const VkDependencyInfo* pDependencyInfo);
ELIXIR_SYSV void elixir_vk_intercept_vkCmdPipelineBarrier2KHR(VkCommandBuffer commandBuffer, const VkDependencyInfo* pDependencyInfo);
ELIXIR_SYSV void elixir_vk_intercept_vkCmdResolveImage(VkCommandBuffer commandBuffer, VkImage srcImage, VkImageLayout srcImageLayout, VkImage dstImage, VkImageLayout dstImageLayout, uint32_t regionCount, const VkImageResolve* pRegions);
ELIXIR_SYSV void elixir_vk_intercept_vkCmdResolveImage2(VkCommandBuffer commandBuffer, const VkResolveImageInfo2* pResolveImageInfo);
ELIXIR_SYSV void elixir_vk_intercept_vkCmdResolveImage2KHR(VkCommandBuffer commandBuffer, const VkResolveImageInfo2* pResolveImageInfo);
ELIXIR_SYSV void elixir_vk_intercept_vkCmdSetScissor(VkCommandBuffer commandBuffer, uint32_t firstScissor, uint32_t scissorCount, const VkRect2D* pScissors);
ELIXIR_SYSV void elixir_vk_intercept_vkCmdSetScissorWithCount(VkCommandBuffer commandBuffer, uint32_t scissorCount, const VkRect2D* pScissors);
ELIXIR_SYSV void elixir_vk_intercept_vkCmdSetScissorWithCountEXT(VkCommandBuffer commandBuffer, uint32_t scissorCount, const VkRect2D* pScissors);
ELIXIR_SYSV void elixir_vk_intercept_vkCmdSetViewport(VkCommandBuffer commandBuffer, uint32_t firstViewport, uint32_t viewportCount, const VkViewport* pViewports);
ELIXIR_SYSV void elixir_vk_intercept_vkCmdSetViewportWithCount(VkCommandBuffer commandBuffer, uint32_t viewportCount, const VkViewport* pViewports);
ELIXIR_SYSV void elixir_vk_intercept_vkCmdSetViewportWithCountEXT(VkCommandBuffer commandBuffer, uint32_t viewportCount, const VkViewport* pViewports);
ELIXIR_SYSV VkResult elixir_vk_intercept_vkCreateAndroidSurfaceKHR(VkInstance instance, const VkAndroidSurfaceCreateInfoKHR* pCreateInfo, const VkAllocationCallbacks* pAllocator, VkSurfaceKHR* pSurface);
ELIXIR_SYSV VkResult elixir_vk_intercept_vkCreateDebugReportCallbackEXT(VkInstance instance, const VkDebugReportCallbackCreateInfoEXT* pCreateInfo, const VkAllocationCallbacks* pAllocator, VkDebugReportCallbackEXT* pCallback);
ELIXIR_SYSV VkResult elixir_vk_intercept_vkCreateDebugUtilsMessengerEXT(VkInstance instance, const VkDebugUtilsMessengerCreateInfoEXT* pCreateInfo, const VkAllocationCallbacks* pAllocator, VkDebugUtilsMessengerEXT* pMessenger);
ELIXIR_SYSV VkResult elixir_vk_intercept_vkCreateDescriptorSetLayout(VkDevice device, const VkDescriptorSetLayoutCreateInfo* pCreateInfo, const VkAllocationCallbacks* pAllocator, VkDescriptorSetLayout* pSetLayout);
ELIXIR_SYSV VkResult elixir_vk_intercept_vkCreateDescriptorUpdateTemplate(VkDevice device, const VkDescriptorUpdateTemplateCreateInfo* pCreateInfo, const VkAllocationCallbacks* pAllocator, VkDescriptorUpdateTemplate* pDescriptorUpdateTemplate);
ELIXIR_SYSV VkResult elixir_vk_intercept_vkCreateDescriptorUpdateTemplateKHR(VkDevice device, const VkDescriptorUpdateTemplateCreateInfo* pCreateInfo, const VkAllocationCallbacks* pAllocator, VkDescriptorUpdateTemplate* pDescriptorUpdateTemplate);
ELIXIR_SYSV VkResult elixir_vk_intercept_vkCreateDevice(VkPhysicalDevice physicalDevice, const VkDeviceCreateInfo* pCreateInfo, const VkAllocationCallbacks* pAllocator, VkDevice* pDevice);
ELIXIR_SYSV VkResult elixir_vk_intercept_vkCreateFramebuffer(VkDevice device, const VkFramebufferCreateInfo* pCreateInfo, const VkAllocationCallbacks* pAllocator, VkFramebuffer* pFramebuffer);
ELIXIR_SYSV VkResult elixir_vk_intercept_vkCreateGraphicsPipelines(VkDevice device, VkPipelineCache pipelineCache, uint32_t createInfoCount, const VkGraphicsPipelineCreateInfo* pCreateInfos, const VkAllocationCallbacks* pAllocator, VkPipeline* pPipelines);
ELIXIR_SYSV VkResult elixir_vk_intercept_vkCreateImage(VkDevice device, const VkImageCreateInfo* pCreateInfo, const VkAllocationCallbacks* pAllocator, VkImage* pImage);
ELIXIR_SYSV VkResult elixir_vk_intercept_vkCreateImageView(VkDevice device, const VkImageViewCreateInfo* pCreateInfo, const VkAllocationCallbacks* pAllocator, VkImageView* pView);
ELIXIR_SYSV VkResult elixir_vk_intercept_vkCreateInstance(const VkInstanceCreateInfo* pCreateInfo, const VkAllocationCallbacks* pAllocator, VkInstance* pInstance);
ELIXIR_SYSV VkResult elixir_vk_intercept_vkCreatePipelineLayout(VkDevice device, const VkPipelineLayoutCreateInfo* pCreateInfo, const VkAllocationCallbacks* pAllocator, VkPipelineLayout* pPipelineLayout);
ELIXIR_SYSV VkResult elixir_vk_intercept_vkCreateRenderPass(VkDevice device, const VkRenderPassCreateInfo* pCreateInfo, const VkAllocationCallbacks* pAllocator, VkRenderPass* pRenderPass);
ELIXIR_SYSV VkResult elixir_vk_intercept_vkCreateRenderPass2(VkDevice device, const VkRenderPassCreateInfo2* pCreateInfo, const VkAllocationCallbacks* pAllocator, VkRenderPass* pRenderPass);
ELIXIR_SYSV VkResult elixir_vk_intercept_vkCreateRenderPass2KHR(VkDevice device, const VkRenderPassCreateInfo2* pCreateInfo, const VkAllocationCallbacks* pAllocator, VkRenderPass* pRenderPass);
ELIXIR_SYSV VkResult elixir_vk_intercept_vkCreateShaderModule(VkDevice device, const VkShaderModuleCreateInfo* pCreateInfo, const VkAllocationCallbacks* pAllocator, VkShaderModule* pShaderModule);
ELIXIR_SYSV VkResult elixir_vk_intercept_vkCreateSwapchainKHR(VkDevice device, const VkSwapchainCreateInfoKHR* pCreateInfo, const VkAllocationCallbacks* pAllocator, VkSwapchainKHR* pSwapchain);
ELIXIR_SYSV void elixir_vk_intercept_vkDestroyBuffer(VkDevice device, VkBuffer buffer, const VkAllocationCallbacks* pAllocator);
ELIXIR_SYSV void elixir_vk_intercept_vkDestroyCommandPool(VkDevice device, VkCommandPool commandPool, const VkAllocationCallbacks* pAllocator);
ELIXIR_SYSV void elixir_vk_intercept_vkDestroyDebugReportCallbackEXT(VkInstance instance, VkDebugReportCallbackEXT callback, const VkAllocationCallbacks* pAllocator);
ELIXIR_SYSV void elixir_vk_intercept_vkDestroyDebugUtilsMessengerEXT(VkInstance instance, VkDebugUtilsMessengerEXT messenger, const VkAllocationCallbacks* pAllocator);
ELIXIR_SYSV void elixir_vk_intercept_vkDestroyDescriptorSetLayout(VkDevice device, VkDescriptorSetLayout descriptorSetLayout, const VkAllocationCallbacks* pAllocator);
ELIXIR_SYSV void elixir_vk_intercept_vkDestroyDescriptorUpdateTemplate(VkDevice device, VkDescriptorUpdateTemplate descriptorUpdateTemplate, const VkAllocationCallbacks* pAllocator);
ELIXIR_SYSV void elixir_vk_intercept_vkDestroyDescriptorUpdateTemplateKHR(VkDevice device, VkDescriptorUpdateTemplate descriptorUpdateTemplate, const VkAllocationCallbacks* pAllocator);
ELIXIR_SYSV void elixir_vk_intercept_vkDestroyDevice(VkDevice device, const VkAllocationCallbacks* pAllocator);
ELIXIR_SYSV void elixir_vk_intercept_vkDestroyFramebuffer(VkDevice device, VkFramebuffer framebuffer, const VkAllocationCallbacks* pAllocator);
ELIXIR_SYSV void elixir_vk_intercept_vkDestroyImage(VkDevice device, VkImage image, const VkAllocationCallbacks* pAllocator);
ELIXIR_SYSV void elixir_vk_intercept_vkDestroyImageView(VkDevice device, VkImageView imageView, const VkAllocationCallbacks* pAllocator);
ELIXIR_SYSV void elixir_vk_intercept_vkDestroyInstance(VkInstance instance, const VkAllocationCallbacks* pAllocator);
ELIXIR_SYSV void elixir_vk_intercept_vkDestroyPipeline(VkDevice device, VkPipeline pipeline, const VkAllocationCallbacks* pAllocator);
ELIXIR_SYSV void elixir_vk_intercept_vkDestroyPipelineLayout(VkDevice device, VkPipelineLayout pipelineLayout, const VkAllocationCallbacks* pAllocator);
ELIXIR_SYSV void elixir_vk_intercept_vkDestroyRenderPass(VkDevice device, VkRenderPass renderPass, const VkAllocationCallbacks* pAllocator);
ELIXIR_SYSV void elixir_vk_intercept_vkDestroyShaderModule(VkDevice device, VkShaderModule shaderModule, const VkAllocationCallbacks* pAllocator);
ELIXIR_SYSV void elixir_vk_intercept_vkDestroySurfaceKHR(VkInstance instance, VkSurfaceKHR surface, const VkAllocationCallbacks* pAllocator);
ELIXIR_SYSV void elixir_vk_intercept_vkDestroySwapchainKHR(VkDevice device, VkSwapchainKHR swapchain, const VkAllocationCallbacks* pAllocator);
ELIXIR_SYSV VkResult elixir_vk_intercept_vkDeviceWaitIdle(VkDevice device);
ELIXIR_SYSV VkResult elixir_vk_intercept_vkEndCommandBuffer(VkCommandBuffer commandBuffer);
ELIXIR_SYSV VkResult elixir_vk_intercept_vkEnumerateDeviceExtensionProperties(VkPhysicalDevice physicalDevice, const char* pLayerName, uint32_t* pPropertyCount, VkExtensionProperties* pProperties);
ELIXIR_SYSV VkResult elixir_vk_intercept_vkEnumerateInstanceExtensionProperties(const char* pLayerName, uint32_t* pPropertyCount, VkExtensionProperties* pProperties);
ELIXIR_SYSV VkResult elixir_vk_intercept_vkEnumerateInstanceLayerProperties(uint32_t* pPropertyCount, VkLayerProperties* pProperties);
ELIXIR_SYSV VkResult elixir_vk_intercept_vkEnumerateInstanceVersion(uint32_t* pApiVersion);
ELIXIR_SYSV VkResult elixir_vk_intercept_vkEnumeratePhysicalDeviceGroups(VkInstance instance, uint32_t* pPhysicalDeviceGroupCount, VkPhysicalDeviceGroupProperties* pPhysicalDeviceGroupProperties);
ELIXIR_SYSV VkResult elixir_vk_intercept_vkEnumeratePhysicalDeviceGroupsKHR(VkInstance instance, uint32_t* pPhysicalDeviceGroupCount, VkPhysicalDeviceGroupProperties* pPhysicalDeviceGroupProperties);
ELIXIR_SYSV VkResult elixir_vk_intercept_vkEnumeratePhysicalDevices(VkInstance instance, uint32_t* pPhysicalDeviceCount, VkPhysicalDevice* pPhysicalDevices);
ELIXIR_SYSV void elixir_vk_intercept_vkFreeCommandBuffers(VkDevice device, VkCommandPool commandPool, uint32_t commandBufferCount, const VkCommandBuffer* pCommandBuffers);
ELIXIR_SYSV void elixir_vk_intercept_vkFreeMemory(VkDevice device, VkDeviceMemory memory, const VkAllocationCallbacks* pAllocator);
ELIXIR_SYSV VkResult elixir_vk_intercept_vkGetAndroidHardwareBufferPropertiesANDROID(VkDevice device, const struct AHardwareBuffer* buffer, VkAndroidHardwareBufferPropertiesANDROID* pProperties);
ELIXIR_SYSV void elixir_vk_intercept_vkGetDeviceImageMemoryRequirements(VkDevice device, const VkDeviceImageMemoryRequirements* pInfo, VkMemoryRequirements2* pMemoryRequirements);
ELIXIR_SYSV void elixir_vk_intercept_vkGetDeviceImageMemoryRequirementsKHR(VkDevice device, const VkDeviceImageMemoryRequirements* pInfo, VkMemoryRequirements2* pMemoryRequirements);
ELIXIR_SYSV void elixir_vk_intercept_vkGetDeviceImageSparseMemoryRequirements(VkDevice device, const VkDeviceImageMemoryRequirements* pInfo, uint32_t* pSparseMemoryRequirementCount, VkSparseImageMemoryRequirements2* pSparseMemoryRequirements);
ELIXIR_SYSV void elixir_vk_intercept_vkGetDeviceImageSparseMemoryRequirementsKHR(VkDevice device, const VkDeviceImageMemoryRequirements* pInfo, uint32_t* pSparseMemoryRequirementCount, VkSparseImageMemoryRequirements2* pSparseMemoryRequirements);
ELIXIR_SYSV void elixir_vk_intercept_vkGetDeviceImageSubresourceLayout(VkDevice device, const VkDeviceImageSubresourceInfo* pInfo, VkSubresourceLayout2* pLayout);
ELIXIR_SYSV void elixir_vk_intercept_vkGetDeviceImageSubresourceLayoutKHR(VkDevice device, const VkDeviceImageSubresourceInfo* pInfo, VkSubresourceLayout2* pLayout);
ELIXIR_SYSV PFN_vkVoidFunction elixir_vk_intercept_vkGetDeviceProcAddr(VkDevice device, const char* pName);
ELIXIR_SYSV void elixir_vk_intercept_vkGetDeviceQueue(VkDevice device, uint32_t queueFamilyIndex, uint32_t queueIndex, VkQueue* pQueue);
ELIXIR_SYSV void elixir_vk_intercept_vkGetDeviceQueue2(VkDevice device, const VkDeviceQueueInfo2* pQueueInfo, VkQueue* pQueue);
ELIXIR_SYSV PFN_vkVoidFunction elixir_vk_intercept_vkGetInstanceProcAddr(VkInstance instance, const char* pName);
ELIXIR_SYSV VkResult elixir_vk_intercept_vkGetMemoryAndroidHardwareBufferANDROID(VkDevice device, const VkMemoryGetAndroidHardwareBufferInfoANDROID* pInfo, struct AHardwareBuffer** pBuffer);
ELIXIR_SYSV void elixir_vk_intercept_vkGetPhysicalDeviceFeatures(VkPhysicalDevice physicalDevice, VkPhysicalDeviceFeatures* pFeatures);
ELIXIR_SYSV void elixir_vk_intercept_vkGetPhysicalDeviceFeatures2(VkPhysicalDevice physicalDevice, VkPhysicalDeviceFeatures2* pFeatures);
ELIXIR_SYSV void elixir_vk_intercept_vkGetPhysicalDeviceFeatures2KHR(VkPhysicalDevice physicalDevice, VkPhysicalDeviceFeatures2* pFeatures);
ELIXIR_SYSV void elixir_vk_intercept_vkGetPhysicalDeviceFormatProperties(VkPhysicalDevice physicalDevice, VkFormat format, VkFormatProperties* pFormatProperties);
ELIXIR_SYSV void elixir_vk_intercept_vkGetPhysicalDeviceFormatProperties2(VkPhysicalDevice physicalDevice, VkFormat format, VkFormatProperties2* pFormatProperties);
ELIXIR_SYSV void elixir_vk_intercept_vkGetPhysicalDeviceFormatProperties2KHR(VkPhysicalDevice physicalDevice, VkFormat format, VkFormatProperties2* pFormatProperties);
ELIXIR_SYSV VkResult elixir_vk_intercept_vkGetPhysicalDeviceImageFormatProperties(VkPhysicalDevice physicalDevice, VkFormat format, VkImageType type, VkImageTiling tiling, VkImageUsageFlags usage, VkImageCreateFlags flags, VkImageFormatProperties* pImageFormatProperties);
ELIXIR_SYSV VkResult elixir_vk_intercept_vkGetPhysicalDeviceImageFormatProperties2(VkPhysicalDevice physicalDevice, const VkPhysicalDeviceImageFormatInfo2* pImageFormatInfo, VkImageFormatProperties2* pImageFormatProperties);
ELIXIR_SYSV VkResult elixir_vk_intercept_vkGetPhysicalDeviceImageFormatProperties2KHR(VkPhysicalDevice physicalDevice, const VkPhysicalDeviceImageFormatInfo2* pImageFormatInfo, VkImageFormatProperties2* pImageFormatProperties);
ELIXIR_SYSV void elixir_vk_intercept_vkGetPhysicalDeviceProperties(VkPhysicalDevice physicalDevice, VkPhysicalDeviceProperties* pProperties);
ELIXIR_SYSV void elixir_vk_intercept_vkGetPhysicalDeviceProperties2(VkPhysicalDevice physicalDevice, VkPhysicalDeviceProperties2* pProperties);
ELIXIR_SYSV void elixir_vk_intercept_vkGetPhysicalDeviceProperties2KHR(VkPhysicalDevice physicalDevice, VkPhysicalDeviceProperties2* pProperties);
ELIXIR_SYSV VkResult elixir_vk_intercept_vkGetPhysicalDeviceSurfaceCapabilities2KHR(VkPhysicalDevice physicalDevice, const VkPhysicalDeviceSurfaceInfo2KHR* pSurfaceInfo, VkSurfaceCapabilities2KHR* pSurfaceCapabilities);
ELIXIR_SYSV VkResult elixir_vk_intercept_vkGetPhysicalDeviceSurfaceCapabilitiesKHR(VkPhysicalDevice physicalDevice, VkSurfaceKHR surface, VkSurfaceCapabilitiesKHR* pSurfaceCapabilities);
ELIXIR_SYSV VkResult elixir_vk_intercept_vkGetPhysicalDeviceSurfacePresentModesKHR(VkPhysicalDevice physicalDevice, VkSurfaceKHR surface, uint32_t* pPresentModeCount, VkPresentModeKHR* pPresentModes);
ELIXIR_SYSV VkResult elixir_vk_intercept_vkGetSwapchainImagesKHR(VkDevice device, VkSwapchainKHR swapchain, uint32_t* pSwapchainImageCount, VkImage* pSwapchainImages);
ELIXIR_SYSV VkResult elixir_vk_intercept_vkMapMemory(VkDevice device, VkDeviceMemory memory, VkDeviceSize offset, VkDeviceSize size, VkMemoryMapFlags flags, void** ppData);
ELIXIR_SYSV VkResult elixir_vk_intercept_vkMapMemory2(VkDevice device, const VkMemoryMapInfo* pMemoryMapInfo, void** ppData);
ELIXIR_SYSV VkResult elixir_vk_intercept_vkMapMemory2KHR(VkDevice device, const VkMemoryMapInfo* pMemoryMapInfo, void** ppData);
ELIXIR_SYSV VkResult elixir_vk_intercept_vkQueuePresentKHR(VkQueue queue, const VkPresentInfoKHR* pPresentInfo);
ELIXIR_SYSV VkResult elixir_vk_intercept_vkQueueSubmit(VkQueue queue, uint32_t submitCount, const VkSubmitInfo* pSubmits, VkFence fence);
ELIXIR_SYSV VkResult elixir_vk_intercept_vkQueueSubmit2(VkQueue queue, uint32_t submitCount, const VkSubmitInfo2* pSubmits, VkFence fence);
ELIXIR_SYSV VkResult elixir_vk_intercept_vkQueueSubmit2KHR(VkQueue queue, uint32_t submitCount, const VkSubmitInfo2* pSubmits, VkFence fence);
ELIXIR_SYSV VkResult elixir_vk_intercept_vkQueueWaitIdle(VkQueue queue);
ELIXIR_SYSV VkResult elixir_vk_intercept_vkResetCommandBuffer(VkCommandBuffer commandBuffer, VkCommandBufferResetFlags flags);
ELIXIR_SYSV VkResult elixir_vk_intercept_vkResetCommandPool(VkDevice device, VkCommandPool commandPool, VkCommandPoolResetFlags flags);
ELIXIR_SYSV void elixir_vk_intercept_vkUnmapMemory(VkDevice device, VkDeviceMemory memory);
ELIXIR_SYSV VkResult elixir_vk_intercept_vkUnmapMemory2(VkDevice device, const VkMemoryUnmapInfo* pMemoryUnmapInfo);
ELIXIR_SYSV VkResult elixir_vk_intercept_vkUnmapMemory2KHR(VkDevice device, const VkMemoryUnmapInfo* pMemoryUnmapInfo);
ELIXIR_SYSV void elixir_vk_intercept_vkUpdateDescriptorSetWithTemplate(VkDevice device, VkDescriptorSet descriptorSet, VkDescriptorUpdateTemplate descriptorUpdateTemplate, const void* pData);
ELIXIR_SYSV void elixir_vk_intercept_vkUpdateDescriptorSetWithTemplateKHR(VkDevice device, VkDescriptorSet descriptorSet, VkDescriptorUpdateTemplate descriptorUpdateTemplate, const void* pData);
ELIXIR_SYSV void elixir_vk_intercept_vkUpdateDescriptorSets(VkDevice device, uint32_t descriptorWriteCount, const VkWriteDescriptorSet* pDescriptorWrites, uint32_t descriptorCopyCount, const VkCopyDescriptorSet* pDescriptorCopies);
ELIXIR_SYSV VkResult elixir_vk_intercept_vkWaitForFences(VkDevice device, uint32_t fenceCount, const VkFence* pFences, VkBool32 waitAll, uint64_t timeout);
}

#endif
