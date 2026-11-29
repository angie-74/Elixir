// Copyright 2026 Elixir Project Authors
// Licensed under the Apache License, Version 2.0
#ifndef ELIXIR_GRAPHICS_VULKAN_LAST_PASS_H_
#define ELIXIR_GRAPHICS_VULKAN_LAST_PASS_H_

#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

#include "graphics/shader_names.h"

namespace elixir::vulkan {

struct ShaderLook {
  float sharpen = 0.0f;
  float vibrance = 0.0f;
  float contrast = 0.0f;
  float warmth = 0.0f;
  float vignette = 0.0f;

  bool Colour() const { return vibrance > 0.0f || contrast > 0.0f || warmth > 0.0f; }
  bool Any() const { return sharpen > 0.0f || vignette > 0.0f || Colour(); }
};

struct LastPassShape {
  bool linear = false;
  bool whole_view = false;
};

struct LastPassDone {
  bool sharpen = false;
  bool colour = false;
  bool vignette = false;

  bool Any() const { return sharpen || colour || vignette; }
};

ShaderLook ShaderLookFrom(const ShaderStrengths& strengths);
std::string ShaderLookText(const ShaderLook& look, const LastPassDone& done);

bool IsLastPassShader(std::string_view fragment_name);
LastPassShape LastPassShapeFor(std::string_view vertex_name, std::string_view fragment_name);

bool EditLastPass(const std::uint32_t* words, std::size_t count, const ShaderLook& look, const LastPassShape& shape,
                  std::vector<std::uint32_t>* edited, LastPassDone* done, std::string* why);

float ShaderSharpenStep(const ShaderLook& look, const float centre[3], const float around[4][3]);
void ShaderColour(const ShaderLook& look, float rgb[3]);
float ShaderVignette(const ShaderLook& look, float x, float y);

}

#endif
