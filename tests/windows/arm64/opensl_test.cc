#include "arm64/runtime.h"
#include "arm64/opensl.h"

#include <windows.h>
#include <gtest/gtest.h>

#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <unordered_map>

#include "abi/sysv_abi.h"
#include "audio/opensl_exports_windows.h"
#include "audio/wasapi_audio.h"

namespace {
using Symbols = std::unordered_map<std::string, void*>;

void* LookupSl(void* context, const char* lib, const char* symbol) {
  if (std::strcmp(lib, elixir::audio::kOpenSlSoname) != 0) return nullptr;
  auto& symbols = *static_cast<Symbols*>(context);
  const auto it = symbols.find(symbol);
  return it == symbols.end() ? nullptr : it->second;
}

TEST(Arm64OpenSl, CallsEngineMixPlayerAndQueueThroughAndroidInterfaces) {
  mocktail::audio::WasapiAudioSubsystemOptions audio;
  audio.driver = std::getenv("ELIXIR_TEST_OPENSL_OUTPUT") ? mocktail::audio::AudioOutputDriver::kWasapi
                                                          : mocktail::audio::AudioOutputDriver::kNull;
  ASSERT_TRUE(mocktail::audio::InitializeWasapiAudioSubsystem(audio).ok());
  struct Shutdown {
    ~Shutdown() { EXPECT_TRUE(mocktail::audio::ShutdownWasapiAudioSubsystem().ok()); }
  } shutdown;
  static Symbols symbols;
  elixir::audio::RegisterOpenSlExports(symbols);
  elixir::arm64::Lookup api;
  api.context = &symbols;
  api.symbol = &LookupSl;
  api.library = [](void*, const char* name) { return std::strcmp(name, elixir::audio::kOpenSlSoname) == 0; };
  api.log = [](const char* msg) { std::fprintf(stderr, "%s\n", msg); };
  std::string error;
  auto* instance = elixir::arm64::Load(std::filesystem::path(ELIXIR_ARM64_TEST_DIR) / L"libopensl_fixture.so", api, error);
  ASSERT_TRUE(instance) << error;
  auto entry = [instance](const char* name) {
    return reinterpret_cast<elixir::abi::SysvFn<std::uint32_t()>>(elixir::arm64::Entry(instance, name));
  };
  auto prepare = entry("prepare");
  auto start = entry("start");
  auto status = entry("status");
  auto finish = entry("finish");
  ASSERT_TRUE(prepare && start && status && finish);
  for (int attempt = 0; attempt < 2; ++attempt) {
    const auto initial = prepare();
    ASSERT_EQ(initial, 0u) << "fixture line " << (initial >> 8);
    const auto result = start();
    if (audio.driver == mocktail::audio::AudioOutputDriver::kWasapi && ((result & 255) == 4 || (result & 255) == 6)) {
      finish();
      GTEST_SKIP() << "Windows audio output unavailable";
    }
    ASSERT_EQ(result, 0u) << "fixture line " << (result >> 8);
    const auto deadline = GetTickCount64() + 4000;
    while (status() == 0 && GetTickCount64() < deadline) Sleep(10);
    EXPECT_EQ(status(), 1u);
    if (!attempt) EXPECT_EQ(finish(), 0u);
    else {
      auto& machine = *static_cast<elixir::arm64::Machine*>(instance);
      elixir::arm64::ReleaseOpenSl(machine);
      elixir::arm64::ReleaseOpenSl(machine);
    }
  }
}
}
