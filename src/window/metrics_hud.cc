#include "window/metrics_hud.h"

#include <d2d1.h>
#include <dwrite.h>
#include <wrl/client.h>

#include <array>
#include <cmath>

#include "window/hud_widget_painter.h"
#include "window/overlay_surface.h"

namespace elixir {
namespace {

using Microsoft::WRL::ComPtr;

double DisplayValue(HudMetric metric, const OverlayFrameHistory& history, double ping) {
  switch (metric) {
    case HudMetric::Fps:
    case HudMetric::FrameTime:
      return history.count ? history.current : -1;
    case HudMetric::Ping:
      return std::isfinite(ping) && ping >= 0 ? std::round(ping) : -1;
    case HudMetric::Clock: {
      SYSTEMTIME now{};
      GetLocalTime(&now);
      return now.wHour * 60 + now.wMinute;
    }
  }
  return -1;
}

struct Widget {
  HWND game;
  HWND window;
  OverlaySurface surface;
  RECT bounds{};
  float scale = 0;
  int opacity = -1;
  double value = -1;
  std::uint64_t sampled = 0;

  Widget(HWND owner, RECT position) : game(owner), bounds(position) {
    window = CreateWindowExW(WS_EX_LAYERED | WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE | WS_EX_TRANSPARENT,
                             L"STATIC", L"", WS_POPUP | WS_DISABLED, position.left, position.top, 1, 1,
                             game, nullptr, GetModuleHandleW(nullptr), nullptr);
  }

  ~Widget() {
    if (window && GetWindow(window, GW_OWNER) == game) DestroyWindow(window);
  }

  bool Update(ID2D1Factory* factory, IDWriteFactory* writer, HudMetric metric, const HudSettings& style,
              const OverlayFrameHistory& history, double ping, RECT position, float zoom) {
    if (!window) return false;
    if (position.left != bounds.left || position.top != bounds.top) {
      if (!SetWindowPos(window, nullptr, position.left, position.top, 0, 0,
                        SWP_NOSIZE | SWP_NOACTIVATE | SWP_NOZORDER | SWP_NOOWNERZORDER)) return false;
    }
    const bool resize = !surface.Target() || position.right - position.left != bounds.right - bounds.left ||
                        position.bottom - position.top != bounds.bottom - bounds.top;
    const auto current = DisplayValue(metric, history, ping);
    const auto sample = metric == HudMetric::Fps && style.graph ? history.sampled : 0;
    if (resize || scale != zoom || opacity != style.opacity || value != current || sampled != sample) {
      if (resize) {
        const auto size = D2D1::SizeU(position.right - position.left, position.bottom - position.top);
        if (!surface.Prepare(window, factory, size)) return false;
      }
      auto* canvas = surface.Target();
      canvas->BeginDraw();
      canvas->Clear(D2D1::ColorF(0, 0.f));
      canvas->SetTransform(D2D1::Matrix3x2F::Scale(zoom, zoom));
      DrawHudWidget(canvas, writer, metric, style, history, ping, 1.f);
      if (FAILED(canvas->EndDraw()) || !surface.Present(window)) return false;
      scale = zoom;
      opacity = style.opacity;
      value = current;
      sampled = sample;
    }
    bounds = position;
    if (!IsWindowVisible(window)) ShowWindow(window, SW_SHOWNOACTIVATE);
    return true;
  }
};

}

struct MetricsHud::Impl {
  HWND game = nullptr;
  ComPtr<ID2D1Factory> factory;
  ComPtr<IDWriteFactory> writer;
  std::array<std::unique_ptr<Widget>, 4> widgets;
  HudSettings settings;
  HudLayout layout;
  RECT client{};
  UINT dpi = 0;

  bool Open(HWND owner) {
    game = owner;
    return SUCCEEDED(D2D1CreateFactory(D2D1_FACTORY_TYPE_SINGLE_THREADED, factory.GetAddressOf())) &&
           SUCCEEDED(DWriteCreateFactory(DWRITE_FACTORY_TYPE_SHARED, __uuidof(IDWriteFactory),
                                         reinterpret_cast<IUnknown**>(writer.GetAddressOf())));
  }
};

MetricsHud::MetricsHud() = default;
MetricsHud::~MetricsHud() = default;

void MetricsHud::Close() { impl_.reset(); }

void MetricsHud::Update(HWND game, const HudSettings& style, const OverlayFrameHistory& history, double ping) {
  if (!style.visible || !style.Any() || !IsWindow(game)) {
    Close();
    return;
  }
  if (impl_ && impl_->game != game) Close();
  RECT client{};
  POINT origin{};
  if (GetForegroundWindow() != game || !IsWindowVisible(game) || IsIconic(game) ||
      !GetClientRect(game, &client) || IsRectEmpty(&client) || !ClientToScreen(game, &origin)) {
    if (impl_) {
      for (std::size_t i = 0; i < impl_->widgets.size(); ++i) {
        auto& widget = impl_->widgets[i];
        if (!style.enabled[i]) widget.reset();
        if (widget && IsWindowVisible(widget->window)) ShowWindow(widget->window, SW_HIDE);
      }
    }
    return;
  }
  if (!impl_) {
    impl_ = std::make_unique<Impl>();
    if (!impl_->Open(game)) {
      Close();
      return;
    }
  }
  auto& hud = *impl_;
  const UINT dpi = GetDpiForWindow(game);
  if (dpi != hud.dpi || !EqualRect(&client, &hud.client) || !(hud.settings == style)) {
    hud.layout = LayoutHud(style, client.right, client.bottom, dpi);
    hud.settings = style;
    hud.client = client;
    hud.dpi = dpi;
  }
  for (std::size_t i = 0; i < hud.widgets.size(); ++i) {
    auto& widget = hud.widgets[i];
    RECT position = hud.layout.boxes[i];
    if (!style.enabled[i] || IsRectEmpty(&position)) {
      widget.reset();
      continue;
    }
    OffsetRect(&position, origin.x, origin.y);
    if (!widget) widget = std::make_unique<Widget>(game, position);
    if (!widget->Update(hud.factory.Get(), hud.writer.Get(), static_cast<HudMetric>(i),
                        style, history, ping, position, hud.layout.scale)) widget.reset();
  }
}

}
