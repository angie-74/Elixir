#include "window/overlay_crosshair_editor.h"

#include <commdlg.h>
#include <wrl/client.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <filesystem>
#include <vector>

#include "window/crosshair_hud.h"

namespace elixir {
namespace {

using Microsoft::WRL::ComPtr;
using Box = D2D1_RECT_F;
constexpr unsigned White = 0xf8f8fa;
constexpr unsigned Grey = 0xc0c0c6;
constexpr unsigned CardColor = 0x0e0e12;
constexpr unsigned Dark = 0x101014;
constexpr unsigned Palette[] = {0xffffff, 0x121212, 0xff4e65, 0xff9f4b, 0xffe155,
                                0x72ffbf, 0x3de4ff, 0x77aaff, 0xdb83ff, 0xff8abc};
enum Id {
  Enable,
  Background,
  LineMode,
  DotMode,
  RingMode,
  Precision,
  Chevron,
  ColourTab,
  InnerTab,
  OuterTab,
  DetailTab,
  ImageTab,
  Red,
  Green,
  Blue,
  Alpha,
  Outline,
  Border,
  BorderAlpha,
  Lines,
  Length,
  Link,
  Height,
  Width,
  Gap,
  LineAlpha,
  Dot,
  DotSize,
  DotAlpha,
  Ring,
  Radius,
  RingWidth,
  Tee,
  Image,
  Browse,
  Size,
  Rotation,
  Horizontal,
  Vertical,
  FirstColour
};

Box Bounds(float x, float y, float width, float height) {
  return {x, y, x + width, y + height};
}

struct Hit {
  int id;
  Box box;
  int low = 0;
  int high = 0;
  bool Slider() const { return high > low; }
};

CrosshairStyle Preset(int id) {
  CrosshairStyle s;
  s.enabled = true;
  if (id == DotMode) {
    s.inner.enabled = false;
    s.dot = true;
    s.dot_size = 5;
    s.rgb = 0xffe155;
  } else if (id == RingMode) {
    s.inner.enabled = false;
    s.ring = true;
    s.ring_radius = 7;
    s.dot = true;
    s.rgb = 0xffffff;
  } else if (id == Precision) {
    s.inner = {true, 5, 5, 1, 2, 100, true};
    s.outer = {true, 5, 5, 1, 11, 80, true};
    s.rgb = 0x3de4ff;
  } else if (id == Chevron) {
    s.tee = true;
    s.inner = {true, 9, 7, 2, 2, 100, false};
    s.rgb = 0xff4e65;
  }
  return s;
}

}

namespace overlay_ui {

float Ease(float progress) {
  const float t = std::clamp(progress, 0.f, 1.f);
  float u = t;
  for (int i = 0; i < 4; ++i) {
    const float x = u * (.6f + u * (-.51f + .91f * u));
    const float dx = .6f + u * (-1.02f + 2.73f * u);
    u = std::clamp(u - (x - t) / dx, 0.f, 1.f);
  }
  return u * (2.25f + u * (-1.5f + .25f * u));
}

float Motion::Update(ULONGLONG now, float goal, float duration, bool& dirty) {
  if (goal != end) {
    start = current;
    end = goal;
    since = now;
  }
  if (current == end) return current;
  const float t = duration > 0 ? (now - since) / duration : 1;
  current = t >= 1 ? end : start + (end - start) * Ease(t);
  dirty = true;
  return current;
}

ID2D1Brush* Canvas::Ink(UINT32 color, float alpha) {
  brush->SetColor(D2D1::ColorF(color, std::clamp(opacity * alpha, 0.f, 1.f)));
  return brush;
}

void Canvas::Fill(Box box, float radius, UINT32 color, float alpha) {
  target->FillRoundedRectangle({box, radius, radius}, Ink(color, alpha));
}

void Canvas::Outline(Box box, float radius, float alpha, float width) {
  target->DrawRoundedRectangle({box, radius, radius}, Ink(0xffffff, alpha), width);
}

void Canvas::Dot(float x, float y, float radius, UINT32 color, float alpha) {
  target->FillEllipse({{x, y}, radius, radius}, Ink(color, alpha));
}

void Canvas::Line(float x, float y, float right, float bottom, UINT32 color, float alpha, float width) {
  target->DrawLine({x, y}, {right, bottom}, Ink(color, alpha), width);
}

void Canvas::Card(Box box, float radius) {
  for (int i = 6; i > 0; --i) {
    const float blur = 2.8f * i;
    const float offset = 2 + blur * .5f;
    Fill({box.left - blur, box.top + offset - blur, box.right + blur, box.bottom + offset + blur},
         radius + blur, 0, .046f);
  }
  Fill(box, radius, CardColor, radius >= 26 ? .61f : .74f);
  Outline(box, radius);
  target->PushAxisAlignedClip({box.left, box.top - 1, box.right, box.top + radius}, D2D1_ANTIALIAS_MODE_ALIASED);
  Outline(box, radius, .075f);
  target->PopAxisAlignedClip();
}

void Canvas::Pill(Box box, float radius) {
  Fill(box, radius, 0, .25f);
  Outline(box, radius, .105f);
}

void Canvas::Chip(Box box, float radius) {
  Fill({box.left - 1, box.top + 1, box.right + 1, box.bottom + 2}, radius + 1, 0, .18f);
  Fill(box, radius, 0xffffff, .90f);
  Outline(box, radius, .38f);
}

void Canvas::Mark(float x, float y, float progress, UINT32 color) {
  if (progress <= 0) return;
  const float a = std::min(1.f, progress * 3);
  const float b = std::max(0.f, (progress - 1.f / 3) * 1.5f);
  const float mid_x = x - 1.9f, mid_y = y + 3.3f;
  Line(x - 5.1f, y, x - 5.1f + 3.2f * a, y + 3.3f * a, color, 1, 1.9f);
  Dot(x - 5.1f, y, .95f, color);
  if (b > 0) {
    Dot(mid_x, mid_y, .95f, color);
    Line(mid_x, mid_y, mid_x + 7.2f * b, mid_y - 7.25f * b, color, 1, 1.9f);
    Dot(mid_x + 7.2f * b, mid_y - 7.25f * b, .95f, color);
  }
}

void Canvas::Check(float x, float y, float amount, float hover, float press) {
  const float radius = 9.5f * (1 - press * .13f);
  const auto area = [&](float r) { return Box{x - r, y - r, x + r, y + r}; };
  if (hover > 0) Fill(area(radius + 4), 9, White, .054f * hover);
  if (press > 0) Outline(area(radius + 5 * (1 - press)), 8, .36f * press);
  Fill(area(radius), 5.5f, White, .036f + .037f * hover);
  Outline(area(radius), 5.5f, (.43f + .31f * hover) * (1 - amount));
  if (amount <= 0) return;
  const float fill = std::min(1.f, amount * 1.8f);
  const float pop = 1.15f * amount * (1 - amount);
  Fill(area(radius * (.55f + .45f * fill + pop)), 5.5f, 0xf4f4f7, fill);
  Mark(x, y, Ease((amount - .21f) / .79f), 0x161619);
}

void Canvas::Slider(float x, float y, float width, float value, float active, float hover, float press) {
  const float thumb = x + width * value;
  const float radius = (8.f + active) * (1 + hover * .06f - press * .12f);
  const auto track = Bounds(x, y - 3, width, 6);
  Fill(track, 3, White, .14f);
  Outline(track, 3, .036f);
  if (thumb > x) Fill(Bounds(x, y - 3, thumb - x, 6), 3, 0xf2f2f5, .28f + .72f * active);
  if (hover > 0) Dot(thumb, y, radius + 5, White, .08f * hover);
  Dot(thumb, y + 1.5f, radius + 1, 0, .28f);
  Dot(thumb, y, radius, 0xd4d4dc, .68f + .32f * active);
  Dot(thumb, y - .6f, radius - .55f, 0xfafafb, .07f + .91f * active);
}

}

struct OverlayCrosshairEditor::Impl {
  HWND owner{};
  int page = ColourTab;
  int hot = -1;
  int pressed = -1;
  int focus = -1;
  int background = 0;
  bool keyboard = false;
  bool animate = true;
  bool dirty = true;
  std::vector<Hit> controls;
  std::array<float, 64> hover{};
  std::array<float, 64> toggled{};
  std::array<float, 64> press{};
  std::array<overlay_ui::Motion, 64> sliders{};
  std::array<bool, 64> seen{};
  overlay_ui::Motion thumb_left, thumb_right;
  ULONGLONG last = 0;
  float progress = 1;
  std::wstring warning;
  std::array<ComPtr<IDWriteTextFormat>, 3> fonts;
  CrosshairBitmap bitmap;
  CrosshairStyle previous;
  bool cached = false;
  ComPtr<ID2D1SolidColorBrush> brush;
  ID2D1RenderTarget* target{};
  float opacity = 1;

