// Copyright 2026 Elixir Project Authors
// Licensed under the Apache License, Version 2.0
#include <algorithm>
#include <cstdint>
#include <cstring>
#include <string>
#include <utility>
#include <vector>

#include <gtest/gtest.h>

#include "abi/sysv_abi.h"
#include "graphics/vulkan/card_listing.h"
#include "graphics/vulkan/device_order.h"
#include "graphics/vulkan/extension_policy.h"
#include "graphics/vulkan/generated/vk_sysv_thunks.h"
#include "graphics/vulkan/guest_vulkan.h"
#include "graphics/vulkan/present_policy.h"

namespace {

namespace gen = elixir::vulkan::generated;
namespace vk = elixir::vulkan;

VkExtensionProperties Ext(const char* name, uint32_t spec = 1) {
  VkExtensionProperties property{};
  std::strncpy(property.extensionName, name, sizeof(property.extensionName) - 1);
  property.specVersion = spec;
  return property;
}

std::vector<std::string> NamesOf(const std::vector<VkExtensionProperties>& list) {
  std::vector<std::string> names;
  for (const auto& e : list) names.emplace_back(e.extensionName);
  return names;
}

bool Contains(const std::vector<std::string>& names, const char* name) {
  return std::find(names.begin(), names.end(), name) != names.end();
}

class ScopedHostSlot {
 public:
  ScopedHostSlot(const char* name, PFN_vkVoidFunction replacement) {
    index_ = gen::CommandIndex(gen::FindCommand(name));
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

TEST(VulkanExtensionPolicyTest, InstanceListHidesWin32AndAdvertisesAndroidSurface) {
  const std::vector<VkExtensionProperties> host = {
      Ext("VK_KHR_surface", 25), Ext("VK_KHR_win32_surface", 6), Ext("VK_EXT_debug_utils", 2),
      Ext("VK_KHR_get_physical_device_properties2"), Ext("VK_LUNARG_direct_driver_loading"),
      Ext("VK_EXT_swapchain_colorspace", 4)};
  const auto guest = vk::GuestInstanceExtensions(host, false);
  const auto names = NamesOf(guest);
  EXPECT_TRUE(Contains(names, "VK_KHR_surface"));
  EXPECT_TRUE(Contains(names, "VK_EXT_debug_utils"));
  EXPECT_TRUE(Contains(names, "VK_EXT_swapchain_colorspace"));
  EXPECT_FALSE(Contains(names, "VK_KHR_win32_surface"));
  EXPECT_FALSE(Contains(names, "VK_LUNARG_direct_driver_loading"));
  ASSERT_TRUE(Contains(names, "VK_KHR_android_surface"));
  for (const auto& e : guest) {
    if (std::strcmp(e.extensionName, "VK_KHR_android_surface") == 0) EXPECT_EQ(e.specVersion, 6u);
  }
  EXPECT_FALSE(Contains(NamesOf(vk::GuestInstanceExtensions(host, true)), "VK_KHR_android_surface"));
  const std::vector<VkExtensionProperties> headless = {Ext("VK_KHR_surface"), Ext("VK_EXT_debug_utils")};
  EXPECT_FALSE(Contains(NamesOf(vk::GuestInstanceExtensions(headless, false)), "VK_KHR_android_surface"));
}

TEST(VulkanExtensionPolicyTest, AndroidSurfaceBecomesWin32Surface) {
  const std::vector<VkExtensionProperties> host = {
      Ext("VK_KHR_surface"), Ext("VK_KHR_win32_surface"), Ext("VK_KHR_get_surface_capabilities2"),
      Ext("VK_EXT_surface_maintenance1"), Ext("VK_EXT_debug_utils")};
  vk::InstanceExtensionPlan plan;
  ASSERT_EQ(vk::PlanInstanceExtensions({"VK_EXT_debug_utils", "VK_KHR_android_surface",
                                        "VK_KHR_surface", "VK_EXT_debug_utils",
                                        "VK_LUNARG_direct_driver_loading"},
                                       host, &plan),
            VK_SUCCESS);
  EXPECT_EQ(plan.host_extensions,
            (std::vector<std::string>{"VK_EXT_debug_utils", "VK_KHR_surface", "VK_KHR_win32_surface",
                                      "VK_KHR_get_surface_capabilities2", "VK_EXT_surface_maintenance1"}));
  EXPECT_EQ(plan.dropped, (std::vector<std::string>{"VK_LUNARG_direct_driver_loading"}));
  EXPECT_TRUE(plan.android_surface);
  EXPECT_TRUE(plan.surface_maintenance);

  ASSERT_EQ(vk::PlanInstanceExtensions({"VK_KHR_android_surface"},
                                       {Ext("VK_KHR_surface"), Ext("VK_KHR_win32_surface")}, &plan),
            VK_SUCCESS);
  EXPECT_EQ(plan.host_extensions, (std::vector<std::string>{"VK_KHR_surface", "VK_KHR_win32_surface"}));
  EXPECT_FALSE(plan.surface_maintenance);

  EXPECT_EQ(vk::PlanInstanceExtensions({"VK_KHR_android_surface"}, {Ext("VK_KHR_surface")}, &plan),
            VK_ERROR_EXTENSION_NOT_PRESENT);
  ASSERT_EQ(vk::PlanInstanceExtensions({"VK_EXT_debug_report"}, host, &plan), VK_SUCCESS);
  EXPECT_EQ(plan.host_extensions, (std::vector<std::string>{"VK_EXT_debug_report"}));
  EXPECT_FALSE(plan.android_surface);
}

TEST(VulkanExtensionPolicyTest, DeviceListHidesAndroidAndWin32Extensions) {
  const std::vector<VkExtensionProperties> host = {
      Ext("VK_KHR_swapchain"), Ext("VK_ANDROID_external_memory_android_hardware_buffer"),
      Ext("VK_ANDROID_native_buffer"), Ext("VK_ANDROID_external_format_resolve"),
      Ext("VK_KHR_external_memory_win32"), Ext("VK_KHR_external_semaphore_win32"),
      Ext("VK_EXT_full_screen_exclusive"), Ext("VK_GOOGLE_display_timing"),
      Ext("VK_KHR_dynamic_rendering")};
  const auto names = NamesOf(vk::GuestDeviceExtensions(host));
  EXPECT_EQ(names, (std::vector<std::string>{"VK_KHR_swapchain", "VK_GOOGLE_display_timing",
                                             "VK_KHR_dynamic_rendering"}));
  std::vector<std::string> dropped;
  EXPECT_EQ(vk::PlanDeviceExtensions({"VK_KHR_swapchain", "VK_ANDROID_external_memory_android_hardware_buffer",
                                      "VK_KHR_swapchain", "VK_KHR_external_fence_win32"},
                                     &dropped),
            (std::vector<std::string>{"VK_KHR_swapchain"}));
  EXPECT_EQ(dropped, (std::vector<std::string>{"VK_ANDROID_external_memory_android_hardware_buffer",
                                               "VK_KHR_external_fence_win32"}));
}

TEST(VulkanExtensionPolicyTest, ExtensionsWithoutForwardedCommandsAreHidden) {
  const std::vector<VkExtensionProperties> device = {
      Ext("VK_KHR_swapchain"), Ext("VK_KHR_pipeline_library_group_handles"),
      Ext("VK_EXT_cooperative_matrix_maintenance1"), Ext("VK_EXT_image_tiling_control"),
      Ext("VK_EXT_pipeline_library_group_handles"), Ext("VK_FUCHSIA_external_memory"),
      Ext("VK_QNX_external_memory_screen_buffer"), Ext("VK_EXT_not_in_any_registry")};
  EXPECT_EQ(NamesOf(vk::GuestDeviceExtensions(device)),
            (std::vector<std::string>{"VK_KHR_swapchain", "VK_EXT_pipeline_library_group_handles"}));
  const std::vector<VkExtensionProperties> instance = {
      Ext("VK_KHR_surface"), Ext("VK_KHR_win32_surface"), Ext("VK_KHR_xcb_surface"),
      Ext("VK_KHR_xlib_surface"), Ext("VK_KHR_wayland_surface"), Ext("VK_EXT_metal_surface"),
      Ext("VK_EXT_future_instance_extension")};
  EXPECT_EQ(NamesOf(vk::GuestInstanceExtensions(instance, false)),
            (std::vector<std::string>{"VK_KHR_surface", "VK_KHR_android_surface"}));
  EXPECT_EQ(NamesOf(vk::GuestInstanceExtensions(instance, true)), (std::vector<std::string>{"VK_KHR_surface"}));
  std::vector<std::string> dropped;
  EXPECT_EQ(vk::PlanDeviceExtensions({"VK_KHR_swapchain", "VK_EXT_image_tiling_control"}, &dropped),
            (std::vector<std::string>{"VK_KHR_swapchain"}));
  EXPECT_EQ(dropped, (std::vector<std::string>{"VK_EXT_image_tiling_control"}));
  vk::InstanceExtensionPlan plan;
  ASSERT_EQ(vk::PlanInstanceExtensions({"VK_KHR_surface", "VK_KHR_xcb_surface"}, instance, &plan), VK_SUCCESS);
  EXPECT_EQ(plan.host_extensions, (std::vector<std::string>{"VK_KHR_surface"}));
  EXPECT_EQ(plan.dropped, (std::vector<std::string>{"VK_KHR_xcb_surface"}));
}

TEST(VulkanExtensionPolicyTest, EnumerationIdiomReportsIncomplete) {
  const std::vector<int> values = {1, 2, 3};
  uint32_t count = 0;
  EXPECT_EQ(vk::CopyEnumeration(values, &count, static_cast<int*>(nullptr)), VK_SUCCESS);
  EXPECT_EQ(count, 3u);
  int out[3] = {};
  count = 2;
  EXPECT_EQ(vk::CopyEnumeration(values, &count, out), VK_INCOMPLETE);
  EXPECT_EQ(count, 2u);
  EXPECT_EQ(out[1], 2);
  count = 3;
  EXPECT_EQ(vk::CopyEnumeration(values, &count, out), VK_SUCCESS);
  EXPECT_EQ(out[2], 3);
}

struct CallbackLog {
  int utils_calls = 0;
  int report_calls = 0;
  int memory_calls = 0;
  void* last_user_data = nullptr;
  std::string last_message;
} g_log;

extern "C" ELIXIR_SYSV VkBool32 GuestUtilsCallback(VkDebugUtilsMessageSeverityFlagBitsEXT,
                                                   VkDebugUtilsMessageTypeFlagsEXT,
                                                   const VkDebugUtilsMessengerCallbackDataEXT* data,
                                                   void* user_data) {
  ++g_log.utils_calls;
  g_log.last_user_data = user_data;
  g_log.last_message = data != nullptr && data->pMessage != nullptr ? data->pMessage : "";
  return VK_TRUE;
}

extern "C" ELIXIR_SYSV VkBool32 GuestReportCallback(VkDebugReportFlagsEXT, VkDebugReportObjectTypeEXT,
                                                    uint64_t object, size_t location, int32_t code,
                                                    const char* prefix, const char* message,
                                                    void* user_data) {
  ++g_log.report_calls;
  g_log.last_user_data = user_data;
  g_log.last_message = std::string(prefix) + ":" + message + ":" + std::to_string(object) + ":" +
                       std::to_string(location) + ":" + std::to_string(code);
  return VK_FALSE;
}

extern "C" ELIXIR_SYSV void GuestMemoryReportCallback(const VkDeviceMemoryReportCallbackDataEXT* data,
                                                      void* user_data) {
  ++g_log.memory_calls;
  g_log.last_user_data = user_data;
  g_log.last_message = std::to_string(data->size);
}

struct Captured {
  std::vector<std::string> extensions;
  std::vector<VkStructureType> chain;
  bool validation_features_intact = false;
  const void* allocator = reinterpret_cast<const void*>(1);
} g_captured;

int g_user_data_token;

VkResult VKAPI_CALL FakeEnumerateInstanceExtensions(const char* layer, uint32_t* count,
                                                    VkExtensionProperties* properties) {
  static const VkExtensionProperties host[] = {
      Ext("VK_KHR_surface"), Ext("VK_KHR_win32_surface"), Ext("VK_EXT_debug_utils"),
      Ext("VK_EXT_debug_report"), Ext("VK_LUNARG_direct_driver_loading")};
  if (layer != nullptr) return VK_ERROR_LAYER_NOT_PRESENT;
  std::vector<VkExtensionProperties> list(std::begin(host), std::end(host));
  return vk::CopyEnumeration(list, count, properties);
}

VkResult VKAPI_CALL FakeCreateInstance(const VkInstanceCreateInfo* info,
                                       const VkAllocationCallbacks* allocator, VkInstance*) {
  g_captured = {};
  g_captured.allocator = allocator;
  for (uint32_t i = 0; i < info->enabledExtensionCount; ++i) {
    g_captured.extensions.emplace_back(info->ppEnabledExtensionNames[i]);
  }
  for (auto* node = static_cast<const VkBaseInStructure*>(info->pNext); node != nullptr; node = node->pNext) {
    g_captured.chain.push_back(node->sType);
    if (node->sType == VK_STRUCTURE_TYPE_VALIDATION_FEATURES_EXT) {
      const auto* features = reinterpret_cast<const VkValidationFeaturesEXT*>(node);
      g_captured.validation_features_intact = features->enabledValidationFeatureCount == 1 &&
                                              features->pEnabledValidationFeatures != nullptr &&
                                              features->pEnabledValidationFeatures[0] ==
                                                  VK_VALIDATION_FEATURE_ENABLE_BEST_PRACTICES_EXT;
    }
    if (node->sType == VK_STRUCTURE_TYPE_DEBUG_UTILS_MESSENGER_CREATE_INFO_EXT) {
      const auto* messenger = reinterpret_cast<const VkDebugUtilsMessengerCreateInfoEXT*>(node);
      VkDebugUtilsMessengerCallbackDataEXT data{};
      data.sType = VK_STRUCTURE_TYPE_DEBUG_UTILS_MESSENGER_CALLBACK_DATA_EXT;
      data.pMessage = "host says hi";
      messenger->pfnUserCallback(VK_DEBUG_UTILS_MESSAGE_SEVERITY_WARNING_BIT_EXT,
                                 VK_DEBUG_UTILS_MESSAGE_TYPE_GENERAL_BIT_EXT, &data, messenger->pUserData);
    }
    if (node->sType == VK_STRUCTURE_TYPE_DEBUG_REPORT_CALLBACK_CREATE_INFO_EXT) {
      const auto* report = reinterpret_cast<const VkDebugReportCallbackCreateInfoEXT*>(node);
      report->pfnCallback(VK_DEBUG_REPORT_WARNING_BIT_EXT, VK_DEBUG_REPORT_OBJECT_TYPE_INSTANCE_EXT, 77,
                          5, -3, "layer", "report", report->pUserData);
    }
  }
  return VK_ERROR_INITIALIZATION_FAILED;
}

class VulkanInterceptorRewriteTest : public ::testing::Test {
 protected:
  void SetUp() override {
    std::string error;
    if (!vk::InitializeHostVulkan(&error)) GTEST_SKIP() << "vkCreateInstance needs vulkan-1.dll: " << error;
    g_log = {};
  }
};

TEST_F(VulkanInterceptorRewriteTest, CreateInstanceRewritesExtensionsAndWrapsCallbacks) {
  ScopedHostSlot enumerate("vkEnumerateInstanceExtensionProperties", AsHost(&FakeEnumerateInstanceExtensions));
  ScopedHostSlot create("vkCreateInstance", AsHost(&FakeCreateInstance));

  const VkValidationFeatureEnableEXT enable = VK_VALIDATION_FEATURE_ENABLE_BEST_PRACTICES_EXT;
  VkDebugReportCallbackCreateInfoEXT report{};
  report.sType = VK_STRUCTURE_TYPE_DEBUG_REPORT_CALLBACK_CREATE_INFO_EXT;
  report.flags = VK_DEBUG_REPORT_WARNING_BIT_EXT;
  report.pfnCallback = reinterpret_cast<PFN_vkDebugReportCallbackEXT>(&GuestReportCallback);
  report.pUserData = &g_user_data_token;
  VkDirectDriverLoadingListLUNARG drivers{};
  drivers.sType = VK_STRUCTURE_TYPE_DIRECT_DRIVER_LOADING_LIST_LUNARG;
  drivers.pNext = &report;
  VkDebugUtilsMessengerCreateInfoEXT messenger{};
  messenger.sType = VK_STRUCTURE_TYPE_DEBUG_UTILS_MESSENGER_CREATE_INFO_EXT;
  messenger.pNext = &drivers;
  messenger.messageSeverity = VK_DEBUG_UTILS_MESSAGE_SEVERITY_WARNING_BIT_EXT;
  messenger.messageType = VK_DEBUG_UTILS_MESSAGE_TYPE_GENERAL_BIT_EXT;
  messenger.pfnUserCallback = reinterpret_cast<PFN_vkDebugUtilsMessengerCallbackEXT>(&GuestUtilsCallback);
  messenger.pUserData = &g_user_data_token;
  VkValidationFeaturesEXT features{};
  features.sType = VK_STRUCTURE_TYPE_VALIDATION_FEATURES_EXT;
  features.pNext = &messenger;
  features.enabledValidationFeatureCount = 1;
  features.pEnabledValidationFeatures = &enable;

  const char* names[] = {"VK_KHR_android_surface", "VK_EXT_debug_utils", "VK_EXT_debug_report",
                         "VK_LUNARG_direct_driver_loading"};
  VkInstanceCreateInfo info{};
  info.sType = VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO;
  info.pNext = &features;
  info.enabledExtensionCount = 4;
  info.ppEnabledExtensionNames = names;
  VkInstance instance = VK_NULL_HANDLE;
  static const VkAllocationCallbacks guest_allocator{};
  EXPECT_EQ(elixir_vk_intercept_vkCreateInstance(&info, &guest_allocator, &instance),
            VK_ERROR_INITIALIZATION_FAILED);

  EXPECT_EQ(g_captured.allocator, nullptr);
  EXPECT_EQ(g_captured.extensions,
            (std::vector<std::string>{"VK_EXT_debug_utils", "VK_EXT_debug_report", "VK_KHR_surface",
                                      "VK_KHR_win32_surface"}));
  EXPECT_EQ(g_captured.chain,
            (std::vector<VkStructureType>{VK_STRUCTURE_TYPE_VALIDATION_FEATURES_EXT,
                                          VK_STRUCTURE_TYPE_DEBUG_UTILS_MESSENGER_CREATE_INFO_EXT,
                                          VK_STRUCTURE_TYPE_DEBUG_REPORT_CALLBACK_CREATE_INFO_EXT}));
  EXPECT_TRUE(g_captured.validation_features_intact);
  EXPECT_EQ(g_log.utils_calls, 1);
  EXPECT_EQ(g_log.report_calls, 1);
  EXPECT_EQ(g_log.last_user_data, &g_user_data_token);
  EXPECT_EQ(g_log.last_message, "layer:report:77:5:-3");
  EXPECT_EQ(messenger.pfnUserCallback,
            reinterpret_cast<PFN_vkDebugUtilsMessengerCallbackEXT>(&GuestUtilsCallback));
  EXPECT_EQ(messenger.pNext, &drivers);
}

TEST_F(VulkanInterceptorRewriteTest, UnknownStructureBeforeACallbackIsRefused) {
  ScopedHostSlot enumerate("vkEnumerateInstanceExtensionProperties", AsHost(&FakeEnumerateInstanceExtensions));
  ScopedHostSlot create("vkCreateInstance", AsHost(&FakeCreateInstance));
  VkDebugUtilsMessengerCreateInfoEXT messenger{};
  messenger.sType = VK_STRUCTURE_TYPE_DEBUG_UTILS_MESSENGER_CREATE_INFO_EXT;
  messenger.pfnUserCallback = reinterpret_cast<PFN_vkDebugUtilsMessengerCallbackEXT>(&GuestUtilsCallback);
  VkBaseInStructure unknown{static_cast<VkStructureType>(0x7ffffff0), reinterpret_cast<const VkBaseInStructure*>(&messenger)};
  VkInstanceCreateInfo info{};
  info.sType = VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO;
  info.pNext = &unknown;
  VkInstance instance = VK_NULL_HANDLE;
  g_captured = {};
  EXPECT_EQ(elixir_vk_intercept_vkCreateInstance(&info, nullptr, &instance), VK_ERROR_INITIALIZATION_FAILED);
  EXPECT_TRUE(g_captured.chain.empty());

  unknown.pNext = nullptr;
  messenger.pNext = &unknown;
  info.pNext = &messenger;
  EXPECT_EQ(elixir_vk_intercept_vkCreateInstance(&info, nullptr, &instance), VK_ERROR_INITIALIZATION_FAILED);
  EXPECT_EQ(g_captured.chain,
            (std::vector<VkStructureType>{VK_STRUCTURE_TYPE_DEBUG_UTILS_MESSENGER_CREATE_INFO_EXT,
                                          static_cast<VkStructureType>(0x7ffffff0)}));
  EXPECT_EQ(g_log.utils_calls, 1);
}

struct CapturedDevice {
  std::vector<std::string> extensions;
  int memory_report_wrapped = 0;
  const void* allocator = reinterpret_cast<const void*>(1);
} g_device;

VkResult VKAPI_CALL FakeCreateDevice(VkPhysicalDevice, const VkDeviceCreateInfo* info,
                                     const VkAllocationCallbacks* allocator, VkDevice*) {
  g_device = {};
  g_device.allocator = allocator;
  for (uint32_t i = 0; i < info->enabledExtensionCount; ++i) {
    g_device.extensions.emplace_back(info->ppEnabledExtensionNames[i]);
  }
  for (auto* node = static_cast<const VkBaseInStructure*>(info->pNext); node != nullptr; node = node->pNext) {
    if (node->sType == VK_STRUCTURE_TYPE_DEVICE_DEVICE_MEMORY_REPORT_CREATE_INFO_EXT) {
      const auto* report = reinterpret_cast<const VkDeviceDeviceMemoryReportCreateInfoEXT*>(node);
      VkDeviceMemoryReportCallbackDataEXT data{};
      data.sType = VK_STRUCTURE_TYPE_DEVICE_MEMORY_REPORT_CALLBACK_DATA_EXT;
      data.size = 4096;
      report->pfnUserCallback(&data, report->pUserData);
      ++g_device.memory_report_wrapped;
    }
  }
  return VK_ERROR_INITIALIZATION_FAILED;
}

TEST(VulkanDeviceRewriteTest, CreateDeviceDropsHiddenExtensionsAndWrapsMemoryReports) {
  g_log = {};
  ScopedHostSlot create("vkCreateDevice", AsHost(&FakeCreateDevice));
  VkDeviceDeviceMemoryReportCreateInfoEXT report{};
  report.sType = VK_STRUCTURE_TYPE_DEVICE_DEVICE_MEMORY_REPORT_CREATE_INFO_EXT;
  report.pfnUserCallback = reinterpret_cast<PFN_vkDeviceMemoryReportCallbackEXT>(&GuestMemoryReportCallback);
  report.pUserData = &g_user_data_token;
  const char* names[] = {"VK_KHR_swapchain", "VK_ANDROID_external_memory_android_hardware_buffer",
                         "VK_KHR_external_memory_win32", "VK_EXT_device_memory_report"};
  VkDeviceCreateInfo info{};
  info.sType = VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO;
  info.pNext = &report;
  info.enabledExtensionCount = 4;
  info.ppEnabledExtensionNames = names;
  VkDevice device = VK_NULL_HANDLE;
  static const VkAllocationCallbacks guest_allocator{};
  EXPECT_EQ(elixir_vk_intercept_vkCreateDevice(reinterpret_cast<VkPhysicalDevice>(&g_user_data_token), &info,
                                               &guest_allocator, &device),
            VK_ERROR_INITIALIZATION_FAILED);
  EXPECT_EQ(g_device.allocator, nullptr);
  EXPECT_EQ(g_device.extensions,
            (std::vector<std::string>{"VK_KHR_swapchain", "VK_EXT_device_memory_report"}));
  EXPECT_EQ(g_device.memory_report_wrapped, 1);
  EXPECT_EQ(g_log.memory_calls, 1);
  EXPECT_EQ(g_log.last_user_data, &g_user_data_token);
  EXPECT_EQ(g_log.last_message, "4096");
}

struct RecycleFakes {
  std::uint64_t handle = 0;
  bool reenter = false;
  int destroys = 0;
  PFN_vkDebugUtilsMessengerCallbackEXT host_callback = nullptr;
  void* host_user_data = nullptr;
} g_recycle;

int g_second_token;

VkDebugUtilsMessengerCreateInfoEXT GuestMessengerInfo(void* user_data) {
  VkDebugUtilsMessengerCreateInfoEXT info{};
  info.sType = VK_STRUCTURE_TYPE_DEBUG_UTILS_MESSENGER_CREATE_INFO_EXT;
  info.messageSeverity = VK_DEBUG_UTILS_MESSAGE_SEVERITY_WARNING_BIT_EXT;
  info.messageType = VK_DEBUG_UTILS_MESSAGE_TYPE_GENERAL_BIT_EXT;
  info.pfnUserCallback = reinterpret_cast<PFN_vkDebugUtilsMessengerCallbackEXT>(&GuestUtilsCallback);
  info.pUserData = user_data;
  return info;
}

VkResult VKAPI_CALL FakeCreateMessenger(VkInstance, const VkDebugUtilsMessengerCreateInfoEXT* info,
                                        const VkAllocationCallbacks*, VkDebugUtilsMessengerEXT* messenger) {
  g_recycle.host_callback = info->pfnUserCallback;
  g_recycle.host_user_data = info->pUserData;
  *messenger = reinterpret_cast<VkDebugUtilsMessengerEXT>(static_cast<std::uintptr_t>(g_recycle.handle));
  return VK_SUCCESS;
}

void VKAPI_CALL FakeDestroyMessenger(VkInstance instance, VkDebugUtilsMessengerEXT messenger,
                                     const VkAllocationCallbacks*) {
  ++g_recycle.destroys;
  if (!g_recycle.reenter) return;
  g_recycle.reenter = false;
  const VkDebugUtilsMessengerCreateInfoEXT info = GuestMessengerInfo(&g_second_token);
  VkDebugUtilsMessengerEXT again = VK_NULL_HANDLE;
  EXPECT_EQ(elixir_vk_intercept_vkCreateDebugUtilsMessengerEXT(instance, &info, nullptr, &again), VK_SUCCESS);
  EXPECT_EQ(again, messenger);
}

TEST(VulkanDestroyRaceTest, RecycledMessengerHandleKeepsItsCallback) {
  g_log = {};
  g_recycle = {};
  g_recycle.handle = 0x4d455353;
  ScopedHostSlot create("vkCreateDebugUtilsMessengerEXT", AsHost(&FakeCreateMessenger));
  ScopedHostSlot destroy("vkDestroyDebugUtilsMessengerEXT", AsHost(&FakeDestroyMessenger));
  const VkInstance instance = reinterpret_cast<VkInstance>(&g_user_data_token);
  const std::size_t before = vk::GetDispatchState().live_debug_callbacks;

  const VkDebugUtilsMessengerCreateInfoEXT info = GuestMessengerInfo(&g_user_data_token);
  VkDebugUtilsMessengerEXT first = VK_NULL_HANDLE;
  ASSERT_EQ(elixir_vk_intercept_vkCreateDebugUtilsMessengerEXT(instance, &info, nullptr, &first), VK_SUCCESS);
  EXPECT_EQ(vk::GetDispatchState().live_debug_callbacks, before + 1);

  g_recycle.reenter = true;
  elixir_vk_intercept_vkDestroyDebugUtilsMessengerEXT(instance, first, nullptr);
  EXPECT_EQ(g_recycle.destroys, 1);
  ASSERT_EQ(vk::GetDispatchState().live_debug_callbacks, before + 1)
      << "the destroy of the first messenger erased the record of the second";
  VkDebugUtilsMessengerCallbackDataEXT data{};
  data.sType = VK_STRUCTURE_TYPE_DEBUG_UTILS_MESSENGER_CALLBACK_DATA_EXT;
  data.pMessage = "recycled";
  g_recycle.host_callback(VK_DEBUG_UTILS_MESSAGE_SEVERITY_WARNING_BIT_EXT,
                          VK_DEBUG_UTILS_MESSAGE_TYPE_GENERAL_BIT_EXT, &data, g_recycle.host_user_data);
  EXPECT_EQ(g_log.utils_calls, 1);
  EXPECT_EQ(g_log.last_user_data, &g_second_token);
  EXPECT_EQ(g_log.last_message, "recycled");

  elixir_vk_intercept_vkDestroyDebugUtilsMessengerEXT(instance, first, nullptr);
  EXPECT_EQ(vk::GetDispatchState().live_debug_callbacks, before);
}

alignas(16) std::uint64_t g_fake_instance_object[4];

VkResult VKAPI_CALL FakeCreateInstanceOk(const VkInstanceCreateInfo*, const VkAllocationCallbacks*,
                                         VkInstance* instance) {
  *instance = reinterpret_cast<VkInstance>(g_fake_instance_object);
  return VK_SUCCESS;
}

PFN_vkVoidFunction VKAPI_CALL FakeGetInstanceProcAddr(VkInstance, const char*) { return nullptr; }

VkResult CreateGuestInstance(bool android_surface, VkInstance* instance) {
  const char* names[] = {"VK_KHR_android_surface"};
  VkInstanceCreateInfo info{};
  info.sType = VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO;
  info.enabledExtensionCount = android_surface ? 1 : 0;
  info.ppEnabledExtensionNames = names;
  return elixir_vk_intercept_vkCreateInstance(&info, nullptr, instance);
}

void VKAPI_CALL FakeDestroyInstance(VkInstance instance, const VkAllocationCallbacks*) {
  ++g_recycle.destroys;
  if (!g_recycle.reenter) return;
  g_recycle.reenter = false;
  VkInstance again = VK_NULL_HANDLE;
  EXPECT_EQ(CreateGuestInstance(true, &again), VK_SUCCESS);
  EXPECT_EQ(again, instance);
}

TEST_F(VulkanInterceptorRewriteTest, RecycledInstanceHandleKeepsItsRecord) {
  g_recycle = {};
  ScopedHostSlot enumerate("vkEnumerateInstanceExtensionProperties", AsHost(&FakeEnumerateInstanceExtensions));
  ScopedHostSlot create("vkCreateInstance", AsHost(&FakeCreateInstanceOk));
  ScopedHostSlot gipa("vkGetInstanceProcAddr", AsHost(&FakeGetInstanceProcAddr));
  ScopedHostSlot destroy("vkDestroyInstance", AsHost(&FakeDestroyInstance));
  const auto guest_gipa = vk::GuestGetInstanceProcAddr();
  const std::size_t before = vk::GetDispatchState().live_instances;

  VkInstance first = VK_NULL_HANDLE;
  ASSERT_EQ(CreateGuestInstance(false, &first), VK_SUCCESS);
  EXPECT_EQ(vk::GetDispatchState().live_instances, before + 1);
  EXPECT_EQ(guest_gipa(first, "vkCreateAndroidSurfaceKHR"), nullptr);

  g_recycle.reenter = true;
  elixir_vk_intercept_vkDestroyInstance(first, nullptr);
  EXPECT_EQ(g_recycle.destroys, 1);
  EXPECT_EQ(vk::GetDispatchState().live_instances, before + 1)
      << "the destroy of the first instance erased the record of the second";
  EXPECT_EQ(reinterpret_cast<void*>(guest_gipa(first, "vkCreateAndroidSurfaceKHR")),
            reinterpret_cast<void*>(&elixir_vk_intercept_vkCreateAndroidSurfaceKHR));

  elixir_vk_intercept_vkDestroyInstance(first, nullptr);
  EXPECT_EQ(vk::GetDispatchState().live_instances, before);
}

struct FakeCards {
  std::vector<VkPhysicalDeviceType> types;
  std::vector<bool> can_present;
  std::vector<std::pair<uint32_t, uint32_t>> ids;
} g_cards;

constexpr std::uintptr_t kFirstFakeCard = 0x51000;

VkPhysicalDevice FakeCard(std::size_t index) {
  return reinterpret_cast<VkPhysicalDevice>(kFirstFakeCard + index * 0x100);
}

std::size_t FakeCardIndex(VkPhysicalDevice device) {
  return (reinterpret_cast<std::uintptr_t>(device) - kFirstFakeCard) / 0x100;
}

VKAPI_ATTR VkResult VKAPI_CALL FakeEnumeratePhysicalDevices(VkInstance, uint32_t* count, VkPhysicalDevice* devices) {
  const auto available = static_cast<uint32_t>(g_cards.types.size());
  if (devices == nullptr) {
    *count = available;
    return VK_SUCCESS;
  }
  const uint32_t copied = std::min(*count, available);
  for (uint32_t index = 0; index < copied; ++index) devices[index] = FakeCard(index);
  *count = copied;
  return copied < available ? VK_INCOMPLETE : VK_SUCCESS;
}

VKAPI_ATTR void VKAPI_CALL FakeGetPhysicalDeviceProperties(VkPhysicalDevice device,
                                                           VkPhysicalDeviceProperties* properties) {
  *properties = {};
  properties->deviceType = g_cards.types[FakeCardIndex(device)];
  if (FakeCardIndex(device) < g_cards.ids.size()) {
    properties->vendorID = g_cards.ids[FakeCardIndex(device)].first;
    properties->deviceID = g_cards.ids[FakeCardIndex(device)].second;
  }
  const std::string name = "card " + std::to_string(FakeCardIndex(device));
  std::strncpy(properties->deviceName, name.c_str(), sizeof(properties->deviceName) - 1);
}

VKAPI_ATTR void VKAPI_CALL FakeGetQueueFamilies(VkPhysicalDevice, uint32_t* count, VkQueueFamilyProperties* families) {
  if (families != nullptr && *count >= 1) {
    families[0] = {};
    families[0].queueCount = 1;
    families[0].queueFlags = VK_QUEUE_GRAPHICS_BIT;
  }
  *count = 1;
}

VKAPI_ATTR VkBool32 VKAPI_CALL FakeCanPresent(VkPhysicalDevice device, uint32_t) {
  return g_cards.can_present[FakeCardIndex(device)] ? VK_TRUE : VK_FALSE;
}

class ScopedDeviceOrder {
 public:
  explicit ScopedDeviceOrder(vk::DeviceOrderPolicy policy) : policy_(policy) { vk::SetDeviceOrderPolicyForTest(&policy_); }
  ~ScopedDeviceOrder() { vk::SetDeviceOrderPolicyForTest(nullptr); }
  void Set(vk::DeviceOrderPolicy policy) { policy_ = policy; }

 private:
  vk::DeviceOrderPolicy policy_;
};

std::vector<std::size_t> OfferedCards(uint32_t capacity, VkResult* result = nullptr) {
  const auto instance = reinterpret_cast<VkInstance>(std::uintptr_t{0x7700});
  std::vector<VkPhysicalDevice> devices(capacity);
  uint32_t count = capacity;
  const VkResult status = elixir_vk_intercept_vkEnumeratePhysicalDevices(instance, &count, devices.data());
  if (result != nullptr) *result = status;
  std::vector<std::size_t> order;
  for (uint32_t index = 0; index < count; ++index) order.push_back(FakeCardIndex(devices[index]));
  return order;
}

TEST(VulkanDeviceOrderTest, TheGuestIsOfferedTheDedicatedCardFirst) {
  ScopedHostSlot enumerate("vkEnumeratePhysicalDevices", AsHost(&FakeEnumeratePhysicalDevices));
  ScopedHostSlot properties("vkGetPhysicalDeviceProperties", AsHost(&FakeGetPhysicalDeviceProperties));
  ScopedHostSlot families("vkGetPhysicalDeviceQueueFamilyProperties", AsHost(&FakeGetQueueFamilies));
  ScopedHostSlot present("vkGetPhysicalDeviceWin32PresentationSupportKHR", AsHost(&FakeCanPresent));
  ScopedDeviceOrder order(vk::DeviceOrderPolicy::kPreferDiscrete);
  g_cards = {{VK_PHYSICAL_DEVICE_TYPE_INTEGRATED_GPU, VK_PHYSICAL_DEVICE_TYPE_DISCRETE_GPU,
              VK_PHYSICAL_DEVICE_TYPE_CPU},
             {true, true, true}};

  uint32_t count = 0;
  const auto instance = reinterpret_cast<VkInstance>(std::uintptr_t{0x7700});
  EXPECT_EQ(elixir_vk_intercept_vkEnumeratePhysicalDevices(instance, &count, nullptr), VK_SUCCESS);
  EXPECT_EQ(count, 3u);
  VkResult result = VK_ERROR_UNKNOWN;
  EXPECT_EQ(OfferedCards(3, &result), (std::vector<std::size_t>{1, 0, 2}));
  EXPECT_EQ(result, VK_SUCCESS);
  EXPECT_EQ(OfferedCards(1, &result), (std::vector<std::size_t>{1}));
  EXPECT_EQ(result, VK_INCOMPLETE);

  order.Set(vk::DeviceOrderPolicy::kLoader);
  EXPECT_EQ(OfferedCards(3), (std::vector<std::size_t>{0, 1, 2}));

  order.Set(vk::DeviceOrderPolicy::kPreferDiscrete);
  g_cards.can_present = {true, false, true};
  EXPECT_EQ(OfferedCards(3), (std::vector<std::size_t>{0, 1, 2}));

  g_cards = {{VK_PHYSICAL_DEVICE_TYPE_DISCRETE_GPU, VK_PHYSICAL_DEVICE_TYPE_INTEGRATED_GPU}, {true, true}};
  EXPECT_EQ(OfferedCards(2), (std::vector<std::size_t>{0, 1}));
  order.Set(vk::DeviceOrderPolicy::kPreferIntegrated);
  EXPECT_EQ(OfferedCards(2), (std::vector<std::size_t>{1, 0}));

  g_cards = {{VK_PHYSICAL_DEVICE_TYPE_INTEGRATED_GPU}, {true}};
  EXPECT_EQ(OfferedCards(4), (std::vector<std::size_t>{0}));
}

TEST(VulkanDeviceOrderTest, TheLogNamesTheCardsAlsoWhenThereIsOne) {
  ScopedHostSlot enumerate("vkEnumeratePhysicalDevices", AsHost(&FakeEnumeratePhysicalDevices));
  ScopedHostSlot properties("vkGetPhysicalDeviceProperties", AsHost(&FakeGetPhysicalDeviceProperties));
  ScopedHostSlot families("vkGetPhysicalDeviceQueueFamilyProperties", AsHost(&FakeGetQueueFamilies));
  ScopedHostSlot present("vkGetPhysicalDeviceWin32PresentationSupportKHR", AsHost(&FakeCanPresent));
  ScopedDeviceOrder order(vk::DeviceOrderPolicy::kPreferDiscrete);

  g_cards = {{VK_PHYSICAL_DEVICE_TYPE_INTEGRATED_GPU, VK_PHYSICAL_DEVICE_TYPE_DISCRETE_GPU}, {true, true}};
  testing::internal::CaptureStderr();
  EXPECT_EQ(OfferedCards(2), (std::vector<std::size_t>{1, 0}));
  std::string log = testing::internal::GetCapturedStderr();
  EXPECT_NE(log.find("graphics cards: card 0 (integrated), card 1 (dedicated); Roblox is offered card 1 first "
                     "(order: the dedicated card first)"),
            std::string::npos)
      << log;

  g_cards = {{VK_PHYSICAL_DEVICE_TYPE_INTEGRATED_GPU}, {true}};
  testing::internal::CaptureStderr();
  uint32_t count = 0;
  const auto instance = reinterpret_cast<VkInstance>(std::uintptr_t{0x7700});
  EXPECT_EQ(elixir_vk_intercept_vkEnumeratePhysicalDevices(instance, &count, nullptr), VK_SUCCESS);
  EXPECT_EQ(count, 1u);
  log = testing::internal::GetCapturedStderr();
  EXPECT_EQ(log.find("graphics cards:"), std::string::npos) << "asking how many there are says nothing: " << log;

  testing::internal::CaptureStderr();
  EXPECT_EQ(OfferedCards(4), (std::vector<std::size_t>{0}));
  log = testing::internal::GetCapturedStderr();
  EXPECT_NE(log.find("graphics cards: card 0 (integrated) is the only one Vulkan lists; Roblox is offered it"),
            std::string::npos)
      << "a PC whose dedicated card is hidden has to show that in its log: " << log;

  testing::internal::CaptureStderr();
  EXPECT_EQ(OfferedCards(4), (std::vector<std::size_t>{0}));
  log = testing::internal::GetCapturedStderr();
  EXPECT_EQ(log.find("graphics cards:"), std::string::npos) << "said once, not on every call: " << log;

  g_cards = {{VK_PHYSICAL_DEVICE_TYPE_DISCRETE_GPU}, {false}};
  testing::internal::CaptureStderr();
  EXPECT_EQ(OfferedCards(4), (std::vector<std::size_t>{0}));
  log = testing::internal::GetCapturedStderr();
  EXPECT_NE(log.find("graphics cards: card 0 (dedicated, cannot show a window) is the only one Vulkan lists"),
            std::string::npos)
      << log;
}

TEST(VulkanDeviceOrderTest, ACardChosenInSettingsIsOfferedFirst) {
  using vk::CardChoice;
  using vk::DeviceCandidate;
  using vk::DeviceOrderPolicy;
  CardChoice choice;
  EXPECT_TRUE(vk::ParseCardChoice("10de:25a2", &choice));
  EXPECT_TRUE(choice.set);
  EXPECT_EQ(choice.vendor, 0x10DEu);
  EXPECT_EQ(choice.device, 0x25A2u);
  EXPECT_EQ(vk::CardChoiceText(choice), "10de:25a2");
  EXPECT_TRUE(vk::ParseCardChoice("10DE:25A2", nullptr));
  for (const char* bad : {"", "auto", "10de25a2", "10de:25a", "10de:25a2 ", "10de-25a2", "10dg:25a2", "0x10de:25a2"}) {
    CardChoice untouched;
    EXPECT_FALSE(vk::ParseCardChoice(bad, &untouched)) << bad;
    EXPECT_FALSE(untouched.set) << bad;
  }

  const DeviceCandidate integrated{VK_PHYSICAL_DEVICE_TYPE_INTEGRATED_GPU, true, 0x1002, 0x1638};
  const DeviceCandidate dedicated{VK_PHYSICAL_DEVICE_TYPE_DISCRETE_GPU, true, 0x10DE, 0x25A2};
  const DeviceCandidate second{VK_PHYSICAL_DEVICE_TYPE_DISCRETE_GPU, true, 0x1002, 0x73FF};
  const DeviceCandidate headless{VK_PHYSICAL_DEVICE_TYPE_DISCRETE_GPU, false, 0x1002, 0x73FF};
  const CardChoice weak{0x1002, 0x1638, true};
  const CardChoice other{0x1002, 0x73FF, true};
  const CardChoice gone{0x8086, 0x4680, true};
  EXPECT_EQ(vk::PreferredDevice(DeviceOrderPolicy::kPreferDiscrete, {integrated, dedicated}), 1u);
  EXPECT_EQ(vk::PreferredDevice(DeviceOrderPolicy::kPreferDiscrete, {integrated, dedicated}, weak), 0u)
      << "the person's own choice counts for more than the kind of card";
  EXPECT_EQ(vk::PreferredDevice(DeviceOrderPolicy::kPreferDiscrete, {integrated, dedicated, second}, other), 2u);
  EXPECT_EQ(vk::PreferredDevice(DeviceOrderPolicy::kPreferIntegrated, {integrated, dedicated}, choice), 1u);
  EXPECT_EQ(vk::PreferredDevice(DeviceOrderPolicy::kLoader, {integrated, dedicated}, choice), 1u);
  EXPECT_EQ(vk::PreferredDevice(DeviceOrderPolicy::kPreferDiscrete, {integrated, dedicated}, gone), 1u)
      << "a card that is not there leaves the choice automatic";
  EXPECT_EQ(vk::PreferredDevice(DeviceOrderPolicy::kPreferDiscrete, {integrated, headless, dedicated}, other), 2u)
      << "a chosen card that cannot show a window is not offered first";
  EXPECT_EQ(vk::PreferredDevice(DeviceOrderPolicy::kPreferDiscrete, {dedicated}, weak), 0u);
  EXPECT_TRUE(vk::IsChosenCard(choice, dedicated));
  EXPECT_FALSE(vk::IsChosenCard(choice, integrated));
  EXPECT_FALSE(vk::IsChosenCard(other, headless));
  EXPECT_FALSE(vk::IsChosenCard(CardChoice{}, dedicated));

  ScopedHostSlot enumerate("vkEnumeratePhysicalDevices", AsHost(&FakeEnumeratePhysicalDevices));
  ScopedHostSlot properties("vkGetPhysicalDeviceProperties", AsHost(&FakeGetPhysicalDeviceProperties));
  ScopedHostSlot families("vkGetPhysicalDeviceQueueFamilyProperties", AsHost(&FakeGetQueueFamilies));
  ScopedHostSlot present("vkGetPhysicalDeviceWin32PresentationSupportKHR", AsHost(&FakeCanPresent));
  ScopedDeviceOrder order(DeviceOrderPolicy::kPreferDiscrete);
  g_cards = {{VK_PHYSICAL_DEVICE_TYPE_INTEGRATED_GPU, VK_PHYSICAL_DEVICE_TYPE_DISCRETE_GPU},
             {true, true},
             {{0x1002, 0x1638}, {0x10DE, 0x25A2}}};
  EXPECT_FALSE(vk::CurrentCardChoice().set);
  EXPECT_EQ(OfferedCards(2), (std::vector<std::size_t>{1, 0}));

  vk::SetCardChoice(weak);
  EXPECT_TRUE(vk::CurrentCardChoice().set);
  EXPECT_EQ(vk::CurrentCardChoice().device, 0x1638u);
  testing::internal::CaptureStderr();
  EXPECT_EQ(OfferedCards(2), (std::vector<std::size_t>{0, 1}));
  std::string log = testing::internal::GetCapturedStderr();
  EXPECT_NE(log.find("Roblox is offered card 0 first (order: the card chosen in Settings)"), std::string::npos) << log;

  vk::SetCardChoice(gone);
  testing::internal::CaptureStderr();
  EXPECT_EQ(OfferedCards(2), (std::vector<std::size_t>{1, 0}));
  log = testing::internal::GetCapturedStderr();
  EXPECT_NE(log.find("Roblox is offered card 1 first (order: the dedicated card first; the card chosen in Settings "
                     "(8086:4680) is not listed)"),
            std::string::npos)
      << log;

  g_cards = {{VK_PHYSICAL_DEVICE_TYPE_INTEGRATED_GPU}, {true}, {{0x1002, 0x1638}}};
  testing::internal::CaptureStderr();
  EXPECT_EQ(OfferedCards(2), (std::vector<std::size_t>{0}));
  log = testing::internal::GetCapturedStderr();
  EXPECT_NE(log.find("is the only one Vulkan lists; Roblox is offered it; the card chosen in Settings (8086:4680) "
                     "is not listed"),
            std::string::npos)
      << log;

  vk::SetCardChoice(CardChoice{});
  EXPECT_FALSE(vk::CurrentCardChoice().set);
  g_cards = {{VK_PHYSICAL_DEVICE_TYPE_INTEGRATED_GPU, VK_PHYSICAL_DEVICE_TYPE_DISCRETE_GPU},
             {true, true},
             {{0x1002, 0x1638}, {0x10DE, 0x25A2}}};
  EXPECT_EQ(OfferedCards(2), (std::vector<std::size_t>{1, 0})) << "without a choice the dedicated card is first again";
}

class ScopedVariable {
 public:
  explicit ScopedVariable(const wchar_t* name) : name_(name) {
    wchar_t value[256] = {};
    SetLastError(ERROR_SUCCESS);
    const DWORD length = GetEnvironmentVariableW(name, value, 256);
    had_ = length != 0 || GetLastError() != ERROR_ENVVAR_NOT_FOUND;
    if (had_ && length < 256) previous_.assign(value, length);
    SetEnvironmentVariableW(name_, nullptr);
  }
  ~ScopedVariable() { SetEnvironmentVariableW(name_, had_ ? previous_.c_str() : nullptr); }
  void Set(const wchar_t* value) { SetEnvironmentVariableW(name_, value); }
  std::wstring Now() const {
    wchar_t value[256] = {};
    GetEnvironmentVariableW(name_, value, 256);
    return value;
  }
  bool Present() const { return vk::EnvironmentHasVariable(name_); }

 private:
  const wchar_t* name_;
  bool had_ = false;
  std::wstring previous_;
};

TEST(VulkanCardListingTest, TheDriversOwnSwitchingIsTurnedOffForThisProgram) {
  ScopedVariable amd(L"DISABLE_LAYER_AMD_SWITCHABLE_GRAPHICS_1");
  ScopedVariable nvidia(L"DISABLE_LAYER_NV_OPTIMUS_1");
  ScopedVariable order(L"ELIXIR_GPU_ORDER");
  ASSERT_FALSE(amd.Present());
  ASSERT_FALSE(nvidia.Present());
  EXPECT_FALSE(vk::CardSwitchingIsLeftToTheDrivers());

  EXPECT_EQ(vk::ListEveryGraphicsCard(), 2) << "one switch for a Ryzen PC, one for an Intel PC with an NVIDIA card";
  EXPECT_EQ(amd.Now(), L"1");
  EXPECT_EQ(nvidia.Now(), L"1");
  EXPECT_EQ(vk::ListEveryGraphicsCard(), 0) << "nothing left to do the second time";

  amd.Set(nullptr);
  nvidia.Set(L"0");
  EXPECT_EQ(vk::ListEveryGraphicsCard(), 1);
  EXPECT_EQ(amd.Now(), L"1");
  EXPECT_EQ(nvidia.Now(), L"0") << "a value the person set is theirs";

  amd.Set(nullptr);
  nvidia.Set(nullptr);
  order.Set(L"discrete");
  EXPECT_EQ(vk::ListEveryGraphicsCard(), 2);

  amd.Set(nullptr);
  nvidia.Set(nullptr);
  order.Set(L"loader");
  EXPECT_TRUE(vk::CardSwitchingIsLeftToTheDrivers());
  EXPECT_EQ(vk::ListEveryGraphicsCard(), 0) << "the loader's own order means the drivers' switching too";
  EXPECT_FALSE(amd.Present());
  EXPECT_FALSE(nvidia.Present());
}

TEST(VulkanDeviceOrderTest, WindowsOwnSettingDecidesTheOrder) {
  using vk::DeviceOrderPolicy;
  EXPECT_EQ(vk::ResolveDeviceOrderPolicy("", ""), DeviceOrderPolicy::kPreferDiscrete);
  EXPECT_EQ(vk::ResolveDeviceOrderPolicy("auto", "GpuPreference=0;"), DeviceOrderPolicy::kPreferDiscrete);
  EXPECT_EQ(vk::ResolveDeviceOrderPolicy("", "GpuPreference=2;"), DeviceOrderPolicy::kPreferDiscrete);
  EXPECT_EQ(vk::ResolveDeviceOrderPolicy("", "GpuPreference=1;"), DeviceOrderPolicy::kPreferIntegrated);
  EXPECT_EQ(vk::ResolveDeviceOrderPolicy("", "SpecificAdapter=4098&5567&0;GpuPreference=1073741824;"),
            DeviceOrderPolicy::kLoader);
  EXPECT_EQ(vk::ResolveDeviceOrderPolicy("", "GpuPreference=;"), DeviceOrderPolicy::kPreferDiscrete);
  EXPECT_EQ(vk::ResolveDeviceOrderPolicy("loader", "GpuPreference=2;"), DeviceOrderPolicy::kLoader);
  EXPECT_EQ(vk::ResolveDeviceOrderPolicy("integrated", ""), DeviceOrderPolicy::kPreferIntegrated);
  EXPECT_EQ(vk::ResolveDeviceOrderPolicy("discrete", "GpuPreference=1;"), DeviceOrderPolicy::kPreferDiscrete);
  EXPECT_EQ(vk::WindowsGpuPreference(L"Z:\\no such folder\\elixir-device-order-test.exe"), "");
}

TEST(VulkanDeviceOrderTest, OnlyACardThatCanShowAWindowIsPreferred) {
  using vk::DeviceCandidate;
  using vk::DeviceOrderPolicy;
  const DeviceCandidate integrated{VK_PHYSICAL_DEVICE_TYPE_INTEGRATED_GPU, true};
  const DeviceCandidate dedicated{VK_PHYSICAL_DEVICE_TYPE_DISCRETE_GPU, true};
  const DeviceCandidate headless{VK_PHYSICAL_DEVICE_TYPE_DISCRETE_GPU, false};
  const DeviceCandidate software{VK_PHYSICAL_DEVICE_TYPE_CPU, true};
  EXPECT_EQ(vk::PreferredDevice(DeviceOrderPolicy::kPreferDiscrete, {integrated, dedicated}), 1u);
  EXPECT_EQ(vk::PreferredDevice(DeviceOrderPolicy::kPreferDiscrete, {integrated, headless, dedicated}), 2u);
  EXPECT_EQ(vk::PreferredDevice(DeviceOrderPolicy::kPreferDiscrete, {integrated, headless}), 0u);
  EXPECT_EQ(vk::PreferredDevice(DeviceOrderPolicy::kPreferDiscrete, {software, integrated}), 0u);
  EXPECT_EQ(vk::PreferredDevice(DeviceOrderPolicy::kPreferDiscrete, {dedicated, integrated}), 0u);
  EXPECT_EQ(vk::PreferredDevice(DeviceOrderPolicy::kPreferIntegrated, {dedicated, integrated}), 1u);
  EXPECT_EQ(vk::PreferredDevice(DeviceOrderPolicy::kLoader, {integrated, dedicated}), 0u);
  EXPECT_EQ(vk::PreferredDevice(DeviceOrderPolicy::kPreferDiscrete, {}), 0u);
  EXPECT_STREQ(vk::PhysicalDeviceTypeName(VK_PHYSICAL_DEVICE_TYPE_DISCRETE_GPU), "dedicated");
}

TEST(VulkanPresentPolicyTest, ResolvesFromEnvironmentValues) {
  using vk::PresentModePolicy;
  EXPECT_EQ(vk::ResolvePresentModePolicy("auto", "-1", "auto"), PresentModePolicy::kHostDefault);
  EXPECT_EQ(vk::ResolvePresentModePolicy("on", "-1", "auto"), PresentModePolicy::kVsync);
  EXPECT_EQ(vk::ResolvePresentModePolicy("off", "-1", "auto"), PresentModePolicy::kUnthrottled);
  EXPECT_EQ(vk::ResolvePresentModePolicy("auto", "unlimited", "auto"), PresentModePolicy::kUnthrottled);
  EXPECT_EQ(vk::ResolvePresentModePolicy("auto", "144", "auto"), PresentModePolicy::kVsync);
  EXPECT_EQ(vk::ResolvePresentModePolicy("on", "-1", "mailbox"), PresentModePolicy::kMailbox);
  EXPECT_EQ(vk::ResolvePresentModePolicy("off", "-1", "vsync"), PresentModePolicy::kFifo);
  EXPECT_EQ(vk::ResolvePresentModePolicy("on", "-1", "uncapped"), PresentModePolicy::kUnthrottled);
  EXPECT_EQ(vk::ResolvePresentModePolicy("on", "-1", "adaptive"), PresentModePolicy::kAdaptive);
}

TEST(VulkanPresentPolicyTest, FiltersHostModes) {
  using vk::PresentModePolicy;
  const std::vector<VkPresentModeKHR> host = {VK_PRESENT_MODE_IMMEDIATE_KHR, VK_PRESENT_MODE_MAILBOX_KHR,
                                              VK_PRESENT_MODE_FIFO_KHR, VK_PRESENT_MODE_FIFO_RELAXED_KHR};
  EXPECT_EQ(vk::FilterPresentModes(PresentModePolicy::kHostDefault, host), host);
  EXPECT_EQ(vk::FilterPresentModes(PresentModePolicy::kVsync, host),
            std::vector<VkPresentModeKHR>{VK_PRESENT_MODE_MAILBOX_KHR});
  EXPECT_EQ(vk::FilterPresentModes(PresentModePolicy::kUnthrottled, host),
            std::vector<VkPresentModeKHR>{VK_PRESENT_MODE_IMMEDIATE_KHR});
  EXPECT_EQ(vk::FilterPresentModes(PresentModePolicy::kImmediate, {VK_PRESENT_MODE_FIFO_KHR}),
            std::vector<VkPresentModeKHR>{VK_PRESENT_MODE_FIFO_KHR});
  EXPECT_EQ(vk::FilterPresentModes(PresentModePolicy::kAdaptive, host),
            std::vector<VkPresentModeKHR>{VK_PRESENT_MODE_FIFO_RELAXED_KHR});
  EXPECT_EQ(vk::FilterPresentModes(PresentModePolicy::kAdaptive, {VK_PRESENT_MODE_FIFO_KHR}),
            std::vector<VkPresentModeKHR>{VK_PRESENT_MODE_FIFO_KHR});
  EXPECT_EQ(vk::FilterPresentModes(PresentModePolicy::kVsync,
                                  {VK_PRESENT_MODE_FIFO_LATEST_READY_KHR, VK_PRESENT_MODE_FIFO_KHR}),
            std::vector<VkPresentModeKHR>{VK_PRESENT_MODE_FIFO_KHR});
  EXPECT_EQ(vk::FilterPresentModes(PresentModePolicy::kUnthrottled,
                                  {VK_PRESENT_MODE_MAILBOX_KHR, VK_PRESENT_MODE_FIFO_KHR}),
            std::vector<VkPresentModeKHR>{VK_PRESENT_MODE_MAILBOX_KHR});
}

TEST(VulkanPresentPolicyTest, TellsAGuestThatKnowsOnlyTheFourCoreModesTheNearestOne) {
  using Modes = std::vector<VkPresentModeKHR>;
  EXPECT_EQ(vk::CorePresentModes({VK_PRESENT_MODE_FIFO_LATEST_READY_KHR}), Modes{VK_PRESENT_MODE_MAILBOX_KHR})
      << "the newest frame at each refresh is what mailbox means to it";
  EXPECT_EQ(vk::CorePresentModes({VK_PRESENT_MODE_IMMEDIATE_KHR}), Modes{VK_PRESENT_MODE_IMMEDIATE_KHR});
  EXPECT_EQ(vk::CorePresentModes({VK_PRESENT_MODE_FIFO_KHR}), Modes{VK_PRESENT_MODE_FIFO_KHR});
  EXPECT_EQ(vk::CorePresentModes({VK_PRESENT_MODE_FIFO_LATEST_READY_KHR, VK_PRESENT_MODE_MAILBOX_KHR,
                                  VK_PRESENT_MODE_FIFO_KHR}),
            (Modes{VK_PRESENT_MODE_MAILBOX_KHR, VK_PRESENT_MODE_FIFO_KHR}))
      << "none is named twice";
  EXPECT_EQ(vk::CorePresentModes({VK_PRESENT_MODE_SHARED_DEMAND_REFRESH_KHR}), Modes{VK_PRESENT_MODE_FIFO_KHR})
      << "a list of modes it does not know leaves the one every surface has";
  EXPECT_EQ(vk::CorePresentModes({}), Modes{VK_PRESENT_MODE_FIFO_KHR});
  EXPECT_FALSE(vk::GuestKnowsCorePresentModesOnly()) << "only the Mac engine is told so";
}

TEST(VulkanPresentPolicyTest, ImageCounts) {
  using vk::PresentModePolicy;
  EXPECT_EQ(vk::PreferSwapchainMinImageCount(PresentModePolicy::kHostDefault, 1, 2, 8), 2u);
  EXPECT_EQ(vk::PreferSwapchainMinImageCount(PresentModePolicy::kVsync, 2, 2, 8), 4u);
  EXPECT_EQ(vk::PreferSwapchainMinImageCount(PresentModePolicy::kUnthrottled, 2, 2, 0), 5u);
  EXPECT_EQ(vk::PreferSwapchainMinImageCount(PresentModePolicy::kUnthrottled, 4, 2, 0), 5u);
  EXPECT_EQ(vk::PreferSwapchainMinImageCount(PresentModePolicy::kAdaptive, 3, 2, 0), 3u);
  EXPECT_EQ(vk::PreferSwapchainMinImageCount(PresentModePolicy::kMailbox, 2, 3, 8), 4u);
  EXPECT_EQ(vk::PreferSwapchainMinImageCount(PresentModePolicy::kMailbox, 2, 3, 3), 3u);
  EXPECT_EQ(vk::NormalizeAndroidSwapchainResult(VK_SUBOPTIMAL_KHR), VK_SUCCESS);
  EXPECT_EQ(vk::NormalizeAndroidSwapchainResult(VK_ERROR_OUT_OF_DATE_KHR), VK_ERROR_OUT_OF_DATE_KHR);
}

TEST(VulkanPresentPolicyTest, RequiresBothSurfaceCapabilitiesForPresentWait) {
  static VkBool32 supports_ids, supports_wait;
  static VkResult result;
  const auto query = [](VkPhysicalDevice, const VkPhysicalDeviceSurfaceInfo2KHR* surface,
                        VkSurfaceCapabilities2KHR* caps) -> VkResult {
    EXPECT_NE(surface->surface, VK_NULL_HANDLE);
    auto* ids = static_cast<VkSurfaceCapabilitiesPresentId2KHR*>(caps->pNext);
    auto* wait = static_cast<VkSurfaceCapabilitiesPresentWait2KHR*>(ids->pNext);
    ids->presentId2Supported = supports_ids;
    wait->presentWait2Supported = supports_wait;
    return result;
  };
  const auto physical = reinterpret_cast<VkPhysicalDevice>(1);
  const auto surface = reinterpret_cast<VkSurfaceKHR>(2);
  supports_ids = VK_TRUE;
  supports_wait = VK_FALSE;
  result = VK_SUCCESS;
  EXPECT_FALSE(vk::EnablePresentWaitForSurface(physical, surface, nullptr));
  EXPECT_FALSE(vk::EnablePresentWaitForSurface(physical, surface, query));
  supports_ids = VK_FALSE;
  supports_wait = VK_TRUE;
  EXPECT_FALSE(vk::EnablePresentWaitForSurface(physical, surface, query));
  supports_ids = VK_TRUE;
  EXPECT_TRUE(vk::EnablePresentWaitForSurface(physical, surface, query));
  result = VK_ERROR_SURFACE_LOST_KHR;
  EXPECT_FALSE(vk::EnablePresentWaitForSurface(physical, surface, query));
}

TEST(VulkanPresentPolicyTest, LimitsOnlyOptedInSwapchainsAndBoundsDriverWaits) {
  static uint64_t submitted, completed;
  static VkResult wait_status;
  submitted = completed = 0;
  wait_status = VK_SUCCESS;
  VkSwapchainKHR swapchain = reinterpret_cast<VkSwapchainKHR>(1);
  const auto device = reinterpret_cast<VkDevice>(2);
  const auto present = [](VkQueue, const VkPresentInfoKHR* info) -> VkResult {
    const auto* marker = static_cast<const VkPresentId2KHR*>(info->pNext);
    if (marker) {
      EXPECT_EQ(marker->sType, VK_STRUCTURE_TYPE_PRESENT_ID_2_KHR);
      EXPECT_EQ(marker->swapchainCount, 1u);
      EXPECT_EQ(*marker->pPresentIds, submitted + 1);
      submitted = *marker->pPresentIds;
    }
    return VK_SUCCESS;
  };
  const auto wait = [](VkDevice, VkSwapchainKHR, const VkPresentWait2InfoKHR* info) -> VkResult {
    EXPECT_GT(info->timeout, 0u);
    EXPECT_LE(info->timeout, 32'000'000u);
    completed = info->presentId;
    return wait_status;
  };
  VkPresentInfoKHR info{VK_STRUCTURE_TYPE_PRESENT_INFO_KHR};
  info.swapchainCount = 1;
  info.pSwapchains = &swapchain;
  vk::RegisterPresentWait(device, swapchain, wait);
  EXPECT_EQ(vk::PresentWithLatency(present, {}, &info, 0), VK_SUCCESS);
  EXPECT_EQ(submitted, 0u);
  EXPECT_EQ(vk::PresentWithLatency(present, {}, &info, 2), VK_SUCCESS);
  EXPECT_EQ(completed, 0u);
  EXPECT_EQ(vk::PresentWithLatency(present, {}, &info, 2), VK_SUCCESS);
  EXPECT_EQ(completed, 1u);
  EXPECT_EQ(info.pNext, nullptr);
  wait_status = VK_TIMEOUT;
  for (int n = 0; n < 5; ++n) EXPECT_EQ(vk::PresentWithLatency(present, {}, &info, 2), VK_SUCCESS);
  EXPECT_EQ(submitted, 5u);
  EXPECT_EQ(completed, 4u);
  vk::ForgetPresentWait(device, swapchain);
  EXPECT_EQ(vk::PresentWithLatency(present, {}, &info, 1), VK_SUCCESS);
  EXPECT_EQ(submitted, 5u);
  submitted = completed = 0;
  VkResult failed = VK_ERROR_OUT_OF_DATE_KHR;
  info.pResults = &failed;
  vk::RegisterPresentWait(device, swapchain, wait);
  EXPECT_EQ(vk::PresentWithLatency(present, {}, &info, 1), VK_SUCCESS);
  EXPECT_EQ(submitted, 1u);
  EXPECT_EQ(completed, 0u);
  vk::ForgetPresentWait(device, swapchain);
}

}
