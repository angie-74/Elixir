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
constexpr UINT32 kHudAccents[] = {0x91dfba, 0xf8f8fa, 0x8bc6ff, 0xc4a6ff, 0xffc47a};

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
  int room_x = 0;
  int room_y = 0;
  int dpi = 0;
  bool operator==(const HudPosition& other) const {
    return x == other.x && y == other.y && room_x == other.room_x && room_y == other.room_y && dpi == other.dpi;
  }
};

struct HudSettings {
  std::array<bool, 4> enabled{};
  std::array<HudPosition, 4> positions{};
  bool visible = true;
  bool graph = true;
  bool icons = true;
  bool compact = false;
  bool snap = true;
  int grid = 16;
  int style = 0;
  int accent = 0;
  int opacity = 70;
  int scale = 100;

  bool Any() const { return std::any_of(enabled.begin(), enabled.end(), [](bool on) { return on; }); }
  bool operator==(const HudSettings& other) const {
    return enabled == other.enabled && positions == other.positions && visible == other.visible && graph == other.graph &&
           opacity == other.opacity && scale == other.scale && icons == other.icons && compact == other.compact &&
           snap == other.snap && grid == other.grid && style == other.style && accent == other.accent;
  }
};

inline int HudWidth(HudMetric metric, const HudSettings& hud) {
  int width = HudWidth(metric, hud.graph);
  if (hud.compact && metric == HudMetric::Ping) width -= 24;
  if (hud.compact && metric == HudMetric::FrameTime) width -= 34;
  if (!hud.icons && !(metric == HudMetric::Fps && hud.graph)) width -= 22;
  return width;
}

inline int HudGridStep(const HudSettings& hud, UINT dpi) {
  return std::max(1, MulDiv(hud.grid, dpi ? dpi : 96, 96));
}

inline int SnapHudAxis(int value, int room, int step) {
  if (room <= 0) return 0;
  if (value >= room - step / 2) return room;
  if (value <= step / 2) return 0;
  if (std::abs(value - room / 2) <= step / 2) return room / 2;
  return std::min(room, ((value + step / 2) / step) * step);
}

inline bool IsHudShortcut(UINT key, UINT modifiers) {
  return key == 'H' && modifiers == (MOD_CONTROL | MOD_SHIFT);
}

struct HudLayout {
  float scale = 1;
  std::array<RECT, 4> boxes{};
};

inline HudPosition HudPositionAt(int x, int y, int width, int height, const RECT& box, UINT dpi = 96) {
  const auto coord = [](int value, int room) {
    return static_cast<int>(std::round(kHudUnits * std::clamp(value / static_cast<double>(std::max(1, room)), 0., 1.)));
  };
  const int horizontal = std::max(0L, width - (box.right - box.left));
  const int vertical = std::max(0L, height - (box.bottom - box.top));
  return {coord(x, horizontal), coord(y, vertical), horizontal, vertical, static_cast<int>(dpi ? dpi : 96)};
}

inline int HudAxis(int coord, int old_room, int new_room, int initial_dpi, UINT dpi) {
  if (new_room <= 0) return 0;
  const double fraction = double(coord) / kHudUnits;
  if (old_room <= 0 || initial_dpi <= 0) return static_cast<int>(std::lround(fraction * new_room));
  const double anchor = fraction < 1. / 3 ? 0 : fraction > 2. / 3 ? 1 : .5;
  const double offset = (fraction - anchor) * old_room * (dpi ? dpi : 96) / initial_dpi;
  return std::clamp(static_cast<int>(std::lround(new_room * anchor + offset)), 0, new_room);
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
      const int w = px(HudWidth(static_cast<HudMetric>(i), settings));
      const int right = width - w;
      const int x = automatic ? std::max(0, right - padding) : HudAxis(pos.x, pos.room_x, right, pos.dpi, dpi);
      const int y = automatic ? std::min(bottom, padding) : HudAxis(pos.y, pos.room_y, bottom, pos.dpi, dpi);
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
