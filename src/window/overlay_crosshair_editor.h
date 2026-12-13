#pragma once

#include <windows.h>
#include <d2d1.h>
#include <dwrite.h>
#include <memory>

#include "window/crosshair_style.h"

namespace elixir {

namespace overlay_ui {

float Ease(float progress);

struct Motion {
  float current = 0;
  float start = 0;
  float end = 0;
  ULONGLONG since = 0;
  float Update(ULONGLONG now, float goal, float duration, bool& dirty);
};

struct Canvas {
  ID2D1RenderTarget* target;
  ID2D1SolidColorBrush* brush;
  float opacity;

  ID2D1Brush* Ink(UINT32 color, float alpha = 1);
  void Fill(D2D1_RECT_F box, float radius, UINT32 color, float alpha = 1);
  void Outline(D2D1_RECT_F box, float radius, float alpha = .13f, float width = 1);
  void Dot(float x, float y, float radius, UINT32 color = 0xf8f8fa, float alpha = 1);
  void Line(float x, float y, float right, float bottom, UINT32 color, float alpha = 1, float width = 1);
  void Card(D2D1_RECT_F box, float radius = 23);
  void Mark(float x, float y, float progress, UINT32 color);
  void Check(float x, float y, float amount, float hover, float press);
  void Slider(float x, float y, float width, float value, float active, float hover, float press);
  void Pill(D2D1_RECT_F box, float radius);
  void Chip(D2D1_RECT_F box, float radius);
};

}

class OverlayCrosshairEditor {
 public:
  OverlayCrosshairEditor();
  ~OverlayCrosshairEditor();
  void SetOwner(HWND owner);
  void Draw(ID2D1RenderTarget* canvas, IDWriteFactory* writer, const CrosshairStyle& style,
            float opacity, bool animations);
  bool Mouse(UINT message, float x, float y, WPARAM w, CrosshairStyle& style);
  bool Key(UINT key, UINT modifiers, CrosshairStyle& style);
  bool Tick();

 private:
  struct Impl;
  std::unique_ptr<Impl> impl_;
};

}
