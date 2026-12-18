#include "arm64/elf/image.h"

#include <windows.h>
#include <gtest/gtest.h>

#include <array>
#include <cstring>
#include <fstream>
#include <iterator>

namespace elixir::arm64::elf {
namespace {
using U64 = std::uint64_t;
const std::filesystem::path kFixtures(ELIXIR_ARM64_TEST_DIR);

std::string ReadFixture(const char* name) {
  std::ifstream stream(kFixtures / name, std::ios::binary);
  return {std::istreambuf_iterator<char>(stream), {}};
}

template <class T>
T Read(U64 at) {
  T value{};
  std::memcpy(&value, reinterpret_cast<const void*>(at), sizeof(T));
  return value;
}

class Aarch64Elf : public ::testing::TestWithParam<const char*> {};

TEST_P(Aarch64Elf, LinksARealNdkSharedObject) {
  std::string error;
  auto provider = Image::Open(kFixtures / "libprovider.so", &error);
  ASSERT_TRUE(provider) << error;
  EXPECT_EQ(provider->soname(), "libprovider.so");
  EXPECT_TRUE(provider->needed().empty());
  EXPECT_TRUE(provider->imports().empty());
  LinkOptions dependency;
  dependency.tp_offset = 256;
  ASSERT_TRUE(provider->Relocate(dependency, &error)) << error;
  EXPECT_EQ(provider->Find("dep_fn"), provider->Find("dep_fn", "ELIXIR_API"));
  EXPECT_EQ(provider->Find("dep_fn", "NOT_THIS_VERSION"), 0u);
  auto consumer = Image::Open(kFixtures / GetParam(), &error);
  ASSERT_TRUE(consumer) << error;
  ASSERT_EQ(consumer->needed().size(), 1u);
  EXPECT_EQ(consumer->needed()[0], "libprovider.so");
  EXPECT_EQ(consumer->soname(), "libconsumer.so");
  const U64 code = consumer->Find("call");
  EXPECT_TRUE(consumer->Executable(code));
  EXPECT_FALSE(consumer->Contains(0));
  EXPECT_FALSE(consumer->Contains(consumer->base() + consumer->size()));
  EXPECT_FALSE(consumer->Contains(code, SIZE_MAX));
  EXPECT_FALSE(consumer->Executable(consumer->Find("value")));
  EXPECT_EQ(consumer->load_bias() % 16384, 0u);
  MEMORY_BASIC_INFORMATION page{};
  ASSERT_TRUE(VirtualQuery(reinterpret_cast<void*>(code), &page, sizeof(page)));
  EXPECT_EQ(page.Protect, DWORD{PAGE_READONLY});
  EXPECT_EQ(consumer->imports().size(), 5u);
  LinkOptions options;
  unsigned callbacks = 0;
  options.tls_module = 2;
  options.tp_offset = 512;
  options.tlsdesc_resolver = 0x14600;
  options.resolve = [&](const Symbol& symbol) -> Resolution {
    ++callbacks;
    if (symbol.name == "host_fn") return {0x14300};
    if (symbol.name == "weak_fn") {
      EXPECT_TRUE(symbol.weak);
      return {};
    }
    EXPECT_EQ(symbol.library, provider->soname());
    EXPECT_EQ(symbol.version, "ELIXIR_API");
    return provider->Lookup(symbol.name, symbol.version);
  };
  ASSERT_TRUE(consumer->Relocate(options, &error)) << error;
  EXPECT_EQ(callbacks, 5u);
  ASSERT_EQ(consumer->constructors().size(), 2u);
  ASSERT_EQ(consumer->destructors().size(), 2u);
  for (auto pointer : consumer->constructors()) EXPECT_TRUE(consumer->Executable(pointer));
  for (auto pointer : consumer->destructors()) EXPECT_TRUE(consumer->Executable(pointer));
  ASSERT_NE(consumer->Find("host_address"), 0u);
  ASSERT_NE(consumer->Find("weak_address"), 0u);
  ASSERT_NE(consumer->Find("dep_address"), 0u);
  EXPECT_EQ(Read<U64>(consumer->Find("host_address")), 0x14300u);
  EXPECT_EQ(Read<U64>(consumer->Find("weak_address")), 0u);
  EXPECT_EQ(Read<U64>(consumer->Find("dep_address")), provider->Find("dep_data"));
  const U64 slots = consumer->Find("addresses");
  ASSERT_NE(slots, 0u);
  const auto value = Read<U64>(slots);
  ASSERT_TRUE(consumer->Contains(value, 4));
  EXPECT_EQ(Read<int>(value), 37);
  for (int i = 0; i < 80; ++i) EXPECT_EQ(Read<U64>(slots + i * 8), value);
  ASSERT_TRUE(VirtualQuery(reinterpret_cast<void*>(slots), &page, sizeof(page)));
  EXPECT_EQ(page.Protect, DWORD{PAGE_READWRITE});

  const auto tls = consumer->tls();
  ASSERT_EQ(tls.size, 132u);
  EXPECT_EQ(tls.file_size, 8u);
  const auto first = consumer->Lookup("tls_value");
  const auto zeroed = consumer->Lookup("tls_empty");
  const auto fast = consumer->Lookup("tls_fast");
  EXPECT_EQ(first.tls_module, 2u);
  EXPECT_EQ(first.tp_offset, 512);
  EXPECT_EQ(fast.tp_offset, 516);
  std::array<unsigned char, 132> block{};
  block.fill(0xff);
  EXPECT_FALSE(consumer->CopyTls(block.data(), block.size() - 1));
  ASSERT_TRUE(consumer->CopyTls(block.data(), block.size()));
  EXPECT_EQ(block[first.tls_offset], 73u);
  EXPECT_EQ(block[fast.tls_offset], 42u);
  for (std::size_t i = zeroed.tls_offset; i < block.size(); ++i) EXPECT_EQ(block[i], 0u);

  bool self = false, other = false, uninitialized = false, initial_exec = false;
  for (const auto& segment : consumer->segments()) {
    if (segment.writable || segment.executable) continue;
    ASSERT_TRUE(VirtualQuery(reinterpret_cast<void*>(segment.address), &page, sizeof(page)));
    EXPECT_EQ(page.Protect, DWORD{PAGE_READONLY});
    for (U64 at = segment.address; at + 16 <= segment.address + segment.size; at += 8) {
      const auto word = Read<U64>(at);
      initial_exec |= word == 516;
      if (word != options.tlsdesc_resolver) continue;
      const auto offset = Read<U64>(at + 8);
      self |= offset == 512;
      other |= offset == 256;
      uninitialized |= offset == 520;
    }
  }
  EXPECT_TRUE(self);
  EXPECT_TRUE(other);
  EXPECT_TRUE(uninitialized);
  EXPECT_TRUE(initial_exec);
  EXPECT_FALSE(consumer->Relocate(options, &error));
}

INSTANTIATE_TEST_SUITE_P(Android, Aarch64Elf, ::testing::Values(
    "libnone.so", "libandroid.so", "librelr.so", "libmixed.so", "liblegacy.so"));

TEST(Arm64Loader, RejectsWrongArchitectureAndOutOfRangeSegments) {
  std::string error;
  auto bytes = ReadFixture("libmixed.so");
  ASSERT_GT(bytes.size(), 128u);
  EXPECT_FALSE(Image::Map(std::string_view(bytes).substr(0, 63), &error));
  bytes[18] = 62;
  EXPECT_FALSE(Image::Map(bytes, &error));
  EXPECT_NE(error.find("AArch64"), error.npos);
  bytes[18] = static_cast<char>(183);
  std::memset(bytes.data() + 32, 0xff, 8);
  EXPECT_FALSE(Image::Map(bytes, &error));
  EXPECT_NE(error.find("program headers"), error.npos);
}

TEST(Arm64Loader, RejectsBrokenPackedRelocations) {
  std::string error;
  auto bytes = ReadFixture("libmixed.so");
  const auto pos = bytes.find("APS2");
  ASSERT_NE(pos, std::string::npos);
  std::memset(bytes.data() + pos + 4, 0x80, 10);
  auto image = Image::Map(bytes, &error);
  ASSERT_TRUE(image) << error;
  EXPECT_FALSE(image->Relocate({}, &error));
  EXPECT_NE(error.find("LEB128"), error.npos);
}

TEST(Arm64Loader, RejectsMissingImportsAndResolver) {
  std::string error;
  LinkOptions options;
  options.tlsdesc_resolver = 0x14300;
  auto image = Image::Open(kFixtures / "libmixed.so", &error);
  ASSERT_TRUE(image) << error;
  EXPECT_FALSE(image->Relocate(options, &error));
  EXPECT_NE(error.find("unresolved import"), error.npos);
  options.tlsdesc_resolver = 0;
  image = Image::Open(kFixtures / "libmixed.so", &error);
  ASSERT_TRUE(image) << error;
  EXPECT_FALSE(image->Relocate(options, &error));
  EXPECT_NE(error.find("TLSDESC"), error.npos);
}

}
}
