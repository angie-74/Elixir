// Copyright 2026 Elixir Project Authors
// Licensed under the Apache License, Version 2.0
#ifndef ELIXIR_LAUNCHER_CORE_ZSTD_READER_H_
#define ELIXIR_LAUNCHER_CORE_ZSTD_READER_H_

#include <cstddef>
#include <string>
#include <string_view>

namespace elixir::launcher {

inline constexpr std::size_t kZstdMaxOutput = 256u << 20;

bool ZstdDecode(std::string_view source, std::size_t max_output, std::string* out);

std::string ZstdStore(std::string_view data);

}

#endif
