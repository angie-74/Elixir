// Copyright 2026 Elixir Project Authors
// Licensed under the Apache License, Version 2.0
#ifndef ELIXIR_GRAPHICS_VULKAN_WEATHER_H_
#define ELIXIR_GRAPHICS_VULKAN_WEATHER_H_

#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>

namespace elixir::vulkan {

enum class WeatherKind { kNone, kRain, kStorm, kSnow };
enum class WeatherDepth { kNone = 0, kPlain = 1, kManySampled = 2 };

inline constexpr std::size_t kWeatherSheets = 4;
inline constexpr std::size_t kWeatherBytes = 512;
inline constexpr std::size_t kWeatherUsedBytes = 480;
inline constexpr double kWeatherWrapSeconds = 3600.0;

WeatherKind WeatherKindFor(std::string_view sky);
const char* WeatherName(WeatherKind kind);

struct WeatherCode {
  const std::uint32_t* words = nullptr;
  std::size_t count = 0;
};

WeatherCode WeatherShader(WeatherKind kind, WeatherDepth depth);

struct WeatherView {
  double eye[3] = {0.0, 0.0, 0.0};
  double corner[3] = {0.0, 0.0, 0.0};
  double across[3] = {0.0, 0.0, 0.0};
  double down[3] = {0.0, 0.0, 0.0};
  double axis[3] = {0.0, 0.0, 0.0};
  double depth_scale = 0.0;
  double depth_offset = 0.0;
};

bool ReadWeatherView(const float view_projection[16], WeatherView* view, std::string* why);
void WeatherRay(const WeatherView& view, double u, double v, double ray[3]);
double WeatherReach(const WeatherView& view, double device_depth);

struct WeatherSheet {
  double radius = 0.0;
  double half_width = 0.0;
  double cell = 0.0;
  double period = 0.0;
  double length = 0.0;
  double speed = 0.0;
  double lean[2] = {0.0, 0.0};
  double drift[2] = {0.0, 0.0};
  double turn = 0.0;
  double alpha = 0.0;
  double keep = 0.0;
  double sway = 0.0;
};

void WeatherSheets(WeatherKind kind, const WeatherView& view, std::uint32_t height, WeatherSheet sheets[kWeatherSheets]);

void FillWeatherValues(WeatherKind kind, const WeatherView& view, double seconds, std::uint32_t width,
                       std::uint32_t height, unsigned char values[kWeatherBytes]);

}

#endif
