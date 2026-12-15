// Copyright 2026 Elixir Project Authors
// Licensed under the Apache License, Version 2.0
#ifndef ELIXIR_TESTS_GUEST_ETC2_REFERENCE_H_
#define ELIXIR_TESTS_GUEST_ETC2_REFERENCE_H_

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

static inline uint64_t etc2ref_word(const uint8_t* block) {
  uint64_t word = 0;
  for (int i = 0; i < 8; ++i) word = (word << 8) | block[i];
  return word;
}

static inline int etc2ref_field(uint64_t word, int high, int count) {
  return (int)((word >> (high - count + 1)) & ((1ull << count) - 1));
}

static inline int etc2ref_clamp(int value, int low, int high) {
  return value < low ? low : (value > high ? high : value);
}

static inline int etc2ref_delta(int bits3) { return bits3 >= 4 ? bits3 - 8 : bits3; }

static inline int etc2ref_expand(int value, int bits) {
  int result = value << (8 - bits);
  for (int shift = bits; shift < 8; shift += bits) result |= (value << (8 - bits)) >> shift;
  return result & 0xff;
}

static inline int etc2ref_index(uint64_t word, int x, int y) {
  const int bit = x * 4 + y;
  const int msb = (int)((word >> (16 + bit)) & 1);
  const int lsb = (int)((word >> bit) & 1);
  return (msb << 1) | lsb;
}

static const int etc2ref_intensity[8][2] = {{2, 8},   {5, 17},  {9, 29},  {13, 42},
                                            {18, 60}, {24, 80}, {33, 106}, {47, 183}};
static const int etc2ref_distance[8] = {3, 6, 11, 16, 23, 32, 41, 64};

static inline void etc2ref_put(uint8_t out[4][4][4], int x, int y, int r, int g, int b, int a) {
  out[y][x][0] = (uint8_t)etc2ref_clamp(r, 0, 255);
  out[y][x][1] = (uint8_t)etc2ref_clamp(g, 0, 255);
  out[y][x][2] = (uint8_t)etc2ref_clamp(b, 0, 255);
  out[y][x][3] = (uint8_t)a;
}

