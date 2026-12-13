#include "window/game_overlay.h"

#include <d2d1.h>
#include <dwrite.h>
#include <windowsx.h>
#include <wrl/client.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdio>
#include <initializer_list>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "graphics/sky_names.h"
#include "window/hud_widget_painter.h"
#include "window/overlay_crosshair_editor.h"
#include "window/overlay_surface.h"
#include "window/sky_thumbnails.h"

namespace elixir {
namespace {

using Microsoft::WRL::ComPtr;
using Rect = D2D1_RECT_F;
using Point = D2D1_POINT_2F;

constexpr wchar_t kWindowClass[] = L"ElixirGameOverlay";
constexpr float kWidth = 872.0f;
constexpr float kHeight = 570.0f;
constexpr float kRegionWidth = 125.0f;
constexpr UINT32 kText = 0xf8f8fa;
constexpr UINT32 kMuted = 0xc0c0c6;
constexpr UINT32 kDark = 0x101014;
constexpr UINT32 kBorder = 0xffffff;
constexpr UINT32 kPositive = 0x91dfba;
constexpr UINT_PTR kExitTimer = 1;

enum Control {
  None = -1, Master, EffectsMode, Reset, CrosshairMode, ExitButton, Rebind, Light, Ground, Everything, Cross, Signal, Graph,
  HudMode, HudVisible, HudGraph, HudSize, HudOpacity, Arrange, Done, HudPin, HudMove = HudPin + 4, HudLast = HudMove + 3,
  HudLayoutPage, HudStylePage, HudSnap, HudCompact, HudIcons, ResetPositions,
  Spacing, Shape = Spacing + 3, Accent = Shape + 3, LastAccent = Accent + 4,
  Tab, Sky = Tab + 3, Effect = Sky + 9, Slider = Effect + kShaderCount, Count = Slider + kShaderCount
};

enum Face { Small, Body, Label, Heading, Title, Stat, Region, FaceCount };
constexpr float kSizes[] = {12, 14, 14, 16, 21, 17, 13};
constexpr const wchar_t* kEffects[] = {
    L"Sharpen", L"Vibrance", L"Contrast", L"Warmth", L"Vignette", L"Bloom", L"Motion blur",
    L"Ambient occlusion", L"Reflections", L"Global illumination", L"Tone mapping", L"God rays",
    L"Contact shadows", L"Depth of field", L"Lens flare", L"Fog"};
constexpr const wchar_t* kTabs[] = {L"Color", L"Lighting", L"Depth & motion"};
constexpr int kRows[3][6] = {{0, 1, 2, 3, 4, 10}, {5, 7, 9, 11, 12, 14}, {6, 8, 13, 15, -1, -1}};
constexpr const wchar_t* kSkies[] = {L"Default", L"Clear", L"Clouds", L"Sunset", L"Dusk",
                                     L"Rain", L"Storm", L"Snow", L"Aurora"};
static_assert(std::size(kEffects) == kShaderCount);
static_assert(std::size(kSkies) == kSkyNames.size() + 1);

Rect Box(float x, float y, float w, float h) { return {x, y, x + w, y + h}; }
Rect Grow(Rect r, float by) { return {r.left - by, r.top - by, r.right + by, r.bottom + by}; }
float Middle(Rect r) { return (r.top + r.bottom) * .5f; }

std::wstring CountryCode(std::wstring country) {
  if (country.size() <= 3) return country;
  const auto match = [](LPWSTR locale, DWORD, LPARAM data) -> BOOL {
    auto& name = *reinterpret_cast<std::wstring*>(data);
    wchar_t full[128], code[4];
    if (GetLocaleInfoEx(locale, LOCALE_SENGLISHCOUNTRYNAME, full, static_cast<int>(std::size(full))) &&
        CompareStringOrdinal(full, -1, name.c_str(), -1, TRUE) == CSTR_EQUAL &&
        GetLocaleInfoEx(locale, LOCALE_SISO3166CTRYNAME, code, static_cast<int>(std::size(code))) == 3) {
      name = code;
      return FALSE;
    }
    return TRUE;
  };
  EnumSystemLocalesEx(match, LOCALE_SPECIFICDATA, reinterpret_cast<LPARAM>(&country), nullptr);
  return country.size() == 2 ? country : L"";
}

std::wstring RegionLabel(const std::wstring& value, IDWriteFactory* writer, IDWriteTextFormat* font) {
  const auto fits = [&](const std::wstring& text) {
    ComPtr<IDWriteTextLayout> layout;
    DWRITE_TEXT_METRICS metrics{};
    return SUCCEEDED(writer->CreateTextLayout(text.data(), static_cast<UINT32>(text.size()), font,
                                               8192, 24, &layout)) &&
           SUCCEEDED(layout->GetMetrics(&metrics)) && metrics.width <= kRegionWidth;
  };
  if (value.empty() || fits(value)) return value;
  const auto first = value.find(L", ");
  const auto last = value.rfind(L", ");
  auto place = value.substr(0, first);
  if (last != std::wstring::npos) {
    if (first != last && !fits(place)) place = value.substr(first + 2, last - first - 2);
    const auto country = CountryCode(value.substr(last + 2));
    if (!country.empty() && fits(place + L", " + country)) return place + L", " + country;
  }
  if (fits(place)) return place;
  for (auto end = place.rfind(L' '); end != std::wstring::npos && end > 0; end = place.rfind(L' ', end - 1)) {
    const auto shorter = place.substr(0, end) + L"…";
    if (fits(shorter)) return shorter;
  }
  return place;
}

std::wstring Shortcut(const GameOverlayState& state) {
  std::wstring name;
  if (state.modifiers & MOD_CONTROL) name += L"Ctrl + ";
  if (state.modifiers & MOD_ALT) name += L"Alt + ";
  if (state.modifiers & MOD_SHIFT) name += L"Shift + ";
  if (state.hotkey >= VK_F1 && state.hotkey <= VK_F24) name += L"F" + std::to_wstring(state.hotkey - VK_F1 + 1);
  else name += static_cast<wchar_t>(state.hotkey);
  return name;
}

UINT Modifier(UINT key) {
  if (key == VK_LWIN || key == VK_RWIN) return MOD_WIN;
  if (key == VK_SHIFT || key == VK_LSHIFT || key == VK_RSHIFT) return MOD_SHIFT;
  if (key == VK_MENU || key == VK_LMENU || key == VK_RMENU) return MOD_ALT;
  if (key == VK_CONTROL || key == VK_LCONTROL || key == VK_RCONTROL) return MOD_CONTROL;
  return 0;
}

UINT HeldModifiers() {
  UINT result = 0;
  for (UINT key : {VK_SHIFT, VK_CONTROL, VK_MENU, VK_LWIN, VK_RWIN}) {
    if (GetKeyState(key) < 0) result |= Modifier(key);
  }
  return result;
}

struct Painter : overlay_ui::Canvas {
  const ComPtr<IDWriteTextFormat>* fonts;

  void Text(std::wstring_view value, Rect r, Face face = Body, UINT32 color = kText,
            DWRITE_TEXT_ALIGNMENT align = DWRITE_TEXT_ALIGNMENT_LEADING, float alpha = 1) {
    auto* format = fonts[face].Get();
    format->SetTextAlignment(align);
    target->DrawTextW(value.data(), static_cast<UINT32>(value.size()), format, r, Ink(color, alpha),
                      D2D1_DRAW_TEXT_OPTIONS_CLIP);
  }

  void Center(std::wstring_view value, Rect r, Face face = Label, UINT32 color = kText, float alpha = 1) {
    Text(value, r, face, color, DWRITE_TEXT_ALIGNMENT_CENTER, alpha);
  }

  void Arc(float x, float y, float radius, float start, float end, UINT32 color, float alpha) {
    Point previous{};
    for (int i = 0; i <= 16; ++i) {
      const float angle = start + (end - start) * i / 16;
      const Point next{x + radius * std::cos(angle), y + radius * std::sin(angle)};
      if (i) Line(previous.x, previous.y, next.x, next.y, color, alpha, 1.65f);
      previous = next;
    }
  }

