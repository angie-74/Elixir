// Copyright 2026 Mocktail Project Authors
// Licensed under the Apache License, Version 2.0
//
// Adapted from Mocktail's include/mocktail/graphics/etc2_decoder.h.
// Modified by Elixir.
#ifndef ELIXIR_GRAPHICS_VULKAN_ETC2_DECODER_H_
#define ELIXIR_GRAPHICS_VULKAN_ETC2_DECODER_H_

#include <cstddef>
#include <cstdint>

namespace elixir::vulkan {

enum class EtcFormat {
  kEtc2Rgb8,
  kEtc2Rgb8A1,
  kEtc2Rgba8,
  kEacR11,
  kEacR11Signed,
  kEacRg11,
  kEacRg11Signed,
};

std::size_t EtcBlockBytes(EtcFormat format);

std::size_t EtcDecodedTexelBytes(EtcFormat format);

bool DecodeEtcImage(EtcFormat format, const std::uint8_t* source, std::size_t source_bytes,
                    std::uint32_t width, std::uint32_t height, std::uint8_t* destination,
                    std::size_t destination_bytes);

bool DecodeEtcImageBlockRows(EtcFormat format, const std::uint8_t* source,
                             std::size_t source_bytes, std::uint32_t width, std::uint32_t height,
                             std::uint32_t first_block_row, std::uint32_t block_row_count,
                             std::uint8_t* destination, std::size_t destination_bytes);

bool DecodeEtcImageBlockRowsPortable(EtcFormat format, const std::uint8_t* source,
                                     std::size_t source_bytes, std::uint32_t width, std::uint32_t height,
                                     std::uint32_t first_block_row, std::uint32_t block_row_count,
                                     std::uint8_t* destination, std::size_t destination_bytes);

bool EtcDecoderIsVectorized();

struct EtcDecodeJob {
  EtcFormat format = EtcFormat::kEtc2Rgb8;
  const std::uint8_t* source = nullptr;
  std::size_t source_bytes = 0;
  std::uint32_t width = 0;
  std::uint32_t height = 0;
  std::uint8_t* destination = nullptr;
  std::size_t destination_bytes = 0;
  bool ok = false;
};

inline constexpr std::uint64_t kEtcParallelMinimumBlocks = 32768;
inline constexpr unsigned kEtcMaximumDecodeThreads = 4;

using EtcBlockEncoder = void (*)(const EtcDecodeJob&, std::uint32_t, std::uint32_t);

void EncodeEtcRows(EtcDecodeJob& job, EtcBlockEncoder encoder);
void DecodeEtcJobs(EtcDecodeJob* jobs, std::size_t count, unsigned worker_count);

unsigned DecodeWorkerCount();

}

#endif
