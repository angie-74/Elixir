#pragma once

#include <windows.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <limits>

namespace elixir {

enum class HudMetric { Fps, Ping, FrameTime, Clock };

constexpr int kHudHeight = 36;
constexpr int kHudUnits = 10000;

constexpr int HudWidth(HudMetric metric, bool graph) {
  switch (metric) {
    case HudMetric::Fps: return graph ? 148 : 90;
    case HudMetric::Ping: return 112;
    case HudMetric::FrameTime: return 124;
    case HudMetric::Clock: return 94;
  }
  return 0;
}

struct HudPosition {
  int x = -1;
  int y = -1;
  bool operator==(const HudPosition& other) const { return x == other.x && y == other.y; }
};

struct HudSettings {
  std::array<bool, 4> enabled{};
  std::array<HudPosition, 4> positions{};
  bool visible = true;
  bool graph = true;
  int opacity = 70;
  int scale = 100;

  bool Any() const { return std::any_of(enabled.begin(), enabled.end(), [](bool on) { return on; }); }
  bool operator==(const HudSettings& other) const {
    return enabled == other.enabled && positions == other.positions && visible == other.visible && graph == other.graph &&
           opacity == other.opacity && scale == other.scale;
  }
};

inline bool IsHudShortcut(UINT key, UINT modifiers) {
  return key == 'H' && modifiers == (MOD_CONTROL | MOD_SHIFT);
}

struct HudLayout {
  float scale = 1;
  std::array<RECT, 4> boxes{};
};

inline HudPosition HudPositionAt(int x, int y, int width, int height, const RECT& box) {
  const auto coord = [](int value, int room) {
    return static_cast<int>(std::round(kHudUnits * std::clamp(value / static_cast<double>(std::max(1, room)), 0., 1.)));
  };
  return {coord(x, width - (box.right - box.left)), coord(y, height - (box.bottom - box.top))};
}

inline HudLayout LayoutHud(const HudSettings& settings, int width, int height, UINT dpi) {
  HudLayout layout;
  if (width < 1 || height < 1) return layout;
  layout.scale = std::min({std::clamp(settings.scale, 75, 150) * (dpi ? dpi : 96) / 9600.f,
                           width / 154.f, height / 172.f});
  const auto px = [&](int value) { return static_cast<int>(std::ceil(value * layout.scale)); };
  const int gap = px(6);
  const int padding = px(16);
  const int h = px(kHudHeight);
  const int bottom = height - h;
  std::array<RECT, 4> placed{};
  int count = 0;
  for (bool automatic : {false, true}) {
    for (int i = 0; i < 4; ++i) {
      const auto pos = settings.positions[i];
      if (!settings.enabled[i] || (pos.x < 0 || pos.y < 0) != automatic) continue;
      const int w = px(HudWidth(static_cast<HudMetric>(i), settings.graph));
      const int right = width - w;
      const int x = automatic ? std::max(0, right - padding) : std::lround(right * pos.x / double(kHudUnits));
      const int y = automatic ? std::min(bottom, padding) : std::lround(bottom * pos.y / double(kHudUnits));
      std::array<int, 9> xs{x, 0, right}, ys{y, 0, bottom};
      for (int j = 0; j < count; ++j) {
        xs[3 + 2 * j] = placed[j].left - gap - w;
        xs[4 + 2 * j] = placed[j].right + gap;
        ys[3 + 2 * j] = placed[j].top - gap - h;
        ys[4 + 2 * j] = placed[j].bottom + gap;
      }
      auto nearest = std::numeric_limits<double>::max();
      RECT result{x, y, x + w, y + h};
      for (int yi = 0; yi < 3 + count * 2 && nearest > 0; ++yi) {
        for (int xi = 0; xi < 3 + count * 2; ++xi) {
          const int a = xs[xi], b = ys[yi];
          if (a < 0 || b < 0 || a > right || b > bottom) continue;
          bool clear = true;
          for (int j = 0; j < count; ++j) {
            const RECT& r = placed[j];
            if (a < r.right + gap && a + w + gap > r.left && b < r.bottom + gap && b + h + gap > r.top) clear = false;
          }
          if (!clear) continue;
          const double cost = (a - x) * double(a - x) * (automatic ? 4 : 1) + (b - y) * double(b - y);
          if (cost >= nearest) continue;
          result = {a, b, a + w, b + h};
          nearest = cost;
        }
      }
      layout.boxes[i] = placed[count++] = result;
    }
  }
  return layout;
}

}
