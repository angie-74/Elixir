// Copyright 2026 Elixir Project Authors
// Licensed under the Apache License, Version 2.0
#ifndef ELIXIR_GRAPHICS_VULKAN_SHADER_RETARGET_H_
#define ELIXIR_GRAPHICS_VULKAN_SHADER_RETARGET_H_

#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

namespace elixir::vulkan {

inline constexpr std::uint32_t kTranslatedVertexBindings = 256;
inline constexpr std::uint32_t kTranslatedFragmentBindings = 512;
inline constexpr std::uint32_t kTranslatedBufferSet = 0;
inline constexpr std::uint32_t kTranslatedPictureSet = 1;
inline constexpr std::uint32_t kTranslatedSamplerSet = 2;

bool RetargetOwnShader(const std::uint32_t* words, std::size_t count, std::vector<std::uint32_t>* out,
                       std::string* why);

}

#endif
