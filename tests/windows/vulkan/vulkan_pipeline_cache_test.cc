#include "graphics/vulkan/pipeline_cache.h"

#include <atomic>
#include <chrono>
#include <cstring>
#include <fstream>
#include <thread>
#include <vector>

#include <gtest/gtest.h>

#include "graphics/vulkan/generated/vk_sysv_thunks.h"

namespace {

namespace vk = elixir::vulkan;
namespace gen = elixir::vulkan::generated;
namespace fs = std::filesystem;

const auto device = reinterpret_cast<VkDevice>(0x1234);
const auto physical = reinterpret_cast<VkPhysicalDevice>(0x4321);
const auto owned = reinterpret_cast<VkPipelineCache>(0x3000);

struct Driver {
  VkPhysicalDeviceProperties props{};
  std::vector<unsigned char> bytes;
  std::vector<std::size_t> loads;
  VkPipelineCache received = VK_NULL_HANDLE;
  int releases = 0;
  bool refuse_initial = false;
  bool refuse_all = false;
  bool too_large = false;
  int reads = 0;
  std::thread::id worker;
} driver;

VKAPI_ATTR void VKAPI_CALL Properties(VkPhysicalDevice, VkPhysicalDeviceProperties* props) { *props = driver.props; }

VKAPI_ATTR VkResult VKAPI_CALL Create(VkDevice, const VkPipelineCacheCreateInfo* info,
                                      const VkAllocationCallbacks*, VkPipelineCache* handle) {
  driver.loads.push_back(info->initialDataSize);
  if (driver.refuse_all || (driver.refuse_initial && info->initialDataSize)) return VK_ERROR_INITIALIZATION_FAILED;
  *handle = owned;
  return VK_SUCCESS;
}

VKAPI_ATTR VkResult VKAPI_CALL Read(VkDevice, VkPipelineCache, size_t* size, void* output) {
  ++driver.reads;
  driver.worker = std::this_thread::get_id();
  if (driver.too_large) {
    *size = 1024u * 1024 * 32;
    return VK_SUCCESS;
  }
  if (output) {
    if (*size < driver.bytes.size()) return VK_INCOMPLETE;
    std::memcpy(output, driver.bytes.data(), driver.bytes.size());
  }
  *size = driver.bytes.size();
  return VK_SUCCESS;
}

VKAPI_ATTR void VKAPI_CALL Destroy(VkDevice, VkPipelineCache, const VkAllocationCallbacks*) { ++driver.releases; }

VKAPI_ATTR PFN_vkVoidFunction VKAPI_CALL Resolve(VkDevice, const char* name) {
  if (!std::strcmp(name, "vkCreatePipelineCache")) return reinterpret_cast<PFN_vkVoidFunction>(&Create);
  if (!std::strcmp(name, "vkGetPipelineCacheData")) return reinterpret_cast<PFN_vkVoidFunction>(&Read);
  if (!std::strcmp(name, "vkDestroyPipelineCache")) return reinterpret_cast<PFN_vkVoidFunction>(&Destroy);
  return nullptr;
}

VKAPI_ATTR VkResult VKAPI_CALL Graphics(VkDevice, VkPipelineCache cache, uint32_t,
                                        const VkGraphicsPipelineCreateInfo*, const VkAllocationCallbacks*, VkPipeline*) {
  driver.received = cache;
  return VK_SUCCESS;
}

class PersistentPipelineCache : public ::testing::Test {
 protected:
  fs::path directory;
  PFN_vkVoidFunction previous{};

  void SetUp() override {
    driver = {};
    driver.props.vendorID = 42;
    driver.props.deviceID = 90;
    driver.props.driverVersion = 10;
    driver.props.pipelineCacheUUID[0] = 56;
    VkPipelineCacheHeaderVersionOne header{};
    header.headerSize = sizeof(header);
    header.headerVersion = VK_PIPELINE_CACHE_HEADER_VERSION_ONE;
    header.vendorID = driver.props.vendorID;
    header.deviceID = driver.props.deviceID;
    std::memcpy(header.pipelineCacheUUID, driver.props.pipelineCacheUUID, VK_UUID_SIZE);
    driver.bytes.resize(sizeof(header) + 64, 17);
    std::memcpy(driver.bytes.data(), &header, sizeof(header));
    directory = fs::temp_directory_path() / ("elixir-pipeline-cache-" + std::to_string(GetCurrentProcessId()) +
                                              "-" + std::to_string(GetTickCount64()));
    ASSERT_TRUE(fs::create_directory(directory));
    previous = gen::ExchangeHostSlot(gen::kCmd_vkGetPhysicalDeviceProperties,
                                     reinterpret_cast<PFN_vkVoidFunction>(&Properties));
    vk::ConfigurePipelineCache(directory);
  }

  void TearDown() override {
    vk::ForgetPipelineCache(device);
    vk::ConfigurePipelineCache({});
    gen::SetHostSlot(gen::kCmd_vkGetPhysicalDeviceProperties, previous);
    if (!directory.empty()) {
      for (const auto& item : fs::directory_iterator(directory)) fs::remove(item.path());
      fs::remove(directory);
    }
  }

