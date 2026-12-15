#include "graphics/dxil_provider.h"

#include <windows.h>

#include <chrono>
#include <fstream>
#include <future>

#include <gtest/gtest.h>

namespace {

namespace fs = std::filesystem;
using elixir::graphics::PrepareDxil;

class DxilProviderTest : public testing::Test {
 protected:
  void SetUp() override {
    const auto name = "elixir-dxil-" + std::to_string(GetCurrentProcessId()) + "-" +
                      std::to_string(std::chrono::steady_clock::now().time_since_epoch().count());
    const auto path = fs::temp_directory_path() / name;
    ASSERT_TRUE(fs::create_directory(path));
    directory = path;
  }

  void TearDown() override {
    if (!directory.empty()) {
      std::error_code ec;
      fs::remove_all(directory, ec);
      EXPECT_FALSE(ec) << ec.message();
    }
  }

  fs::path directory;
};

TEST_F(DxilProviderTest, RequiresAnExistingRendererDirectory) {
  std::string error;
  EXPECT_FALSE(PrepareDxil(directory / "missing", &error));
  EXPECT_FALSE(error.empty());
  EXPECT_FALSE(PrepareDxil({}, nullptr));
  EXPECT_TRUE(fs::is_empty(directory));
}

TEST_F(DxilProviderTest, RefusesToReplaceDirectoriesOrChangeAnExistingFileOnFailure) {
  std::ofstream(directory / "dxil.dll", std::ios::binary) << "unchanged";
  ASSERT_TRUE(fs::create_directory(directory / "LICENSE-MS.txt"));
  std::string error;
  EXPECT_FALSE(PrepareDxil(directory, &error));
  EXPECT_FALSE(error.empty());
  EXPECT_TRUE(fs::is_directory(directory / "LICENSE-MS.txt"));
  EXPECT_FALSE(fs::exists(directory / "dxil.lock"));
  std::string content;
  std::ifstream(directory / "dxil.dll", std::ios::binary) >> content;
  EXPECT_EQ(content, "unchanged");
}

TEST_F(DxilProviderTest, DISABLED_DownloadsOnceForConcurrentCallersAndRepairsCorruption) {
  auto prepare = [this] {
    std::string error;
    if (!PrepareDxil(directory, &error)) return error.empty() ? std::string("DXIL setup failed") : error;
    return std::string{};
  };
  auto first = std::async(std::launch::async, prepare);
  auto second = std::async(std::launch::async, prepare);
  ASSERT_EQ(first.get(), "");
  ASSERT_EQ(second.get(), "");
  const auto dll = directory / "dxil.dll";
  ASSERT_EQ(fs::file_size(dll), 1995584u);
  EXPECT_EQ(fs::file_size(directory / "LICENSE-MS.txt"), 13163u);
  EXPECT_EQ(fs::file_size(directory / "LICENSE-LLVM.txt"), 1979u);
  EXPECT_EQ(fs::file_size(directory / "LICENCE-MIT.txt"), 1093u);
  const auto original = fs::last_write_time(dll);
  ASSERT_EQ(prepare(), "");
  EXPECT_EQ(fs::last_write_time(dll), original);
  {
    std::fstream corrupt(dll, std::ios::in | std::ios::out | std::ios::binary);
    ASSERT_TRUE(corrupt.put('!'));
  }
  ASSERT_EQ(prepare(), "");
  EXPECT_EQ(std::ifstream(dll, std::ios::binary).get(), 'M');
  EXPECT_EQ(std::distance(fs::directory_iterator(directory), fs::directory_iterator{}), 4);
}

}
