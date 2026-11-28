// Copyright 2026 Elixir Project Authors
// Licensed under the Apache License, Version 2.0
#ifndef ELIXIR_LAUNCHER_CORE_ETC2_WRITER_H_
#define ELIXIR_LAUNCHER_CORE_ETC2_WRITER_H_

#include <cstddef>
#include <cstdint>
#include <string>

namespace elixir::launcher {

enum class Etc2Layout { kRgb8, kRgba8 };

std::size_t Etc2DataBytes(Etc2Layout layout, std::uint32_t width, std::uint32_t height);

std::string EncodeEtc2(Etc2Layout layout, const std::uint8_t* rgba, std::uint32_t width, std::uint32_t height);

}

#endif
