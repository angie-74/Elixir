#ifndef ELIXIR_WINDOW_GAME_OVERLAY_H_
#define ELIXIR_WINDOW_GAME_OVERLAY_H_

#include <windows.h>

#include <functional>
#include <memory>
#include <string>

#include "window/game_overlay_state.h"
#include "window/overlay_frame_history.h"

namespace elixir {

class GameOverlay final {
 public:
  using Callback = std::function<void(const GameOverlayState&)>;
  using Blur = void (*)(float);

  explicit GameOverlay(Blur blur = nullptr);
  ~GameOverlay();
  GameOverlay(const GameOverlay&) = delete;
  GameOverlay& operator=(const GameOverlay&) = delete;

  bool Show(HWND game, const GameOverlayState& initial, Callback preview, Callback save);
  void Close();
  bool IsOpen() const;
  bool CapturingKey() const;
  void SetRegion(const std::wstring& value);
  void Tick(double fps = -1.0, double ping_ms = -1.0);
  const OverlayFrameHistory& History() const { return history_; }
  HWND hwnd() const;

 private:
  struct Impl;
  Blur blur_ = nullptr;
  OverlayFrameHistory history_;
  std::unique_ptr<Impl> impl_;
};

}

#endif