  void Symbol(int id, float x, float y, UINT32 color, float size) {
    D2D1_MATRIX_3X2_F saved{};
    target->GetTransform(&saved);
    target->SetTransform(D2D1::Matrix3x2F(size, 0, 0, size, x, y) * saved);
    const auto line = [&](float a, float b, float c, float d) { Line(a, b, c, d, color, 1, 1.5f); };
    if (id == EffectsMode) {
      for (int i : {-1, 0, 1}) {
        const float y0 = i * 5.f;
        const float x0 = i == 0 ? 3.f : -3.f;
        line(-8, y0, x0 - 2, y0);
        line(x0 + 2, y0, 8, y0);
        target->DrawEllipse({{x0, y0}, 1.8f, 1.8f}, Ink(color), 1.45f);
      }
    } else if (id == CrosshairMode) {
      target->DrawEllipse({{0, 0}, 6.3f, 6.3f}, Ink(color), 1.5f);
      for (const float d : {-1.f, 1.f}) {
        line(0, d * 4, 0, d * 9);
        line(d * 4, 0, d * 9, 0);
      }
      Dot(0, 0, 1.2f, color);
    } else if (id == HudMode) {
      for (float side : {-1.f, 1.f}) {
        for (float row : {-1.f, 1.f}) {
          target->DrawRoundedRectangle({Box(5 * side - 3.2f, 5 * row - 3.2f, 6.4f, 6.4f), 1.5f, 1.5f},
                                       Ink(color), 1.5f);
        }
      }
    } else if (id == Reset) {
      Arc(0, 0, 6.2f, -2.66f, 2.65f, color, 1);
      line(-6.6f, -7.8f, -6.6f, -2.2f);
      line(-7.2f, -2.4f, -1.8f, -2.4f);
    } else if (id == Rebind) {
      Outline(Box(-9, -6, 18, 12), 2.5f, .86f, 1.45f);
      for (int i = -2; i <= 2; ++i) {
        Dot(i * 3.f, -2.5f, .7f, color);
        Dot(i * 3.f, 0, .7f, color);
      }
      line(-4, 3, 4, 3);
    } else if (id == Sky) {
      Arc(2, -.5f, 5.9f, -2.99f, 1.57f, color, 1);
      Arc(-4.3f, 1.1f, 4.3f, 1.57f, 4.93f, color, 1);
      line(-4.3f, 5.4f, 2, 5.4f);
    }
    target->SetTransform(saved);
  }
};

}

struct GameOverlay::Impl {
  HWND game = nullptr;
  HWND window = nullptr;
  GameOverlayState value;
  OverlayCrosshairEditor editor;
  Callback preview;
  Callback save;
  ComPtr<ID2D1Factory> factory;
  ComPtr<IDWriteFactory> writer;
  ComPtr<IDWriteTextFormat> fonts[FaceCount];
  OverlaySurface surface;
  Blur blur = nullptr;
  ComPtr<ID2D1SolidColorBrush> brush;
  std::array<ComPtr<ID2D1BitmapBrush>, std::size(kSkies)> images;
  std::array<Rect, Count> hits{};
  std::vector<int> order;
  std::array<float, Count> checks{};
  std::array<float, Count> hovering{};
  std::array<float, Count> pressure{};
  std::array<overlay_ui::Motion, kShaderCount> strengths{};
  const OverlayFrameHistory* history = nullptr;
  ComPtr<ID2D1LinearGradientBrush> chart_fill;
  int page = 0;
  int hot = None;
  int pressed = None;
  int focus = None;
  UINT modifiers = 0;
  overlay_ui::Motion tab, mode, reflection, hint, graph_hint, graph_center, graph_span;
  overlay_ui::Motion hud_size, hud_opacity, placement, hud_switch, hud_shape, grid_size, grid_alpha;
  bool hud_tab = false;
  bool styling = false;
  bool arranging = false;
  POINT grip{};
  HudLayout hud_layout;
  float panel = 1;
  float rows = 1;
  float scale = 1;
  float left = 0;
  float top = 0;
  float reveal = 1;
  double ping_ms = -1;
  std::wstring region;
  std::wstring region_label;
  ULONGLONG opened = 0, frame = 0, stats = 0, pulse = 0, dismissed = 0;
  float exit_from = 0, signal = 0, blur_level = 0, exit_blur = 0;
  bool show_ping = false;
  bool show_graph = false;
  bool crosshair = false;
  bool editor_drag = false;
  bool closing = false;
  bool capturing = false;
  bool invalid_key = false;
  bool tracking = false;
  bool keyboard = false;
  bool dirty = true;

  bool Graphics();
  bool EnsureTarget();
  bool Open();
  void Finish();
  void SyncBounds();
  void Tick(double ping);
  void Repaint(HDC copy = nullptr);
  void Layout();
  void Draw(Painter& p);
  void DrawEffects(Painter& p);
  bool DrawImage(Painter& p, int index, Rect box);
  void DrawStats(Painter& p);
  void DrawGraph(Painter& p);
  void DrawHud(Painter& p);
  void Segment(Painter& p, int base, float selected, std::initializer_list<const wchar_t*> names);
  void DrawGrid(Painter& p);
  void DrawPlacement(Painter& p);
  void EditPlacement(bool edit);
  void MoveWidget(int id, int x, int y, bool precise);
  void SetHudLevel(int id, int amount);
  void DrawSky(Painter& p, int index, Rect box);
  void Animate(ULONGLONG now);
  void Publish();
  void Activate(int id);
  void Adjust(int index, int strength);
  void Drag(float x);
  void Key(UINT key, bool down, LPARAM flags);
  int Hit(float x, float y) const;
  LRESULT Message(UINT message, WPARAM w, LPARAM l);
  static LRESULT CALLBACK Procedure(HWND hwnd, UINT message, WPARAM w, LPARAM l);
};

bool GameOverlay::Impl::Graphics() {
  if (FAILED(D2D1CreateFactory(D2D1_FACTORY_TYPE_SINGLE_THREADED, factory.GetAddressOf()))) return false;
  if (FAILED(DWriteCreateFactory(DWRITE_FACTORY_TYPE_SHARED, __uuidof(IDWriteFactory),
                                 reinterpret_cast<IUnknown**>(writer.GetAddressOf())))) return false;
  for (int i = 0; i < FaceCount; ++i) {
    const auto weight = i < Label ? DWRITE_FONT_WEIGHT_NORMAL : DWRITE_FONT_WEIGHT_SEMI_BOLD;
    if (FAILED(writer->CreateTextFormat(L"Segoe UI", nullptr, weight, DWRITE_FONT_STYLE_NORMAL,
                                        DWRITE_FONT_STRETCH_NORMAL, kSizes[i], L"en-us", &fonts[i]))) return false;
    fonts[i]->SetWordWrapping(DWRITE_WORD_WRAPPING_NO_WRAP);
    fonts[i]->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
  }
  ComPtr<IDWriteInlineObject> ellipsis;
  if (SUCCEEDED(writer->CreateEllipsisTrimmingSign(fonts[Region].Get(), &ellipsis))) {
    const DWRITE_TRIMMING trim{DWRITE_TRIMMING_GRANULARITY_CHARACTER, 0, 0};
    fonts[Region]->SetTrimming(&trim, ellipsis.Get());
  }
  return true;
}

bool GameOverlay::Impl::EnsureTarget() {
  RECT client{};
  if (!window || !GetClientRect(window, &client) || client.right <= 0 || client.bottom <= 0) return false;
  const auto size = D2D1::SizeU(client.right, client.bottom);
  const auto* target = surface.Target();
  if (!target || target->GetPixelSize().width != size.width || target->GetPixelSize().height != size.height) {
    images = {};
    chart_fill.Reset();
    brush.Reset();
    if (!surface.Prepare(window, factory.Get(), size)) return false;
  }
  return brush || SUCCEEDED(surface.Target()->CreateSolidColorBrush(D2D1::ColorF(kText), &brush));
}

bool GameOverlay::Impl::Open() {
  if (!IsWindow(game) || !Graphics()) return false;
  WNDCLASSEXW type{};
  type.cbSize = sizeof(type);
  type.lpfnWndProc = Procedure;
  type.lpszClassName = kWindowClass;
  type.hCursor = LoadCursorW(nullptr, IDC_ARROW);
  GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                     reinterpret_cast<LPCWSTR>(&Procedure), &type.hInstance);
  if (!RegisterClassExW(&type) && GetLastError() != ERROR_CLASS_ALREADY_EXISTS) return false;
  const bool foreground = GetForegroundWindow() == game;
  if (!CreateWindowExW(WS_EX_TOOLWINDOW | WS_EX_NOREDIRECTIONBITMAP, kWindowClass, L"Elixir · Effects", WS_POPUP, 0, 0, 1, 1,
                       game, nullptr, type.hInstance, this)) return false;
  editor.SetOwner(window);
  Layout();
  SyncBounds();
  if (!EnsureTarget()) {
    DestroyWindow(window);
    return false;
  }
  opened = GetTickCount64();
  Animate(opened);
  Repaint();
  if (IsWindowVisible(game) && !IsIconic(game)) {
    ShowWindow(window, foreground ? SW_SHOW : SW_SHOWNOACTIVATE);
    if (foreground) SetFocus(window);
  }
  return true;
}

void GameOverlay::Impl::Finish() {
  if (!window || closing) return;
  closing = true;
  const HWND owner = game;
  const bool restore = GetForegroundWindow() == window;
  const auto state = value;
  auto commit = std::move(save);
  pressed = None;
  if (GetCapture() == window) ReleaseCapture();
  if (value.animations && reveal > 0 && IsWindowVisible(window) && IsWindowVisible(owner) &&
      !IsIconic(owner) && SetTimer(window, kExitTimer, 15, nullptr)) {
    dismissed = GetTickCount64();
    exit_from = reveal;
    exit_blur = blur_level;
    SetWindowLongPtrW(window, GWL_EXSTYLE,
                      GetWindowLongPtrW(window, GWL_EXSTYLE) | WS_EX_TRANSPARENT | WS_EX_NOACTIVATE);
  } else {
    DestroyWindow(window);
  }
  if (restore && IsWindow(owner) && IsWindowVisible(owner) && !IsIconic(owner)) {
    SetActiveWindow(owner);
    SetFocus(owner);
  }
  if (commit) commit(state);
}

void GameOverlay::Impl::SyncBounds() {
  RECT client{}, previous{};
  POINT origin{};
  if (!GetClientRect(game, &client) || !ClientToScreen(game, &origin) || client.right <= 0 || client.bottom <= 0) return;
  GetWindowRect(window, &previous);
  if (previous.left != origin.x || previous.top != origin.y ||
      previous.right - previous.left != client.right || previous.bottom - previous.top != client.bottom) {
    SetWindowPos(window, nullptr, origin.x, origin.y, client.right, client.bottom,
                 SWP_NOACTIVATE | SWP_NOZORDER | SWP_NOOWNERZORDER);
    dirty = true;
  }
  const float dpi = static_cast<float>(GetDpiForWindow(game)) / 96;
  const float next = std::min({std::max(1.0f, dpi), client.right / (kWidth + 42), client.bottom / (kHeight + 42)});
  if (next != scale) dirty = true;
  scale = next;
  left = (client.right - kWidth * scale) * .5f;
  top = (client.bottom - kHeight * scale) * .5f;
  if (arranging && dirty) Layout();
}

void GameOverlay::Impl::Tick(double ping) {
  if (!window) return;
  const auto now = GetTickCount64();
  if (now - frame < 15) return;
  if (!IsWindow(game)) {
    Finish();
    return;
  }
  SyncBounds();
  if (!IsWindowVisible(game) || IsIconic(game)) {
    if (IsWindowVisible(window)) {
      ShowWindow(window, SW_HIDE);
      if (blur) blur(0);
    }
    frame = now;
    return;
  }
  if (!IsWindowVisible(window)) {
    ShowWindow(window, SW_SHOWNOACTIVATE);
    dirty = true;
  }
  if (crosshair && editor.Tick()) dirty = true;
  const double latency = std::isfinite(ping) && ping >= 0 ? std::round(ping) : -1;
  if (latency != ping_ms) {
    ping_ms = latency;
    if (value.animations && ping_ms >= 0 && now - pulse > 450) pulse = now;
    dirty = true;
  }
  if (now - stats >= 1000 || (value.animations && history->count >= 2 && now - stats >= 32 &&
                              now - history->sampled <= OverlayFrameHistory::interval_ms)) {
    stats = now;
    dirty = true;
  }
  Animate(now);
  if (dirty) InvalidateRect(window, nullptr, FALSE);
}

