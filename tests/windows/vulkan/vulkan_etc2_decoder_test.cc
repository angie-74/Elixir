// Copyright 2026 Elixir Project Authors
// Licensed under the Apache License, Version 2.0
//
// The threading and invalid-job tests are ported from Mocktail (Apache-2.0).
// Modified by Elixir.
#include <windows.h>

#include <tlhelp32.h>

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <memory>
#include <random>
#include <string>
#include <thread>
#include <vector>

#include <gtest/gtest.h>

#include "../../guest/etc2_reference.h"
#include "graphics/vulkan/etc2_decoder.h"
#include "graphics/vulkan/etc2_emulation.h"
#include "graphics/vulkan/texture_override.h"

namespace {

namespace vk = elixir::vulkan;
using vk::EtcFormat;

using Block = std::array<std::uint8_t, 8>;
using Rgba = std::array<std::uint8_t, 4>;

std::array<std::array<Rgba, 4>, 4> DecodeColor(EtcFormat format, const std::uint8_t* block) {
  std::uint8_t pixels[4 * 4 * 4];
  EXPECT_TRUE(vk::DecodeEtcImage(format, block, vk::EtcBlockBytes(format), 4, 4, pixels, sizeof(pixels)));
  std::array<std::array<Rgba, 4>, 4> result{};
  for (int y = 0; y < 4; ++y) {
    for (int x = 0; x < 4; ++x) {
      std::memcpy(result[y][x].data(), pixels + (y * 4 + x) * 4, 4);
    }
  }
  return result;
}

std::array<std::array<std::array<std::uint16_t, 2>, 4>, 4> DecodeEac(EtcFormat format, const std::uint8_t* block) {
  const std::size_t texel = vk::EtcDecodedTexelBytes(format);
  std::uint8_t pixels[4 * 4 * 4] = {};
  EXPECT_TRUE(vk::DecodeEtcImage(format, block, vk::EtcBlockBytes(format), 4, 4, pixels, 16 * texel));
  std::array<std::array<std::array<std::uint16_t, 2>, 4>, 4> result{};
  for (int y = 0; y < 4; ++y) {
    for (int x = 0; x < 4; ++x) {
      for (std::size_t c = 0; c < texel / 2; ++c) {
        const std::uint8_t* p = pixels + (y * 4 + x) * texel + c * 2;
        result[y][x][c] = static_cast<std::uint16_t>(p[0] | (p[1] << 8));
      }
    }
  }
  return result;
}

#define EXPECT_RGBA(pixel, r, g, b, a)                                                                 \
  EXPECT_EQ((Rgba{static_cast<std::uint8_t>(pixel[0]), static_cast<std::uint8_t>(pixel[1]),              \
                  static_cast<std::uint8_t>(pixel[2]), static_cast<std::uint8_t>(pixel[3])}),              \
            (Rgba{static_cast<std::uint8_t>(r), static_cast<std::uint8_t>(g), static_cast<std::uint8_t>(b), \
                  static_cast<std::uint8_t>(a)}))

constexpr Block kIndividual = {0xf0, 0x84, 0x21, 0x1c, 0x00, 0xff, 0x0f, 0x0f};

constexpr Block kDifferential = {0x83, 0x44, 0xff, 0x77, 0x55, 0x55, 0x33, 0x33};

constexpr Block kTMode = {0x15, 0x3c, 0xa5, 0x7b, 0xf0, 0xf0, 0xff, 0x00};

constexpr Block kHMode = {0x23, 0xf2, 0xe4, 0x96, 0x33, 0x33, 0x55, 0x55};

constexpr Block kPlanar = {0x41, 0x00, 0x14, 0xff, 0x01, 0x00, 0x1f, 0xd5};

Block WithoutBit33(Block block) {
  block[3] = static_cast<std::uint8_t>(block[3] & ~2);
  return block;
}

TEST(Etc2DecoderTest, IndividualMode) {
  const auto p = DecodeColor(EtcFormat::kEtc2Rgb8, kIndividual.data());
  for (int y = 0; y < 4; ++y) {
    EXPECT_RGBA(p[y][0], 247, 128, 26, 255);
    EXPECT_RGBA(p[y][1], 253, 134, 32, 255);
    EXPECT_RGBA(p[y][2], 183, 251, 200, 255);
    EXPECT_RGBA(p[y][3], 47, 115, 64, 255);
  }
}

TEST(Etc2DecoderTest, DifferentialModeWithFlip) {
  const auto p = DecodeColor(EtcFormat::kEtc2Rgb8, kDifferential.data());
  for (int x = 0; x < 4; ++x) {
    EXPECT_RGBA(p[0][x], 90, 24, 213, 255);
    EXPECT_RGBA(p[1][x], 174, 108, 255, 255);
    EXPECT_RGBA(p[2][x], 132, 9, 223, 255);
    EXPECT_RGBA(p[3][x], 180, 57, 255, 255);
  }
}

TEST(Etc2DecoderTest, TMode) {
  const auto p = DecodeColor(EtcFormat::kEtc2Rgb8, kTMode.data());
  for (int y = 0; y < 4; ++y) {
    EXPECT_RGBA(p[y][0], 153, 51, 204, 255);
    EXPECT_RGBA(p[y][1], 170, 85, 119, 255);
    EXPECT_RGBA(p[y][2], 202, 117, 151, 255);
    EXPECT_RGBA(p[y][3], 138, 53, 87, 255);
  }
}

TEST(Etc2DecoderTest, HMode) {
  const auto p = DecodeColor(EtcFormat::kEtc2Rgb8, kHMode.data());
  for (int x = 0; x < 4; ++x) {
    EXPECT_RGBA(p[0][x], 181, 130, 11, 255);
    EXPECT_RGBA(p[1][x], 227, 176, 57, 255);
    EXPECT_RGBA(p[2][x], 45, 96, 62, 255);
    EXPECT_RGBA(p[3][x], 91, 142, 108, 255);
  }
}

TEST(Etc2DecoderTest, PlanarMode) {
  const auto p = DecodeColor(EtcFormat::kEtc2Rgb8, kPlanar.data());
  EXPECT_RGBA(p[0][0], 130, 129, 69, 255);
  EXPECT_RGBA(p[0][3], 224, 32, 115, 255);
  EXPECT_RGBA(p[3][0], 33, 224, 81, 255);
  EXPECT_RGBA(p[3][3], 126, 127, 127, 255);
  EXPECT_RGBA(p[2][1], 96, 160, 92, 255);
}

TEST(Etc2DecoderTest, PunchThroughOpaqueBlocksMatchRgb8) {
  for (const Block& block : {kDifferential, kTMode, kHMode, kPlanar}) {
    EXPECT_EQ(DecodeColor(EtcFormat::kEtc2Rgb8A1, block.data()), DecodeColor(EtcFormat::kEtc2Rgb8, block.data()));
  }
}

TEST(Etc2DecoderTest, PunchThroughTransparentDifferential) {
  const auto p = DecodeColor(EtcFormat::kEtc2Rgb8A1, WithoutBit33(kDifferential).data());
  for (int x = 0; x < 4; ++x) {
    EXPECT_RGBA(p[0][x], 90, 24, 213, 255);
    EXPECT_RGBA(p[1][x], 174, 108, 255, 255);
    EXPECT_RGBA(p[2][x], 0, 0, 0, 0);
    EXPECT_RGBA(p[3][x], 156, 33, 247, 255);
  }
}

TEST(Etc2DecoderTest, PunchThroughHasNoIndividualMode) {
  const auto p = DecodeColor(EtcFormat::kEtc2Rgb8A1, kIndividual.data());
  for (int y = 0; y < 4; ++y) {
    EXPECT_RGBA(p[y][0], 239, 124, 25, 255);
    EXPECT_RGBA(p[y][1], 0, 0, 0, 0);
    EXPECT_RGBA(p[y][2], 255, 255, 224, 255);
    EXPECT_RGBA(p[y][3], 247, 99, 41, 255);
  }
}

TEST(Etc2DecoderTest, PunchThroughTransparentTAndHModes) {
  const auto t = DecodeColor(EtcFormat::kEtc2Rgb8A1, WithoutBit33(kTMode).data());
  const auto h = DecodeColor(EtcFormat::kEtc2Rgb8A1, WithoutBit33(kHMode).data());
  for (int i = 0; i < 4; ++i) {
    EXPECT_RGBA(t[i][0], 153, 51, 204, 255);
    EXPECT_RGBA(t[i][1], 0, 0, 0, 0);
    EXPECT_RGBA(t[i][2], 202, 117, 151, 255);
    EXPECT_RGBA(t[i][3], 138, 53, 87, 255);
    EXPECT_RGBA(h[0][i], 181, 130, 11, 255);
    EXPECT_RGBA(h[1][i], 0, 0, 0, 0);
    EXPECT_RGBA(h[2][i], 45, 96, 62, 255);
    EXPECT_RGBA(h[3][i], 91, 142, 108, 255);
  }
}

TEST(Etc2DecoderTest, PunchThroughPlanarIsAlwaysOpaque) {
  EXPECT_EQ(DecodeColor(EtcFormat::kEtc2Rgb8A1, WithoutBit33(kPlanar).data()),
            DecodeColor(EtcFormat::kEtc2Rgb8, kPlanar.data()));
}

constexpr std::uint8_t kRampIndices[6] = {0x05, 0x39, 0x77, 0x05, 0x39, 0x77};

std::array<std::uint8_t, 8> EacBlock(std::uint8_t base, std::uint8_t multiplier, std::uint8_t table,
                                     const std::uint8_t* indices = kRampIndices) {
  std::array<std::uint8_t, 8> block{base, static_cast<std::uint8_t>((multiplier << 4) | table)};
  std::copy(indices, indices + 6, block.begin() + 2);
  return block;
}

TEST(Etc2DecoderTest, Rgba8AlphaBlock) {
  std::array<std::uint8_t, 16> block{};
  const auto alpha = EacBlock(128, 3, 13);
  std::copy(alpha.begin(), alpha.end(), block.begin());
  std::copy(kIndividual.begin(), kIndividual.end(), block.begin() + 8);
  const auto p = DecodeColor(EtcFormat::kEtc2Rgba8, block.data());
  const std::uint8_t expected[8] = {125, 122, 119, 98, 128, 131, 134, 155};
  const auto rgb = DecodeColor(EtcFormat::kEtc2Rgb8, kIndividual.data());
  for (int x = 0; x < 4; ++x) {
    for (int y = 0; y < 4; ++y) {
      EXPECT_RGBA(p[y][x], rgb[y][x][0], rgb[y][x][1], rgb[y][x][2], expected[(x * 4 + y) % 8]);
    }
  }
}

TEST(Etc2DecoderTest, Rgba8AlphaClamps) {
  std::array<std::uint8_t, 16> block{};
  const auto alpha = EacBlock(250, 15, 0);
  std::copy(alpha.begin(), alpha.end(), block.begin());
  std::copy(kIndividual.begin(), kIndividual.end(), block.begin() + 8);
  const auto p = DecodeColor(EtcFormat::kEtc2Rgba8, block.data());
  EXPECT_EQ(p[3][0][3], 25);
  EXPECT_EQ(p[3][1][3], 255);
  EXPECT_EQ(p[0][1][3], 255);
  EXPECT_EQ(p[0][0][3], 205);
}

TEST(Etc2DecoderTest, EacR11Unsigned) {
  const std::uint16_t expected[8] = {24203, 22667, 21130, 18056, 26765, 28301, 29838, 32912};
  const auto block = EacBlock(100, 2, 0);
  const auto p = DecodeEac(EtcFormat::kEacR11, block.data());
  for (int x = 0; x < 4; ++x) {
    for (int y = 0; y < 4; ++y) EXPECT_EQ(p[y][x][0], expected[(x * 4 + y) % 8]) << x << "," << y;
  }
}

TEST(Etc2DecoderTest, EacR11MultiplierZeroAndClamping) {
  const auto zero = DecodeEac(EtcFormat::kEacR11, EacBlock(100, 0, 0).data());
  const int values[8] = {801, 798, 795, 789, 806, 809, 812, 818};
  for (int p = 0; p < 16; ++p) {
    const int v = values[p % 8];
    EXPECT_EQ(zero[p % 4][p / 4][0], (v << 5) | (v >> 6)) << p;
  }
  EXPECT_EQ(DecodeEac(EtcFormat::kEacR11, EacBlock(255, 15, 0).data())[3][1][0], 65535);
  EXPECT_EQ(DecodeEac(EtcFormat::kEacR11, EacBlock(0, 15, 0).data())[3][0][0], 0);
}

TEST(Etc2DecoderTest, EacR11Signed) {
  const std::int16_t expected[8] = {-26393, -26906, -27418, -27931, -25112, -24600, -24087, -23575};
  const auto p = DecodeEac(EtcFormat::kEacR11Signed, EacBlock(0x9c, 1, 15).data());
  for (int x = 0; x < 4; ++x) {
    for (int y = 0; y < 4; ++y) {
      EXPECT_EQ(static_cast<std::int16_t>(p[y][x][0]), expected[(x * 4 + y) % 8]) << x << "," << y;
    }
  }
}

TEST(Etc2DecoderTest, EacSignedBaseMinus128IsMinus127) {
  const std::uint8_t sevens[6] = {0xff, 0xff, 0xff, 0xff, 0xff, 0xff};
  const auto p = DecodeEac(EtcFormat::kEacR11Signed, EacBlock(0x80, 0, 13, sevens).data());
  for (int y = 0; y < 4; ++y) {
    for (int x = 0; x < 4; ++x) EXPECT_EQ(static_cast<std::int16_t>(p[y][x][0]), -32255);
  }
  const std::uint8_t threes[6] = {0x6d, 0xb6, 0xdb, 0x6d, 0xb6, 0xdb};
  const auto q = DecodeEac(EtcFormat::kEacR11Signed, EacBlock(0x80, 0, 13, threes).data());
  EXPECT_EQ(static_cast<std::int16_t>(q[2][1][0]), -32767);
}

TEST(Etc2DecoderTest, EacRg11UsesTwoBlocks) {
  std::array<std::uint8_t, 16> block{};
  const auto red = EacBlock(100, 2, 0);
  const auto green = EacBlock(100, 0, 0);
  std::copy(red.begin(), red.end(), block.begin());
  std::copy(green.begin(), green.end(), block.begin() + 8);
  const auto rg = DecodeEac(EtcFormat::kEacRg11, block.data());
  const auto r = DecodeEac(EtcFormat::kEacR11, red.data());
  const auto g = DecodeEac(EtcFormat::kEacR11, green.data());
  for (int y = 0; y < 4; ++y) {
    for (int x = 0; x < 4; ++x) {
      EXPECT_EQ(rg[y][x][0], r[y][x][0]);
      EXPECT_EQ(rg[y][x][1], g[y][x][0]);
    }
  }
  const auto signed_rg = DecodeEac(EtcFormat::kEacRg11Signed, block.data());
  const auto signed_r = DecodeEac(EtcFormat::kEacR11Signed, red.data());
  EXPECT_EQ(signed_rg[1][2][0], signed_r[1][2][0]);
}

TEST(Etc2DecoderTest, ElevenBitExpansionIsFaithful) {
  double worst_unsigned = 0;
  for (int v = 0; v <= 2047; ++v) {
    const int expanded = (v << 5) | (v >> 6);
    worst_unsigned = std::max(worst_unsigned, std::abs(expanded / 65535.0 - v / 2047.0));
  }
  double worst_signed = 0;
  for (int v = 0; v <= 1023; ++v) {
    const int expanded = (v << 5) | (v >> 5);
    worst_signed = std::max(worst_signed, std::abs(expanded / 32767.0 - v / 1023.0));
  }
  EXPECT_LT(worst_unsigned, 1.0 / 65535);
  EXPECT_LT(worst_signed, 1.0 / 32767);
}

enum class Mode { kIndividual, kDifferential, kT, kH, kPlanar };

Mode Classify(const std::uint8_t* block, bool punchthrough) {
  const std::uint64_t w = etc2ref_word(block);
  if (!punchthrough && etc2ref_field(w, 33, 1) == 0) return Mode::kIndividual;
  const int r = etc2ref_field(w, 63, 5) + etc2ref_delta(etc2ref_field(w, 58, 3));
  const int g = etc2ref_field(w, 55, 5) + etc2ref_delta(etc2ref_field(w, 50, 3));
  const int b = etc2ref_field(w, 47, 5) + etc2ref_delta(etc2ref_field(w, 42, 3));
  if (r < 0 || r > 31) return Mode::kT;
  if (g < 0 || g > 31) return Mode::kH;
  if (b < 0 || b > 31) return Mode::kPlanar;
  return Mode::kDifferential;
}

std::vector<std::uint8_t> ReferenceImage(EtcFormat format, const std::uint8_t* source, std::uint32_t width,
                                         std::uint32_t height) {
  const std::size_t texel = vk::EtcDecodedTexelBytes(format);
  const std::size_t block_bytes = vk::EtcBlockBytes(format);
  const std::uint32_t blocks_wide = (width + 3) / 4;
  std::vector<std::uint8_t> out(static_cast<std::size_t>(width) * height * texel);
  for (std::uint32_t by = 0; by < (height + 3) / 4; ++by) {
    for (std::uint32_t bx = 0; bx < blocks_wide; ++bx) {
      const std::uint8_t* block = source + (static_cast<std::size_t>(by) * blocks_wide + bx) * block_bytes;
      std::uint8_t rgba[4][4][4] = {};
      std::uint8_t alpha[4][4] = {};
      int eac[2][4][4] = {};
      switch (format) {
        case EtcFormat::kEtc2Rgb8: etc2ref_rgb(block, 0, rgba); break;
        case EtcFormat::kEtc2Rgb8A1: etc2ref_rgb(block, 1, rgba); break;
        case EtcFormat::kEtc2Rgba8:
          etc2ref_alpha(block, alpha);
          etc2ref_rgb(block + 8, 0, rgba);
          break;
        case EtcFormat::kEacR11: etc2ref_eac(block, 0, eac[0]); break;
        case EtcFormat::kEacR11Signed: etc2ref_eac(block, 1, eac[0]); break;
        case EtcFormat::kEacRg11:
          etc2ref_eac(block, 0, eac[0]);
          etc2ref_eac(block + 8, 0, eac[1]);
          break;
        case EtcFormat::kEacRg11Signed:
          etc2ref_eac(block, 1, eac[0]);
          etc2ref_eac(block + 8, 1, eac[1]);
          break;
      }
      const bool is_signed = format == EtcFormat::kEacR11Signed || format == EtcFormat::kEacRg11Signed;
      for (int y = 0; y < 4 && by * 4 + y < height; ++y) {
        for (int x = 0; x < 4 && bx * 4 + x < width; ++x) {
          std::uint8_t* p = out.data() + ((static_cast<std::size_t>(by) * 4 + y) * width + bx * 4 + x) * texel;
          if (texel == 4 && format <= EtcFormat::kEtc2Rgba8) {
            std::memcpy(p, rgba[y][x], 4);
            if (format == EtcFormat::kEtc2Rgba8) p[3] = alpha[y][x];
            continue;
          }
          for (std::size_t c = 0; c < texel / 2; ++c) {
            const int v = eac[c][y][x];
            int value;
            if (is_signed) {
              const int m = v < 0 ? -v : v;
              const int e = (m << 5) | (m >> 5);
              value = v < 0 ? -e : e;
            } else {
              value = (v << 5) | (v >> 6);
            }
            p[c * 2] = static_cast<std::uint8_t>(value & 0xff);
            p[c * 2 + 1] = static_cast<std::uint8_t>((value >> 8) & 0xff);
          }
        }
      }
    }
  }
  return out;
}

constexpr EtcFormat kAllFormats[] = {EtcFormat::kEtc2Rgb8,       EtcFormat::kEtc2Rgb8A1, EtcFormat::kEtc2Rgba8,
                                     EtcFormat::kEacR11,         EtcFormat::kEacR11Signed, EtcFormat::kEacRg11,
                                     EtcFormat::kEacRg11Signed};

const char* FormatName(EtcFormat format) {
  switch (format) {
    case EtcFormat::kEtc2Rgb8: return "ETC2 RGB8";
    case EtcFormat::kEtc2Rgb8A1: return "ETC2 RGB8A1";
    case EtcFormat::kEtc2Rgba8: return "ETC2 RGBA8";
    case EtcFormat::kEacR11: return "EAC R11";
    case EtcFormat::kEacR11Signed: return "EAC R11 signed";
    case EtcFormat::kEacRg11: return "EAC RG11";
    case EtcFormat::kEacRg11Signed: return "EAC RG11 signed";
  }
  return "?";
}

std::vector<std::uint8_t> RandomBytes(std::size_t size, std::uint32_t seed) {
  std::mt19937 random(seed);
  std::vector<std::uint8_t> bytes(size);
  for (auto& byte : bytes) byte = static_cast<std::uint8_t>(random());
  return bytes;
}

TEST(Etc2DecoderTest, MatchesTheReferenceDecoderOnRandomBlocks) {
  for (EtcFormat format : kAllFormats) {
    SCOPED_TRACE(FormatName(format));
    std::size_t modes[5] = {};
    std::size_t mismatched_images = 0;
    for (std::uint32_t round = 0; round < 33; ++round) {
      const std::uint32_t width = round == 32 ? 37 : 256;
      const std::uint32_t height = round == 32 ? 29 : 256;
      const std::size_t blocks = ((width + 3) / 4) * ((height + 3) / 4);
      const auto source = RandomBytes(blocks * vk::EtcBlockBytes(format), 1000 + round * 7 + static_cast<int>(format));
      std::vector<std::uint8_t> decoded(static_cast<std::size_t>(width) * height * vk::EtcDecodedTexelBytes(format));
      ASSERT_TRUE(vk::DecodeEtcImage(format, source.data(), source.size(), width, height, decoded.data(),
                                     decoded.size()));
      if (decoded != ReferenceImage(format, source.data(), width, height)) ++mismatched_images;
      if (format <= EtcFormat::kEtc2Rgba8) {
        const std::size_t color = format == EtcFormat::kEtc2Rgba8 ? 8 : 0;
        for (std::size_t i = 0; i < blocks; ++i) {
          ++modes[static_cast<int>(
              Classify(source.data() + i * vk::EtcBlockBytes(format) + color, format == EtcFormat::kEtc2Rgb8A1))];
        }
      }
    }
    EXPECT_EQ(mismatched_images, 0u);
    if (format <= EtcFormat::kEtc2Rgba8) {
      std::printf("[ ref  ] %-15s blocks by mode: individual %zu, differential %zu, T %zu, H %zu, planar %zu\n",
                  FormatName(format), modes[0], modes[1], modes[2], modes[3], modes[4]);
      if (format != EtcFormat::kEtc2Rgb8A1) EXPECT_GT(modes[0], 0u);
      for (int m = 1; m < 5; ++m) EXPECT_GT(modes[m], 0u) << m;
    }
  }
}

TEST(Etc2DecoderTest, HandEncodedBlocksAgreeWithTheReference) {
  for (const Block& block : {kIndividual, kDifferential, kTMode, kHMode, kPlanar}) {
    for (bool punchthrough : {false, true}) {
      for (const Block& variant : {block, WithoutBit33(block)}) {
        const EtcFormat format = punchthrough ? EtcFormat::kEtc2Rgb8A1 : EtcFormat::kEtc2Rgb8;
        std::vector<std::uint8_t> decoded(64);
        ASSERT_TRUE(vk::DecodeEtcImage(format, variant.data(), 8, 4, 4, decoded.data(), decoded.size()));
        EXPECT_EQ(decoded, ReferenceImage(format, variant.data(), 4, 4));
      }
    }
  }
}

std::vector<std::uint8_t> BlocksOfMode(Mode mode, bool punchthrough, bool opaque, std::size_t count,
                                       std::uint32_t seed) {
  std::mt19937 random(seed);
  std::vector<std::uint8_t> blocks;
  blocks.reserve(count * 8);
  while (blocks.size() < count * 8) {
    Block block;
    for (auto& byte : block) byte = static_cast<std::uint8_t>(random());
    if (punchthrough) block[3] = static_cast<std::uint8_t>(opaque ? (block[3] | 2) : (block[3] & ~2));
    if (Classify(block.data(), punchthrough) != mode) continue;
    blocks.insert(blocks.end(), block.begin(), block.end());
  }
  return blocks;
}

const char* ModeName(Mode mode) {
  switch (mode) {
    case Mode::kIndividual: return "individual";
    case Mode::kDifferential: return "differential";
    case Mode::kT: return "T";
    case Mode::kH: return "H";
    case Mode::kPlanar: return "planar";
  }
  return "?";
}

constexpr Mode kAllModes[] = {Mode::kIndividual, Mode::kDifferential, Mode::kT, Mode::kH, Mode::kPlanar};

TEST(Etc2DecoderTest, EveryBlockModeMatchesTheReferenceOnBothPaths) {
  struct Case {
    EtcFormat format;
    bool opaque;
  };
  const Case cases[] = {{EtcFormat::kEtc2Rgb8, true},
                        {EtcFormat::kEtc2Rgb8A1, true},
                        {EtcFormat::kEtc2Rgb8A1, false},
                        {EtcFormat::kEtc2Rgba8, true}};
  constexpr std::uint32_t kSide = 128;
  constexpr std::size_t kBlocks = (kSide / 4) * (kSide / 4);
  std::uint32_t seed = 4000;
  for (const Case& item : cases) {
    const bool punchthrough = item.format == EtcFormat::kEtc2Rgb8A1;
    for (Mode mode : kAllModes) {
      if (punchthrough && mode == Mode::kIndividual) continue;
      SCOPED_TRACE(::testing::Message() << FormatName(item.format) << (item.opaque ? "" : " transparent") << " "
                                        << ModeName(mode));
      for (int round = 0; round < 4; ++round) {
        const auto color = BlocksOfMode(mode, punchthrough, item.opaque, kBlocks, ++seed);
        std::vector<std::uint8_t> source;
        if (item.format == EtcFormat::kEtc2Rgba8) {
          const auto alpha = RandomBytes(kBlocks * 8, seed * 3);
          for (std::size_t block = 0; block < kBlocks; ++block) {
            source.insert(source.end(), alpha.begin() + block * 8, alpha.begin() + block * 8 + 8);
            source.insert(source.end(), color.begin() + block * 8, color.begin() + block * 8 + 8);
          }
        } else {
          source = color;
        }
        const std::size_t bytes = static_cast<std::size_t>(kSide) * kSide * 4;
        std::vector<std::uint8_t> fast(bytes);
        std::vector<std::uint8_t> portable(bytes);
        ASSERT_TRUE(vk::DecodeEtcImage(item.format, source.data(), source.size(), kSide, kSide, fast.data(), bytes));
        ASSERT_TRUE(vk::DecodeEtcImageBlockRowsPortable(item.format, source.data(), source.size(), kSide, kSide, 0,
                                                        kSide / 4, portable.data(), bytes));
        const auto reference = ReferenceImage(item.format, source.data(), kSide, kSide);
        EXPECT_EQ(fast, reference);
        EXPECT_EQ(portable, reference);
      }
    }
  }
}

TEST(Etc2DecoderTest, BothPathsMatchTheReferenceAtEverySmallSize) {
  for (EtcFormat format : kAllFormats) {
    const std::size_t texel = vk::EtcDecodedTexelBytes(format);
    for (std::uint32_t width = 1; width <= 13; ++width) {
      for (std::uint32_t height = 1; height <= 13; ++height) {
        SCOPED_TRACE(::testing::Message() << FormatName(format) << " " << width << "x" << height);
        const std::size_t blocks = ((width + 3) / 4) * ((height + 3) / 4);
        const auto source = RandomBytes(blocks * vk::EtcBlockBytes(format),
                                        9000 + width * 131 + height * 17 + static_cast<int>(format));
        const std::size_t bytes = static_cast<std::size_t>(width) * height * texel;
        std::vector<std::uint8_t> fast(bytes + 66, 0x5a);
        std::vector<std::uint8_t> portable(bytes);
        ASSERT_TRUE(vk::DecodeEtcImage(format, source.data(), source.size(), width, height, fast.data() + 1, bytes));
        ASSERT_TRUE(vk::DecodeEtcImageBlockRowsPortable(format, source.data(), source.size(), width, height, 0,
                                                        (height + 3) / 4, portable.data(), bytes));
        const auto reference = ReferenceImage(format, source.data(), width, height);
        EXPECT_EQ(portable, reference);
        EXPECT_EQ(std::vector<std::uint8_t>(fast.begin() + 1, fast.begin() + 1 + bytes), reference);
        EXPECT_EQ(fast.front(), 0x5a);
        EXPECT_TRUE(std::all_of(fast.begin() + 1 + bytes, fast.end(), [](std::uint8_t value) { return value == 0x5a; }));
      }
    }
  }
}

TEST(Etc2DecoderTest, ABandWritesOnlyItsOwnRows) {
  constexpr std::uint32_t kWidth = 22;
  constexpr std::uint32_t kHeight = 19;
  for (EtcFormat format : kAllFormats) {
    SCOPED_TRACE(FormatName(format));
    const std::size_t texel = vk::EtcDecodedTexelBytes(format);
    const std::size_t blocks = ((kWidth + 3) / 4) * ((kHeight + 3) / 4);
    const auto source = RandomBytes(blocks * vk::EtcBlockBytes(format), 700 + static_cast<int>(format));
    const auto reference = ReferenceImage(format, source.data(), kWidth, kHeight);
    for (std::uint32_t first = 0; first < 5; ++first) {
      for (std::uint32_t count = 1; first + count <= 5; ++count) {
        std::vector<std::uint8_t> output(reference.size(), 0x5a);
        ASSERT_TRUE(vk::DecodeEtcImageBlockRows(format, source.data(), source.size(), kWidth, kHeight, first, count,
                                                output.data(), output.size()));
        const std::size_t row_bytes = kWidth * texel;
        const std::size_t begin = std::min<std::size_t>(first * 4, kHeight) * row_bytes;
        const std::size_t end = std::min<std::size_t>((first + count) * 4, kHeight) * row_bytes;
        std::vector<std::uint8_t> expected(reference.size(), 0x5a);
        std::copy(reference.begin() + begin, reference.begin() + end, expected.begin() + begin);
        EXPECT_EQ(output, expected) << first << "+" << count;
      }
    }
    std::vector<std::uint8_t> output(reference.size());
    EXPECT_FALSE(vk::DecodeEtcImageBlockRows(format, source.data(), source.size(), kWidth, kHeight, 4, 2, output.data(),
                                             output.size()));
  }
}

std::size_t ProcessThreadCount() {
  const HANDLE snapshot = CreateToolhelp32Snapshot(TH32CS_SNAPTHREAD, 0);
  if (snapshot == INVALID_HANDLE_VALUE) return 0;
  std::size_t count = 0;
  THREADENTRY32 entry{};
  entry.dwSize = sizeof(entry);
  for (BOOL ok = Thread32First(snapshot, &entry); ok; ok = Thread32Next(snapshot, &entry)) {
    if (entry.th32OwnerProcessID == GetCurrentProcessId()) ++count;
  }
  CloseHandle(snapshot);
  return count;
}

struct ImageFixture {
  explicit ImageFixture(EtcFormat format, std::uint32_t width = 257, std::uint32_t height = 129, unsigned seed = 191)
      : source(((width + 3) / 4) * ((height + 3) / 4) * vk::EtcBlockBytes(format)),
        expected(static_cast<std::size_t>(width) * height * vk::EtcDecodedTexelBytes(format)),
        output(expected.size() + 2, 0xa5) {
    std::uint32_t value = seed;
    for (auto& byte : source) {
      value ^= value << 13;
      value ^= value >> 17;
      value ^= value << 5;
      byte = static_cast<std::uint8_t>(value);
    }
    job = {format, source.data(), source.size(), width, height, output.data() + 1, expected.size(), false};
    EXPECT_TRUE(
        vk::DecodeEtcImage(format, source.data(), source.size(), width, height, expected.data(), expected.size()));
  }

