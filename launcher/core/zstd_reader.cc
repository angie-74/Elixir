// Copyright 2026 Elixir Project Authors
// Licensed under the Apache License, Version 2.0

#include "core/zstd_reader.h"

#include <array>
#include <cstdint>
#include <cstring>
#include <vector>

namespace elixir::launcher {

namespace {

constexpr std::uint32_t kFrameMagic = 0xFD2FB528u;
constexpr std::uint32_t kSkippableMagic = 0x184D2A50u;
constexpr std::size_t kMaxBlock = 128u << 10;
constexpr std::size_t kStoredChunk = 100000;
constexpr int kMaxHuffmanBits = 12;
constexpr int kMaxFseAccuracy = 9;

constexpr std::int16_t kLiteralLengthDefault[36] = {4, 3, 2, 2, 2, 2, 2, 2, 2, 2, 2, 2, 2, 1, 1, 1, 2, 2,
                                                    2, 2, 2, 2, 2, 2, 2, 3, 2, 1, 1, 1, 1, 1, -1, -1, -1, -1};
constexpr std::int16_t kMatchLengthDefault[53] = {1, 4, 3, 2, 2, 2, 2, 2, 2, 1, 1, 1, 1, 1, 1, 1, 1, 1,
                                                  1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1,
                                                  1, 1, 1, 1, 1, 1, 1, 1, 1, 1, -1, -1, -1, -1, -1, -1, -1};
constexpr std::int16_t kOffsetDefault[29] = {1, 1, 1, 1, 1, 1, 2, 2, 2, 1, 1, 1, 1, 1, 1,
                                             1, 1, 1, 1, 1, 1, 1, 1, 1, -1, -1, -1, -1, -1};

constexpr std::uint32_t kLiteralLengthBase[36] = {0,  1,  2,  3,  4,  5,  6,  7,  8,   9,   10,  11,
                                                  12, 13, 14, 15, 16, 18, 20, 22, 24,  28,  32,  40,
                                                  48, 64, 128, 256, 512, 1024, 2048, 4096, 8192, 16384, 32768, 65536};
constexpr std::uint8_t kLiteralLengthBits[36] = {0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0,  0,  0,  0,  1,  1,
                                                 1, 1, 2, 2, 3, 3, 4, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15, 16};
constexpr std::uint32_t kMatchLengthBase[53] = {3,  4,  5,  6,  7,  8,  9,  10, 11, 12, 13,  14,  15,  16,
                                                17, 18, 19, 20, 21, 22, 23, 24, 25, 26, 27,  28,  29,  30,
                                                31, 32, 33, 34, 35, 37, 39, 41, 43, 47, 51,  59,  67,  83,
                                                99, 131, 259, 515, 1027, 2051, 4099, 8195, 16387, 32771, 65539};
constexpr std::uint8_t kMatchLengthBits[53] = {0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0,  0,  0,  0,  0,
                                               0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0,  1,  1,  1,  1,
                                               2, 2, 3, 3, 4, 4, 5, 7, 8, 9, 10, 11, 12, 13, 14, 15, 16};

int HighBit(std::uint32_t value) {
  int bit = 0;
  while (value > 1) {
    value >>= 1;
    ++bit;
  }
  return bit;
}

struct ForwardBits {
  const std::uint8_t* data = nullptr;
  std::size_t size = 0;
  std::size_t bit = 0;
  bool failed = false;

  std::uint32_t Read(int count) {
    if (bit + static_cast<std::size_t>(count) > size * 8) {
      failed = true;
      return 0;
    }
    const std::size_t byte = bit >> 3;
    std::uint64_t value = 0;
    for (std::size_t i = 0; i < 4 && byte + i < size; ++i) value |= static_cast<std::uint64_t>(data[byte + i]) << (8 * i);
    value >>= bit & 7;
    bit += static_cast<std::size_t>(count);
    return static_cast<std::uint32_t>(value & ((1ull << count) - 1));
  }
  void Rewind(int count) { bit -= static_cast<std::size_t>(count); }
  std::size_t BytesUsed() const { return (bit + 7) >> 3; }
};

struct BackwardBits {
  const std::uint8_t* data = nullptr;
  std::size_t size = 0;
  std::int64_t offset = 0;