void GameOverlay::Impl::Repaint(HDC copy) {
  if (!EnsureTarget()) return;
  ComPtr<ID2D1DCRenderTarget> dc;
  ComPtr<ID2D1SolidColorBrush> local;
  ID2D1RenderTarget* canvas = surface.Target();
  if (copy) {
    RECT client{};
    GetClientRect(window, &client);
    const auto props = D2D1::RenderTargetProperties(D2D1_RENDER_TARGET_TYPE_SOFTWARE,
        D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED), 96, 96);
    if (FAILED(factory->CreateDCRenderTarget(&props, &dc)) || FAILED(dc->BindDC(copy, &client)) ||
        FAILED(dc->CreateSolidColorBrush(D2D1::ColorF(kText), &local))) return;
    canvas = dc.Get();
    canvas->SetTextAntialiasMode(D2D1_TEXT_ANTIALIAS_MODE_GRAYSCALE);
  }
  canvas->BeginDraw();
  canvas->Clear(D2D1::ColorF(0x06070b, (.22f - .15f * placement.current) * reveal));
  const float zoom = scale * (.98f + .02f * reveal);
  canvas->SetTransform(D2D1::Matrix3x2F(zoom, 0, 0, zoom, left + (scale - zoom) * kWidth * .5f,
                                       top + (scale - zoom) * kHeight * .5f + (1 - reveal) * 12 * scale));
  Painter painter{{canvas, copy ? local.Get() : brush.Get(), reveal}, fonts};
  Draw(painter);
  const HRESULT result = canvas->EndDraw();
  if (copy) return;
  dirty = FAILED(result) || !surface.Present(window);
  if (blur) {
    const float t = std::clamp(blur_level * (1 - placement.current), 0.f, 1.f);
    blur(!dirty && IsWindowVisible(game) && !IsIconic(game) ? t : 0.f);
  }
  if (dirty) {
    images = {};
    chart_fill.Reset();
    brush.Reset();
    surface.Reset();
  }
}

void GameOverlay::Impl::Layout() {
  order.clear();
  hits.fill({});
  const auto add = [&](int id, Rect box) {
    hits[id] = box;
    order.push_back(id);
  };
  if (arranging) {
    RECT client{};
    GetClientRect(window, &client);
    hud_layout = LayoutHud(value.hud, client.right, client.bottom, GetDpiForWindow(game));
    for (int i = 0; i < 4; ++i) {
      if (!value.hud.enabled[i]) continue;
      const auto& r = hud_layout.boxes[i];
      const Rect item{(r.left - left) / scale, (r.top - top) / scale, (r.right - left) / scale, (r.bottom - top) / scale};
      add(HudMove + i, item);
    }
    float toolbar = kHeight - 46;
    for (float y : {kHeight - 46, 10.f, kHeight - 170, 134.f, 262.f}) {
      const bool free = std::none_of(order.begin(), order.end(), [&](int id) {
        const auto& box = hits[id];
        return box.bottom > y - 10 && box.top < y + 46 && box.right > 166 && box.left < 706;
      });
      if (free) {
        toolbar = y;
        break;
      }
    }
    add(HudSnap, Box(185, toolbar, 108, 36));
    for (int i = 0; i < 3; ++i) add(Spacing + i, Box(308 + 56.f * i, toolbar + 2, 56, 32));
    add(ResetPositions, Box(492, toolbar, 103, 36));
    add(Done, Box(607, toolbar, 82, 36));
    return;
  }
  if (hud_tab) {
    for (int i = 0; i < 4; ++i) add(HudPin + i, Box(16, 147 + i * 82.f, 428, 72));
    add(HudLayoutPage, Box(500, 89, 174, 34));
    add(HudStylePage, Box(674, 89, 174, 34));
    if (styling) {
      for (int i = 0; i < 3; ++i) add(Shape + i, Box(500 + i * 116.f, 148, 116, 34));
      for (int i = 0; i < 5; ++i) add(Accent + i, Box(653 + i * 40.f, 191, 38, 38));
      add(HudIcons, Box(494, 235, 171, 36));
      add(HudCompact, Box(679, 235, 175, 36));
      add(HudSize, Box(493, 300, 362, 34));
      if (value.hud.style != 2) add(HudOpacity, Box(493, 368, 362, 34));
    } else {
      add(HudVisible, Box(494, 145, 360, 44));
      add(HudGraph, Box(494, 205, 360, 44));
      add(HudSnap, Box(494, 265, 360, 44));
      for (int i = 0; i < 3; ++i) add(Spacing + i, Box(664 + 60.f * i, 341, 60, 32));
    }
    if (value.hud.Any()) add(Arrange, Box(500, 423, 348, 46));
  } else if (!crosshair) {
    add(Master, Box(340, 82, 115, 36));
    add(Cross, Box(472, 82, 36, 36));
    for (int i = 0; i < 3; ++i) add(Tab + i, Box(24 + 160.0f * i, 134, 160, 34));
    for (int i = 0; i < 6; ++i) {
      const int index = kRows[page][i];
      if (index < 0) continue;
      const float y = 186.0f + i * 48;
      add(Effect + index, Box(474, y + 4, 38, 38));
      add(Slider + index, Box(216, y + 5, 198, 36));
    }
    if (page == 2) {
      add(Ground, Box(221, 400, 139, 34));
      add(Everything, Box(360, 400, 144, 34));
    }
    add(Light, Box(744, 82, 112, 36));
    for (int i = 0; i < 9; ++i) add(Sky + i, Box(564.0f + (i % 3) * 98, 132.0f + (i / 3) * 67, 90, 59));
    add(Rebind, Box(564, 399, 286, 43));
  }
  add(EffectsMode, Box(18, 522, 113, 34));
  add(CrosshairMode, Box(131, 522, 113, 34));
  add(HudMode, Box(244, 522, 113, 34));
  add(Reset, Box(370, 520, 149, 38));
  add(ExitButton, Box(760, 520, 94, 38));
  add(Signal, Box(574, 6, 134, 40));
  add(Graph, Box(256, 6, 211, 40));
}

int GameOverlay::Impl::Hit(float x, float y) const {
  if (arranging) {
    for (int id : std::array<int, 6>{Done, ResetPositions, HudSnap, Spacing, Spacing + 1, Spacing + 2}) {
      const auto r = hits[id];
      if (x >= r.left && x <= r.right && y >= r.top && y <= r.bottom) return id;
    }
  }
  for (int id : order) {
    const auto r = hits[id];
    if (x >= r.left && x <= r.right && y >= r.top && y <= r.bottom) return id;
  }
  return None;
}

void GameOverlay::Impl::Animate(ULONGLONG now) {
  const float dt = value.animations && frame != 0 ? std::min(50.0f, static_cast<float>(now - frame)) : 1000;
  const auto approach = [&](float& current, float goal, float duration) {
    if (current == goal) return;
    const float diff = goal - current;
    if (std::abs(diff) <= dt / duration) current = goal;
    else current += std::copysign(dt / duration, diff);
    dirty = true;
  };
  const float time = value.animations ? static_cast<float>(now - opened) / 290 : 1;
  const float elapsed = std::min(1.f, time);
  const float next_blur = elapsed * elapsed * (3 - 2 * elapsed);
  if (blur_level != next_blur) dirty = true;
  blur_level = next_blur;
  const float visible = overlay_ui::Ease(time);
  if (visible != reveal) dirty = true;
  reveal = visible;
  const bool animate = value.animations && frame != 0;
  frame = now;
  tab.Update(now, static_cast<float>(page), animate ? 320.f : 0.f, dirty);
  mode.Update(now, hud_tab ? 2.f : crosshair ? 1.f : 0.f, animate ? 320.f : 0.f, dirty);
  placement.Update(now, arranging ? 1.f : 0.f, animate ? 280.f : 0.f, dirty);
  hud_switch.Update(now, styling ? 1.f : 0.f, animate ? 245.f : 0.f, dirty);
  hud_shape.Update(now, static_cast<float>(value.hud.style), animate ? 225.f : 0.f, dirty);
  grid_size.Update(now, value.hud.grid == 8 ? 0.f : value.hud.grid == 16 ? 1.f : 2.f, animate ? 215.f : 0.f, dirty);
  grid_alpha.Update(now, arranging && value.hud.snap ? 1.f : 0.f, animate ? 200.f : 0.f, dirty);
  hud_size.Update(now, (value.hud.scale - 75) / 75.f, animate && pressed != HudSize ? 160.f : 0.f, dirty);
  hud_opacity.Update(now, value.hud.opacity / 100.f, animate && pressed != HudOpacity ? 160.f : 0.f, dirty);
  reflection.Update(now, value.reflect_everything ? 1.f : 0.f, animate ? 320.f : 0.f, dirty);
  const int stat = keyboard ? focus : hot;
  const bool ping_focus = stat == Signal || (stat != Graph && show_ping);
  const bool graph_focus = stat == Graph || (stat != Signal && show_graph);
  hint.Update(now, ping_focus ? 1.f : 0.f, animate && !graph_focus ? 170.f : 0.f, dirty);
  graph_hint.Update(now, graph_focus ? 1.f : 0.f, animate && !ping_focus ? 170.f : 0.f, dirty);
  const auto& h = *history;
  const float duration = animate && h.count > 1 ? 175.f : 0.f;
  graph_center.Update(now, (h.low + h.high) * .5f, duration, dirty);
  graph_span.Update(now, std::max({10.f, h.average * .08f, (h.high - h.low) * 1.12f}), duration, dirty);
  const float sample = value.animations && pulse && ping_ms >= 0 ? std::min(1.f, (now - pulse) / 430.f) : 1.f;
  if (sample < 1 || signal != 0) dirty = true;
  signal = sample < 1 ? std::sin(sample * 3.14159f) : 0;
  const auto check = [&](int id, bool on) { approach(checks[id], on ? 1.f : 0.f, on ? 245.f : 175.f); };
  check(Master, value.enabled);
  check(Light, value.sky_light);
  check(HudVisible, value.hud.visible);
  check(HudGraph, value.hud.graph);
  check(HudSnap, value.hud.snap);
  check(HudIcons, value.hud.icons);
  check(HudCompact, value.hud.compact);
  for (int i = 0; i < 5; ++i) check(Accent + i, value.hud.accent == i);
  for (int i = 0; i < 4; ++i) check(HudPin + i, value.hud.enabled[i]);
  approach(panel, 1.f, 210);
  approach(rows, 1.f, 175);
  for (std::size_t i = 0; i < kShaderCount; ++i) {
    check(Effect + static_cast<int>(i), value.checked[i]);
    const float level = static_cast<float>(value.strength[i] - 1) / 99;
    strengths[i].Update(now, level, animate && pressed != Slider + static_cast<int>(i) ? 160.f : 0.f, dirty);
  }
  for (std::size_t i = 0; i < std::size(kSkies); ++i) {
    const bool selected = i == 0 ? value.sky.empty() : value.sky == kSkyNames[i - 1];
    approach(checks[Sky + i], selected ? 1.f : 0.f, selected ? 255.f : 180.f);
  }
  for (int i = 0; i < Count; ++i) {
    approach(hovering[i], hot == i || (keyboard && focus == i) ? 1.f : 0.f, 140);
    approach(pressure[i], pressed == i ? 1.f : 0.f, pressed == i ? 70.f : 200.f);
  }
}

