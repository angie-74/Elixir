#include "window/hud_widget_painter.h"

#include <wrl/client.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <cwchar>
#include <iterator>
#include <string>
#include <utility>

namespace elixir {
namespace {

using Microsoft::WRL::ComPtr;
using Point = D2D1_POINT_2F;
constexpr UINT32 kWhite = 0xf8f8fa;
constexpr float kCenter = kHudHeight * .5f;

struct Readout {
  wchar_t text[32]{};
  UINT32 start = 0;
  UINT32 length = 0;
};

Readout Format(HudMetric metric, double fps, double ping, bool compact) {
  Readout result;
  const bool running = std::isfinite(fps) && fps > 0;
  const bool connected = std::isfinite(ping) && ping >= 0;
  wchar_t value[16] = L"—";
  const wchar_t* name = L"";
  const wchar_t* unit = L"";
  switch (metric) {
    case HudMetric::Fps:
      if (running) std::swprintf(value, std::size(value), L"%.0f", std::min(fps, 9999.0));
      unit = L" FPS";
      break;
    case HudMetric::Ping:
      if (!compact) name = L"Ping  ";
      if (connected) std::swprintf(value, std::size(value), L"%.0f", std::min(ping, 9999.0));
      if (connected || compact) unit = L" ms";
      break;
    case HudMetric::FrameTime:
      if (!compact) name = L"Frame  ";
      if (running || compact) unit = L" ms";
      if (running) {
        const double ms = std::min(9999.0, 1000.0 / fps);
        std::swprintf(value, std::size(value), ms < 100 ? L"%.1f" : L"%.0f", ms);
      }
      break;
    case HudMetric::Clock: {
      SYSTEMTIME time{};
      GetLocalTime(&time);
      std::swprintf(value, std::size(value), L"%02u:%02u", unsigned(time.wHour), unsigned(time.wMinute));
      break;
    }
  }
  std::swprintf(result.text, std::size(result.text), L"%ls%ls%ls", name, value, unit);
  result.start = static_cast<UINT32>(std::wcslen(name));
  result.length = static_cast<UINT32>(std::wcslen(value));
  return result;
}

struct TextCache {
  struct Entry {
    std::wstring text;
    float width = 0;
    ComPtr<IDWriteTextLayout> layout;
  };

  ComPtr<IDWriteFactory> writer;
  ComPtr<IDWriteTextFormat> face;
  std::array<Entry, 4> entries;

  IDWriteTextLayout* Get(IDWriteFactory* source, HudMetric metric, const Readout& content, float width) {
    if (writer.Get() != source || !face) {
      entries = {};
      writer = source;
      if (FAILED(writer->CreateTextFormat(L"Segoe UI", nullptr, DWRITE_FONT_WEIGHT_SEMI_BOLD,
              DWRITE_FONT_STYLE_NORMAL, DWRITE_FONT_STRETCH_NORMAL, 12, L"en-us", face.ReleaseAndGetAddressOf()))) {
        return nullptr;
      }
      face->SetWordWrapping(DWRITE_WORD_WRAPPING_NO_WRAP);
      face->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_CENTER);
      face->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
    }
    auto& entry = entries[static_cast<unsigned>(metric)];
    if (entry.text == content.text && entry.width == width && entry.layout) return entry.layout.Get();
    const auto length = static_cast<UINT32>(std::wcslen(content.text));
    ComPtr<IDWriteTextLayout> layout;
    if (FAILED(writer->CreateTextLayout(content.text, length, face.Get(), width, kHudHeight, &layout))) return nullptr;
    layout->SetFontSize(16, {content.start, content.length});
    DWRITE_TEXT_METRICS bounds{};
    if (SUCCEEDED(layout->GetMetrics(&bounds)) && bounds.width > width) {
      const float fit = width / bounds.width;
      layout->SetFontSize(12 * fit, {0, length});
      layout->SetFontSize(16 * fit, {content.start, content.length});
    }
    entry.text = content.text;
    entry.width = width;
    entry.layout = std::move(layout);
    return entry.layout.Get();
  }
};

struct Painter {
  ID2D1RenderTarget* canvas;
  ID2D1SolidColorBrush* brush;
  float alpha;

  ID2D1Brush* Ink(UINT32 color, float weight = 1) const {
    brush->SetColor(D2D1::ColorF(color, alpha * weight));
    return brush;
  }

  void Icon(HudMetric metric, ID2D1Brush* ink, float stroke) const {
    const auto line = [&](float x, float y, float u, float v) {
      canvas->DrawLine({x, y}, {u, v}, ink, stroke);
    };
    switch (metric) {
      case HudMetric::Fps: {
        const float edge = (stroke - 1.6f) * .6f;
        for (int i = 0; i < 3; ++i) {
          const float x = 11.f + 5 * i;
          const auto bar = D2D1::RectF(x - edge, 19.f - 4 * i - edge, x + 3 + edge, 25 + edge);
          canvas->FillRoundedRectangle({bar, 1 + edge, 1 + edge}, ink);
        }
        break;
      }
      case HudMetric::Ping:
        for (float radius : {4.f, 8.f, 12.f}) {
          Point last{};
          for (int i = -5; i <= 5; ++i) {
            const float a = i * .16f;
            const Point point{20 + radius * std::sin(a), 24 - radius * std::cos(a)};
            if (i != -5) canvas->DrawLine(last, point, ink, stroke);
            last = point;
          }
        }
        canvas->FillEllipse({{20, 24}, 1.55f, 1.55f}, ink);
        break;
      case HudMetric::FrameTime:
        canvas->DrawRoundedRectangle({{12, 11.5f, 28, 22.5f}, 2.2f, 2.2f}, ink, stroke);
        line(16, 25.5f, 24, 25.5f);
        break;
      case HudMetric::Clock:
        canvas->DrawEllipse({{21, 18}, 7.5f, 7.5f}, ink, stroke);
        line(21, 13.5f, 21, 18.5f);
        line(20.5f, 18, 24.5f, 20);
        break;
    }
  }