  overlay_ui::Canvas Paint() { return {target, brush.Get(), opacity}; }

  ID2D1Brush* Ink(unsigned colour, float alpha = 1) {
    brush->SetColor(D2D1::ColorF(colour, std::clamp(alpha * opacity, 0.f, 1.f)));
    return brush.Get();
  }
  void Fill(Box box, float radius, unsigned colour, float alpha = 1) {
    target->FillRoundedRectangle({box, radius, radius}, Ink(colour, alpha));
  }
  void Stroke(Box box, float radius, float alpha = .1f) {
    target->DrawRoundedRectangle({box, radius, radius}, Ink(White, alpha), 1.f);
  }
  void Text(const std::wstring& s, Box box, int face = 1, unsigned color = White,
            DWRITE_TEXT_ALIGNMENT align = DWRITE_TEXT_ALIGNMENT_LEADING) {
    auto* font = fonts[face].Get();
    font->SetTextAlignment(align);
    target->DrawTextW(s.data(), static_cast<UINT32>(s.size()), font, box, Ink(color), D2D1_DRAW_TEXT_OPTIONS_CLIP);
  }
  void Label(const std::wstring& s, Box box, int face = 1, unsigned colour = White) {
    Text(s, box, face, colour, DWRITE_TEXT_ALIGNMENT_CENTER);
  }
  void Control(int id, Box box, int low = 0, int high = 0) {
    controls.push_back({id, box, low, high});
    if (keyboard && id == focus) Stroke({box.left - 2, box.top - 2, box.right + 2, box.bottom + 2}, 8, .76f);
  }
  void Check(int id, Box box, const wchar_t* name, bool on) {
    Control(id, box);
    Text(name, {box.left, box.top, box.right - 25, box.bottom});
    const float over = keyboard && focus == id ? 1.f : hover[id];
    Paint().Check(box.right - 9.5f, (box.top + box.bottom) * .5f, toggled[id], over, press[id]);
    if (toggled[id] != static_cast<float>(on)) dirty = true;
  }
  void Slide(int id, float y, const wchar_t* name, int current, int low, int high, const wchar_t* unit = L"") {
    Control(id, Bounds(514, y - 16, 258, 32), low, high);
    Text(name, Bounds(329, y - 16, 180, 32));
    const float goal = static_cast<float>(current - low) / (high - low);
    const float duration = animate && seen[id] && pressed != id ? 155.f : 0.f;
    const float value = sliders[id].Update(last, goal, duration, dirty);
    seen[id] = true;
    const float over = keyboard && focus == id ? 1.f : hover[id];
    Paint().Slider(524, y, 238, value, 1, over, press[id]);
    Fill(Bounds(784, y - 14, 62, 28), 8, White, .05f + .075f * over);
    Stroke(Bounds(784, y - 14, 62, 28), 8, .07f);
    Label(std::to_wstring(current) + unit, Bounds(784, y - 14, 62, 28), 0);
  }