void GameOverlay::Impl::DrawGraph(Painter& p) {
  constexpr float x0 = 270, x1 = 373, floor = 41;
  const auto& h = *history;
  if (!h.count) {
    p.Line(x0, 26, x1, 26, kText, .12f);
    return;
  }
  const auto y = [&](float rate) {
    const float delta = (rate - graph_center.current) / std::max(1.f, graph_span.current);
    return 25.f - std::clamp(delta, -.5f, .5f) * 24.f;
  };
  const float t = value.animations ? std::min(1.f, (GetTickCount64() - h.sampled) / 230.f) : 1.f;
  const auto* data = h.values.data() + h.capacity - h.count;
  float tip = y(h.values.back());
  if (h.count > 1) {
    const float previous = y(data[h.count - 2]);
    tip = previous + (tip - previous) * overlay_ui::Ease(t);
    const float spacing = (x1 - x0) / (h.count - 1);
    const auto x = [&](unsigned i) {
      const float next = x0 + spacing * i;
      if (h.count == h.capacity) return next + (1 - t) * spacing;
      if (h.count < 3) return next;
      return next + (1 - t) * spacing * i / (h.count - 2);
    };
    ComPtr<ID2D1PathGeometry> plot;
    ComPtr<ID2D1GeometrySink> path;
    if (SUCCEEDED(factory->CreatePathGeometry(&plot)) && SUCCEEDED(plot->Open(&path))) {
      Point from{x0, y(data[0])};
      path->BeginFigure(from, D2D1_FIGURE_BEGIN_FILLED);
      for (unsigned i = 1; i < h.count; ++i) {
        const bool last = i == h.count - 1;
        const Point to{last ? x1 : x(i), last ? tip : y(data[i])};
        const float mid = (from.x + to.x) * .5f;
        path->AddBezier(D2D1::BezierSegment({mid, from.y}, {mid, to.y}, to));
        from = to;
      }
      path->SetSegmentFlags(D2D1_PATH_SEGMENT_FORCE_UNSTROKED);
      path->AddLine({x1, floor});
      path->AddLine({x0, floor});
      path->AddLine({x0, y(data[0])});
      path->EndFigure(D2D1_FIGURE_END_OPEN);
      if (SUCCEEDED(path->Close())) {
        ComPtr<ID2D1LinearGradientBrush> temporary;
        auto& fill = p.target == surface.Target() ? chart_fill : temporary;
        if (!fill) {
          const D2D1_GRADIENT_STOP stops[] = {
              {0, D2D1::ColorF(0x66e5a5, .36f)}, {1, D2D1::ColorF(0x66e5a5, 0)}};
          ComPtr<ID2D1GradientStopCollection> gradient;
          if (SUCCEEDED(p.target->CreateGradientStopCollection(stops, 2, &gradient))) {
            p.target->CreateLinearGradientBrush(D2D1::LinearGradientBrushProperties({0, 11}, {0, floor}),
                                                gradient.Get(), &fill);
          }
        }
        if (fill) {
          fill->SetOpacity(p.opacity);
          p.target->FillGeometry(plot.Get(), fill.Get());
        }
        p.target->DrawGeometry(plot.Get(), p.Ink(kPositive, .96f), 1.65f);
      }
    }
  }
  const float pulse_size = value.animations ? 1 - t : 0;
  p.Dot(x1, tip, 4.5f + 1.2f * pulse_size, kPositive, .15f + .09f * pulse_size);
  p.Dot(x1, tip, 2.35f, kPositive);
}

void GameOverlay::Impl::DrawStats(Painter& p) {
  p.Card(Box(20, 0, 832, 52), 26);
  DrawImage(p, 0, Box(33, 10, 32, 32));
  p.Text(L"Elixir", Box(74, 0, 68, 52), Stat);
  for (int x : {141, 256, 467, 574, 708}) p.Line(static_cast<float>(x), 14, static_cast<float>(x), 38, kText, .13f);
  SYSTEMTIME time{};
  GetLocalTime(&time);
  wchar_t text[64]{};
  std::swprintf(text, std::size(text), L"%02u:%02u", static_cast<unsigned>(time.wHour), static_cast<unsigned>(time.wMinute));
  p.target->DrawEllipse(D2D1::Ellipse({169, 26}, 8, 8), p.Ink(kText, .9f), 1.4f);
  p.Line(169, 21, 169, 26, kText, 1, 1.5f);
  p.Line(169, 26, 172, 28, kText, 1, 1.5f);
  p.Text(text, Box(186, 0, 62, 52), Stat);
  p.Fill(Grow(hits[Graph], -3), 17, kText, .06f * hovering[Graph]);
  DrawGraph(p);
  const float fps = history->current;
  if (fps > 0) std::swprintf(text, std::size(text), L"%.0f", fps);
  p.Text(fps > 0 ? text : L"—", Box(376, 0, 47, 52), Stat, kText, DWRITE_TEXT_ALIGNMENT_TRAILING);
  p.Text(L"FPS", Box(429, 1, 33, 52), Small, kMuted);
  if (fps > 0) std::swprintf(text, std::size(text), L"%.1f ms", 1000 / fps);
  p.Center(fps > 0 ? text : L"— ms", Box(468, 0, 105, 52), Heading);
  p.Fill(Grow(hits[Signal], -3), 17, kText, .07f * hovering[Signal]);
  const auto tint = ping_ms >= 0 ? kText : kMuted;
  p.Dot(595, 31, 1.45f, tint);
  for (int i = 1; i <= 3; ++i) {
    p.Arc(595, 31, (3.7f * i + .5f) * (1 + signal * .06f), -2.38f, -.76f,
          tint, .76f + .24f * signal);
  }
  p.Text(L"Ping", Box(611, 0, 31, 52), Small, kMuted);
  if (ping_ms >= 0) std::swprintf(text, std::size(text), L"%.0f ms", std::min(9999.0, ping_ms));
  p.Center(ping_ms >= 0 ? text : L"—", Box(638, 0, 65, 52), Label, tint);
  if (!region_label.empty()) {
    p.Center(L"Region", Box(714, 6, kRegionWidth, 18), Small, kMuted);
    p.Center(region_label, Box(714, 23, kRegionWidth, 20), Region);
    return;
  }
  p.Outline(Box(726, 19, 17, 12), 2, .8f, 1.3f);
  p.Line(731, 34, 738, 34, kText, .8f, 1.3f);
  RECT size{};
  GetClientRect(game, &size);
  std::swprintf(text, std::size(text), L"%ld × %ld", size.right, size.bottom);
  p.Center(text, Box(747, 0, 96, 52), Label);
}

bool GameOverlay::Impl::DrawImage(Painter& p, int index, Rect box) {
  ComPtr<ID2D1BitmapBrush> temporary;
  auto& tile = p.target == surface.Target() ? images[index] : temporary;
  const UINT32 width = index == 0 ? 64 : overlay_art::kSkyWidth;
  const UINT32 height = index == 0 ? 64 : overlay_art::kSkyHeight;
  if (!tile) {
    const auto* pixels = index == 0 ? overlay_art::LogoPixels() : overlay_art::SkyPixels(index);
    const auto format = D2D1::BitmapProperties(
        D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED), 96, 96);
    ComPtr<ID2D1Bitmap> bitmap;
    if (pixels && SUCCEEDED(p.target->CreateBitmap(D2D1::SizeU(width, height), pixels, width * 4, format, &bitmap))) {
      p.target->CreateBitmapBrush(bitmap.Get(), &tile);
    }
  }
  if (!tile) return false;
  const float extra = index == 0 ? 0 : .075f * hovering[Sky + index] + .045f * checks[Sky + index];
  const float zoom = (box.right - box.left) * (1 + extra) / width;
  const float offset = index == 0 ? 0 : (height * zoom - 38) * .5f;
  const float radius = index == 0 ? 0 : 9;
  tile->SetTransform(D2D1::Matrix3x2F(zoom, 0, 0, zoom, (box.left + box.right - width * zoom) * .5f,
                                      box.top - offset));
  tile->SetOpacity(p.opacity);
  p.target->FillRoundedRectangle(D2D1::RoundedRect(box, radius, radius), tile.Get());
  return true;
}

