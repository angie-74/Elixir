#include "graphics/bundled_drivers.h"
#include "elixir_runtime/gpu_memory.h"
#include "graphics/vulkan/guest_vulkan.h"

#include <cstdlib>
#include <fstream>
#include <future>
#include <vector>

#include <gtest/gtest.h>

namespace {
using elixir::graphics::DozenSession;
using elixir::graphics::HasProvider;
using elixir::graphics::Provider;
using elixir::graphics::UnpackProvider;
namespace fs = std::filesystem;

TEST(BundledDrivers, UnpacksOnlySelectedFilesAndRepairsDamage) {
  if (!HasProvider(Provider::Angle)) GTEST_SKIP();
  const auto dir = fs::temp_directory_path() / (L"elixir-check-" + std::to_wstring(GetCurrentProcessId()) +
                                                 L"-" + std::to_wstring(GetTickCount64()));
  ASSERT_TRUE(fs::create_directory(dir));
  EXPECT_FALSE(UnpackProvider(Provider::Angle, "relative"));
  auto first = std::async(std::launch::async, [&] { return UnpackProvider(Provider::Angle, dir); });
  ASSERT_TRUE(UnpackProvider(Provider::Angle, dir));
  ASSERT_TRUE(first.get());
  for (const auto* file : {"libEGL.dll", "libGLESv2.dll", "vulkan-1.dll", "LICENSE", "LICENSES.chromium.html"}) {
    EXPECT_GT(fs::file_size(dir / file), 0u);
  }
  EXPECT_FALSE(fs::exists(dir / "vulkan_dzn.dll"));
  auto dll = dir / "libEGL.dll";
  const auto length = fs::file_size(dll);
  std::fstream(dll, std::ios::in | std::ios::out | std::ios::binary).put('X');
  EXPECT_EQ(fs::file_size(dll), length);
  ASSERT_TRUE(UnpackProvider(Provider::Angle, dir));
  EXPECT_EQ(std::ifstream(dll, std::ios::binary).get(), 'M');
  ASSERT_TRUE(UnpackProvider(Provider::Dozen, dir));
  EXPECT_TRUE(fs::exists(dir / "vulkan_dzn.dll"));
  EXPECT_TRUE(fs::exists(dir / "dzn_icd.x86_64.json"));
  EXPECT_FALSE(fs::exists(dir / "dxil.dll"));
  fs::remove_all(dir);
}

TEST(BundledDrivers, DISABLED_DozenExposesDirect3D12AndRestoresThePreviousDriver) {
  const auto variable = [] {
    const auto* value = _wgetenv(L"VK_DRIVER_FILES");
    return value ? std::wstring(value) : std::wstring{};
  };
  const auto initial = variable();
  DozenSession session;
  std::string error;
  ASSERT_TRUE(session.Start(&error)) << error;
  ASSERT_TRUE(fs::exists(variable()));
  bool ready = false;
  elixir::runtime::DetectVulkanGpuMemory(nullptr, &ready);
  EXPECT_TRUE(ready) << "Dozen must pass the same adapter probe used at launch";
  ASSERT_TRUE(elixir::vulkan::InitializeHostVulkan(&error)) << error;
  const auto lookup = reinterpret_cast<PFN_vkGetInstanceProcAddr>(
      elixir::vulkan::CurrentHostEntryPoint("vkGetInstanceProcAddr"));
  ASSERT_TRUE(lookup);
  const auto create = reinterpret_cast<PFN_vkCreateInstance>(lookup(nullptr, "vkCreateInstance"));
  ASSERT_TRUE(create);
  VkApplicationInfo app{VK_STRUCTURE_TYPE_APPLICATION_INFO};
  app.apiVersion = VK_API_VERSION_1_1;
  VkInstanceCreateInfo info{VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO};
  info.pApplicationInfo = &app;
  VkInstance instance{};
  ASSERT_EQ(create(&info, nullptr, &instance), VK_SUCCESS);
  const auto enumerate = reinterpret_cast<PFN_vkEnumeratePhysicalDevices>(lookup(instance, "vkEnumeratePhysicalDevices"));
  const auto properties = reinterpret_cast<PFN_vkGetPhysicalDeviceProperties>(lookup(instance, "vkGetPhysicalDeviceProperties"));
  const auto destroy = reinterpret_cast<PFN_vkDestroyInstance>(lookup(instance, "vkDestroyInstance"));
  ASSERT_TRUE(enumerate && properties && destroy);
  uint32_t count = 0;
  ASSERT_EQ(enumerate(instance, &count, nullptr), VK_SUCCESS);
  std::vector<VkPhysicalDevice> devices(count);
  ASSERT_EQ(enumerate(instance, &count, devices.data()), VK_SUCCESS);
  bool hardware = false;
  for (const auto device : devices) {
    VkPhysicalDeviceProperties props{};
    properties(device, &props);
    std::printf("Vulkan adapter %s\n", props.deviceName);
    if (props.deviceType != VK_PHYSICAL_DEVICE_TYPE_CPU &&
        std::string(props.deviceName).find("Direct3D12") != std::string::npos) hardware = true;
  }
  EXPECT_TRUE(hardware);
  destroy(instance, nullptr);
  session.Stop();
  EXPECT_EQ(variable(), initial);
}
}
