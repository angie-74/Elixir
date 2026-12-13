#pragma once

#include <windows.h>

#include <memory>

#include "window/hud_settings.h"
#include "window/overlay_frame_history.h"

namespace elixir {

class MetricsHud final {
 public:
  MetricsHud();
  ~MetricsHud();
  MetricsHud(const MetricsHud&) = delete;
  MetricsHud& operator=(const MetricsHud&) = delete;

  void Update(HWND game, const HudSettings& style, const OverlayFrameHistory& history, double ping);
  void Close();

 private:
  struct Impl;
  std::unique_ptr<Impl> impl_;
};

}