void GameOverlay::Impl::DrawSky(Painter& p, int index, Rect box) {
  const int id = Sky + index;
  const float selected = checks[id];
  const float hover = hovering[id];
  const float lift = -1.8f * hover + 2.2f * pressure[id];
  box.top += lift;
  box.bottom += lift;
  const float x = box.left, y = box.top;
  const float glow = overlay_ui::Ease(selected);
  if (index == 0 || !DrawImage(p, index, box)) {
    p.Fill(box, 9, 0x36363c);
    p.target->DrawEllipse(D2D1::Ellipse({x + 45, y + 19}, 9.f, 9.f), p.Ink(kText, .85f), 1.6f);
    p.Line(x + 39, y + 25, x + 51, y + 13, kText, .85f, 1.6f);
  }
  p.target->PushAxisAlignedClip(Box(x - 1, y + 38, 92, 22), D2D1_ANTIALIAS_MODE_ALIASED);
  p.Fill(box, 9, kDark, .86f);
  p.target->PopAxisAlignedClip();
  if (hover > 0) p.Fill(box, 9, kText, hover * .09f);
  p.Center(kSkies[index], Box(x, y + 38, 90, 20), Small);
  p.Outline(box, 9, glow + (1 - glow) * (.13f + .30f * hover), 1 + .8f * glow);
  if (selected > 0) {
    const float size = glow + .51f * selected * (1 - selected);
    p.Dot(x + 77, y + 12.8f, 9 * size, 0, .25f * glow);
    p.Dot(x + 77, y + 12, 8.5f * size, kText);
    p.Mark(x + 77, y + 12, overlay_ui::Ease((selected - .25f) / .75f), kDark);
  }
}

void GameOverlay::Impl::Segment(Painter& p, int base, float selected, std::initializer_list<const wchar_t*> names) {
  const auto& first = hits[base];
  const float width = first.right - first.left;
  const float height = first.bottom - first.top;
  const float radius = height / 2;
  const auto group = Box(first.left, first.top, width * names.size(), height);
  p.Pill(Grow(group, 3), radius + 3);
  const auto labels = [&](UINT32 ink) {
    int id = base;
    for (const auto name : names) {
      p.Center(name, hits[id], base == Spacing ? Small : Label, ink);
      ++id;
    }
  };
  for (int i = 0; i < static_cast<int>(names.size()); ++i) {
    p.Fill(hits[base + i], radius, kText, .1f * hovering[base + i]);
  }
  labels(kText);
  const auto chip = Box(first.left + width * selected, first.top, width, height);
  p.Chip(chip, radius);
  p.target->PushAxisAlignedClip(chip, D2D1_ANTIALIAS_MODE_ALIASED);
  labels(kDark);
  p.target->PopAxisAlignedClip();
}

void GameOverlay::Impl::DrawHud(Painter& p) {
  const HudSettings& hud = value.hud;
  p.Card(Box(0, 68, 460, 426));
  p.Card(Box(476, 68, 396, 426));
  p.Symbol(HudMode, 34, 106, kText, 1.1f);
  p.Text(L"HUD widgets", Box(56, 88, 246, 36), Title);
  const int pins = static_cast<int>(std::count(hud.enabled.begin(), hud.enabled.end(), true));
  p.Text(hud.visible ? std::to_wstring(pins) + L" pinned" : L"Hidden", Box(312, 88, 121, 36), Body, kMuted,
         DWRITE_TEXT_ALIGNMENT_TRAILING);
  const wchar_t* labels[] = {L"Frame rate", L"Internet ping", L"Frame time", L"Clock"};
  D2D1_MATRIX_3X2_F origin{};
  p.target->GetTransform(&origin);
  for (int i = 0; i < 4; ++i) {
    const auto id = HudPin + i;
    const auto r = hits[id];
    const float cy = Middle(r);
    const float chosen = checks[id];
    if (i) p.Line(26, cy - 41, 434, cy - 41, kText, .09f);
    p.Fill(r, 13, kText, .05f * hovering[id] + .025f * chosen);
    p.Text(labels[i], Box(32, cy - 18, 130, 36), Label, kText, DWRITE_TEXT_ALIGNMENT_LEADING, .78f + .22f * chosen);
    const auto metric = static_cast<HudMetric>(i);
    const float zoom = std::min(hud.scale / 100.f, 213.f / HudWidth(metric, hud));
    const float x = 278.f - HudWidth(metric, hud) * zoom * .5f;
    p.target->SetTransform(D2D1::Matrix3x2F(zoom, 0, 0, zoom, x, cy - zoom * kHudHeight / 2) * origin);
    DrawHudWidget(p.target, writer.Get(), metric, hud, *history, ping_ms, p.opacity);
    p.target->SetTransform(origin);
    p.Check(418, cy, chosen, hovering[id], pressure[id]);
  }
  Segment(p, HudLayoutPage, hud_switch.current, {L"Layout", L"Appearance"});
  const auto toggle = [&](int id, const wchar_t* label) {
    const auto r = hits[id];
    p.Fill(r, 10, kText, .04f * hovering[id]);
    p.Text(label, Box(r.left + 9, Middle(r) - 18, r.right - r.left - 52, 36), Label);
    p.Check(r.right - 19, Middle(r), checks[id], hovering[id], pressure[id]);
  };
  const float normal = p.opacity;
  p.opacity *= .3f + .7f * overlay_ui::Ease(rows);
  if (!styling) {
    toggle(HudVisible, L"Show HUD");
    if (!IsHudShortcut(value.hotkey, value.modifiers))
      p.Text(L"Ctrl + Shift + H", Box(660, 149, 144, 36), Small, kMuted, DWRITE_TEXT_ALIGNMENT_TRAILING);
    toggle(HudGraph, L"FPS graph");
    toggle(HudSnap, L"Snap to grid");
    for (float y : {197.f, 257.f, 317.f}) p.Line(502, y, 846, y, kText, .08f);
    p.Text(L"Grid spacing", Box(503, 339, 140, 36), Label);
    Segment(p, Spacing, grid_size.current, {L"8 px", L"16 px", L"32 px"});
  } else {
    Segment(p, Shape, hud_shape.current, {L"Pill", L"Tile", L"Text"});
    p.Text(L"Accent", Box(503, 192, 128, 36), Label);
    for (int i = 0; i < 5; ++i) {
      const auto id = Accent + i;
      const float x = hits[id].left + 19;
      const float radius = 11.f + 1.5f * hovering[id] - pressure[id];
      p.Dot(x, 210, radius, kHudAccents[i]);
      p.Outline(Box(x - 15, 195, 30, 30), 15, .8f * checks[id], 1.4f);
      p.Mark(x, 210, checks[id], kDark);
    }
    toggle(HudIcons, L"Icons");
    toggle(HudCompact, L"Compact");
    const auto slider = [&](int id, const wchar_t* label, float amount, int percent) {
      const auto r = hits[id];
      p.Text(label, Box(503, r.top - 26, 235, 28), Label);
      p.Text(std::to_wstring(percent) + L"%", Box(777, r.top - 26, 67, 28), Label, kMuted, DWRITE_TEXT_ALIGNMENT_TRAILING);
      p.Slider(r.left + 10, Middle(r), r.right - r.left - 20, amount, 1.f, hovering[id], pressure[id]);
    };
    slider(HudSize, L"Widget size", hud_size.current, hud.scale);
    if (hud.style != 2) slider(HudOpacity, L"Background opacity", hud_opacity.current, hud.opacity);
  }
  p.opacity = normal;
  const auto place = Grow(Box(500, 423, 348, 46), -1.2f * pressure[Arrange]);
  p.Fill(place, 14, kText, hud.Any() ? .09f + .07f * hovering[Arrange] : .035f);
  p.Outline(place, 14, .105f);
  p.Center(L"Arrange widgets", place, Label, kText, hud.Any() ? 1.f : .45f);
}

void GameOverlay::Impl::DrawGrid(Painter& p) {
  if (grid_alpha.current <= 0) return;
  RECT client{};
  if (!GetClientRect(window, &client)) return;
  const auto step = HudGridStep(value.hud, GetDpiForWindow(game));
  const float w = static_cast<float>(client.right), h = static_cast<float>(client.bottom);
  D2D1_MATRIX_3X2_F saved{};
  p.target->GetTransform(&saved);
  p.target->SetTransform(D2D1::Matrix3x2F::Identity());
  const auto aa = p.target->GetAntialiasMode();
  p.target->SetAntialiasMode(D2D1_ANTIALIAS_MODE_ALIASED);
  const auto strength = [&](int i) { return grid_alpha.current * (i % 4 == 0 ? .18f : .073f); };
  for (int x = step; x < client.right; x += step) p.Line(x + .5f, 0, x + .5f, h, kText, strength(x / step));
  for (int y = step; y < client.bottom; y += step) p.Line(0, y + .5f, w, y + .5f, kText, strength(y / step));
  const int selected = keyboard ? focus : pressed;
  if (selected >= HudMove && selected <= HudLast) {
    const auto& r = hud_layout.boxes[selected - HudMove];
    const float x = std::abs(r.left + r.right - client.right) <= 1 ? w / 2 : static_cast<float>(r.left);
    const float y = std::abs(r.top + r.bottom - client.bottom) <= 1 ? h / 2 : static_cast<float>(r.top);
    const auto ink = kHudAccents[value.hud.accent];
    p.Line(x + .5f, 0, x + .5f, h, ink, .86f);
    p.Line(0, y + .5f, w, y + .5f, ink, .86f);
  }
  p.target->SetAntialiasMode(aa);
  p.target->SetTransform(saved);
}

void GameOverlay::Impl::DrawPlacement(Painter& p) {
  DrawGrid(p);
  D2D1_MATRIX_3X2_F origin{};
  p.target->GetTransform(&origin);
  for (int i = 0; i < 4; ++i) {
    if (!value.hud.enabled[i]) continue;
    const int id = HudMove + i;
    const auto r = hits[id];
    const float zoom = hud_layout.scale / scale;
    p.target->SetTransform(D2D1::Matrix3x2F(zoom, 0, 0, zoom, r.left, r.top) * origin);
    DrawHudWidget(p.target, writer.Get(), static_cast<HudMetric>(i), value.hud, *history, ping_ms, p.opacity);
    p.target->SetTransform(origin);
    const float radius = value.hud.style == 0 ? 18 * zoom + 3 : 9 * zoom + 3;
    const float active = std::max(hovering[id], float(focus == id));
    p.Outline(Grow(r, 3), radius, .28f + .55f * active, 1.4f);
  }
  const auto button = hits[Done];
  p.Card(Box(173, button.top - 9, 526, 54), 20);
  p.Fill(hits[HudSnap], 12, kText, .07f * hovering[HudSnap]);
  p.Check(204, Middle(button), checks[HudSnap], hovering[HudSnap], pressure[HudSnap]);
  p.Text(L"Grid", Box(227, button.top, 59, 36), Label);
  Segment(p, Spacing, grid_size.current, {L"8 px", L"16 px", L"32 px"});
  const auto reset = hits[ResetPositions];
  p.Fill(reset, 12, kText, .08f + .08f * hovering[ResetPositions]);
  p.Center(L"Reset layout", reset, Label);
  p.Fill(Grow(button, -1.2f * pressure[Done]), 13, kText, .90f + .1f * hovering[Done]);
  p.Center(L"Done", button, Label, kDark);
  if (keyboard && focus != None && (focus < HudMove || focus > HudLast)) p.Outline(Grow(hits[focus], 2), 14, .9f);
}