static inline void etc2ref_rgb(const uint8_t* block, int punchthrough, uint8_t out[4][4][4]) {
  const uint64_t w = etc2ref_word(block);
  const int bit33 = etc2ref_field(w, 33, 1);
  const int opaque = punchthrough ? bit33 : 1;
  const int diff = punchthrough ? 1 : bit33;

  if (!diff) {
    const int base[2][3] = {
        {etc2ref_expand(etc2ref_field(w, 63, 4), 4), etc2ref_expand(etc2ref_field(w, 55, 4), 4),
         etc2ref_expand(etc2ref_field(w, 47, 4), 4)},
        {etc2ref_expand(etc2ref_field(w, 59, 4), 4), etc2ref_expand(etc2ref_field(w, 51, 4), 4),
         etc2ref_expand(etc2ref_field(w, 43, 4), 4)}};
    const int table[2] = {etc2ref_field(w, 39, 3), etc2ref_field(w, 36, 3)};
    const int flip = etc2ref_field(w, 32, 1);
    for (int y = 0; y < 4; ++y) {
      for (int x = 0; x < 4; ++x) {
        const int sub = flip ? (y >= 2) : (x >= 2);
        const int index = etc2ref_index(w, x, y);
        const int magnitude = etc2ref_intensity[table[sub]][index & 1];
        const int modifier = (index & 2) ? -magnitude : magnitude;
        etc2ref_put(out, x, y, base[sub][0] + modifier, base[sub][1] + modifier, base[sub][2] + modifier, 255);
      }
    }
    return;
  }

  const int r = etc2ref_field(w, 63, 5);
  const int g = etc2ref_field(w, 55, 5);
  const int b = etc2ref_field(w, 47, 5);
  const int r2 = r + etc2ref_delta(etc2ref_field(w, 58, 3));
  const int g2 = g + etc2ref_delta(etc2ref_field(w, 50, 3));
  const int b2 = b + etc2ref_delta(etc2ref_field(w, 42, 3));

  if (r2 < 0 || r2 > 31 || g2 < 0 || g2 > 31) {
    int c1[3];
    int c2[3];
    int paint[4][3];
    if (r2 < 0 || r2 > 31) {
      c1[0] = (etc2ref_field(w, 60, 2) << 2) | etc2ref_field(w, 57, 2);
      c1[1] = etc2ref_field(w, 55, 4);
      c1[2] = etc2ref_field(w, 51, 4);
      c2[0] = etc2ref_field(w, 47, 4);
      c2[1] = etc2ref_field(w, 43, 4);
      c2[2] = etc2ref_field(w, 39, 4);
      const int d = etc2ref_distance[(etc2ref_field(w, 35, 2) << 1) | etc2ref_field(w, 32, 1)];
      for (int c = 0; c < 3; ++c) {
        const int one = etc2ref_expand(c1[c], 4);
        const int two = etc2ref_expand(c2[c], 4);
        paint[0][c] = one;
        paint[1][c] = two + d;
        paint[2][c] = two;
        paint[3][c] = two - d;
      }
    } else {
      c1[0] = etc2ref_field(w, 62, 4);
      c1[1] = (etc2ref_field(w, 58, 3) << 1) | etc2ref_field(w, 52, 1);
      c1[2] = (etc2ref_field(w, 51, 1) << 3) | etc2ref_field(w, 49, 3);
      c2[0] = etc2ref_field(w, 46, 4);
      c2[1] = etc2ref_field(w, 42, 4);
      c2[2] = etc2ref_field(w, 38, 4);
      const int order = ((c1[0] << 8) | (c1[1] << 4) | c1[2]) >= ((c2[0] << 8) | (c2[1] << 4) | c2[2]);
      const int d = etc2ref_distance[(etc2ref_field(w, 34, 1) << 2) | (etc2ref_field(w, 32, 1) << 1) | order];
      for (int c = 0; c < 3; ++c) {
        const int one = etc2ref_expand(c1[c], 4);
        const int two = etc2ref_expand(c2[c], 4);
        paint[0][c] = one + d;
        paint[1][c] = one - d;
        paint[2][c] = two + d;
        paint[3][c] = two - d;
      }
    }
    for (int y = 0; y < 4; ++y) {
      for (int x = 0; x < 4; ++x) {
        const int index = etc2ref_index(w, x, y);
        if (!opaque && index == 2) {
          etc2ref_put(out, x, y, 0, 0, 0, 0);
        } else {
          etc2ref_put(out, x, y, paint[index][0], paint[index][1], paint[index][2], 255);
        }
      }
    }
    return;
  }

  if (b2 < 0 || b2 > 31) {
    const int ro = etc2ref_expand(etc2ref_field(w, 62, 6), 6);
    const int go = etc2ref_expand((etc2ref_field(w, 56, 1) << 6) | etc2ref_field(w, 54, 6), 7);
    const int bo = etc2ref_expand(
        (etc2ref_field(w, 48, 1) << 5) | (etc2ref_field(w, 44, 2) << 3) | etc2ref_field(w, 41, 3), 6);
    const int rh = etc2ref_expand((etc2ref_field(w, 38, 5) << 1) | etc2ref_field(w, 32, 1), 6);
    const int gh = etc2ref_expand(etc2ref_field(w, 31, 7), 7);
    const int bh = etc2ref_expand(etc2ref_field(w, 24, 6), 6);
    const int rv = etc2ref_expand(etc2ref_field(w, 18, 6), 6);
    const int gv = etc2ref_expand(etc2ref_field(w, 12, 7), 7);
    const int bv = etc2ref_expand(etc2ref_field(w, 5, 6), 6);
    for (int y = 0; y < 4; ++y) {
      for (int x = 0; x < 4; ++x) {
        const int rr = x * (rh - ro) + y * (rv - ro) + 4 * ro + 2;
        const int gg = x * (gh - go) + y * (gv - go) + 4 * go + 2;
        const int bb = x * (bh - bo) + y * (bv - bo) + 4 * bo + 2;
        etc2ref_put(out, x, y, rr < 0 ? -1 : rr / 4, gg < 0 ? -1 : gg / 4, bb < 0 ? -1 : bb / 4, 255);
      }
    }
    return;
  }

  const int base[2][3] = {{etc2ref_expand(r, 5), etc2ref_expand(g, 5), etc2ref_expand(b, 5)},
                          {etc2ref_expand(r2, 5), etc2ref_expand(g2, 5), etc2ref_expand(b2, 5)}};
  const int table[2] = {etc2ref_field(w, 39, 3), etc2ref_field(w, 36, 3)};
  const int flip = etc2ref_field(w, 32, 1);
  for (int y = 0; y < 4; ++y) {
    for (int x = 0; x < 4; ++x) {
      const int sub = flip ? (y >= 2) : (x >= 2);
      const int index = etc2ref_index(w, x, y);
      if (!opaque && index == 2) {
        etc2ref_put(out, x, y, 0, 0, 0, 0);
        continue;
      }
      int modifier;
      if (!opaque && index == 0) {
        modifier = 0;
      } else {
        const int magnitude = etc2ref_intensity[table[sub]][index & 1];
        modifier = (index & 2) ? -magnitude : magnitude;
      }
      etc2ref_put(out, x, y, base[sub][0] + modifier, base[sub][1] + modifier, base[sub][2] + modifier, 255);
    }
  }
}