  bool Init(const std::uint8_t* bytes, std::size_t count) {
    if (count == 0 || bytes[count - 1] == 0) return false;
    data = bytes;
    size = count;
    offset = static_cast<std::int64_t>(count - 1) * 8 + HighBit(bytes[count - 1]);
    return true;
  }

  std::uint64_t Peek(std::int64_t at, int bits) const {
    const std::size_t byte = static_cast<std::size_t>(at >> 3);
    std::uint64_t value = 0;
    if (byte + 8 <= size) {
      std::memcpy(&value, data + byte, 8);
    } else {
      for (std::size_t i = 0; byte + i < size; ++i) value |= static_cast<std::uint64_t>(data[byte + i]) << (8 * i);
    }
    value >>= at & 7;
    return value & ((1ull << bits) - 1);
  }

  std::uint64_t Read(int count) {
    if (count == 0) return 0;
    offset -= count;
    if (offset >= 0) return Peek(offset, count);
    const std::int64_t available = count + offset;
    std::uint64_t value = available > 0 ? Peek(0, static_cast<int>(available)) : 0;
    const std::int64_t shift = -offset;
    return shift >= 64 ? 0 : value << shift;
  }
};

struct FseTable {
  int accuracy = 0;
  bool valid = false;
  std::array<std::uint8_t, 1 << kMaxFseAccuracy> symbol{};
  std::array<std::uint8_t, 1 << kMaxFseAccuracy> bits{};
  std::array<std::uint16_t, 1 << kMaxFseAccuracy> base{};
};

bool BuildFse(const std::int16_t* frequency, int count, int accuracy, FseTable* table) {
  if (accuracy > kMaxFseAccuracy || count > 256) return false;
  const int size = 1 << accuracy;
  std::array<std::uint16_t, 256> next{};
  int high = size;
  for (int s = 0; s < count; ++s) {
    if (frequency[s] == -1) {
      if (high == 0) return false;
      table->symbol[static_cast<std::size_t>(--high)] = static_cast<std::uint8_t>(s);
      next[static_cast<std::size_t>(s)] = 1;
    }
  }
  const int step = (size >> 1) + (size >> 3) + 3;
  const int mask = size - 1;
  int position = 0;
  for (int s = 0; s < count; ++s) {
    if (frequency[s] <= 0) continue;
    next[static_cast<std::size_t>(s)] = static_cast<std::uint16_t>(frequency[s]);
    for (int i = 0; i < frequency[s]; ++i) {
      if (position >= high) return false;
      table->symbol[static_cast<std::size_t>(position)] = static_cast<std::uint8_t>(s);
      do {
        position = (position + step) & mask;
      } while (position >= high);
    }
  }
  if (position != 0) return false;
  for (int i = 0; i < size; ++i) {
    const std::uint8_t symbol = table->symbol[static_cast<std::size_t>(i)];
    const std::uint32_t state = next[symbol]++;
    if (state == 0) return false;
    const int bits = accuracy - HighBit(state);
    if (bits < 0) return false;
    table->bits[static_cast<std::size_t>(i)] = static_cast<std::uint8_t>(bits);
    table->base[static_cast<std::size_t>(i)] = static_cast<std::uint16_t>((state << bits) - static_cast<std::uint32_t>(size));
  }
  table->accuracy = accuracy;
  table->valid = true;
  return true;
}

bool ReadFseHeader(const std::uint8_t* data, std::size_t size, int max_accuracy, int max_symbol, FseTable* table,
                   std::size_t* used) {
  ForwardBits bits{data, size};
  const int accuracy = static_cast<int>(bits.Read(4)) + 5;
  if (bits.failed || accuracy > max_accuracy) return false;
  int remaining = 1 << accuracy;
  std::array<std::int16_t, 256> frequency{};
  int symbol = 0;
  while (remaining > 0 && symbol <= max_symbol) {
    const int count = HighBit(static_cast<std::uint32_t>(remaining + 1)) + 1;
    int value = static_cast<int>(bits.Read(count));
    if (bits.failed) return false;
    const int lower_mask = (1 << (count - 1)) - 1;
    const int threshold = (1 << count) - 1 - (remaining + 1);
    if ((value & lower_mask) < threshold) {
      bits.Rewind(1);
      value &= lower_mask;
    } else if (value > lower_mask) {
      value -= threshold;
    }
    const int probability = value - 1;
    remaining -= probability < 0 ? 1 : probability;
    frequency[static_cast<std::size_t>(symbol++)] = static_cast<std::int16_t>(probability);
    if (probability == 0) {
      int repeat = static_cast<int>(bits.Read(2));
      for (;;) {
        for (int i = 0; i < repeat; ++i) {
          if (symbol > max_symbol) return false;
          frequency[static_cast<std::size_t>(symbol++)] = 0;
        }
        if (repeat != 3) break;
        repeat = static_cast<int>(bits.Read(2));
      }
      if (bits.failed) return false;
    }
  }
  if (remaining != 0 || symbol > max_symbol + 1) return false;
  *used = bits.BytesUsed();
  return BuildFse(frequency.data(), symbol, accuracy, table);
}

void MakeRleTable(std::uint8_t symbol, FseTable* table) {
  table->accuracy = 0;
  table->symbol[0] = symbol;
  table->bits[0] = 0;
  table->base[0] = 0;
  table->valid = true;
}

struct HuffmanTable {
  int max_bits = 0;
  bool valid = false;
  std::vector<std::uint8_t> symbol;
  std::vector<std::uint8_t> bits;
};

bool ReadHuffman(const std::uint8_t* data, std::size_t size, HuffmanTable* table, std::size_t* used) {
  if (size < 1) return false;
  const int header = data[0];
  std::array<std::uint8_t, 256> weights{};
  int count = 0;
  if (header >= 128) {
    count = header - 127;
    const std::size_t bytes = static_cast<std::size_t>(count + 1) / 2;
    if (1 + bytes > size) return false;
    for (int i = 0; i < count; ++i) {
      const std::uint8_t packed = data[1 + static_cast<std::size_t>(i) / 2];
      weights[static_cast<std::size_t>(i)] = (i & 1) != 0 ? (packed & 15) : (packed >> 4);
    }
    *used = 1 + bytes;
  } else {
    if (header == 0 || 1 + static_cast<std::size_t>(header) > size) return false;
    FseTable fse;
    std::size_t fse_used = 0;
    if (!ReadFseHeader(data + 1, static_cast<std::size_t>(header), 7, 255, &fse, &fse_used)) return false;
    if (fse_used >= static_cast<std::size_t>(header)) return false;
    BackwardBits stream;
    if (!stream.Init(data + 1 + fse_used, static_cast<std::size_t>(header) - fse_used)) return false;
    std::uint32_t first = static_cast<std::uint32_t>(stream.Read(fse.accuracy));
    std::uint32_t second = static_cast<std::uint32_t>(stream.Read(fse.accuracy));
    if (stream.offset < 0) return false;
    const auto push = [&weights, &count](std::uint8_t weight) {
      if (count >= 255) return false;
      weights[static_cast<std::size_t>(count++)] = weight;
      return true;
    };
    for (;;) {
      if (!push(fse.symbol[first])) return false;
      first = fse.base[first] + static_cast<std::uint32_t>(stream.Read(fse.bits[first]));
      if (stream.offset < 0) {
        if (!push(fse.symbol[second])) return false;
        break;
      }
      if (!push(fse.symbol[second])) return false;
      second = fse.base[second] + static_cast<std::uint32_t>(stream.Read(fse.bits[second]));
      if (stream.offset < 0) {
        if (!push(fse.symbol[first])) return false;
        break;
      }
    }
    *used = 1 + static_cast<std::size_t>(header);
  }
  std::uint32_t total = 0;
  for (int i = 0; i < count; ++i) {
    const int weight = weights[static_cast<std::size_t>(i)];
    if (weight > kMaxHuffmanBits) return false;
    if (weight != 0) total += 1u << (weight - 1);
  }
  if (total == 0) return false;
  const int max_bits = HighBit(total) + 1;
  if (max_bits > kMaxHuffmanBits) return false;
  const std::uint32_t left = (1u << max_bits) - total;
  if ((left & (left - 1)) != 0) return false;
  weights[static_cast<std::size_t>(count++)] = static_cast<std::uint8_t>(HighBit(left) + 1);
  const std::size_t entries = static_cast<std::size_t>(1) << max_bits;
  table->symbol.assign(entries, 0);
  table->bits.assign(entries, 0);
  std::size_t position = 0;
  for (int weight = 1; weight <= max_bits; ++weight) {
    const std::size_t length = static_cast<std::size_t>(1) << (weight - 1);
    for (int s = 0; s < count; ++s) {
      if (weights[static_cast<std::size_t>(s)] != weight) continue;
      if (position + length > entries) return false;
      for (std::size_t i = 0; i < length; ++i) {
        table->symbol[position + i] = static_cast<std::uint8_t>(s);
        table->bits[position + i] = static_cast<std::uint8_t>(max_bits + 1 - weight);
      }
      position += length;
    }
  }
  if (position != entries) return false;
  table->max_bits = max_bits;
  table->valid = true;
  return true;
}

bool DecodeHuffmanStream(const HuffmanTable& table, const std::uint8_t* data, std::size_t size, std::uint8_t* out,
                         std::size_t count) {
  BackwardBits stream;
  if (!stream.Init(data, size)) return false;
  const std::uint32_t mask = (1u << table.max_bits) - 1;
  std::uint32_t state = static_cast<std::uint32_t>(stream.Read(table.max_bits));
  for (std::size_t i = 0; i < count; ++i) {
    out[i] = table.symbol[state];
    const int bits = table.bits[state];
    state = ((state << bits) | static_cast<std::uint32_t>(stream.Read(bits))) & mask;
  }
  return stream.offset == -static_cast<std::int64_t>(table.max_bits);
}

struct FrameState {
  HuffmanTable huffman;
  FseTable literal_lengths;
  FseTable offsets;
  FseTable match_lengths;
  std::uint64_t repeat[3] = {1, 4, 8};
  std::vector<std::uint8_t> literals;
};

bool DecodeLiterals(FrameState* state, const std::uint8_t* data, std::size_t size, std::size_t* used) {
  if (size < 1) return false;
  const int type = data[0] & 3;
  const int format = (data[0] >> 2) & 3;
  if (type == 0 || type == 1) {
    std::size_t header = 1;
    std::size_t regenerated = data[0] >> 3;
    if (format == 1) {
      if (size < 2) return false;
      header = 2;
      regenerated = (data[0] >> 4) | (static_cast<std::size_t>(data[1]) << 4);
    } else if (format == 3) {
      if (size < 3) return false;
      header = 3;
      regenerated = (data[0] >> 4) | (static_cast<std::size_t>(data[1]) << 4) | (static_cast<std::size_t>(data[2]) << 12);
    }
    if (regenerated > kMaxBlock) return false;
    if (type == 0) {
      if (header + regenerated > size) return false;
      state->literals.assign(data + header, data + header + regenerated);
      *used = header + regenerated;
    } else {
      if (header + 1 > size) return false;
      state->literals.assign(regenerated, data[header]);
      *used = header + 1;
    }
    return true;
  }
  std::size_t header = 3;
  std::size_t regenerated = 0;
  std::size_t compressed = 0;
  const int streams = format == 0 ? 1 : 4;
  if (format <= 1) {
    if (size < 3) return false;
    const std::uint32_t value = data[0] | (static_cast<std::uint32_t>(data[1]) << 8) | (static_cast<std::uint32_t>(data[2]) << 16);
    regenerated = (value >> 4) & 0x3FF;
    compressed = (value >> 14) & 0x3FF;
  } else if (format == 2) {
    if (size < 4) return false;
    header = 4;
    const std::uint32_t value = data[0] | (static_cast<std::uint32_t>(data[1]) << 8) |
                                (static_cast<std::uint32_t>(data[2]) << 16) | (static_cast<std::uint32_t>(data[3]) << 24);
    regenerated = (value >> 4) & 0x3FFF;
    compressed = (value >> 18) & 0x3FFF;
  } else {
    if (size < 5) return false;
    header = 5;
    std::uint64_t value = 0;
    for (int i = 0; i < 5; ++i) value |= static_cast<std::uint64_t>(data[i]) << (8 * i);
    regenerated = static_cast<std::size_t>((value >> 4) & 0x3FFFF);
    compressed = static_cast<std::size_t>((value >> 22) & 0x3FFFF);
  }
  if (regenerated > kMaxBlock || header + compressed > size) return false;
  const std::uint8_t* cursor = data + header;
  std::size_t left = compressed;
  if (type == 2) {
    std::size_t tree = 0;
    if (!ReadHuffman(cursor, left, &state->huffman, &tree)) return false;
    cursor += tree;
    left -= tree;
  } else if (!state->huffman.valid) {
    return false;
  }
  state->literals.assign(regenerated, 0);
  if (streams == 1) {
    if (!DecodeHuffmanStream(state->huffman, cursor, left, state->literals.data(), regenerated)) return false;
  } else {
    if (left < 6) return false;
    const std::size_t sizes[3] = {static_cast<std::size_t>(cursor[0] | (cursor[1] << 8)),
                                  static_cast<std::size_t>(cursor[2] | (cursor[3] << 8)),
                                  static_cast<std::size_t>(cursor[4] | (cursor[5] << 8))};
    if (6 + sizes[0] + sizes[1] + sizes[2] > left) return false;
    const std::size_t last = left - 6 - sizes[0] - sizes[1] - sizes[2];
    const std::size_t each = (regenerated + 3) / 4;
    if (each * 3 > regenerated) return false;
    const std::uint8_t* stream = cursor + 6;
    std::uint8_t* out = state->literals.data();
    for (int i = 0; i < 3; ++i) {
      if (!DecodeHuffmanStream(state->huffman, stream, sizes[i], out, each)) return false;
      stream += sizes[i];
      out += each;
    }
    if (!DecodeHuffmanStream(state->huffman, stream, last, out, regenerated - each * 3)) return false;
  }
  *used = header + compressed;
  return true;
}

bool ReadSequenceTable(int mode, const std::uint8_t* data, std::size_t size, std::size_t* position, int max_accuracy,
                       int max_symbol, const std::int16_t* defaults, int default_count, int default_accuracy,
                       FseTable* table) {
  switch (mode) {
    case 0:
      return BuildFse(defaults, default_count, default_accuracy, table);
    case 1:
      if (*position >= size || data[*position] > max_symbol) return false;
      MakeRleTable(data[(*position)++], table);
      return true;
    case 2: {
      std::size_t used = 0;
      if (!ReadFseHeader(data + *position, size - *position, max_accuracy, max_symbol, table, &used)) return false;
      *position += used;
      return true;
    }
    default:
      return table->valid;
  }
}

bool DecodeBlock(FrameState* state, const std::uint8_t* data, std::size_t size, std::size_t frame_start,
                 std::size_t max_output, std::string* out) {
  std::size_t used = 0;
  if (!DecodeLiterals(state, data, size, &used)) return false;
  data += used;
  size -= used;
  const std::vector<std::uint8_t>& literals = state->literals;
  if (size < 1) return false;
  std::size_t position = 0;
  std::uint32_t sequences = data[0];
  if (sequences == 0) {
    if (out->size() + literals.size() > max_output) return false;
    out->append(reinterpret_cast<const char*>(literals.data()), literals.size());
    return true;
  }
  if (sequences < 128) {
    position = 1;
  } else if (sequences < 255) {
    if (size < 2) return false;
    sequences = ((sequences - 128) << 8) + data[1];
    position = 2;
  } else {
    if (size < 3) return false;
    sequences = data[1] + (static_cast<std::uint32_t>(data[2]) << 8) + 0x7F00;
    position = 3;
  }
  if (position >= size) return false;
  const int modes = data[position++];
  if ((modes & 3) != 0) return false;
  if (!ReadSequenceTable((modes >> 6) & 3, data, size, &position, 9, 35, kLiteralLengthDefault, 36, 6,
                         &state->literal_lengths) ||
      !ReadSequenceTable((modes >> 4) & 3, data, size, &position, 8, 31, kOffsetDefault, 29, 5, &state->offsets) ||
      !ReadSequenceTable((modes >> 2) & 3, data, size, &position, 9, 52, kMatchLengthDefault, 53, 6,
                         &state->match_lengths)) {
    return false;
  }
  if (position >= size) return false;
  const FseTable& ll = state->literal_lengths;
  const FseTable& of = state->offsets;
  const FseTable& ml = state->match_lengths;
  BackwardBits stream;
  if (!stream.Init(data + position, size - position)) return false;
  std::uint32_t ll_state = static_cast<std::uint32_t>(stream.Read(ll.accuracy));
  std::uint32_t of_state = static_cast<std::uint32_t>(stream.Read(of.accuracy));
  std::uint32_t ml_state = static_cast<std::uint32_t>(stream.Read(ml.accuracy));
  if (stream.offset < 0) return false;
  std::size_t literal_position = 0;
  for (std::uint32_t i = 0; i < sequences; ++i) {
    const int of_code = of.symbol[of_state];
    const int ll_code = ll.symbol[ll_state];
    const int ml_code = ml.symbol[ml_state];
    if (of_code > 31 || ll_code > 35 || ml_code > 52) return false;
    const std::uint64_t offset_value = (1ull << of_code) + stream.Read(of_code);
    const std::size_t match_length = kMatchLengthBase[ml_code] + static_cast<std::size_t>(stream.Read(kMatchLengthBits[ml_code]));
    const std::size_t literal_length =
        kLiteralLengthBase[ll_code] + static_cast<std::size_t>(stream.Read(kLiteralLengthBits[ll_code]));
    if (i + 1 < sequences) {
      ll_state = ll.base[ll_state] + static_cast<std::uint32_t>(stream.Read(ll.bits[ll_state]));
      ml_state = ml.base[ml_state] + static_cast<std::uint32_t>(stream.Read(ml.bits[ml_state]));
      of_state = of.base[of_state] + static_cast<std::uint32_t>(stream.Read(of.bits[of_state]));
    }
    if (stream.offset < 0) return false;
    std::uint64_t offset = 0;
    std::uint64_t* repeat = state->repeat;
    if (offset_value > 3) {
      offset = offset_value - 3;
      repeat[2] = repeat[1];
      repeat[1] = repeat[0];
      repeat[0] = offset;
    } else {
      std::uint64_t index = offset_value - 1;
      if (literal_length == 0) ++index;
      if (index == 0) {
        offset = repeat[0];
      } else {
        offset = index < 3 ? repeat[index] : repeat[0] - 1;
        if (index > 1) repeat[2] = repeat[1];
        repeat[1] = repeat[0];
        repeat[0] = offset;
      }
    }
    if (literal_position + literal_length > literals.size()) return false;
    if (out->size() + literal_length + match_length > max_output) return false;
    out->append(reinterpret_cast<const char*>(literals.data()) + literal_position, literal_length);
    literal_position += literal_length;
    if (offset == 0 || offset > out->size() - frame_start) return false;
    const std::size_t end = out->size();
    const std::size_t from = end - static_cast<std::size_t>(offset);
    out->resize(end + match_length);
    char* bytes = out->data();
    if (offset >= match_length) {
      std::memcpy(bytes + end, bytes + from, match_length);
    } else {
      for (std::size_t k = 0; k < match_length; ++k) bytes[end + k] = bytes[from + k];
    }
  }
  if (stream.offset != 0) return false;
  if (out->size() + (literals.size() - literal_position) > max_output) return false;
  out->append(reinterpret_cast<const char*>(literals.data()) + literal_position, literals.size() - literal_position);
  return true;
}

std::uint32_t Le32(const std::uint8_t* data) {
  return data[0] | (static_cast<std::uint32_t>(data[1]) << 8) | (static_cast<std::uint32_t>(data[2]) << 16) |
         (static_cast<std::uint32_t>(data[3]) << 24);
}

}

bool ZstdDecode(std::string_view source, std::size_t max_output, std::string* out) {
  out->clear();
  const std::uint8_t* data = reinterpret_cast<const std::uint8_t*>(source.data());
  const std::size_t size = source.size();
  std::size_t position = 0;
  bool any = false;
  while (position < size) {
    if (size - position < 4) return false;
    const std::uint32_t magic = Le32(data + position);
    if ((magic & 0xFFFFFFF0u) == kSkippableMagic) {
      if (size - position < 8) return false;
      const std::size_t length = Le32(data + position + 4);
      if (length > size - position - 8) return false;
      position += 8 + length;
      continue;
    }
    if (magic != kFrameMagic) return false;
    position += 4;
    if (position >= size) return false;
    const int descriptor = data[position++];
    const int content_flag = descriptor >> 6;
    const bool single = (descriptor & 0x20) != 0;
    if ((descriptor & 0x08) != 0) return false;
    const bool checksum = (descriptor & 0x04) != 0;
    const int dictionary_bytes = (descriptor & 3) == 3 ? 4 : (descriptor & 3);
    if (!single) {
      if (position >= size) return false;
      ++position;
    }
    if (size - position < static_cast<std::size_t>(dictionary_bytes)) return false;
    for (int i = 0; i < dictionary_bytes; ++i) {
      if (data[position + static_cast<std::size_t>(i)] != 0) return false;
    }
    position += static_cast<std::size_t>(dictionary_bytes);
    const int content_bytes = content_flag == 0 ? (single ? 1 : 0) : (1 << content_flag);
    if (size - position < static_cast<std::size_t>(content_bytes)) return false;
    std::uint64_t content_size = 0;
    for (int i = 0; i < content_bytes; ++i) {
      content_size |= static_cast<std::uint64_t>(data[position + static_cast<std::size_t>(i)]) << (8 * i);
    }
    if (content_bytes == 2) content_size += 256;
    position += static_cast<std::size_t>(content_bytes);
    if (content_bytes != 0 && content_size > max_output) return false;
    const std::size_t frame_start = out->size();
    if (content_bytes != 0) out->reserve(frame_start + static_cast<std::size_t>(content_size));
    FrameState state;
    for (;;) {
      if (size - position < 3) return false;
      const std::uint32_t header = data[position] | (static_cast<std::uint32_t>(data[position + 1]) << 8) |
                                   (static_cast<std::uint32_t>(data[position + 2]) << 16);
      position += 3;
      const bool last = (header & 1) != 0;
      const int type = (header >> 1) & 3;
      const std::size_t block = header >> 3;
      if (type == 0) {
        if (block > size - position || out->size() + block > max_output) return false;
        out->append(reinterpret_cast<const char*>(data) + position, block);
        position += block;
      } else if (type == 1) {
        if (position >= size || out->size() + block > max_output) return false;
        out->append(block, static_cast<char>(data[position]));
        ++position;
      } else if (type == 2) {
        if (block > size - position || block > kMaxBlock) return false;
        if (!DecodeBlock(&state, data + position, block, frame_start, max_output, out)) return false;
        position += block;
      } else {
        return false;
      }
      if (last) break;
    }
    if (checksum) {
      if (size - position < 4) return false;
      position += 4;
    }
    if (content_bytes != 0 && out->size() - frame_start != content_size) return false;
    any = true;
  }
  return any;
}

std::string ZstdStore(std::string_view data) {
  std::string out;
  out.reserve(data.size() + 16 + 3 * (data.size() / kStoredChunk + 1));
  out.append("\x28\xB5\x2F\xFD", 4);
  const std::size_t size = data.size();
  if (size <= 255) {
    out.push_back('\x20');
    out.push_back(static_cast<char>(size));
  } else if (size <= 65535 + 256) {
    out.push_back('\x60');
    out.push_back(static_cast<char>((size - 256) & 0xFF));
    out.push_back(static_cast<char>((size - 256) >> 8));
  } else {
    out.push_back('\xA0');
    for (int i = 0; i < 4; ++i) out.push_back(static_cast<char>((size >> (8 * i)) & 0xFF));
  }
  std::size_t position = 0;
  do {
    const std::size_t chunk = size - position < kStoredChunk ? size - position : kStoredChunk;
    const bool last = position + chunk >= size;
    const std::uint32_t header = (last ? 1u : 0u) | (static_cast<std::uint32_t>(chunk) << 3);
    out.push_back(static_cast<char>(header & 0xFF));
    out.push_back(static_cast<char>((header >> 8) & 0xFF));
    out.push_back(static_cast<char>((header >> 16) & 0xFF));
    out.append(data.substr(position, chunk));
    position += chunk;
  } while (position < size);
  return out;
}

}
