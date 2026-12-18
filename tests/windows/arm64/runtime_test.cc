#include "elixir_runtime/guest_symbol.h"

#include <windows.h>
#include <jni.h>
#include <gtest/gtest.h>

#include "abi/sysv_abi.h"
#include "jnivm/jnivm.h"

namespace {
namespace fs = std::filesystem;

TEST(Arm64Runtime, AndroidLibraryRunsWithElixirServices) {
  elixir::runtime::GuestEnvironmentOptions options;
  options.package_name = "com.elixir.fixture";
  options.data_root = fs::temp_directory_path() / ("elixir-arm-test-" + std::to_string(GetCurrentProcessId()) +
                                                    "-" + std::to_string(GetTickCount64()));
  options.guest_runtime_dir = ELIXIR_GUEST_RUNTIME_DIR;
  const auto& ready = elixir::runtime::EnsureGuestEnvironment(options);
  ASSERT_TRUE(ready.ok) << ready.error;
  std::string error;
  auto* handle = elixir::arm64::Load(fs::path(ELIXIR_ARM64_TEST_DIR) / L"libarmfixture.so",
                                      elixir::runtime::Arm64Imports(), error);
  ASSERT_NE(handle, nullptr) << error;
  auto get = [&](const char* name) { return elixir::runtime::GuestSymbol(handle, name); };
  const auto mixed = reinterpret_cast<elixir::abi::SysvFn<double(double, float, uint64_t)>>(get("test_mixed"));
  ASSERT_TRUE(mixed);
  EXPECT_DOUBLE_EQ(mixed(0, 2.5f, 7), 10.5);
  const auto scan = reinterpret_cast<elixir::abi::SysvFn<int()>>(get("test_scan"));
  ASSERT_TRUE(scan);
  EXPECT_EQ(scan(), 1);
  const auto files = reinterpret_cast<elixir::abi::SysvFn<uint64_t()>>(get("test_storage"));
  ASSERT_TRUE(files);
  EXPECT_EQ(files(), 0u);
  const auto threads = reinterpret_cast<elixir::abi::SysvFn<uint64_t()>>(get("test_threads"));
  ASSERT_TRUE(threads);
  EXPECT_EQ(threads(), 1u);
  const auto on_load = reinterpret_cast<elixir::abi::SysvFn<jint(JavaVM*, void*)>>(get("JNI_OnLoad"));
  ASSERT_TRUE(on_load);
  static auto* const vm = new jnivm::VM();
  vm->SetEnsureDirectoryQuery(&elixir::runtime::EnsureAndroidDirectory);
  vm->SetFileQuery(&elixir::runtime::QueryAndroidFile, options.package_name);
  vm->GetJNIEnv();
  EXPECT_EQ(on_load(vm->GetJavaVM(), nullptr), JNI_VERSION_1_6);
  EXPECT_TRUE(fs::is_directory(options.data_root / "data/com.elixir.fixture/app_translated/created/by/guest"));
  EXPECT_EQ(get("unknown_arm_entry"), nullptr);
  std::error_code ec;
  fs::remove_all(options.data_root, ec);
}
}