static const int etc2ref_eac_table[16][8] = {
    {-3, -6, -9, -15, 2, 5, 8, 14}, {-3, -7, -10, -13, 2, 6, 9, 12}, {-2, -5, -8, -13, 1, 4, 7, 12},
    {-2, -4, -6, -13, 1, 3, 5, 12}, {-3, -6, -8, -12, 2, 5, 7, 11},  {-3, -7, -9, -11, 2, 6, 8, 10},
    {-4, -7, -8, -11, 3, 6, 7, 10}, {-3, -5, -8, -11, 2, 4, 7, 10},  {-2, -6, -8, -10, 1, 5, 7, 9},
    {-2, -5, -8, -10, 1, 4, 7, 9},  {-2, -4, -8, -10, 1, 3, 7, 9},   {-2, -5, -7, -10, 1, 4, 6, 9},
    {-3, -4, -7, -10, 2, 3, 6, 9},  {-1, -2, -3, -10, 0, 1, 2, 9},   {-4, -6, -8, -9, 3, 5, 7, 8},
    {-3, -5, -7, -9, 2, 4, 6, 8},
};

static inline int etc2ref_eac_index(uint64_t word, int x, int y) {
  const int position = x * 4 + y;
  return etc2ref_field(word, 47 - 3 * position, 3);
}

static inline void etc2ref_alpha(const uint8_t* block, uint8_t out[4][4]) {
  const uint64_t w = etc2ref_word(block);
  const int base = etc2ref_field(w, 63, 8);
  const int multiplier = etc2ref_field(w, 55, 4);
  const int table = etc2ref_field(w, 51, 4);
  for (int y = 0; y < 4; ++y) {
    for (int x = 0; x < 4; ++x) {
      out[y][x] = (uint8_t)etc2ref_clamp(base + etc2ref_eac_table[table][etc2ref_eac_index(w, x, y)] * multiplier,
                                         0, 255);
    }
  }
}

static inline void etc2ref_eac(const uint8_t* block, int is_signed, int out[4][4]) {
  const uint64_t w = etc2ref_word(block);
  int base = etc2ref_field(w, 63, 8);
  const int multiplier = etc2ref_field(w, 55, 4);
  const int table = etc2ref_field(w, 51, 4);
  if (is_signed) {
    base = base >= 128 ? base - 256 : base;
    if (base == -128) base = -127;
  }
  for (int y = 0; y < 4; ++y) {
    for (int x = 0; x < 4; ++x) {
      const int modifier = etc2ref_eac_table[table][etc2ref_eac_index(w, x, y)];
      const int scaled = multiplier == 0 ? modifier : modifier * multiplier * 8;
      out[y][x] = is_signed ? etc2ref_clamp(base * 8 + scaled, -1023, 1023)
                            : etc2ref_clamp(base * 8 + 4 + scaled, 0, 2047);
    }
  }
}

#ifdef __cplusplus
}
#endif

#endif
