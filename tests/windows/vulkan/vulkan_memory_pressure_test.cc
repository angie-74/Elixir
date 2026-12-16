#include "graphics/vulkan/memory_pressure.h"
#include "elixir_runtime/graphics_recovery.h"

#include <gtest/gtest.h>
#include "abi/sysv_abi.h"
#include "graphics/vulkan/generated/vk_sysv_thunks.h"

namespace {
namespace vk = elixir::vulkan;
namespace gen = vk::generated;


TEST(VulkanMemoryPressure, RecognizesGraphicsExhaustionOnlyFromTheGameDiagnostic) {
  using elixir::runtime::LoggedGraphicsExhaustion;
  EXPECT_TRUE(LoggedGraphicsExhaustion(
      "[guest E/Roblox] 2026-01-01T03:00:00.000Z,4839.872559,00000000,6 [LOGCHANNELS + 1] RBXCRASH: OutOfMemoryGraphics (Failed to allocate memory. size = 393216, alignment = 65536)\r\n"));
  EXPECT_TRUE(LoggedGraphicsExhaustion("[guest F/Roblox] RBXCRASH: OutOfMemoryGraphics"));
  EXPECT_FALSE(LoggedGraphicsExhaustion("[guest I/Roblox] [FLog::Output] RBXCRASH: OutOfMemoryGraphics"));
  EXPECT_FALSE(LoggedGraphicsExhaustion("[guest E/Roblox] RBXCRASH: OutOfMemoryGraphicsExtra"));
  EXPECT_FALSE(LoggedGraphicsExhaustion("[guest E/Roblox] RBXCRASH: OutOfMemory"));
  EXPECT_FALSE(LoggedGraphicsExhaustion("RBXCRASH: OutOfMemoryGraphics"));
}

TEST(VulkanMemoryPressure, AutomaticRecoveryReadsOnlyTheLastSessionTail) {
  namespace fs = std::filesystem;
  using elixir::runtime::RecoverGraphicsMemory;
  const auto folder = fs::temp_directory_path() / (L"elixir-graphics-log-" + std::to_wstring(GetCurrentProcessId()) +
                                                    L"-" + std::to_wstring(GetTickCount64()));
  ASSERT_TRUE(fs::create_directory(folder));
  const auto log = folder / L"latest.log";
  EXPECT_FALSE(RecoverGraphicsMemory(folder, "auto"));
  std::ofstream(log) << "[guest E/Roblox] RBXCRASH: OutOfMemoryGraphics\n";
  EXPECT_TRUE(RecoverGraphicsMemory(folder, "auto"));
  for (const auto* mode : {"cpu", "gpu", "compressed"}) EXPECT_FALSE(RecoverGraphicsMemory(folder, mode));
  std::ofstream(log, std::ios::app) << std::string(65536, 'x');
  EXPECT_FALSE(RecoverGraphicsMemory(folder, "auto"));
  std::ofstream(log, std::ios::app) << "\n[guest E/Roblox] RBXCRASH: OutOfMemoryGraphics\n";
  EXPECT_TRUE(RecoverGraphicsMemory(folder, "auto"));
  fs::remove(log);
  fs::remove(folder);
}

TEST(VulkanMemoryPressure, RecoversAfterOneReclaimAndReportsTheFinalResult) {
  for (auto failure : {VK_ERROR_OUT_OF_DEVICE_MEMORY, VK_ERROR_OUT_OF_HOST_MEMORY,
                       VK_ERROR_TOO_MANY_OBJECTS, VK_ERROR_MEMORY_MAP_FAILED}) {
    for (auto retry : {VK_SUCCESS, VK_ERROR_OUT_OF_DEVICE_MEMORY, VK_ERROR_DEVICE_LOST}) {
      int calls = 0, trims = 0, logs = 0;
      const auto result = vk::AllocateWithRecovery(
          [&] { return calls++ == 0 ? failure : retry; },
          [&] { ++trims; return VkDeviceSize{393216}; },
          [&](VkResult first, VkDeviceSize bytes, VkResult last) {
            EXPECT_EQ(first, failure);
            EXPECT_EQ(bytes, 393216u);
            EXPECT_EQ(last, retry);
            ++logs;
          });
      EXPECT_EQ(result, retry);
      EXPECT_EQ(calls, 2);
      EXPECT_EQ(trims, 1);
      EXPECT_EQ(logs, 1);
    }
  }
}

TEST(VulkanMemoryPressure, NeverRetriesWithoutFreedBytes) {
  int calls = 0;
  const auto result = vk::AllocateWithRecovery(
      [&] { ++calls; return VK_ERROR_OUT_OF_DEVICE_MEMORY; },
      [] { return VkDeviceSize{0}; },
      [](VkResult, VkDeviceSize bytes, VkResult) { EXPECT_EQ(bytes, 0u); });
  EXPECT_EQ(calls, 1);
  EXPECT_EQ(result, VK_ERROR_OUT_OF_DEVICE_MEMORY);
}

TEST(VulkanMemoryPressure, NormalAndUnrelatedResultsBypassRecovery) {
  for (auto expected : {VK_SUCCESS, VK_ERROR_DEVICE_LOST, VK_ERROR_FORMAT_NOT_SUPPORTED, VK_ERROR_FEATURE_NOT_PRESENT}) {
    int calls = 0;
    const auto result = vk::AllocateWithRecovery(
        [&] { ++calls; return expected; },
        [] { ADD_FAILURE() << "unexpected reclamation"; return VkDeviceSize{1}; },
        [](VkResult, VkDeviceSize, VkResult) { ADD_FAILURE() << "unexpected diagnostic"; });
    EXPECT_EQ(calls, 1);
    EXPECT_EQ(result, expected);
  }
}

const VkMemoryAllocateInfo* expected_info = nullptr;
int allocation_calls = 0;

VkResult VKAPI_CALL FailAllocation(VkDevice, const VkMemoryAllocateInfo* info, const VkAllocationCallbacks* allocator,
                                   VkDeviceMemory*) {
  ++allocation_calls;
  EXPECT_EQ(info, expected_info);
  EXPECT_EQ(info->allocationSize, 393216u);
  EXPECT_EQ(info->memoryTypeIndex, 2u);
  EXPECT_NE(info->pNext, nullptr);
  EXPECT_EQ(allocator, nullptr);
  return VK_ERROR_OUT_OF_DEVICE_MEMORY;
}

TEST(VulkanMemoryPressure, GuestAllocationPreservesSizeTypeAndChainWhenOutOfMemory) {
  const auto* command = gen::FindCommand("vkAllocateMemory");
  ASSERT_TRUE(command && command->guest_proc);
  const auto index = gen::CommandIndex(command);
  const auto real = gen::ExchangeHostSlot(index, reinterpret_cast<PFN_vkVoidFunction>(FailAllocation));
  VkMemoryAllocateFlagsInfo flags{VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_FLAGS_INFO};
  const VkMemoryAllocateInfo request{VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO, &flags, 393216, 2};
  expected_info = &request;
  allocation_calls = 0;
  const auto allocate = reinterpret_cast<elixir::abi::SysvFn<VkResult(VkDevice, const VkMemoryAllocateInfo*,
      const VkAllocationCallbacks*, VkDeviceMemory*)>>(command->guest_proc);
  VkDeviceMemory memory{};
  const auto result = allocate(reinterpret_cast<VkDevice>(1), &request, nullptr, &memory);
  gen::SetHostSlot(index, real);
  expected_info = nullptr;
  EXPECT_EQ(allocation_calls, 1);
  EXPECT_EQ(result, VK_ERROR_OUT_OF_DEVICE_MEMORY);
}
}