void GameOverlay::Impl::Draw(Painter& p) {
  if (arranging) {
    DrawPlacement(p);
    return;
  }
  DrawStats(p);
  const float normal = p.opacity;
  const float eased = overlay_ui::Ease(panel);
  p.opacity *= .36f + .64f * eased;
  D2D1_MATRIX_3X2_F transform{};
  p.target->GetTransform(&transform);
  p.target->SetTransform(D2D1::Matrix3x2F::Translation(0, 6 * (1 - eased)) * transform);
  if (hud_tab) DrawHud(p);
  else if (crosshair) editor.Draw(p.target, writer.Get(), value.crosshair, p.opacity, value.animations);
  else DrawEffects(p);
  p.target->SetTransform(transform);
  p.opacity = normal;
  p.Card(Box(0, 508, 872, 62));
  p.Pill(Box(14, 518, 347, 42), 21);
  const auto chip = Box(18 + 113 * mode.current, 522, 113, 34);
  const auto labels = [&](UINT32 color) {
    p.Symbol(EffectsMode, 47, 539, color, .9f + .1f * hovering[EffectsMode]);
    p.Symbol(CrosshairMode, 151, 539, color, .9f + .1f * hovering[CrosshairMode]);
    p.Symbol(HudMode, 280, 539, color, .85f + .1f * hovering[HudMode]);
    p.Text(L"Effects", Box(63, 522, 66, 34), Label, color);
    p.Text(L"Crosshair", Box(167, 522, 75, 34), Label, color);
    p.Text(L"HUD", Box(297, 522, 56, 34), Label, color);
  };
  for (int id : {EffectsMode, CrosshairMode, HudMode}) p.Fill(hits[id], 17, kText, .086f * hovering[id]);
  labels(kText);
  p.Chip(chip, 17);
  p.target->PushAxisAlignedClip(chip, D2D1_ANTIALIAS_MODE_ALIASED);
  labels(kDark);
  p.target->PopAxisAlignedClip();
  const auto reset = Grow(hits[Reset], -1.2f * pressure[Reset]);
  p.Fill(reset, 11, kText, .07f + hovering[Reset] * .08f);
  p.Outline(reset, 11, .1f);
  p.Symbol(Reset, hud_tab ? 406.f : crosshair ? 388.f : 397.f, 539, kText, 1 + .12f * hovering[Reset]);
  p.Center(hud_tab ? L"Reset HUD" : crosshair ? L"Reset crosshair" : L"Reset effects", Box(395, 520, 122, 38));
  p.Fill(Grow(hits[ExitButton], -1.2f * pressure[ExitButton]), 11, kText, .90f + hovering[ExitButton] * .1f);
  p.Center(L"Close", hits[ExitButton], Label, kDark);
  if (keyboard && focus != None) p.Outline(Grow(hits[focus], 2), 10, .93f, 1.5f);
  const bool above = top >= scale * 55;
  const float height = above ? 40.f : 30.f;
  const auto tip_y = [above](float opacity) { return above ? -48 + 4 * (1 - opacity) : 55 - 3 * (1 - opacity); };
  if (hint.current > 0) {
    const auto tip = Box(499, tip_y(hint.current), 284, height);
    p.opacity *= hint.current;
    p.Fill(Grow(tip, 2), 14, 0, .35f);
    p.Fill(tip, 12, 0x222228, .97f);
    p.Outline(tip, 12, .18f);
    p.Center(ping_ms >= 0 ? L"Internet ping to 1.1.1.1 (Cloudflare)" : L"No reply from 1.1.1.1 (Cloudflare)",
             tip, Region);
    p.opacity = normal;
  }
  if (graph_hint.current > 0 && history->count) {
    const auto tip = Box(201, tip_y(graph_hint.current), 320, height);
    p.opacity *= graph_hint.current;
    p.Fill(Grow(tip, 2), 14, 0, .26f);
    p.Fill(tip, 12, 0x1b1b20, .97f);
    p.Outline(tip, 12, .14f);
    const auto metric = [&](float x, const wchar_t* label, float rate, UINT32 color) {
      wchar_t number[16]{};
      std::swprintf(number, std::size(number), L"%.0f", rate);
      p.Text(label, Box(x, tip.top, 43, height), Small, kMuted);
      p.Text(number, Box(x + 35, tip.top, 46, height), Heading, color, DWRITE_TEXT_ALIGNMENT_TRAILING);
    };
    metric(219, L"Low", history->low, kText);
    metric(322, L"Avg", history->average, kPositive);
    metric(425, L"Peak", history->high, kText);
    p.opacity = normal;
  }
}

void GameOverlay::Impl::DrawEffects(Painter& p) {
  p.Card(Box(0, 68, 528, 426));
  p.Card(Box(544, 68, 328, 275));
  p.Card(Box(544, 359, 328, 135));

  const auto check = [&](int id, float cx, float cy) {
    p.Check(cx, cy, checks[id], hovering[id], pressure[id]);
  };

  p.Symbol(EffectsMode, 35, 100, kText, 1.25f);
  p.Text(L"Effects", Box(57, 79, 218, 42), Title);
  p.Text(L"Enabled", Box(354, 82, 67, 36), Label, kText, DWRITE_TEXT_ALIGNMENT_TRAILING);
  check(Master, 442, 100);
  p.Fill(Grow(hits[Cross], -1.f * pressure[Cross]), 18, kText, .055f + hovering[Cross] * .1f);
  p.Line(485, 95, 495, 105, kText, 1, 1.5f);
  p.Line(495, 95, 485, 105, kText, 1, 1.5f);
  p.Pill(Box(20, 130, 488, 42), 21);
  const auto chip = Box(24 + 160 * tab.current, 134, 160, 34);
  for (int i = 0; i < 3; ++i) {
    p.Fill(hits[Tab + i], 17, kText, .086f * hovering[Tab + i]);
    p.Center(kTabs[i], hits[Tab + i], Label, kText, .86f + .14f * hovering[Tab + i]);
  }
  p.Chip(chip, 17);
  p.target->PushAxisAlignedClip(chip, D2D1_ANTIALIAS_MODE_ALIASED);
  for (int i = 0; i < 3; ++i) p.Center(kTabs[i], hits[Tab + i], Label, kDark);
  p.target->PopAxisAlignedClip();
  const float normal = p.opacity;
  p.opacity *= .53f + .47f * checks[Master];
  const float sky_opacity = p.opacity;
  const float ease = overlay_ui::Ease(rows);
  p.opacity *= .36f + .64f * ease;
  D2D1_MATRIX_3X2_F origin{};
  p.target->GetTransform(&origin);
  p.target->SetTransform(D2D1::Matrix3x2F::Translation(0, 5 * (1 - ease)) * origin);
  for (int i = 0; i < 6; ++i) {
    const int index = kRows[page][i];
    if (index < 0) continue;
    const auto r = hits[Slider + index];
    const float cy = Middle(r), level = strengths[index].current, on = checks[Effect + index];
    const float hover = std::max(hovering[Slider + index], hovering[Effect + index]);
    if (i) p.Line(24, cy - 24, 504, cy - 24, kBorder, .075f);
    if (hover > 0) p.Fill(Box(14, cy - 22, 500, 44), 9, kText, .035f * hover);
    p.Text(kEffects[index], Box(25, cy - 18, 184, 36), Label, kText, DWRITE_TEXT_ALIGNMENT_LEADING, .78f + .22f * on);
    const float glow = hovering[Slider + index];
    p.Slider(r.left + 10, cy, r.right - r.left - 20, level, on, glow, pressure[Slider + index]);
    const auto readout = Box(420, cy - 13, 49, 26);
    p.Fill(readout, 8, kText, .05f + .075f * glow);
    p.Outline(readout, 8, .07f);
    p.Center(std::to_wstring(value.strength[index]) + L"%", readout, Small, kText, .75f + .25f * on);
    check(Effect + index, 493, cy);
  }
  if (page == 2) {
    p.Line(24, 377, 504, 377, kBorder, .075f);
    p.Text(L"Reflective surfaces", Box(25, 400, 189, 34), Label);
    p.Pill(Box(217, 396, 291, 42), 21);
    const auto surface = Box(221 + 141 * reflection.current, 400, 142, 34);
    p.Center(L"Ground", hits[Ground]);
    p.Center(L"All surfaces", hits[Everything]);
    p.Chip(surface, 17);
    p.target->PushAxisAlignedClip(surface, D2D1_ANTIALIAS_MODE_ALIASED);
    p.Center(L"Ground", hits[Ground], Label, kDark);
    p.Center(L"All surfaces", hits[Everything], Label, kDark);
    p.target->PopAxisAlignedClip();
    p.Text(L"Applies when Reflections is on.", Box(25, 445, 480, 27), Small, kMuted);
  }
  p.target->SetTransform(origin);
  p.opacity = sky_opacity;
  p.Symbol(Sky, 575, 100, kText, 1.08f);
  p.Text(L"Sky & weather", Box(593, 78, 153, 42), Heading);
  p.Text(L"Sky light", Box(732, 82, 81, 36), Body, kText, DWRITE_TEXT_ALIGNMENT_TRAILING);
  check(Light, 835, 100);
  for (int i = 0; i < 9; ++i) DrawSky(p, i, hits[Sky + i]);
  p.opacity = normal;
  p.Symbol(Rebind, 575, 381, kText, 1 + .1f * hovering[Rebind]);
  p.Text(L"Overlay shortcut", Box(593, 365, 223, 32), Heading);
  p.Fill(hits[Rebind], 10, kText, (capturing ? .13f : .055f) + .06f * hovering[Rebind]);
  p.Outline(hits[Rebind], 10, capturing ? .85f : .14f);
  p.Text(capturing ? L"Press a shortcut…" : Shortcut(value), Box(577, 398, 194, 43), Label);
  p.Text(capturing ? L"Cancel" : L"Change", Box(765, 398, 72, 43), Body, kMuted, DWRITE_TEXT_ALIGNMENT_TRAILING);
  p.Text(invalid_key ? L"Try F2 or Shift + F3. Alt + F4 is reserved." :
         capturing ? L"Use F1–F24 or a modified letter or digit." : L"Changes apply immediately.",
         Box(564, 449, 293, 29), Small, invalid_key ? 0xffb790 : kMuted);
}

