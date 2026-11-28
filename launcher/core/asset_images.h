// Copyright 2026 Elixir Project Authors
// Licensed under the Apache License, Version 2.0
#ifndef ELIXIR_LAUNCHER_CORE_ASSET_IMAGES_H_
#define ELIXIR_LAUNCHER_CORE_ASSET_IMAGES_H_

#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace elixir::launcher {

inline constexpr std::uint32_t kMaxPictureSide = 8192;

struct Picture {
  std::uint32_t width = 0;
  std::uint32_t height = 0;
  std::vector<std::uint8_t> rgba;

  bool empty() const { return width == 0 || height == 0; }
};

bool DecodePicture(std::string_view bytes, Picture* out);
bool DecodePictureFile(const std::wstring& path, Picture* out);
std::string EncodePng(const Picture& picture);

Picture ResizePicture(const Picture& source, std::uint32_t width, std::uint32_t height);
Picture FitPicture(const Picture& source, std::uint32_t side);

}

#endif
