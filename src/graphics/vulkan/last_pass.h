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
  float bloom = 0.0f;
  float motion_blur = 0.0f;

  bool Colour() const { return vibrance > 0.0f || contrast > 0.0f || warmth > 0.0f; }
  bool Plain() const { return sharpen > 0.0f || vignette > 0.0f || Colour(); }
  bool Joined() const { return bloom > 0.0f || motion_blur > 0.0f; }
  bool Any() const { return Plain() || Joined(); }
};

struct LastPassShape {
  bool linear = false;
  bool whole_view = false;
};

struct LastPassJoin {
  std::uint32_t set = 0;
  bool history = false;
  bool bloom = false;
  const std::uint32_t* weather = nullptr;
  std::size_t weather_words = 0;

  bool Weather() const { return weather != nullptr && weather_words != 0; }
  bool Any() const { return history || bloom || Weather(); }
};

inline constexpr std::uint32_t kJoinHistoryBinding = 0;
inline constexpr std::uint32_t kJoinBloomBinding = 1;
inline constexpr std::uint32_t kJoinDepthBinding = 2;
inline constexpr std::uint32_t kJoinWeatherBinding = 3;
inline constexpr std::uint32_t kJoinSceneBinding = 4;

struct LastPassDone {
  bool sharpen = false;
  bool colour = false;
  bool vignette = false;
  bool bloom = false;
  bool motion_blur = false;
  bool weather = false;

  bool Any() const { return sharpen || colour || vignette || bloom || motion_blur || weather; }
};

ShaderLook ShaderLookFrom(const ShaderStrengths& strengths);
std::string ShaderLookText(const ShaderLook& look, const LastPassDone& done);

bool IsLastPassShader(std::string_view fragment_name);
LastPassShape LastPassShapeFor(std::string_view vertex_name, std::string_view fragment_name);

bool EditLastPass(const std::uint32_t* words, std::size_t count, const ShaderLook& look, const LastPassShape& shape,
                  const LastPassJoin& join, std::vector<std::uint32_t>* edited, LastPassDone* done, std::string* why);

float ShaderSharpenStep(const ShaderLook& look, const float centre[3], const float around[4][3]);
void ShaderColour(const ShaderLook& look, float rgb[3]);
float ShaderVignette(const ShaderLook& look, float x, float y);

float ShaderMotionShown(const ShaderLook& look);
float ShaderMotionKept(const ShaderLook& look, double seconds);
float ShaderMotionStart(const ShaderLook& look);
float ShaderMotionRise(const ShaderLook& look);
float ShaderMotionMoved(const ShaderLook& look, const float now[3], const float then[3]);
float ShaderBloomThreshold(const ShaderLook& look);
float ShaderBloomKnee(const ShaderLook& look);
float ShaderBloomColour(const ShaderLook& look);
float ShaderBloomGain(const ShaderLook& look);
void ShaderJoin(const ShaderLook& look, const LastPassJoin& join, const float history[3], float moved,
                const float bloom[3], float stored[3]);

}

#endif