void GameOverlay::Impl::Publish() {
  dirty = true;
  if (preview) preview(value);
}

void GameOverlay::Impl::EditPlacement(bool edit) {
  if (edit && !value.hud.Any()) return;
  arranging = edit;
  focus = hot = pressed = None;
  dirty = true;
  if (!edit && value.animations) panel = 0;
  Layout();
}

void GameOverlay::Impl::MoveWidget(int id, int x, int y, bool precise) {
  const int index = id - HudMove;
  RECT client{};
  if (index < 0 || index >= 4 || !GetClientRect(window, &client)) return;
  const auto& box = hud_layout.boxes[index];
  const UINT dpi = GetDpiForWindow(game);
  if (value.hud.snap && !precise) {
    const int step = HudGridStep(value.hud, dpi);
    x = SnapHudAxis(x, client.right - (box.right - box.left), step);
    y = SnapHudAxis(y, client.bottom - (box.bottom - box.top), step);
  }
  auto& pos = value.hud.positions[index];
  const auto next = HudPositionAt(x, y, client.right, client.bottom, box, dpi);
  if (next == pos) return;
  pos = next;
  Layout();
  Publish();
}

void GameOverlay::Impl::SetHudLevel(int id, int amount) {
  const bool resize = id == HudSize;
  const int next = resize ? std::clamp(amount, 75, 150) : std::clamp(amount, 0, 100);
  auto& field = resize ? value.hud.scale : value.hud.opacity;
  if (field == next) return;
  field = next;
  Publish();
}

void GameOverlay::Impl::Activate(int id) {
  dirty = true;
  if (id == Signal) {
    show_graph = false;
    show_ping = !show_ping;
    return;
  }
  show_ping = false;
  if (id == Graph) {
    show_graph = !show_graph;
    return;
  }
  show_graph = false;
  if (id == Rebind) {
    capturing = !capturing;
    invalid_key = false;
    return;
  }
  capturing = invalid_key = false;
  if (id == ExitButton || id == Cross) {
    Finish();
    return;
  }
  if (id == EffectsMode || id == CrosshairMode || id == HudMode) {
    if (crosshair != (id == CrosshairMode) || hud_tab != (id == HudMode)) {
      crosshair = id == CrosshairMode;
      hud_tab = id == HudMode;
      focus = hot = None;
      panel = value.animations ? 0 : 1;
      Layout();
    }
    return;
  }
  if (hud_tab) {
    if (id == HudLayoutPage || id == HudStylePage) {
      if (styling != (id == HudStylePage)) rows = value.animations ? 0.f : 1.f;
      styling = id == HudStylePage;
      Layout();
      return;
    }
    if (id == Arrange || id == Done) {
      EditPlacement(id == Arrange);
      return;
    }
    auto& hud = value.hud;
    if (id == Reset) hud = HudSettings{};
    else if (id == ResetPositions) hud.positions = {};
    else if (id == HudSnap) hud.snap = !hud.snap;
    else if (id == HudIcons) hud.icons = !hud.icons;
    else if (id == HudCompact) hud.compact = !hud.compact;
    else if (id >= Spacing && id < Shape) {
      hud.grid = 8 << (id - Spacing);
      hud.snap = true;
    }
    else if (id >= Shape && id < Accent) hud.style = id - Shape;
    else if (id >= Accent && id <= LastAccent) hud.accent = id - Accent;
    else if (id == HudVisible) hud.visible = !hud.visible;
    else if (id == HudGraph) hud.graph = !hud.graph;
    else if (id >= HudPin && id < HudMove) {
      auto& pin = hud.enabled[id - HudPin];
      pin = !pin;
      if (pin) hud.visible = true;
    } else return;
    Layout();
    Publish();
    return;
  }
  if (id >= Tab && id < Sky) {
    if (page != id - Tab) rows = value.animations ? 0.f : 1.f;
    page = id - Tab;
    Layout();
    return;
  }
  if (id == Reset && crosshair) {
    value.crosshair = CrosshairStyle{};
  } else if (id == Reset) {
    value.enabled = true;
    value.sky_light = false;
    value.reflect_everything = false;
    value.sky.clear();
    value.checked.fill(false);
    value.strength.fill(kShaderStrengthDefault);
  } else if (id == Master) {
    value.enabled = !value.enabled;
  } else if (!value.enabled) {
    return;
  } else if (id == Light) {
    value.sky_light = !value.sky_light;
  } else if (id == Ground || id == Everything) {
    value.reflect_everything = id == Everything;
  } else if (id >= Sky && id < Effect) {
    value.sky = id == Sky ? std::string() : std::string(kSkyNames[id - Sky - 1]);
  } else if (id >= Effect && id < Count) {
    const int index = id >= Slider ? id - Slider : id - Effect;
    value.checked[index] = !value.checked[index];
  } else {
    return;
  }
  Publish();
}

void GameOverlay::Impl::Adjust(int index, int strength) {
  if (!value.enabled) return;
  strength = std::clamp(strength, 1, kShaderStrengthMax);
  if (value.checked[index] && strength == value.strength[index]) return;
  value.strength[index] = strength;
  value.checked[index] = true;
  Publish();
}

void GameOverlay::Impl::Drag(float x) {
  if (pressed < Slider && pressed != HudSize && pressed != HudOpacity) return;
  const Rect r = hits[pressed];
  const float position = std::clamp((x - r.left - 10) / (r.right - r.left - 20), 0.f, 1.f);
  if (pressed == HudSize || pressed == HudOpacity) {
    SetHudLevel(pressed, pressed == HudSize ? 75 + std::lround(position * 75) : std::lround(position * 100));
    return;
  }
  Adjust(pressed - Slider, 1 + static_cast<int>(std::lround(position * (kShaderStrengthMax - 1))));
}

void GameOverlay::Impl::Key(UINT key, bool down, LPARAM flags) {
  if (const UINT bit = Modifier(key)) {
    if (down) modifiers |= bit;
    else modifiers &= ~bit;
    return;
  }
  if (!down) return;
  const bool repeat = (flags & (1LL << 30)) != 0;
  if (repeat && (capturing || key < VK_LEFT || key > VK_DOWN)) return;
  const UINT held = modifiers | (GetForegroundWindow() == window ? HeldModifiers() : 0) |
                    ((flags & (1LL << 29)) ? MOD_ALT : 0);
  dirty = true;
  keyboard = true;
  if (key == VK_F4 && (held & MOD_ALT)) {
    Finish();
    return;
  }
  if (capturing) {
    if (key == VK_ESCAPE) {
      capturing = invalid_key = false;
    } else if (IsOverlayShortcut(key, held)) {
      value.hotkey = key;
      value.modifiers = held;
      capturing = invalid_key = false;
      Publish();
    } else {
      invalid_key = true;
    }
    return;
  }
  if (arranging && (key == VK_ESCAPE || (key == VK_RETURN && (focus == None || (focus >= HudMove && focus <= HudLast))))) {
    EditPlacement(false);
  } else if ((key == value.hotkey && held == value.modifiers) || key == VK_ESCAPE) {
    Finish();
  } else if (IsHudShortcut(key, held) && value.hud.Any()) {
    value.hud.visible = !value.hud.visible;
    if (arranging) EditPlacement(false);
    Publish();
  } else if (key == VK_TAB && (held & MOD_CONTROL)) {
    if (arranging) EditPlacement(false);
    const bool reverse = held & MOD_SHIFT;
    Activate(hud_tab ? (reverse ? CrosshairMode : EffectsMode) :
             crosshair ? (reverse ? EffectsMode : HudMode) : (reverse ? HudMode : CrosshairMode));
  } else if (crosshair) {
    if (editor.Key(key, held, value.crosshair)) Publish();
  } else if (key == VK_TAB) {
    const auto it = std::find(order.begin(), order.end(), focus);
    const bool back = (held & MOD_SHIFT) != 0;
    if (it == order.end()) focus = back ? order.back() : order.front();
    else if (back) focus = it == order.begin() ? order.back() : *(it - 1);
    else focus = it + 1 == order.end() ? order.front() : *(it + 1);
  } else if (key == VK_RETURN || key == VK_SPACE) {
    if (focus != None) Activate(focus);
  } else if (arranging && focus >= HudMove && focus <= HudLast && key >= VK_LEFT && key <= VK_DOWN) {
    const auto& box = hud_layout.boxes[focus - HudMove];
    const bool precise = (held & MOD_ALT) != 0;
    const int step = value.hud.snap && !precise ? HudGridStep(value.hud, GetDpiForWindow(game)) :
                     held & MOD_SHIFT ? 10 : 1;
    MoveWidget(focus, box.left + step * (int(key == VK_RIGHT) - int(key == VK_LEFT)),
               box.top + step * (int(key == VK_DOWN) - int(key == VK_UP)), precise);
  } else if (focus == HudSize || focus == HudOpacity) {
    int amount = focus == HudSize ? value.hud.scale : value.hud.opacity;
    if (key == VK_LEFT || key == VK_DOWN) --amount;
    else if (key == VK_RIGHT || key == VK_UP) ++amount;
    else if (key == VK_HOME) amount = 0;
    else if (key == VK_END) amount = 150;
    else return;
    SetHudLevel(focus, amount);
  } else if (focus >= Slider) {
    const auto index = focus - Slider;
    int level = value.strength[index];
    if (key == VK_LEFT || key == VK_DOWN) --level;
    else if (key == VK_RIGHT || key == VK_UP) ++level;
    else if (key == VK_HOME) level = 1;
    else if (key == VK_END) level = kShaderStrengthMax;
    else if (key == VK_PRIOR) level += 10;
    else if (key == VK_NEXT) level -= 10;
    else return;
    Adjust(index, level);
  } else if (key >= VK_LEFT && key <= VK_DOWN) {
    const int step = key == VK_LEFT || key == VK_UP ? -1 : 1;
    if (focus == HudLayoutPage || focus == HudStylePage) {
      focus = focus == HudLayoutPage ? HudStylePage : HudLayoutPage;
      Activate(focus);
    } else if (focus >= Spacing && focus <= LastAccent) {
      const int base = focus < Shape ? Spacing : focus < Accent ? Shape : Accent;
      const int count = base == Accent ? 5 : 3;
      focus = base + (focus - base + step + count) % count;
      Activate(focus);
    } else if (focus >= Tab && focus < Sky) {
      focus = Tab + (page + step + 3) % 3;
      Activate(focus);
    } else if (focus >= Sky && focus < Effect) {
      focus = Sky + (focus - Sky + step * ((key == VK_UP || key == VK_DOWN) ? 3 : 1) + 9) % 9;
      Activate(focus);
    } else if (focus == Ground || focus == Everything) {
      focus = step == 1 ? Everything : Ground;
      Activate(focus);
    }
  }
}

