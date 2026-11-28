// Copyright 2026 Elixir Project Authors
// Licensed under the Apache License, Version 2.0

#include "core/etc2_writer.h"

#include <algorithm>
#include <climits>
#include <thread>
#include <vector>

namespace elixir::launcher {

namespace {

constexpr int kModifiers[8][4] = {
    {2, 8, -2, -8},       {5, 17, -5, -17},   {9, 29, -9, -29},
    {13, 42, -13, -42},   {18, 60, -18, -60}, {24, 80, -24, -80},
    {33, 106, -33, -106}, {47, 183, -47, -183},
};

constexpr int kAlphaModifiers[16][8] = {
    {-3, -6, -9, -15, 2, 5, 8, 14}, {-3, -7, -10, -13, 2, 6, 9, 12},
    {-2, -5, -8, -13, 1, 4, 7, 12}, {-2, -4, -6, -13, 1, 3, 5, 12},
    {-3, -6, -8, -12, 2, 5, 7, 11}, {-3, -7, -9, -11, 2, 6, 8, 10},
    {-4, -7, -8, -11, 3, 6, 7, 10}, {-3, -5, -8, -11, 2, 4, 7, 10},
    {-2, -6, -8, -10, 1, 5, 7, 9},  {-2, -5, -8, -10, 1, 4, 7, 9},
    {-2, -4, -8, -10, 1, 3, 7, 9},  {-2, -5, -7, -10, 1, 4, 6, 9},
    {-3, -4, -7, -10, 2, 3, 6, 9},  {-1, -2, -3, -10, 0, 1, 2, 9},
    {-4, -6, -8, -9, 3, 5, 7, 8},   {-3, -5, -7, -9, 2, 4, 6, 8},
};

constexpr int kTexels[2][2][8] = {
    {{0, 1, 2, 3, 4, 5, 6, 7}, {8, 9, 10, 11, 12, 13, 14, 15}},
    {{0, 1, 4, 5, 8, 9, 12, 13}, {2, 3, 6, 7, 10, 11, 14, 15}},
};

constexpr std::uint32_t kParallelMinimumBlocks = 4096;
constexpr unsigned kMaximumThreads = 8;

struct Block {
  int color[16][3];
  int alpha[16];
};

int Clamp255(int value) { return value < 0 ? 0 : (value > 255 ? 255 : value); }
int Expand4(int value) { return (value << 4) | value; }
int Expand5(int value) { return (value << 3) | (value >> 2); }
int Expand6(int value) { return (value << 2) | (value >> 4); }
int Expand7(int value) { return (value << 1) | (value >> 6); }

struct HalfFit {
  int error = INT_MAX;
  int table = 0;
  std::uint32_t high = 0;
  std::uint32_t low = 0;
};

HalfFit FitHalf(const Block& block, const int* texels, const int base[3], int limit) {
  HalfFit best;
  best.error = limit;
  for (int table = 0; table < 8; ++table) {
    int error = 0;
    std::uint32_t high = 0;
    std::uint32_t low = 0;
    for (int k = 0; k < 8 && error < best.error; ++k) {
      const int texel = texels[k];
      int least = INT_MAX;
      int chosen = 0;
      for (int index = 0; index < 4; ++index) {
        const int modifier = kModifiers[table][index];
        const int dr = Clamp255(base[0] + modifier) - block.color[texel][0];
        const int dg = Clamp255(base[1] + modifier) - block.color[texel][1];
        const int db = Clamp255(base[2] + modifier) - block.color[texel][2];
        const int distance = dr * dr + dg * dg + db * db;
        if (distance < least) {
          least = distance;
          chosen = index;
        }
      }
      error += least;
      high |= static_cast<std::uint32_t>(chosen >> 1) << texel;
      low |= static_cast<std::uint32_t>(chosen & 1) << texel;
    }
    if (error < best.error) {
      best.error = error;
      best.table = table;
      best.high = high;
      best.low = low;
    }
  }
  return best;
}

int EncodeSubblocks(const Block& block, int limit, std::uint8_t* out) {
  int best = limit;
  for (int flip = 0; flip < 2; ++flip) {
    int average[2][3];
    for (int half = 0; half < 2; ++half) {
      int sum[3] = {0, 0, 0};
      for (int k = 0; k < 8; ++k) {
        for (int c = 0; c < 3; ++c) sum[c] += block.color[kTexels[flip][half][k]][c];
      }
      for (int c = 0; c < 3; ++c) average[half][c] = (sum[c] + 4) / 8;
    }
    for (int differential = 0; differential < 2; ++differential) {
      int packed[2][3];
      int base[2][3];
      for (int c = 0; c < 3; ++c) {
        if (differential == 0) {
          for (int half = 0; half < 2; ++half) {
            packed[half][c] = (average[half][c] + 8) / 17;
            base[half][c] = Expand4(packed[half][c]);
          }
        } else {
          packed[0][c] = (average[0][c] * 31 + 127) / 255;
          const int second = (average[1][c] * 31 + 127) / 255;
          packed[1][c] = std::clamp(second - packed[0][c], -4, 3);
          base[0][c] = Expand5(packed[0][c]);
          base[1][c] = Expand5(packed[0][c] + packed[1][c]);
        }
      }
      const HalfFit first = FitHalf(block, kTexels[flip][0], base[0], best);
      if (first.error >= best) continue;
      const HalfFit second = FitHalf(block, kTexels[flip][1], base[1], best - first.error);
      if (second.error >= best - first.error) continue;
      best = first.error + second.error;
      for (int c = 0; c < 3; ++c) {
        out[c] = differential == 0 ? static_cast<std::uint8_t>((packed[0][c] << 4) | packed[1][c])
                                   : static_cast<std::uint8_t>((packed[0][c] << 3) | (packed[1][c] & 7));
      }
      out[3] = static_cast<std::uint8_t>((first.table << 5) | (second.table << 2) | (differential << 1) | flip);
      const std::uint32_t high = first.high | second.high;
      const std::uint32_t low = first.low | second.low;
      out[4] = static_cast<std::uint8_t>(high >> 8);
      out[5] = static_cast<std::uint8_t>(high);
      out[6] = static_cast<std::uint8_t>(low >> 8);
      out[7] = static_cast<std::uint8_t>(low);
    }
  }
  return best;
}

int EncodePlanar(const Block& block, int limit, std::uint8_t* out) {
  int origin[3];
  int horizontal[3];
  int vertical[3];
  int packed[3][3];
  for (int c = 0; c < 3; ++c) {
    int sum = 0;
    int across = 0;
    int down = 0;
    for (int x = 0; x < 4; ++x) {
      for (int y = 0; y < 4; ++y) {
        const int value = block.color[x * 4 + y][c];
        sum += value;
        across += (2 * x - 3) * value;
        down += (2 * y - 3) * value;
      }
    }
    const double slope_x = across / 40.0;
    const double slope_y = down / 40.0;
    const double start = sum / 16.0 - 1.5 * slope_x - 1.5 * slope_y;
    const double corner[3] = {start, start + 4.0 * slope_x, start + 4.0 * slope_y};
    const int levels = c == 1 ? 127 : 63;
    for (int k = 0; k < 3; ++k) {
      const double value = corner[k] < 0.0 ? 0.0 : (corner[k] > 255.0 ? 255.0 : corner[k]);
      packed[k][c] = static_cast<int>(value * levels / 255.0 + 0.5);
    }
    origin[c] = c == 1 ? Expand7(packed[0][c]) : Expand6(packed[0][c]);
    horizontal[c] = c == 1 ? Expand7(packed[1][c]) : Expand6(packed[1][c]);
    vertical[c] = c == 1 ? Expand7(packed[2][c]) : Expand6(packed[2][c]);
  }
  int error = 0;
  for (int x = 0; x < 4 && error < limit; ++x) {
    for (int y = 0; y < 4; ++y) {
      for (int c = 0; c < 3; ++c) {
        const int value =
            Clamp255((x * (horizontal[c] - origin[c]) + y * (vertical[c] - origin[c]) + 4 * origin[c] + 2) >> 2);
        const int difference = value - block.color[x * 4 + y][c];
        error += difference * difference;
      }
    }
  }
  if (error >= limit) return limit;
  const int ro = packed[0][0], go = packed[0][1], bo = packed[0][2];
  const int rh = packed[1][0], gh = packed[1][1], bh = packed[1][2];
  const int rv = packed[2][0], gv = packed[2][1], bv = packed[2][2];
  out[0] = static_cast<std::uint8_t>((ro << 1) | (go >> 6) | ((ro & 2) != 0 ? 0x80 : 0));
  out[1] = static_cast<std::uint8_t>(((go & 63) << 1) | (bo >> 5) | ((go & 2) != 0 ? 0x80 : 0));
  const int filler = ((bo >> 3) & 3) + ((bo >> 1) & 3) < 4 ? 0x04 : 0xE0;
  out[2] = static_cast<std::uint8_t>((((bo >> 3) & 3) << 3) | ((bo >> 1) & 3) | filler);
  out[3] = static_cast<std::uint8_t>(((bo & 1) << 7) | ((rh >> 1) << 2) | 2 | (rh & 1));
  out[4] = static_cast<std::uint8_t>((gh << 1) | (bh >> 5));
  out[5] = static_cast<std::uint8_t>(((bh & 31) << 3) | (rv >> 3));
  out[6] = static_cast<std::uint8_t>(((rv & 7) << 5) | (gv >> 2));
  out[7] = static_cast<std::uint8_t>(((gv & 3) << 6) | bv);
  return error;
}

void EncodeColor(const Block& block, std::uint8_t* out) {
  std::uint8_t planar[8];
  const int subblocks = EncodeSubblocks(block, INT_MAX, out);
  if (subblocks == 0) return;
  if (EncodePlanar(block, subblocks, planar) < subblocks) std::copy_n(planar, 8, out);
}

void EncodeAlpha(const Block& block, std::uint8_t* out) {
  int least = 255;
  int most = 0;
  for (int value : block.alpha) {
    least = std::min(least, value);
    most = std::max(most, value);
  }
  int best_base = least;
  int best_multiplier = 1;
  int best_table = 13;
  std::uint64_t best_indices = 0x924924924924ull;
  if (least != most) {
    int best_error = INT_MAX;
    for (int table = 0; table < 16; ++table) {
      const int low = kAlphaModifiers[table][3];
      const int high = kAlphaModifiers[table][7];
      const int wanted = (2 * (most - least) + (high - low)) / (2 * (high - low));
      for (int multiplier = std::max(1, wanted - 1); multiplier <= std::min(15, wanted + 1); ++multiplier) {
        const int middle = std::clamp((least + most - multiplier * (low + high) + 1) / 2, 0, 255);
        for (int base = std::max(0, middle - 1); base <= std::min(255, middle + 1); ++base) {
          int error = 0;
          std::uint64_t indices = 0;
          for (int texel = 0; texel < 16 && error < best_error; ++texel) {
            int nearest = INT_MAX;
            int chosen = 0;
            for (int index = 0; index < 8; ++index) {
              const int difference = Clamp255(base + multiplier * kAlphaModifiers[table][index]) - block.alpha[texel];
              if (difference * difference < nearest) {
                nearest = difference * difference;
                chosen = index;
              }
            }
            error += nearest;
            indices |= static_cast<std::uint64_t>(chosen) << (45 - 3 * texel);
          }
          if (error < best_error) {
            best_error = error;
            best_base = base;
            best_multiplier = multiplier;
            best_table = table;
            best_indices = indices;
          }
        }
      }
    }
  }
  out[0] = static_cast<std::uint8_t>(best_base);
  out[1] = static_cast<std::uint8_t>((best_multiplier << 4) | best_table);
  for (int i = 0; i < 6; ++i) out[2 + i] = static_cast<std::uint8_t>(best_indices >> (40 - 8 * i));
}

void EncodeRows(Etc2Layout layout, const std::uint8_t* rgba, std::uint32_t width, std::uint32_t height,
                std::uint32_t first_row, std::uint32_t last_row, std::uint8_t* out) {
  const std::uint32_t across = (width + 3) / 4;
  const std::size_t block_bytes = layout == Etc2Layout::kRgba8 ? 16 : 8;
  for (std::uint32_t by = first_row; by < last_row; ++by) {
    for (std::uint32_t bx = 0; bx < across; ++bx) {
      Block block;
      for (std::uint32_t x = 0; x < 4; ++x) {
        for (std::uint32_t y = 0; y < 4; ++y) {
          const std::uint32_t sx = std::min(bx * 4 + x, width - 1);
          const std::uint32_t sy = std::min(by * 4 + y, height - 1);
          const std::uint8_t* pixel = rgba + (static_cast<std::size_t>(sy) * width + sx) * 4;
          const std::uint32_t texel = x * 4 + y;
          block.color[texel][0] = pixel[0];
          block.color[texel][1] = pixel[1];
          block.color[texel][2] = pixel[2];
          block.alpha[texel] = pixel[3];
        }
      }
      std::uint8_t* target = out + (static_cast<std::size_t>(by) * across + bx) * block_bytes;
      if (layout == Etc2Layout::kRgba8) {
        EncodeAlpha(block, target);
        target += 8;
      }
      EncodeColor(block, target);
    }
  }
}

}

std::size_t Etc2DataBytes(Etc2Layout layout, std::uint32_t width, std::uint32_t height) {
  const std::size_t blocks = (static_cast<std::size_t>(width) + 3) / 4 * ((static_cast<std::size_t>(height) + 3) / 4);
  return blocks * (layout == Etc2Layout::kRgba8 ? 16 : 8);
}

std::string EncodeEtc2(Etc2Layout layout, const std::uint8_t* rgba, std::uint32_t width, std::uint32_t height) {
  std::string out;
  if (width == 0 || height == 0) return out;
  out.assign(Etc2DataBytes(layout, width, height), '\0');
  std::uint8_t* bytes = reinterpret_cast<std::uint8_t*>(out.data());
  const std::uint32_t rows = (height + 3) / 4;
  const std::uint32_t across = (width + 3) / 4;
  unsigned threads = 1;
  if (static_cast<std::uint64_t>(rows) * across >= kParallelMinimumBlocks) {
    threads = std::min({std::max(1u, std::thread::hardware_concurrency()), kMaximumThreads, static_cast<unsigned>(rows)});
  }
  if (threads <= 1) {
    EncodeRows(layout, rgba, width, height, 0, rows, bytes);
    return out;
  }
  std::vector<std::thread> workers;
  workers.reserve(threads - 1);
  for (unsigned i = 0; i < threads; ++i) {
    const std::uint32_t first = static_cast<std::uint32_t>(static_cast<std::uint64_t>(rows) * i / threads);
    const std::uint32_t last = static_cast<std::uint32_t>(static_cast<std::uint64_t>(rows) * (i + 1) / threads);
    if (i + 1 == threads) {
      EncodeRows(layout, rgba, width, height, first, last, bytes);
    } else {
      workers.emplace_back(EncodeRows, layout, rgba, width, height, first, last, bytes);
    }
  }
  for (std::thread& worker : workers) worker.join();
  return out;
}

}