  void DrawPreview(const CrosshairStyle& style) {
    Text(L"Crosshair", Bounds(20, 80, 142, 37), 2);
    Check(Enable, Bounds(179, 82, 88, 32), L"Enabled", style.enabled);
    const auto area = Bounds(19, 129, 250, 192);
    constexpr unsigned fills[] = {0x24242a, 0xcbcbd1, 0x42627a};
    Fill(area, 13, fills[background]);
    target->PushAxisAlignedClip(area, D2D1_ANTIALIAS_MODE_ALIASED);
    if (background == 2) {
      target->FillEllipse({{68, 320}, 184, 96}, Ink(0x26443e));
      target->FillEllipse({{245, 338}, 139, 135}, Ink(0x192d32));
    } else {
      for (int k = -5; k <= 5; ++k) {
        const float delta = 24.f * k;
        target->DrawLine({144 + delta, 129}, {144 + delta, 321}, Ink(background ? Dark : White, .07f));
        target->DrawLine({19, 225 + delta}, {269, 225 + delta}, Ink(background ? Dark : White, .07f));
      }
    }
    CrosshairStyle sample = style;
    sample.enabled = true;
    sample.offset_x = sample.offset_y = 0;
    if (!cached || previous != sample) {
      previous = sample;
      cached = true;
      bitmap = {};
      if (!RenderCrosshair(sample, 1.f, &bitmap)) bitmap = {};
    }
    if (bitmap.width && bitmap.height && !bitmap.pixels.empty()) {
      ComPtr<ID2D1Bitmap> image;
      const auto props =
          D2D1::BitmapProperties(D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED));
      if (SUCCEEDED(target->CreateBitmap(D2D1::SizeU(bitmap.width, bitmap.height), bitmap.pixels.data(),
                                         bitmap.width * 4, props, &image))) {
        const float fit = std::min(1.f, 167.f / std::max(bitmap.width, bitmap.height));
        float w = bitmap.width * fit, h = bitmap.height * fit;
        const float x = std::clamp(144.f + style.offset_x * fit, area.left + w * .5f, area.right - w * .5f);
        const float y = std::clamp(225.f + style.offset_y * fit, area.top + h * .5f, area.bottom - h * .5f);
        target->DrawBitmap(image.Get(), Bounds(std::round(x - w / 2), std::round(y - h / 2), w, h), opacity);
      }
    } else
      Label(L"No image available", area, 1, Grey);
    target->PopAxisAlignedClip();
    Stroke(area, 13, .14f);
    Control(Background, Bounds(19, 330, 250, 34));
    Fill(Bounds(19, 330, 250, 34), 10, White, .06f + .06f * hover[Background]);
    Label(background == 0   ? L"Background  ·  Dark"
          : background == 1 ? L"Background  ·  Light"
                            : L"Background  ·  Landscape",
          Bounds(19, 330, 250, 34));
    Text(L"Presets", Bounds(20, 374, 245, 28));
    for (int id = LineMode; id <= Chevron; ++id) {
      const float x = 19 + (id - LineMode) * 51.f;
      const auto box = Bounds(x, 410, 46, 44);
      Control(id, box);
      Fill(box, 10, White, .06f + .085f * hover[id]);
      auto preset = Preset(id);
      Stroke(box, 10, .045f + .15f * hover[id]);
      const float cx = x + 23, cy = 432 - 1.5f * hover[id] + 2.f * press[id];
      if (preset.inner.enabled) {
        for (int direction : {-1, 1}) {
          const float a = id == Precision ? 2.f : 4.f;
          target->DrawLine({cx + direction * a, cy}, {cx + direction * 10, cy}, Ink(preset.rgb),
                           preset.inner.thickness);
          if (!(preset.tee && direction < 0))
            target->DrawLine({cx, cy + direction * a}, {cx, cy + direction * 10}, Ink(preset.rgb),
                             preset.inner.thickness);
        }
      }
      if (preset.dot) target->FillEllipse({{cx, cy}, 2.5f, 2.5f}, Ink(preset.rgb));
      if (preset.ring) target->DrawEllipse({{cx, cy}, 9, 9}, Ink(preset.rgb), 1.5f);
    }
    Label(L"Select a preset to start over", Bounds(16, 456, 255, 30), 0, Grey);
  }
  void DrawPage(const CrosshairStyle& s) {
    static constexpr const wchar_t* names[] = {L"Color", L"Inner lines", L"Outer lines", L"Shape", L"Image & offset"};
    static constexpr float starts[] = {324, 408, 513, 616, 697, 852};
    Paint().Pill(Bounds(320, 84, 536, 41), 20.5f);
    const int active = page - ColourTab;
    const float duration = animate && thumb_left.current > 0 ? 320.f : 0.f;
    const Box chip{thumb_left.Update(last, starts[active], duration, dirty), 88,
                   thumb_right.Update(last, starts[active + 1], duration, dirty), 121};
    for (int i = 0; i < 5; ++i) {
      Box box{starts[i], 88, starts[i + 1], 121};
      Control(ColourTab + i, box);
      Fill(box, 16.5f, White, hover[ColourTab + i] * .08f);
      Label(names[i], box, 1, White);
    }
    Paint().Chip(chip, 16.5f);
    target->PushAxisAlignedClip(chip, D2D1_ANTIALIAS_MODE_ALIASED);
    for (int i = 0; i < 5; ++i) Label(names[i], {starts[i], 88, starts[i+1], 121}, 1, Dark);
    target->PopAxisAlignedClip();
    const float saved = opacity;
    opacity *= .36f + .64f * progress;
    D2D1_MATRIX_3X2_F origin{};
    target->GetTransform(&origin);
    target->SetTransform(D2D1::Matrix3x2F::Translation(0, 5 * (1 - progress)) * origin);
    if (page == ColourTab) {
      for (int i = 0; i < 10; ++i) {
        const float x = 331.f + 52.f * i;
        Control(FirstColour + i, Bounds(x, 145, 42, 35));
        const float lift = -1.5f * hover[FirstColour + i] + 2 * press[FirstColour + i];
        Fill(Bounds(x, 145 + lift, 42, 35), 10, Palette[i]);
        Stroke(Bounds(x - 2, 143 + lift, 46, 39), 12, s.rgb == Palette[i] ? 1.f : .1f + hover[FirstColour + i] * .65f);
      }
      Slide(Red, 213, L"Red", s.rgb >> 16, 0, 255);
      Slide(Green, 255, L"Green", (s.rgb >> 8) & 255, 0, 255);
      Slide(Blue, 297, L"Blue", s.rgb & 255, 0, 255);
      Slide(Alpha, 339, L"Opacity", s.opacity, 0, 100, L"%");
      Check(Outline, Bounds(329, 366, 515, 32), L"Outline", s.outline);
      Slide(Border, 421, L"Outline width", s.outline_width, 1, 6, L" px");
      Slide(BorderAlpha, 463, L"Outline opacity", s.outline_opacity, 0, 100, L"%");
    } else if (page == InnerTab || page == OuterTab) {
      const auto& l = page == InnerTab ? s.inner : s.outer;
      Check(Lines, Bounds(329, 144, 515, 34), page == InnerTab ? L"Show inner lines" : L"Show outer lines", l.enabled);
      Check(Link, Bounds(329, 189, 515, 34), L"Match horizontal and vertical lengths", l.linked);
      Slide(Length, 257, L"Horizontal length", l.length, 1, 40, L" px");
      Slide(Height, 306, L"Vertical length", l.linked ? l.length : l.vertical, 1, 40, L" px");
      Slide(Width, 355, L"Thickness", l.thickness, 1, 12, L" px");
      Slide(Gap, 404, L"Center gap", l.gap, 0, 45, L" px");
      Slide(LineAlpha, 453, L"Line opacity", l.opacity, 0, 100, L"%");
    } else if (page == DetailTab) {
      Check(Dot, Bounds(329, 143, 515, 32), L"Center dot", s.dot);
      Slide(DotSize, 201, L"Dot size", s.dot_size, 1, 30, L" px");
      Slide(DotAlpha, 244, L"Dot opacity", s.dot_opacity, 0, 100, L"%");
      Check(Ring, Bounds(329, 270, 515, 32), L"Center ring", s.ring);
      Slide(Radius, 329, L"Ring radius", s.ring_radius, 2, 48, L" px");
      Slide(RingWidth, 372, L"Ring thickness", s.ring_width, 1, 10, L" px");
      Check(Tee, Bounds(329, 399, 515, 32), L"T shape", s.tee);
      Slide(Rotation, 459, L"Rotation", s.rotation, -180, 180, L"°");
    } else {
      Check(Image, Bounds(329, 144, 515, 32), L"Use a custom image", s.use_image);
      Control(Browse, Bounds(327, 188, 519, 52));
      Fill(Bounds(327, 188, 519, 52), 10, White, .055f + .06f * hover[Browse]);
      Stroke(Bounds(327, 188, 519, 52), 10, .13f);
      const auto file = std::filesystem::path(s.image_path).filename().wstring();
      Text(file.empty() ? L"PNG, JPEG or BMP" : file.substr(0, 32), Bounds(341, 188, 360, 52), 1,
           file.empty() ? Grey : White);
      Label(L"Choose file", Bounds(731, 188, 114, 52));
      Slide(Size, 277, L"Image size", s.image_size, 8, 256, L" px");
      Slide(Rotation, 319, L"Rotation", s.rotation, -180, 180, L"°");
      Slide(Horizontal, 361, L"Horizontal offset", s.offset_x, -160, 160, L" px");
      Slide(Vertical, 403, L"Vertical offset", s.offset_y, -160, 160, L" px");
      Text(warning.empty() ? L"Offset and rotation apply to every style." : warning, Bounds(329, 435, 516, 42), 0,
           Grey);
    }
    target->SetTransform(origin);
    opacity = saved;
  }

