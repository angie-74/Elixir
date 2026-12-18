#include "elixir_runtime/guest_symbol.h"
#include "arm64/internal.h"

#include <windows.h>
#include <jni.h>
#include <gtest/gtest.h>

#include "abi/sysv_abi.h"
#include "bionic/runtime.h"
#include "jnivm/jnivm.h"

ELIXIR_BIONIC_FN(void*, mmap)(void*, elixir::abi::g_size, int, int, int, elixir::abi::g_off) noexcept;
ELIXIR_BIONIC_FN(int, munmap)(void*, elixir::abi::g_size) noexcept;
ELIXIR_BIONIC_FN(int, mprotect)(void*, elixir::abi::g_size, int) noexcept;
ELIXIR_BIONIC_FN(int, madvise)(void*, elixir::abi::g_size, int) noexcept;

namespace {
namespace fs = std::filesystem;

TEST(Arm64Runtime, ExecutableMappingChangesRetireTranslatedCode) {
  namespace guest = elixir::bionic::guest;
  namespace cpu = elixir::arm64::cpu;
  constexpr std::size_t size = 4096;
  constexpr int flags = guest::kMAP_PRIVATE | guest::kMAP_ANONYMOUS;
  constexpr int rw = guest::kPROT_READ | guest::kPROT_WRITE;
  constexpr int rx = guest::kPROT_READ | guest::kPROT_EXEC;
  static thread_local unsigned changes;
  static thread_local std::uint64_t changed_address;
  static thread_local std::size_t changed_bytes;
  changes = 0;
  elixir::bionic::SetGuestCodeInvalidator([](std::uint64_t address, std::size_t bytes) {
    ++changes;
    changed_address = address;
    changed_bytes = bytes;
    cpu::Invalidate(address, bytes);
  });
  struct Mapping {
    void* page = nullptr;
    ~Mapping() {
      if (page) elixir_bionic_munmap(page, 2 * size);
      elixir::bionic::SetGuestCodeInvalidator(nullptr);
    }
  } mapping;
  auto* page = static_cast<std::uint32_t*>(elixir_bionic_mmap(nullptr, 2 * size, rw, flags, -1, 0));
  ASSERT_NE(page, reinterpret_cast<void*>(-1));
  mapping.page = page;
  EXPECT_EQ(changes, 0u);
  auto* body = page + size / sizeof(*page);
  body[-1] = 0xd503201f;
  ASSERT_EQ(elixir_bionic_mprotect(page, size, rx), 0);
  cpu::Registers regs;
  alignas(16) std::uint8_t stack[128]{};
  regs.sp = reinterpret_cast<std::uintptr_t>(stack + sizeof(stack));
  std::string error;
  const auto run = [&](std::uint32_t instruction, std::uint64_t expected) {
    body[0] = instruction;
    body[1] = 0xd65f03c0;
    ASSERT_EQ(elixir_bionic_mprotect(body, size, rx), 0);
    EXPECT_EQ(changed_address, reinterpret_cast<std::uintptr_t>(body));
    EXPECT_EQ(changed_bytes, size);
    regs.pc = reinterpret_cast<std::uintptr_t>(body - 1);
    ASSERT_TRUE(cpu::Invoke(regs, nullptr, nullptr, error)) << error;
    EXPECT_EQ(regs.x[0], expected);
  };
  run(0x91000400, 1);
  ASSERT_EQ(elixir_bionic_mprotect(body, size, rx), 0);
  EXPECT_EQ(changes, 2u);
  ASSERT_EQ(elixir_bionic_mprotect(body, size, rw), 0);
  run(0x91000800, 3);
  EXPECT_EQ(changes, 4u);
  ASSERT_EQ(elixir_bionic_mmap(body, size, rw, flags | guest::kMAP_FIXED, -1, 0), body);
  EXPECT_EQ(changes, 5u);
  run(0x91001000, 7);
  ASSERT_EQ(elixir_bionic_madvise(body, size, guest::kMADV_DONTNEED), 0);
  EXPECT_EQ(changes, 7u);
  EXPECT_EQ(body[0], 0u);
  regs.pc = reinterpret_cast<std::uintptr_t>(body - 1);
  EXPECT_FALSE(cpu::Invoke(regs, nullptr, nullptr, error));
  ASSERT_EQ(elixir_bionic_munmap(page, 2 * size), 0);
  mapping.page = nullptr;
  EXPECT_EQ(changes, 8u);
  EXPECT_EQ(changed_address, reinterpret_cast<std::uintptr_t>(page));
  EXPECT_EQ(changed_bytes, 2 * size);
}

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
  auto& adapter = *static_cast<elixir::arm64::Machine*>(handle);
  const auto address = adapter.Export("test_mixed");
  const auto callback = adapter.Callback(address);
  ASSERT_NE(callback, nullptr);
  EXPECT_EQ(callback, get("test_mixed"));
  EXPECT_NE(callback, adapter.Callback(address, true));
  EXPECT_NE(callback, adapter.Callback(address, false, 8));
  EXPECT_EQ(adapter.Callback(address + 1), nullptr);
  EXPECT_EQ(adapter.Callback(address, false, 41), nullptr);
  EXPECT_EQ(adapter.Callback(adapter.image->base()), nullptr);

  std::string key = "elixir.arm.temporary.import.name";
  const auto first = adapter.Import(key, callback, 4);
  ASSERT_NE(first, 0u);
  key.clear();
  EXPECT_NE(first, adapter.Import("alias", callback, 4));
  EXPECT_NE(first, adapter.Import("elixir.arm.temporary.import.name", callback, 5));
  for (unsigned n = 0; n < 1024; ++n) ASSERT_NE(adapter.Import("synthetic" + std::to_string(n), callback), 0u);
  EXPECT_EQ(first, adapter.Import("elixir.arm.temporary.import.name", callback, 4));
  EXPECT_EQ(callback, adapter.Callback(address));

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