  void Check() const {
    EXPECT_TRUE(job.ok);
    EXPECT_EQ(output.front(), 0xa5);
    EXPECT_EQ(output.back(), 0xa5);
    EXPECT_EQ(std::vector<std::uint8_t>(output.begin() + 1, output.end() - 1), expected);
  }

  std::vector<std::uint8_t> source;
  std::vector<std::uint8_t> expected;
  std::vector<std::uint8_t> output;
  vk::EtcDecodeJob job;
};

constexpr std::uint32_t kLargeWidth = 1461;
constexpr std::uint32_t kLargeHeight = 1457;
static_assert(((kLargeWidth + 3) / 4) * ((kLargeHeight + 3) / 4) >= vk::kEtcParallelMinimumBlocks,
              "the large test image has to be decoded by several threads");

TEST(EtcDecoderTest, ParallelBatchesMatchSerialForEveryFormat) {
  for (EtcFormat format : kAllFormats) {
    for (unsigned workers : {0U, 1U, 2U, 8U}) {
      SCOPED_TRACE(::testing::Message() << FormatName(format) << " workers=" << workers);
      ImageFixture image(format);
      vk::DecodeEtcJobs(&image.job, 1, workers);
      image.Check();
    }
    for (unsigned workers : {1U, 2U, 3U, 8U}) {
      SCOPED_TRACE(::testing::Message() << FormatName(format) << " large, workers=" << workers);
      ImageFixture image(format, kLargeWidth, kLargeHeight, 77 + workers);
      vk::DecodeEtcJobs(&image.job, 1, workers);
      image.Check();
    }
  }
}

TEST(EtcDecoderTest, StreamedImagesMatchTheSerialDecoderAcrossTheParallelThreshold) {
  for (const auto height : {508u, 512u, 517u}) {
    ImageFixture image(EtcFormat::kEtc2Rgba8, 1024, height);
    vk::DecodeEtcJobs(&image.job, 1, vk::DecodeWorkerCount());
    image.Check();
  }
}

TEST(EtcDecoderTest, SeveralSmallImagesTogetherAreSharedBetweenThreads) {
  std::vector<std::unique_ptr<ImageFixture>> images;
  std::vector<vk::EtcDecodeJob> jobs;
  std::uint64_t blocks = 0;
  for (unsigned index = 0; blocks < vk::kEtcParallelMinimumBlocks * 2; ++index) {
    const std::uint32_t width = 253 + index * 4;
    const std::uint32_t height = 131 + index;
    images.push_back(std::make_unique<ImageFixture>(kAllFormats[index % 7], width, height, 300 + index));
    jobs.push_back(images.back()->job);
    blocks += static_cast<std::uint64_t>((width + 3) / 4) * ((height + 3) / 4);
  }
  vk::DecodeEtcJobs(jobs.data(), jobs.size(), vk::DecodeWorkerCount());
  for (std::size_t index = 0; index < images.size(); ++index) {
    images[index]->job = jobs[index];
    images[index]->Check();
  }
}

TEST(EtcDecoderTest, ReusesThreadsAcrossBatches) {
  ImageFixture image(EtcFormat::kEtc2Rgba8, kLargeWidth, kLargeHeight);
  vk::DecodeEtcJobs(&image.job, 1, 8);
  const std::size_t threads = ProcessThreadCount();
  for (int repeat = 0; repeat < 12; ++repeat) {
    vk::DecodeEtcJobs(&image.job, 1, 8);
    image.Check();
  }
  EXPECT_EQ(ProcessThreadCount(), threads);
}

TEST(EtcDecoderTest, ConcurrentCallersKeepTheirResultsIndependent) {
  std::array<std::thread, 4> callers;
  for (unsigned index = 0; index < callers.size(); ++index) {
    callers[index] = std::thread([index] {
      ImageFixture image(EtcFormat::kEtc2Rgba8, kLargeWidth, kLargeHeight, index + 1);
      for (int repeat = 0; repeat < 12; ++repeat) {
        vk::DecodeEtcJobs(&image.job, 1, 8);
        image.Check();
      }
    });
  }
  for (auto& caller : callers) caller.join();
}

TEST(EtcDecoderTest, InvalidJobsDoNotPreventValidJobsFromCompleting) {
  ImageFixture image(EtcFormat::kEtc2Rgba8);
  auto truncated = image.job;
  --truncated.source_bytes;
  auto short_output = image.job;
  --short_output.destination_bytes;
  std::array<vk::EtcDecodeJob, 4> jobs{{{}, truncated, image.job, short_output}};
  vk::DecodeEtcJobs(jobs.data(), jobs.size(), 8);
  EXPECT_FALSE(jobs[0].ok);
  EXPECT_FALSE(jobs[1].ok);
  EXPECT_FALSE(jobs[3].ok);
  image.job = jobs[2];
  image.Check();
  vk::DecodeEtcJobs(nullptr, 1, 8);
  vk::DecodeEtcJobs(jobs.data(), 0, 8);
}

TEST(EtcDecoderTest, SmallBatchesDoNotCreateThreads) {
  const std::size_t threads = ProcessThreadCount();
  ImageFixture image(EtcFormat::kEtc2Rgb8, 37, 33);
  vk::DecodeEtcJobs(&image.job, 1, 8);
  image.Check();
  EXPECT_LE(ProcessThreadCount(), threads);
}

TEST(EtcDecoderTest, MixedMipSizesKeepEveryPixelAcrossSerialBatches) {
  for (unsigned workers : {0u, 1u, 4u}) {
    ImageFixture single(EtcFormat::kEtc2Rgb8A1, 1, 1);
    ImageFixture odd(EtcFormat::kEacRg11Signed, 13, 7);
    ImageFixture many_rows(EtcFormat::kEtc2Rgba8, 513, 515);
    auto invalid = single.job;
    invalid.source_bytes = 0;
    invalid.ok = true;
    vk::EtcDecodeJob jobs[] = {single.job, invalid, odd.job, many_rows.job};
    vk::DecodeEtcJobs(jobs, 4, workers);
    EXPECT_FALSE(jobs[1].ok);
    single.job = jobs[0];
    odd.job = jobs[2];
    many_rows.job = jobs[3];
    single.Check();
    odd.Check();
    many_rows.Check();
  }
}

TEST(Etc2FormatTest, EveryEtc2AndEacFormatMapsToAHostFormat) {
  const std::pair<VkFormat, VkFormat> expected[] = {
      {VK_FORMAT_ETC2_R8G8B8_UNORM_BLOCK, VK_FORMAT_R8G8B8A8_UNORM},
      {VK_FORMAT_ETC2_R8G8B8_SRGB_BLOCK, VK_FORMAT_R8G8B8A8_SRGB},
      {VK_FORMAT_ETC2_R8G8B8A1_UNORM_BLOCK, VK_FORMAT_R8G8B8A8_UNORM},
      {VK_FORMAT_ETC2_R8G8B8A1_SRGB_BLOCK, VK_FORMAT_R8G8B8A8_SRGB},
      {VK_FORMAT_ETC2_R8G8B8A8_UNORM_BLOCK, VK_FORMAT_R8G8B8A8_UNORM},
      {VK_FORMAT_ETC2_R8G8B8A8_SRGB_BLOCK, VK_FORMAT_R8G8B8A8_SRGB},
      {VK_FORMAT_EAC_R11_UNORM_BLOCK, VK_FORMAT_R16_UNORM},
      {VK_FORMAT_EAC_R11_SNORM_BLOCK, VK_FORMAT_R16_SNORM},
      {VK_FORMAT_EAC_R11G11_UNORM_BLOCK, VK_FORMAT_R16G16_UNORM},
      {VK_FORMAT_EAC_R11G11_SNORM_BLOCK, VK_FORMAT_R16G16_SNORM},
  };
  for (const auto& [guest, host] : expected) {
    vk::Etc2EmulatedFormat mapped;
    ASSERT_TRUE(vk::LookupEmulatedEtc2Format(guest, &mapped)) << guest;
    EXPECT_EQ(mapped.host_format, host) << guest;
  }
  for (VkFormat other : {VK_FORMAT_R8G8B8A8_UNORM, VK_FORMAT_BC1_RGB_UNORM_BLOCK, VK_FORMAT_ASTC_4x4_UNORM_BLOCK,
                         VK_FORMAT_UNDEFINED}) {
    EXPECT_FALSE(vk::LookupEmulatedEtc2Format(other, nullptr)) << other;
  }
}

TEST(Etc2FormatTest, FeaturesAreTheCompressedTextureSubset) {
  const VkFormatFeatureFlags all = 0x7fffffffu;
  EXPECT_EQ(vk::EmulatedEtc2FormatFeatures(all),
            static_cast<VkFormatFeatureFlags>(VK_FORMAT_FEATURE_SAMPLED_IMAGE_BIT |
                                              VK_FORMAT_FEATURE_SAMPLED_IMAGE_FILTER_LINEAR_BIT |
                                              VK_FORMAT_FEATURE_BLIT_SRC_BIT | VK_FORMAT_FEATURE_TRANSFER_SRC_BIT |
                                              VK_FORMAT_FEATURE_TRANSFER_DST_BIT));
  EXPECT_EQ(vk::EmulatedEtc2FormatFeatures(VK_FORMAT_FEATURE_SAMPLED_IMAGE_BIT | VK_FORMAT_FEATURE_STORAGE_IMAGE_BIT),
            static_cast<VkFormatFeatureFlags>(VK_FORMAT_FEATURE_SAMPLED_IMAGE_BIT));
}

TEST(Etc2FormatTest, UploadByteCounts) {
  VkDeviceSize compressed = 0;
  VkDeviceSize decoded = 0;
  ASSERT_TRUE(vk::Etc2UploadByteCounts(EtcFormat::kEtc2Rgb8, {37, 29, 1}, 2, &compressed, &decoded));
  EXPECT_EQ(compressed, 10u * 8u * 8u * 2u);
  EXPECT_EQ(decoded, 37u * 29u * 4u * 2u);
  ASSERT_TRUE(vk::Etc2UploadByteCounts(EtcFormat::kEacR11, {4, 4, 1}, 1, &compressed, &decoded));
  EXPECT_EQ(compressed, 8u);
  EXPECT_EQ(decoded, 32u);
  EXPECT_FALSE(vk::Etc2UploadByteCounts(EtcFormat::kEtc2Rgb8, {4, 4, 2}, 1, &compressed, &decoded));
  EXPECT_FALSE(vk::Etc2UploadByteCounts(EtcFormat::kEtc2Rgb8, {0, 4, 1}, 1, &compressed, &decoded));
}

TEST(Etc2FormatTest, EnvironmentValues) {
  EXPECT_TRUE(vk::Etc2SupportAdvertised(nullptr));
  EXPECT_TRUE(vk::Etc2SupportAdvertised("1"));
  EXPECT_FALSE(vk::Etc2SupportAdvertised("0"));
  EXPECT_FALSE(vk::Etc2EmulationDisabled(nullptr));
  EXPECT_FALSE(vk::Etc2EmulationDisabled(""));
  EXPECT_FALSE(vk::Etc2EmulationDisabled("0"));
  EXPECT_TRUE(vk::Etc2EmulationDisabled("1"));
  EXPECT_EQ(vk::SmallTextureUpscale(nullptr), 1u);
  EXPECT_EQ(vk::SmallTextureUpscale("x"), 1u);
  EXPECT_EQ(vk::SmallTextureUpscale("0"), 1u);
  EXPECT_EQ(vk::SmallTextureUpscale("4"), 4u);
  EXPECT_EQ(vk::SmallTextureUpscale("99"), 8u);
}

std::string TempDirectory(const char* name) {
  wchar_t base[MAX_PATH];
  GetTempPathW(MAX_PATH, base);
  const std::filesystem::path path = std::filesystem::path(base) /
                                     (std::string("elixir-etc2-") + name + "-" + std::to_string(GetCurrentProcessId()));
  std::error_code error;
  std::filesystem::remove_all(path, error);
  std::filesystem::create_directories(path, error);
  return path.u8string();
}

vk::RgbaImage Pattern(std::uint32_t width, std::uint32_t height) {
  vk::RgbaImage image;
  image.width = width;
  image.height = height;
  for (std::uint32_t y = 0; y < height; ++y) {
    for (std::uint32_t x = 0; x < width; ++x) {
      image.pixels.insert(image.pixels.end(), {static_cast<std::uint8_t>(x * 13), static_cast<std::uint8_t>(y * 7),
                                               static_cast<std::uint8_t>(x ^ y), static_cast<std::uint8_t>(x * y)});
    }
  }
  return image;
}

TEST(TextureOverrideTest, PngRoundTripThroughWic) {
  const std::string dir = TempDirectory("png");
  const vk::RgbaImage image = Pattern(19, 11);
  const std::string path = dir + "/round-trip.png";
  ASSERT_TRUE(vk::WritePngRgba(path, image));
  vk::RgbaImage read;
  ASSERT_TRUE(vk::ReadPngRgba(path, &read));
  EXPECT_EQ(read.width, image.width);
  EXPECT_EQ(read.height, image.height);
  EXPECT_EQ(read.pixels, image.pixels);
  EXPECT_FALSE(vk::ReadPngRgba(dir + "/missing.png", &read));
  std::error_code error;
  std::filesystem::remove_all(std::filesystem::u8path(dir), error);
}

TEST(TextureOverrideTest, LookupLoadsAndDumpWritesByHash) {
  const std::string overrides = TempDirectory("override");
  const std::string dumps = TempDirectory("dump");
  const std::uint8_t compressed[8] = {1, 2, 3, 4, 5, 6, 7, 8};
  const std::uint64_t hash = vk::HashBytes(compressed, sizeof(compressed));
  EXPECT_EQ(vk::HashName(0x0123456789abcdefULL), "0123456789abcdef");
  ASSERT_TRUE(vk::WritePngRgba(overrides + "/" + vk::HashName(hash) + ".png", Pattern(8, 8)));
  vk::TextureOverrides textures(overrides, dumps);
  EXPECT_TRUE(textures.enabled());
  const auto loaded = textures.Lookup(hash);
  ASSERT_NE(loaded, nullptr);
  EXPECT_EQ(loaded->pixels, Pattern(8, 8).pixels);
  EXPECT_EQ(textures.Lookup(hash + 1), nullptr);
  const vk::RgbaImage decoded = Pattern(4, 4);
  textures.Dump(hash, 4, 4, decoded.pixels.data());
  vk::RgbaImage dumped;
  ASSERT_TRUE(vk::ReadPngRgba(dumps + "/" + vk::HashName(hash) + "_4x4.png", &dumped));
  EXPECT_EQ(dumped.pixels, decoded.pixels);
  EXPECT_FALSE(vk::TextureOverrides(dumps + "/empty-does-not-exist", "").enabled());
  std::error_code error;
  std::filesystem::remove_all(std::filesystem::u8path(overrides), error);
  std::filesystem::remove_all(std::filesystem::u8path(dumps), error);
}

TEST(TextureOverrideTest, ResampleReplicatesAndAverages) {
  const vk::RgbaImage source = Pattern(2, 2);
  std::vector<std::uint8_t> doubled(4 * 4 * 4);
  vk::ResampleRgba(source, 4, 4, doubled.data());
  for (int y = 0; y < 4; ++y) {
    for (int x = 0; x < 4; ++x) {
      EXPECT_EQ(0, std::memcmp(doubled.data() + (y * 4 + x) * 4, source.pixels.data() + ((y / 2) * 2 + x / 2) * 4, 4));
    }
  }
  std::vector<std::uint8_t> one(4);
  vk::ResampleRgba(source, 1, 1, one.data());
  for (int c = 0; c < 4; ++c) {
    int sum = 0;
    for (int i = 0; i < 4; ++i) sum += source.pixels[i * 4 + c];
    EXPECT_EQ(one[c], (sum + 2) / 4) << c;
  }
}

TEST(Etc2DecoderBenchmark, ThroughputByBlockMode) {
  constexpr std::uint32_t kSide = 1024;
  constexpr std::size_t kBlocks = (kSide / 4) * (kSide / 4);
  const std::size_t bytes = static_cast<std::size_t>(kSide) * kSide * 4;
  std::vector<std::uint8_t> output(bytes);
  const auto best_of = [&](const std::vector<std::uint8_t>& source, bool portable) {
    double best = 1e30;
    for (int round = 0; round < 7; ++round) {
      const auto start = std::chrono::steady_clock::now();
      const bool ok = portable ? vk::DecodeEtcImageBlockRowsPortable(EtcFormat::kEtc2Rgb8, source.data(), source.size(),
                                                                     kSide, kSide, 0, kSide / 4, output.data(), bytes)
                               : vk::DecodeEtcImage(EtcFormat::kEtc2Rgb8, source.data(), source.size(), kSide, kSide,
                                                    output.data(), bytes);
      const double seconds = std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count();
      EXPECT_TRUE(ok);
      best = std::min(best, seconds);
    }
    return static_cast<double>(kSide) * kSide / 1e6 / best;
  };
  std::printf("[ perf ] one thread, ETC2 RGB8, %ux%u, the fast path is %s\n", kSide, kSide,
              vk::EtcDecoderIsVectorized() ? "on" : "off");
  for (Mode mode : kAllModes) {
    const auto source = BlocksOfMode(mode, false, true, kBlocks, 31 + static_cast<int>(mode));
    std::printf("[ perf ] %-13s blocks: %7.1f Mtexel/s, the portable decoder %6.1f\n", ModeName(mode),
                best_of(source, false), best_of(source, true));
  }
  for (std::uint32_t side : {64u, 256u, 1024u, 4096u}) {
    const std::size_t blocks = (side / 4) * (side / 4);
    const auto source = BlocksOfMode(Mode::kDifferential, false, true, blocks, 77);
    std::vector<std::uint8_t> image(static_cast<std::size_t>(side) * side * 4);
    const int repeats = std::max(1, static_cast<int>((16u << 20) / (side * side)));
    double best = 1e30;
    for (int round = 0; round < 5; ++round) {
      const auto start = std::chrono::steady_clock::now();
      for (int repeat = 0; repeat < repeats; ++repeat) {
        EXPECT_TRUE(vk::DecodeEtcImage(EtcFormat::kEtc2Rgb8, source.data(), source.size(), side, side, image.data(),
                                       image.size()));
      }
      best = std::min(best, std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count());
    }
    std::printf("[ perf ] differential blocks at %4ux%-4u: %7.1f Mtexel/s\n", side, side,
                static_cast<double>(side) * side * repeats / 1e6 / best);
  }
}

TEST(Etc2DecoderBenchmark, TimeByImageSizeAndThreads) {
  std::printf("[ perf ] ETC2 RGB8, differential blocks, microseconds for one image (best of 15)\n");
  std::printf("[ perf ] %-11s %9s %9s %9s %9s %9s\n", "size", "1 thread", "2", "3", "4", "8");
  for (std::uint32_t side : {128u, 256u, 512u, 1024u, 2048u, 4096u}) {
    const std::size_t blocks = (side / 4) * (side / 4);
    const auto source = BlocksOfMode(Mode::kDifferential, false, true, blocks, 99);
    std::vector<std::uint8_t> image(static_cast<std::size_t>(side) * side * 4);
    double micros[5] = {};
    const unsigned counts[5] = {1, 2, 3, 4, 8};
    for (int column = 0; column < 5; ++column) {
      double best = 1e30;
      for (int round = 0; round < 15; ++round) {
        vk::EtcDecodeJob job{EtcFormat::kEtc2Rgb8, source.data(), source.size(), side, side, image.data(), image.size(),
                             false};
        const auto start = std::chrono::steady_clock::now();
        vk::DecodeEtcJobs(&job, 1, counts[column]);
        best = std::min(best, std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count());
        EXPECT_TRUE(job.ok);
      }
      micros[column] = best * 1e6;
    }
    std::printf("[ perf ] %4ux%-6u %9.0f %9.0f %9.0f %9.0f %9.0f\n", side, side, micros[0], micros[1], micros[2],
                micros[3], micros[4]);
  }
}

TEST(Etc2DecoderBenchmark, DecodeThroughput) {
  constexpr std::uint32_t kSize = 2048;
  const unsigned workers = vk::DecodeWorkerCount();
  std::printf("[ perf ] %u hardware threads, emulation decodes with %u\n", std::thread::hardware_concurrency(),
              workers);
  for (EtcFormat format : kAllFormats) {
    const std::size_t blocks = (kSize / 4) * (kSize / 4);
    const auto source = RandomBytes(blocks * vk::EtcBlockBytes(format), 77 + static_cast<int>(format));
    std::vector<std::uint8_t> single(static_cast<std::size_t>(kSize) * kSize * vk::EtcDecodedTexelBytes(format));
    std::vector<std::uint8_t> multi(single.size());
    const auto measure = [&](unsigned threads, std::vector<std::uint8_t>* output) {
      double best = 1e30;
      for (int round = 0; round < 5; ++round) {
        vk::EtcDecodeJob job{format, source.data(), source.size(), kSize, kSize, output->data(), output->size(), false};
        const auto start = std::chrono::steady_clock::now();
        vk::DecodeEtcJobs(&job, 1, threads);
        const double seconds = std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count();
        EXPECT_TRUE(job.ok);
        best = std::min(best, seconds);
      }
      return best;
    };
    const double one = measure(1, &single);
    const double many = measure(workers, &multi);
    EXPECT_EQ(single, multi);
    const double megabytes = static_cast<double>(source.size()) / 1e6;
    const double megatexels = static_cast<double>(kSize) * kSize / 1e6;
    std::printf("[ perf ] %-15s %4.1f MB compressed: 1 thread %7.1f MB/s (%6.1f Mtexel/s), %u threads %7.1f MB/s "
                "(%6.1f Mtexel/s), x%.2f\n",
                FormatName(format), megabytes, megabytes / one, megatexels / one, workers, megabytes / many,
                megatexels / many, one / many);
  }
}

}