  void Draw(ID2D1RenderTarget* canvas, IDWriteFactory* writer, const CrosshairStyle& s, float fade, bool animations) {
    if (!canvas || !writer) return;
    target = canvas;
    if (FAILED(canvas->CreateSolidColorBrush(D2D1::ColorF(White), brush.ReleaseAndGetAddressOf()))) return;
    constexpr float sizes[] = {12, 14, 21};
    for (int i = 0; i < 3; ++i) {
      if (fonts[i]) continue;
      if (FAILED(writer->CreateTextFormat(
              L"Segoe UI", nullptr, i ? DWRITE_FONT_WEIGHT_SEMI_BOLD : DWRITE_FONT_WEIGHT_NORMAL,
              DWRITE_FONT_STYLE_NORMAL, DWRITE_FONT_STRETCH_NORMAL, sizes[i], L"en-us", &fonts[i])))
        return;
      fonts[i]->SetWordWrapping(DWRITE_WORD_WRAPPING_NO_WRAP);
      fonts[i]->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
    }
    opacity = fade;
    controls.clear();
    const auto now = GetTickCount64();
    animate = animations;
    const float dt = !animate || !last ? 1000.f : std::min(35.f, static_cast<float>(now - last));
    last = now;
    dirty = false;
    const auto ease = [&](float& value, float goal, float duration) {
      if (value == goal) return;
      value += std::clamp(goal - value, -dt / duration, dt / duration);
      dirty = true;
    };
    for (int i = 0; i < static_cast<int>(hover.size()); ++i) {
      ease(hover[i], hot == i ? 1.f : 0.f, 140);
      ease(press[i], pressed == i ? 1.f : 0.f, pressed == i ? 70.f : 200.f);
    }
    const auto toggle = [&](int id, bool on) { ease(toggled[id], on ? 1.f : 0.f, on ? 245.f : 175.f); };
    toggle(Enable, s.enabled);
    toggle(Outline, s.outline);
    toggle(Dot, s.dot);
    toggle(Ring, s.ring);
    toggle(Tee, s.tee);
    toggle(Lines, page == OuterTab ? s.outer.enabled : s.inner.enabled);
    toggle(Link, page == OuterTab ? s.outer.linked : s.inner.linked);
    toggle(Image, s.use_image);
    ease(progress, 1, 165);
    for (const Box card : {Bounds(0, 68, 288, 426), Bounds(304, 68, 568, 426)}) {
      Paint().Card(card);
    }
    DrawPreview(s);
    DrawPage(s);
    brush.Reset();
    target = nullptr;
  }

