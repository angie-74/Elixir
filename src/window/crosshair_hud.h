#pragma once

#include <windows.h>

#include <memory>
#include <vector>

#include "window/crosshair_style.h"

namespace elixir {

struct CrosshairBitmap {
  int width = 0;
  int height = 0;
  std::vector<unsigned char> pixels;
};

bool RenderCrosshair(const CrosshairStyle& style, float scale, CrosshairBitmap* result);

class CrosshairHud {
 public:
  CrosshairHud();
  ~CrosshairHud();
  CrosshairHud(const CrosshairHud&) = delete;
  CrosshairHud& operator=(const CrosshairHud&) = delete;

  void Update(HWND game, const CrosshairStyle& style);
  void Close();

 private:
  struct Impl;
  std::unique_ptr<Impl> impl_;
};

}
