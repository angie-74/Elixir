#pragma once

#include <cstdint>
#include <string>
#include <tuple>

namespace elixir {

struct CrosshairLines {
  bool enabled = true;
  int length = 7;
  int vertical = 7;
  int thickness = 2;
  int gap = 4;
  int opacity = 100;
  bool linked = true;
  auto members() const { return std::tie(enabled, length, vertical, thickness, gap, opacity, linked); }
  bool operator==(const CrosshairLines& other) const { return members() == other.members(); }
  bool operator!=(const CrosshairLines& other) const { return !(*this == other); }
};

struct CrosshairStyle {
  bool enabled = false;
  bool use_image = false;
  std::wstring image_path;
  int image_size = 48;
  std::uint32_t rgb = 0x72ffbf;
  int opacity = 100;
  bool outline = true;
  int outline_width = 1;
  int outline_opacity = 75;
  bool dot = false;
  int dot_size = 3;
  int dot_opacity = 100;
  bool ring = false;
  int ring_radius = 10;
  int ring_width = 1;
  bool tee = false;
  int rotation = 0;
  int offset_x = 0;
  int offset_y = 0;
  CrosshairLines inner;
  CrosshairLines outer{false, 5, 5, 1, 15, 70, true};
  auto members() const {
    return std::tie(enabled, use_image, image_path, image_size, rgb, opacity, outline, outline_width, outline_opacity,
                    dot, dot_size, dot_opacity, ring, ring_radius, ring_width, tee, rotation, offset_x, offset_y, inner,
                    outer);
  }
  bool operator==(const CrosshairStyle& other) const { return members() == other.members(); }
  bool operator!=(const CrosshairStyle& other) const { return !(*this == other); }
};

}