  void Open() { vk::RegisterPipelineCache(device, physical, &Resolve); }
  void Draw(VkPipelineCache cache = VK_NULL_HANDLE, const void* next = nullptr) {
    VkGraphicsPipelineCreateInfo infos[2]{};
    infos[1].pNext = next;
    VkPipeline pipelines[2]{};
    ASSERT_EQ(vk::CreateGraphicsPipelinesCached(&Graphics, device, cache, 2, infos, pipelines), VK_SUCCESS);
  }
};

TEST_F(PersistentPipelineCache, SavesVerifiedBytesOnWorkerAndReusesThem) {
  Open();
  EXPECT_EQ(driver.loads, (std::vector<std::size_t>{0}));
  Draw();
  EXPECT_EQ(driver.received, owned);
  vk::ForgetPipelineCache(device);
  EXPECT_EQ(driver.reads, 2);
  EXPECT_EQ(driver.releases, 1);
  EXPECT_NE(driver.worker, std::this_thread::get_id());
  ASSERT_FALSE(fs::is_empty(directory));
  Open();
  EXPECT_EQ(driver.loads.back(), driver.bytes.size());
  vk::ForgetPipelineCache(device);
  EXPECT_EQ(driver.reads, 2);
  Draw();
  EXPECT_EQ(driver.received, VK_NULL_HANDLE);
}

TEST_F(PersistentPipelineCache, PreservesIdenticalSnapshotsAndRecreatesMissingFiles) {
  Open();
  Draw();
  vk::ForgetPipelineCache(device);
  ASSERT_FALSE(fs::is_empty(directory));
  const auto file = fs::directory_iterator(directory)->path();
  fs::last_write_time(file, fs::last_write_time(file) - std::chrono::hours(24));
  const auto original = fs::last_write_time(file);
  Open();
  Draw();
  vk::ForgetPipelineCache(device);
  EXPECT_EQ(fs::last_write_time(file), original);
  Open();
  ++driver.bytes.back();
  Draw();
  vk::ForgetPipelineCache(device);
  EXPECT_NE(fs::last_write_time(file), original);
  Open();
  ASSERT_TRUE(fs::remove(file));
  Draw();
  vk::ForgetPipelineCache(device);
  ASSERT_TRUE(fs::exists(file));
  Open();
  EXPECT_EQ(driver.loads.back(), driver.bytes.size());
}

TEST_F(PersistentPipelineCache, ExistingGuestCacheAndBinaryBatchesPassThrough) {
  Open();
  const auto guest = reinterpret_cast<VkPipelineCache>(0x5555);
  Draw(guest);
  EXPECT_EQ(driver.received, guest);
  VkPipelineBinaryInfoKHR binary{VK_STRUCTURE_TYPE_PIPELINE_BINARY_INFO_KHR};
  binary.binaryCount = 1;
  Draw(VK_NULL_HANDLE, &binary);
  EXPECT_EQ(driver.received, VK_NULL_HANDLE);
  VkPipelineCreateFlags2CreateInfo flags{VK_STRUCTURE_TYPE_PIPELINE_CREATE_FLAGS_2_CREATE_INFO};
  flags.flags = VK_PIPELINE_CREATE_2_CAPTURE_DATA_BIT_KHR;
  Draw(VK_NULL_HANDLE, &flags);
  EXPECT_EQ(driver.received, VK_NULL_HANDLE);
  vk::ForgetPipelineCache(device);
  EXPECT_EQ(driver.reads, 0);
  EXPECT_TRUE(fs::is_empty(directory));
}

TEST_F(PersistentPipelineCache, InvalidatesDriverHardwareCorruptionAndTruncation) {
  Open();
  Draw();
  vk::ForgetPipelineCache(device);
  ASSERT_FALSE(fs::is_empty(directory));
  const auto file = fs::directory_iterator(directory)->path();
  ++driver.props.driverVersion;
  Open();
  EXPECT_EQ(driver.loads.back(), 0u);
  vk::ForgetPipelineCache(device);
  --driver.props.driverVersion;
  ++driver.props.pipelineCacheUUID[0];
  Open();
  EXPECT_EQ(driver.loads.back(), 0u);
  vk::ForgetPipelineCache(device);
  --driver.props.pipelineCacheUUID[0];
  std::fstream(file, std::ios::binary | std::ios::in | std::ios::out).seekp(-1, std::ios::end).put('x');
  Open();
  EXPECT_EQ(driver.loads.back(), 0u);
  vk::ForgetPipelineCache(device);
  fs::resize_file(file, 1);
  Open();
  EXPECT_EQ(driver.loads.back(), 0u);
}

TEST_F(PersistentPipelineCache, FallsBackAndRetainsPreviousGoodFileWhenDriverRefusesOrDataGrowsTooLarge) {
  Open();
  Draw();
  vk::ForgetPipelineCache(device);
  driver.refuse_initial = true;
  Open();
  EXPECT_EQ(driver.loads, (std::vector<std::size_t>{0, driver.bytes.size(), 0}));
  driver.too_large = true;
  Draw();
  vk::ForgetPipelineCache(device);
  driver.refuse_initial = false;
  Open();
  EXPECT_EQ(driver.loads.back(), driver.bytes.size());
  vk::ForgetPipelineCache(device);
  driver.refuse_all = true;
  Open();
  Draw();
  EXPECT_EQ(driver.received, VK_NULL_HANDLE);
  vk::ConfigurePipelineCache({});
  const auto count = driver.loads.size();
  Open();
  EXPECT_EQ(driver.loads.size(), count);
}

}
