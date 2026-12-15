#include "android/egl_cache.h"

#include <windows.h>

#include <atomic>
#include <cstdint>
#include <fstream>
#include <string>
#include <thread>
#include <vector>

#include <gtest/gtest.h>

namespace {

namespace glcache = elixir::android;
namespace fs = std::filesystem;
using Size = std::intptr_t;
using Set = void (*)(const void*, Size, const void*, Size);
using Get = Size (*)(const void*, Size, void*, Size);
Set set_blob;
Get get_blob;
int installs;
int display;

void WINAPI Install(void* owner, Set set, Get get) {
  EXPECT_EQ(owner, &display);
  set_blob = set;
  get_blob = get;
  ++installs;
}

class EglCache : public ::testing::Test {
 protected:
  fs::path folder;

  void SetUp() override {
    installs = 0;
    set_blob = nullptr;
    get_blob = nullptr;
    folder = fs::temp_directory_path() / ("elixir-egl-" + std::to_string(GetCurrentProcessId()) +
                                           "-" + std::to_string(GetTickCount64()));
    ASSERT_TRUE(fs::create_directory(folder));
    glcache::ConfigureEglCache(folder);
  }
  void TearDown() override {
    glcache::ReleaseEglCache(&display);
    glcache::ConfigureEglCache({});
    if (!folder.empty()) {
      for (const auto& entry : fs::directory_iterator(folder)) fs::remove(entry.path());
      fs::remove(folder);
    }
  }
  void Open(const char* backend = "d3d11", const char* version = "ANGLE-A") {
    glcache::InstallEglCache(&display, backend, version, reinterpret_cast<void*>(&Install));
    ASSERT_NE(get_blob, nullptr);
    ASSERT_NE(set_blob, nullptr);
  }
};

TEST_F(EglCache, HostCallbacksAndProgramKeysStaySeparate) {
  ASSERT_NO_FATAL_FAILURE(Open());
  Open();
  EXPECT_EQ(installs, 1);
  const char key[] = {'a', 0, 'b'};
  set_blob(key, sizeof(key), "abcd", 4);
  glcache::StoreProgram(key, sizeof(key), "xyz", 3);
  char out[5] = "keep";
  EXPECT_EQ(get_blob(key, sizeof(key), nullptr, 0), 4);
  EXPECT_EQ(get_blob(key, sizeof(key), out, 3), 4);
  EXPECT_STREQ(out, "keep");
  EXPECT_EQ(get_blob(key, sizeof(key), out, 4), 4);
  EXPECT_STREQ(out, "abcd");
  EXPECT_EQ(glcache::ReadProgram(key, sizeof(key), out, 4), 3);
  EXPECT_STREQ(out, "xyzd");
  set_blob(key, sizeof(key), "A", 1);
  EXPECT_EQ(get_blob(key, sizeof(key), nullptr, 0), 1);
  glcache::ReleaseEglCache(nullptr);
  EXPECT_EQ(get_blob(key, sizeof(key), nullptr, 0), 1);
  glcache::ReleaseEglCache(&display);
  EXPECT_EQ(get_blob(key, sizeof(key), nullptr, 0), 0);
}

TEST_F(EglCache, RejectsInvalidSizesAndLimitsEntryCount) {
  ASSERT_NO_FATAL_FAILURE(Open());
  set_blob("K", -1, "v", 1);
  set_blob("K", 1, "v", 0);
  set_blob("K", 1, "v", (Size{1} << 34) + 1);
  set_blob("K", (Size{1} << 34) + 1, "v", 1);
  EXPECT_EQ(get_blob("K", 1, nullptr, 0), 0);
  for (int i = 0; i < 513; ++i) set_blob(&i, sizeof(i), "v", 1);
  int idx = 0;
  EXPECT_EQ(get_blob(&idx, sizeof(idx), nullptr, 0), 0);
  idx = 512;
  EXPECT_EQ(get_blob(&idx, sizeof(idx), nullptr, 0), 1);
}

TEST_F(EglCache, PersistsAndInvalidatesForBackendVersionOrCorruption) {
  ASSERT_NO_FATAL_FAILURE(Open());
  set_blob("K", 1, "value", 5);
  glcache::ReleaseEglCache(&display);
  if (fs::is_empty(folder)) GTEST_SKIP() << "DXGI did not identify a hardware adapter and driver";
  Open();
  EXPECT_EQ(get_blob("K", 1, nullptr, 0), 5);
  glcache::ReleaseEglCache(&display);
  Open("vulkan");
  EXPECT_EQ(get_blob("K", 1, nullptr, 0), 0);
  glcache::ReleaseEglCache(&display);
  Open("d3d11", "ANGLE-B");
  EXPECT_EQ(get_blob("K", 1, nullptr, 0), 0);
  glcache::ReleaseEglCache(&display);
  const auto path = fs::directory_iterator(folder)->path();
  std::fstream(path, std::ios::in | std::ios::out | std::ios::binary).seekp(-1, std::ios::end).put('x');
  Open();
  EXPECT_EQ(get_blob("K", 1, nullptr, 0), 0);
}

TEST_F(EglCache, HandlesParallelReadersAndWritersAndSupportsDisabledMode) {
  glcache::ConfigureEglCache({});
  glcache::InstallEglCache(&display, "d3d11", "ANGLE-A", reinterpret_cast<void*>(&Install));
  EXPECT_EQ(installs, 0);
  glcache::ConfigureEglCache(folder);
  ASSERT_NO_FATAL_FAILURE(Open());
  std::atomic<int> errors{0};
  std::vector<std::thread> workers;
  for (int i = 0; i < 4; ++i) {
    workers.emplace_back([i, &errors] {
      for (int value = 0; value < 512; ++value) {
        set_blob(&i, sizeof(i), &value, sizeof(value));
        int got = 0;
        if (get_blob(&i, sizeof(i), &got, sizeof(got)) != sizeof(got) || got != value) ++errors;
      }
    });
  }
  for (auto& thread : workers) thread.join();
  EXPECT_EQ(errors.load(), 0);
}

}