  bool BrowseImage(CrosshairStyle& s) {
    std::vector<wchar_t> file(32768);
    OPENFILENAMEW prompt{};
    prompt.lStructSize = sizeof(prompt);
    prompt.hwndOwner = owner;
    prompt.lpstrFile = file.data();
    prompt.nMaxFile = static_cast<DWORD>(file.size());
    prompt.lpstrFilter = L"Crosshair images\0*.png;*.jpg;*.jpeg;*.bmp\0\0";
    prompt.lpstrTitle = L"Choose a crosshair image";
    prompt.Flags = OFN_FILEMUSTEXIST | OFN_PATHMUSTEXIST | OFN_NOCHANGEDIR | OFN_DONTADDTORECENT | OFN_EXPLORER;
    if (!GetOpenFileNameW(&prompt)) return false;
    CrosshairStyle candidate = s;
    candidate.image_path = file.data();
    candidate.enabled = candidate.use_image = true;
    CrosshairBitmap check;
    if (!RenderCrosshair(candidate, .5f, &check)) {
      warning = L"Couldn’t load this image. Choose another file.";
      return false;
    }
    warning.clear();
    s = std::move(candidate);
    return true;
  }

  bool Activate(int id, CrosshairStyle& s) {
    dirty = true;
    if (id >= ColourTab && id <= ImageTab) {
      page = id;
      progress = animate ? .1f : 1.f;
      return false;
    }
    if (id >= LineMode && id <= Chevron) {
      const auto path = s.image_path;
      s = Preset(id);
      s.image_path = path;
      return true;
    }
    if (id == Background) {
      background = (background + 1) % 3;
      return false;
    }
    if (id == Enable) {
      s.enabled = !s.enabled;
      return true;
    }
    if (id == Image && s.use_image) {
      s.use_image = false;
      return true;
    }
    if (id == Browse || (id == Image && s.image_path.empty())) return BrowseImage(s);
    if (id == Image) {
      s.enabled = s.use_image = true;
      return true;
    }
    if (id >= FirstColour && id < FirstColour + 10) {
      s.rgb = Palette[id - FirstColour];
      s.enabled = true;
      s.use_image = false;
      return true;
    }
    auto& lines = page == OuterTab ? s.outer : s.inner;
    switch (id) {
      case Lines:
        lines.enabled = !lines.enabled;
        break;
      case Link:
        lines.linked = !lines.linked;
        if (lines.linked) lines.vertical = lines.length;
        break;
      case Dot:
        s.dot = !s.dot;
        break;
      case Ring:
        s.ring = !s.ring;
        break;
      case Tee:
        s.tee = !s.tee;
        break;
      case Outline:
        s.outline = !s.outline;
        break;
      default:
        return false;
    }
    s.enabled = true;
    s.use_image = false;
    return true;
  }
  bool Adjust(const Hit& hit, int value, CrosshairStyle& s, bool relative = false) {
    auto& layer = page == OuterTab ? s.outer : s.inner;
    const auto next = [&](int old) { return std::clamp(relative ? old + value : value, hit.low, hit.high); };
    switch (hit.id) {
      case Red:
      case Green:
      case Blue: {
        const int shift = (Blue - hit.id) * 8;
        const unsigned component = next((s.rgb >> shift) & 255);
        s.rgb = (s.rgb & ~(255u << shift)) | (component << shift);
        break;
      }
      case Alpha:
        s.opacity = next(s.opacity);
        break;
      case Border:
        s.outline = true;
        s.outline_width = next(s.outline_width);
        break;
      case BorderAlpha:
        s.outline = true;
        s.outline_opacity = next(s.outline_opacity);
        break;
      case Length:
        layer.length = next(layer.length);
        if (layer.linked) layer.vertical = layer.length;
        break;
      case Height:
        layer.vertical = next(layer.linked ? layer.length : layer.vertical);
        layer.linked = false;
        break;
      case Width:
        layer.thickness = next(layer.thickness);
        break;
      case Gap:
        layer.gap = next(layer.gap);
        break;
      case LineAlpha:
        layer.opacity = next(layer.opacity);
        break;
      case DotSize:
        s.dot = true;
        s.dot_size = next(s.dot_size);
        break;
      case DotAlpha:
        s.dot = true;
        s.dot_opacity = next(s.dot_opacity);
        break;
      case Radius:
        s.ring = true;
        s.ring_radius = next(s.ring_radius);
        break;
      case RingWidth:
        s.ring = true;
        s.ring_width = next(s.ring_width);
        break;
      case Size:
        s.image_size = next(s.image_size);
        if (!s.image_path.empty()) s.use_image = true;
        break;
      case Rotation:
        s.rotation = next(s.rotation);
        break;
      case Horizontal:
        s.offset_x = next(s.offset_x);
        break;
      case Vertical:
        s.offset_y = next(s.offset_y);
        break;
      default:
        return false;
    }
    if (page == OuterTab || page == InnerTab) layer.enabled = true;
    if (page != ImageTab && hit.id != Alpha && hit.id != Rotation) s.use_image = false;
    s.enabled = true;
    dirty = true;
    return true;
  }
  bool Mouse(UINT message, float x, float y, WPARAM w, CrosshairStyle& s) {
    const auto hit = std::find_if(controls.begin(), controls.end(), [&](const Hit& c) {
      return x >= c.box.left && x <= c.box.right && y >= c.box.top && y <= c.box.bottom;
    });
    const int id = hit == controls.end() || message == WM_MOUSELEAVE ? -1 : hit->id;
    if (id != hot) {
      hot = id;
      dirty = true;
    }
    if (message == WM_MOUSELEAVE) return false;
    if (message == WM_CAPTURECHANGED || message == WM_CANCELMODE) {
      pressed = -1;
      return false;
    }
    if (message == WM_MOUSEWHEEL && id >= 0 && hit->Slider())
      return Adjust(*hit, GET_WHEEL_DELTA_WPARAM(w) > 0 ? 1 : -1, s, true);
    if (message == WM_LBUTTONDOWN) {
      pressed = focus = id;
      keyboard = false;
      dirty = true;
    }
    if (pressed < 0) return false;
    const int selected = pressed;
    if (message == WM_LBUTTONUP) {
      pressed = -1;
      dirty = true;
    }
    const auto found = std::find_if(controls.begin(), controls.end(), [&](const Hit& c) { return c.id == selected; });
    if (found == controls.end()) return false;
    if (!found->Slider()) return message == WM_LBUTTONUP && id == selected && Activate(id, s);
    const float pos = std::clamp((x - found->box.left - 10.f) / (found->box.right - found->box.left - 20.f), 0.f, 1.f);
    return Adjust(*found, found->low + static_cast<int>(std::round(pos * (found->high - found->low))), s);
  }
  bool Key(UINT key, UINT modifiers, CrosshairStyle& s) {
    if (controls.empty()) return false;
    keyboard = true;
    dirty = true;
    auto hit = std::find_if(controls.begin(), controls.end(), [&](const Hit& c) { return c.id == focus; });
    if (key == VK_TAB) {
      if (modifiers & MOD_SHIFT)
        focus = hit == controls.end() || hit == controls.begin() ? controls.back().id : (hit - 1)->id;
      else
        focus = hit == controls.end() || hit + 1 == controls.end() ? controls.front().id : (hit + 1)->id;
      return false;
    }
    if (hit == controls.end()) return false;
    if (!hit->Slider()) return (key == VK_RETURN || key == VK_SPACE) && Activate(hit->id, s);
    if (key == VK_LEFT || key == VK_DOWN) return Adjust(*hit, -1, s, true);
    if (key == VK_RIGHT || key == VK_UP) return Adjust(*hit, 1, s, true);
    if (key == VK_HOME || key == VK_END) return Adjust(*hit, key == VK_HOME ? hit->low : hit->high, s);
    return false;
  }
};

OverlayCrosshairEditor::OverlayCrosshairEditor() : impl_(std::make_unique<Impl>()) {}
OverlayCrosshairEditor::~OverlayCrosshairEditor() = default;
void OverlayCrosshairEditor::SetOwner(HWND owner) {
  impl_->owner = owner;
}
void OverlayCrosshairEditor::Draw(ID2D1RenderTarget* canvas, IDWriteFactory* writer, const CrosshairStyle& style,
                                  float opacity, bool animations) {
  impl_->Draw(canvas, writer, style, opacity, animations);
}
bool OverlayCrosshairEditor::Mouse(UINT message, float x, float y, WPARAM w, CrosshairStyle& style) {
  return impl_->Mouse(message, x, y, w, style);
}
bool OverlayCrosshairEditor::Key(UINT key, UINT modifiers, CrosshairStyle& style) {
  return impl_->Key(key, modifiers, style);
}
bool OverlayCrosshairEditor::Tick() {
  return impl_->dirty;
}

}
