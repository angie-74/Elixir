#pragma once

#include <windows.h>

#include <array>
#include <string>

#include "graphics/shader_names.h"
#include "window/crosshair_style.h"
#include "window/hud_settings.h"

namespace elixir {

struct GameOverlayState {
  bool enabled = true;
  bool sky_light = false;
  bool reflect_everything = false;
  bool animations = true;
  CrosshairStyle crosshair;
  HudSettings hud;
  std::string sky;
  std::array<bool, kShaderCount> checked{};
  ShaderStrengths strength = [] {
    ShaderStrengths values{};
    values.fill(kShaderStrengthDefault);
    return values;
  }();
  UINT hotkey = VK_F2;
  UINT modifiers = 0;

  ShaderStrengths EffectiveStrengths() const {
    ShaderStrengths values{};
    if (enabled) {
      for (std::size_t i = 0; i < values.size(); ++i) {
        if (checked[i]) values[i] = std::clamp(strength[i], 0, kShaderStrengthMax);
      }
    }
    return values;
  }
};

inline bool IsOverlayShortcut(UINT hotkey, UINT modifiers) {
  if (modifiers & ~(MOD_SHIFT | MOD_CONTROL | MOD_ALT)) return false;
  if (hotkey == VK_F4 && (modifiers & MOD_ALT)) return false;
  if (hotkey >= VK_F1 && hotkey <= VK_F24) return true;
  return modifiers != 0 && ((hotkey >= 'A' && hotkey <= 'Z') || (hotkey >= '0' && hotkey <= '9'));
}

}