LRESULT GameOverlay::Impl::Message(UINT message, WPARAM w, LPARAM l) {
  if (closing) {
    if (message == WM_NCHITTEST) return HTTRANSPARENT;
    if (message == WM_MOUSEACTIVATE) return MA_NOACTIVATE;
    if (message == WM_TIMER && w == kExitTimer) {
      const float t = (GetTickCount64() - dismissed) / 210.f;
      if (t >= 1 || !IsWindowVisible(game) || IsIconic(game)) {
        DestroyWindow(window);
      } else {
        const float fade = 1 - t * t * (3 - 2 * t);
        reveal = exit_from * fade;
        blur_level = exit_blur * fade;
        Repaint();
      }
      return 0;
    }
    if ((message >= WM_KEYFIRST && message <= WM_KEYLAST) ||
        (message >= WM_MOUSEFIRST && message <= WM_MOUSELAST) || message == WM_CLOSE) return 0;
  }
  switch (message) {
    case WM_ERASEBKGND: return 1;
    case WM_PAINT: {
      PAINTSTRUCT ps{};
      BeginPaint(window, &ps);
      Repaint();
      EndPaint(window, &ps);
      return 0;
    }
    case WM_PRINT:
    case WM_PRINTCLIENT:
      if (w) Repaint(reinterpret_cast<HDC>(w));
      return 0;
    case WM_SIZE:
    case WM_DPICHANGED:
      dirty = true;
      return 0;
    case WM_CLOSE:
      Finish();
      return 0;
    case WM_KILLFOCUS:
      modifiers = 0;
      capturing = invalid_key = false;
      dirty = true;
      return 0;
    case WM_KEYDOWN:
    case WM_KEYUP:
    case WM_SYSKEYDOWN:
    case WM_SYSKEYUP:
      Key(static_cast<UINT>(w), message == WM_KEYDOWN || message == WM_SYSKEYDOWN, l);
      return 0;
    case WM_CHAR:
    case WM_SYSCHAR:
      return 0;
    case WM_SETCURSOR:
      SetCursor(LoadCursorW(nullptr, hot == None ? IDC_ARROW :
          hot >= HudMove && hot <= HudLast ? IDC_SIZEALL :
          hot >= Slider || hot == HudSize || hot == HudOpacity ? IDC_SIZEWE : IDC_HAND));
      return TRUE;
    case WM_MOUSEMOVE:
    case WM_LBUTTONDOWN:
    case WM_LBUTTONUP: {
      const float x = (GET_X_LPARAM(l) - left) / scale;
      const float y = (GET_Y_LPARAM(l) - top) / scale;
      const int id = Hit(x, y);
      if (!tracking) {
        TRACKMOUSEEVENT watch{sizeof(watch), TME_LEAVE, window, 0};
        tracking = TrackMouseEvent(&watch) != FALSE;
      }
      if (id != hot) {
        hot = id;
        dirty = true;
      }
      if (message == WM_LBUTTONDOWN) {
        if (id != Signal) show_ping = false;
        if (id != Graph) show_graph = false;
        const bool active = GetForegroundWindow() == window;
        if (active) SetFocus(window);
        keyboard = false;
        if (id != Rebind) capturing = invalid_key = false;
        pressed = focus = id;
        if (arranging && id >= HudMove && id <= HudLast) {
          const auto& box = hud_layout.boxes[id - HudMove];
          grip = {GET_X_LPARAM(l) - box.left, GET_Y_LPARAM(l) - box.top};
        }
        editor_drag = crosshair && id == None && x >= 0 && x < kWidth && y >= 68 && y <= 494;
        dirty = true;
        if (active && (pressed != None || editor_drag)) SetCapture(window);
      }
      if (crosshair && (editor_drag || message == WM_MOUSEMOVE)) {
        if (message == WM_LBUTTONUP) {
          editor_drag = false;
          if (GetCapture() == window) ReleaseCapture();
        }
        if (editor.Mouse(message, x, y, w, value.crosshair)) Publish();
        dirty = true;
        return 0;
      }
      if (arranging && pressed >= HudMove && pressed <= HudLast && message == WM_MOUSEMOVE) {
        MoveWidget(pressed, GET_X_LPARAM(l) - grip.x, GET_Y_LPARAM(l) - grip.y, (HeldModifiers() & MOD_ALT) != 0);
      } else {
        Drag(x);
      }
      if (message == WM_LBUTTONUP && pressed != None) {
        const int clicked = pressed;
        pressed = None;
        if (GetCapture() == window) ReleaseCapture();
        if (clicked < Slider && clicked == id) Activate(clicked);
      }
      return 0;
    }
    case WM_CAPTURECHANGED:
      if (editor_drag) {
        editor_drag = false;
        if (editor.Mouse(message, -1, -1, w, value.crosshair)) Publish();
      }
      pressed = None;
      dirty = true;
      return 0;
    case WM_MOUSELEAVE:
      if (crosshair && editor.Mouse(message, -1, -1, w, value.crosshair)) Publish();
      hot = None;
      tracking = false;
      dirty = true;
      return 0;
    case WM_MOUSEWHEEL:
      if (crosshair) {
        POINT point{GET_X_LPARAM(l), GET_Y_LPARAM(l)};
        ScreenToClient(window, &point);
        if (editor.Mouse(message, (point.x - left) / scale, (point.y - top) / scale, w, value.crosshair)) Publish();
        dirty = true;
      } else if (hot == HudSize || hot == HudOpacity) {
        SetHudLevel(hot, (hot == HudSize ? value.hud.scale : value.hud.opacity) + 5 * GET_WHEEL_DELTA_WPARAM(w) / WHEEL_DELTA);
      } else if (hot >= Slider) {
        Adjust(hot - Slider, value.strength[hot - Slider] + GET_WHEEL_DELTA_WPARAM(w) / WHEEL_DELTA);
      }
      return 0;
    default:
      return DefWindowProcW(window, message, w, l);
  }
}

LRESULT CALLBACK GameOverlay::Impl::Procedure(HWND hwnd, UINT message, WPARAM w, LPARAM l) {
  auto* self = reinterpret_cast<Impl*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
  if (message == WM_NCCREATE) {
    self = static_cast<Impl*>(reinterpret_cast<CREATESTRUCTW*>(l)->lpCreateParams);
    self->window = hwnd;
    SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(self));
  }
  if (message == WM_NCDESTROY && self) {
    if (self->dismissed) KillTimer(hwnd, kExitTimer);
    SetWindowLongPtrW(hwnd, GWLP_USERDATA, 0);
    self->window = nullptr;
    self->images = {};
    self->chart_fill.Reset();
    self->brush.Reset();
    if (self->blur) self->blur(0);
    self->surface.Reset();
    self = nullptr;
  }
  if (self) return self->Message(message, w, l);
  return DefWindowProcW(hwnd, message, w, l);
}

GameOverlay::GameOverlay(Blur blur) : blur_(blur) {}
GameOverlay::~GameOverlay() {
  if (impl_ && impl_->window) DestroyWindow(impl_->window);
}

bool GameOverlay::Show(HWND game, const GameOverlayState& initial, Callback preview, Callback save) {
  if (IsOpen()) return true;
  if (impl_ && impl_->window) DestroyWindow(impl_->window);
  auto next = std::make_unique<Impl>();
  next->blur = blur_;
  next->history = &history_;
  next->game = game;
  next->value = initial;
  if (!IsKnownSkyName(next->value.sky)) next->value.sky.clear();
  for (int& strength : next->value.strength) strength = std::clamp(strength, 1, kShaderStrengthMax);
  if (!IsOverlayShortcut(initial.hotkey, initial.modifiers)) {
    next->value.hotkey = VK_F2;
    next->value.modifiers = 0;
  }
  next->preview = std::move(preview);
  next->save = std::move(save);
  if (!next->Open()) return false;
  impl_ = std::move(next);
  return true;
}

void GameOverlay::Close() {
  if (IsOpen()) impl_->Finish();
}

bool GameOverlay::IsOpen() const { return hwnd() != nullptr; }
bool GameOverlay::CapturingKey() const { return IsOpen() && impl_->capturing; }
void GameOverlay::SetRegion(const std::wstring& value) {
  if (!IsOpen() || impl_->region == value) return;
  impl_->region = value;
  impl_->region_label = RegionLabel(value, impl_->writer.Get(), impl_->fonts[Region].Get());
  impl_->dirty = true;
}
void GameOverlay::Tick(double fps, double ping_ms) {
  const bool changed = fps >= 0 && history_.Push(fps, GetTickCount64());
  if (IsOpen()) {
    if (changed) impl_->dirty = true;
    impl_->Tick(ping_ms);
  }
}
HWND GameOverlay::hwnd() const { return impl_ && !impl_->closing ? impl_->window : nullptr; }

}