  void Graph(const OverlayFrameHistory& h, float shadow, UINT32 accent) const {
    constexpr float left = 13, right = 68;
    if (!h.count) {
      if (shadow > .15f) canvas->DrawLine({left, kCenter}, {right, kCenter}, Ink(0, shadow), 3);
      canvas->DrawLine({left, kCenter}, {right, kCenter}, Ink(accent, .54f), 1.4f);
      return;
    }
    const unsigned count = std::min(h.count, h.capacity);
    const float span = std::max({10.f, h.average * .08f, (h.high - h.low) * 1.12f});
    const float center = (h.low + h.high) * .5f;
    const auto point = [&](unsigned i) -> Point {
      const float rate = h.values[h.capacity - count + i];
      const float delta = std::clamp((rate - center) / span, -.5f, .5f);
      const float x = count == 1 ? right : left + (right - left) * i / (count - 1);
      return {x, kCenter - 16 * delta};
    };
    const Point tip = point(count - 1);
    if (count > 1) {
      ComPtr<ID2D1Factory> factory;
      ComPtr<ID2D1PathGeometry> path;
      ComPtr<ID2D1GeometrySink> sink;
      canvas->GetFactory(&factory);
      if (SUCCEEDED(factory->CreatePathGeometry(&path)) && SUCCEEDED(path->Open(&sink))) {
        Point last = point(0);
        sink->BeginFigure(last, D2D1_FIGURE_BEGIN_FILLED);
        for (unsigned i = 1; i < count; ++i) {
          const Point next = point(i);
          const float x = (last.x + next.x) * .5f;
          sink->AddBezier({{x, last.y}, {x, next.y}, next});
          last = next;
        }
        sink->SetSegmentFlags(D2D1_PATH_SEGMENT_FORCE_UNSTROKED);
        sink->AddLine({right, 28});
        sink->AddLine({left, 28});
        sink->EndFigure(D2D1_FIGURE_END_OPEN);
        if (SUCCEEDED(sink->Close())) {
          canvas->FillGeometry(path.Get(), Ink(accent, .13f));
          if (shadow > .15f) canvas->DrawGeometry(path.Get(), Ink(0, shadow), 3.4f);
          canvas->DrawGeometry(path.Get(), Ink(accent), 1.55f);
        }
      }
    }
    canvas->FillEllipse({tip, 4.2f, 4.2f}, Ink(accent, .20f));
    if (shadow > .15f) canvas->FillEllipse({tip, 3, 3}, Ink(0, shadow));
    canvas->FillEllipse({tip, 2.2f, 2.2f}, Ink(accent));
  }
};

}

void DrawHudWidget(ID2D1RenderTarget* canvas, IDWriteFactory* writer, HudMetric metric,
                   const HudSettings& style, const OverlayFrameHistory& history, double ping, float alpha) {
  const float width = static_cast<float>(HudWidth(metric, style));
  if (!canvas || !writer || width <= 0 || !std::isfinite(alpha) || alpha <= 0) return;
  const auto accent = kHudAccents[std::clamp(style.accent, 0, static_cast<int>(std::size(kHudAccents)) - 1)];
  const bool graph = metric == HudMetric::Fps && style.graph;
  const bool text_only = !graph && !style.icons;
  const float start = graph ? 76.f : text_only ? 8.f : metric == HudMetric::Fps ? 27.f : 32.f;
  thread_local TextCache cache;
  const auto content = Format(metric, history.current, ping, style.compact);
  auto* layout = cache.Get(writer, metric, content, width - start - 8);
  ComPtr<ID2D1SolidColorBrush> brush;
  if (!layout || FAILED(canvas->CreateSolidColorBrush(D2D1::ColorF(kWhite), &brush))) return;
  const Painter p{canvas, brush.Get(), std::min(alpha, 1.f)};
  const float opacity = style.style == 2 ? 0.f : std::clamp(style.opacity / 100.f, 0.f, 1.f);
  const float shadow = std::clamp((.74f - opacity) * 1.55f, .12f, .85f);
  if (opacity > 0) {
    const float radius = style.style == 1 ? 9.f : kCenter;
    const auto panel = D2D1::RoundedRect({.6f, .6f, width - .6f, kHudHeight - .6f}, radius, radius);
    canvas->FillRoundedRectangle(panel, p.Ink(0x0e0e12, opacity));
    canvas->DrawRoundedRectangle(panel, p.Ink(0xffffff, .17f * opacity));
  }
  if (graph) {
    p.Graph(history, shadow, accent);
  } else if (style.icons) {
    if (shadow > .15f) p.Icon(metric, p.Ink(0, shadow), 3.4f);
    p.Icon(metric, p.Ink(accent), 1.6f);
  }
  const auto draw = [&](float x, float y, ID2D1Brush* ink) {
    canvas->DrawTextLayout({start + x, y}, layout, ink, D2D1_DRAW_TEXT_OPTIONS_NO_SNAP);
  };
  if (shadow > .15f) {
    draw(-1.15f, 0, p.Ink(0, shadow));
    draw(1.15f, 0, p.Ink(0, shadow));
    draw(0, -1.15f, p.Ink(0, shadow));
  }
  draw(0, 1, p.Ink(0, shadow));
  draw(0, 0, p.Ink(text_only ? accent : kWhite));
}

}
