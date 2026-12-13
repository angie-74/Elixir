#include "window/crosshair_hud.h"

#include <wincodec.h>
#include <wrl/client.h>

#include <algorithm>
#include <cmath>
#include <cstring>
#include <utility>

namespace elixir {
namespace {

using Microsoft::WRL::ComPtr;

float Opacity(int value) { return std::clamp(value, 0, 100) / 100.0f; }

unsigned char Byte(float value) {
  return static_cast<unsigned char>(std::clamp(value + 0.5f, 0.0f, 255.0f));
}

CrosshairBitmap Bitmap(int width, int height) {
  return {width, height, std::vector<unsigned char>(static_cast<std::size_t>(width) * height * 4)};
}

struct Rotation {
  float c, s;
  explicit Rotation(int degrees) {
    const float radians = std::clamp(degrees, -180, 180) * (3.14159265f / 180.0f);
    c = std::cos(radians);
    s = std::sin(radians);
    if (std::abs(c) < 1e-6f) c = 0;
    if (std::abs(s) < 1e-6f) s = 0;
  }
};

struct Apartment {
  HRESULT status = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
  ~Apartment() {
    if (SUCCEEDED(status)) CoUninitialize();
  }
};

bool DecodeImage(const std::wstring& path, int size, CrosshairBitmap* image) {
  WIN32_FILE_ATTRIBUTE_DATA info{};
  if (path.empty() || path.find(L'\0') != std::wstring::npos ||
      !GetFileAttributesExW(path.c_str(), GetFileExInfoStandard, &info) ||
      (info.dwFileAttributes & (FILE_ATTRIBUTE_DIRECTORY | FILE_ATTRIBUTE_REPARSE_POINT)) ||
      info.nFileSizeHigh || !info.nFileSizeLow || info.nFileSizeLow > (32u << 20)) return false;
  Apartment com;
  if (FAILED(com.status) && com.status != RPC_E_CHANGED_MODE) return false;
  ComPtr<IWICImagingFactory> factory;
  ComPtr<IWICBitmapDecoder> decoder;
  ComPtr<IWICBitmapFrameDecode> frame;
  GUID container{};
  UINT width = 0, height = 0;
  if (FAILED(CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER,
                              IID_PPV_ARGS(&factory))) ||
      FAILED(factory->CreateDecoderFromFilename(path.c_str(), nullptr, GENERIC_READ,
                                                 WICDecodeMetadataCacheOnDemand, &decoder)) ||
      FAILED(decoder->GetContainerFormat(&container)) ||
      (container != GUID_ContainerFormatPng && container != GUID_ContainerFormatJpeg &&
       container != GUID_ContainerFormatBmp) ||
      FAILED(decoder->GetFrame(0, &frame)) || FAILED(frame->GetSize(&width, &height)) ||
      !width || !height || width > 4096 || height > 4096) return false;
  const UINT longest = std::max(width, height);
  const int w = std::max(1, MulDiv(size, width, longest));
  const int h = std::max(1, MulDiv(size, height, longest));
  ComPtr<IWICFormatConverter> converter;
  ComPtr<IWICBitmapScaler> scaler;
  if (FAILED(factory->CreateFormatConverter(&converter)) ||
      FAILED(converter->Initialize(frame.Get(), GUID_WICPixelFormat32bppPBGRA, WICBitmapDitherTypeNone,
                                   nullptr, 0, WICBitmapPaletteTypeCustom)) ||
      FAILED(factory->CreateBitmapScaler(&scaler)) ||
      FAILED(scaler->Initialize(converter.Get(), w, h, WICBitmapInterpolationModeFant))) return false;
  *image = Bitmap(w, h);
  return SUCCEEDED(scaler->CopyPixels(nullptr, w * 4, static_cast<UINT>(image->pixels.size()), image->pixels.data()));
}

bool DrawImage(const CrosshairStyle& style, float scale, CrosshairBitmap* result) {
  CrosshairBitmap source;
  const int size = std::max(1, static_cast<int>(std::lround(std::clamp(style.image_size, 8, 256) * scale)));
  if (!DecodeImage(style.image_path, size, &source)) return false;
  const float opacity = Opacity(style.opacity);
  if (!style.rotation) {
    if (opacity < 1) for (auto& value : source.pixels) value = Byte(value * opacity);
    *result = std::move(source);
    return true;
  }
  const Rotation r(style.rotation);
  const auto extent = [&](int w, int h) {
    return static_cast<int>(std::ceil(std::abs(r.c) * w + std::abs(r.s) * h));
  };
  *result = Bitmap(extent(source.width, source.height), extent(source.height, source.width));
  for (int y = 0; y < result->height; ++y) {
    auto* pixel = result->pixels.data() + y * result->width * 4;
    const float dy = y - (result->height - 1) * 0.5f;
    for (int x = 0; x < result->width; ++x, pixel += 4) {
      const float dx = x - (result->width - 1) * 0.5f;
      const float u = r.c * dx + r.s * dy + (source.width - 1) * 0.5f;
      const float v = r.c * dy - r.s * dx + (source.height - 1) * 0.5f;
      const int ix = static_cast<int>(std::floor(u)), iy = static_cast<int>(std::floor(v));
      float channels[4]{};
      for (int j = iy; j <= iy + 1; ++j) {
        if (j < 0 || j >= source.height) continue;
        for (int i = ix; i <= ix + 1; ++i) {
          if (i < 0 || i >= source.width) continue;
          const float weight = (1.0f - std::abs(u - i)) * (1.0f - std::abs(v - j));
          const auto* sample = &source.pixels[(j * source.width + i) * 4];
          for (int k = 0; k < 4; ++k) channels[k] += weight * sample[k];
        }
      }
      for (int k = 0; k < 4; ++k) pixel[k] = Byte(channels[k] * opacity);
    }
  }
  return true;
}

struct Lines {
  float gap, horizontal, vertical, half, opacity;
  Lines(const CrosshairLines& lines, float scale)
      : gap(std::clamp(lines.gap, 0, 45) * scale),
        horizontal(gap + std::clamp(lines.length, 1, 40) * scale),
        vertical(lines.linked ? horizontal : gap + std::clamp(lines.vertical, 1, 40) * scale),
        half(std::clamp(lines.thickness, 1, 12) * scale * 0.5f),
        opacity(lines.enabled ? Opacity(lines.opacity) : 0) {}

  float Extent() const { return opacity > 0 ? std::max(horizontal, vertical) + half : 0; }
  float Distance(float x, float y, bool tee) const {
    const float ax = std::abs(x), ay = std::abs(y), down = tee ? y : ay;
    const float across = gap > 0 ? std::max(gap - ax, ax - horizontal) : ax - horizontal;
    const float along = tee || gap > 0 ? std::max(gap - down, down - vertical) : down - vertical;
    return std::min(std::max(across, ay - half), std::max(along, ax - half));
  }
};

bool Upload(HWND window, const CrosshairBitmap& image, POINT dest, POINT origin, SIZE size) {
  BITMAPINFO info{};
  info.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
  info.bmiHeader.biWidth = image.width;
  info.bmiHeader.biHeight = -image.height;
  info.bmiHeader.biPlanes = 1;
  info.bmiHeader.biBitCount = 32;
  info.bmiHeader.biCompression = BI_RGB;
  HDC dc = CreateCompatibleDC(nullptr);
  if (!dc) return false;
  void* bits = nullptr;
  HBITMAP bitmap = CreateDIBSection(dc, &info, DIB_RGB_COLORS, &bits, nullptr, 0);
  bool ok = false;
  if (bitmap && bits) {
    std::memcpy(bits, image.pixels.data(), image.pixels.size());
    HGDIOBJ previous = SelectObject(dc, bitmap);
    BLENDFUNCTION alpha{AC_SRC_OVER, 0, 255, AC_SRC_ALPHA};
    ok = UpdateLayeredWindow(window, nullptr, &dest, &size, dc, &origin, 0, &alpha, ULW_ALPHA) != FALSE;
    SelectObject(dc, previous);
  }
  if (bitmap) DeleteObject(bitmap);
  DeleteDC(dc);
  return ok;
}

}

bool RenderCrosshair(const CrosshairStyle& style, float scale, CrosshairBitmap* result) {
  if (!result) return false;
  *result = {};
  if (!std::isfinite(scale) || scale <= 0) return false;
  scale = std::min(scale, 4.0f);
  if (style.use_image) return DrawImage(style, scale, result);
  const Rotation r(style.rotation);
  const Lines inner(style.inner, scale), outer(style.outer, scale);
  const float dot = style.dot ? std::clamp(style.dot_size, 1, 30) * scale * 0.5f : 0;
  const float radius = style.ring ? std::clamp(style.ring_radius, 2, 48) * scale : 0;
  const float ring = style.ring ? std::clamp(style.ring_width, 1, 10) * scale * 0.5f : 0;
  const float border = style.outline ? std::clamp(style.outline_width, 1, 6) * scale : 0;
  const float opacity = Opacity(style.opacity), edge = Opacity(style.outline_opacity);
  const float extent = std::max({inner.Extent(), outer.Extent(), dot, radius + ring}) + border + 1;
  const float align = inner.opacity ? inner.half : outer.opacity ? outer.half : dot ? dot : ring;
  const int side = 2 * static_cast<int>(std::ceil(extent)) + (std::lround(align * 2) & 1);
  const float center = (side - 1) * 0.5f;
  *result = Bitmap(side, side);
  auto* pixel = result->pixels.data();
  for (int y = 0; y < side; ++y) {
    const float dy = y - center;
    for (int x = 0; x < side; ++x, pixel += 4) {
      const float dx = x - center;
      const float u = r.c * dx + r.s * dy, v = r.c * dy - r.s * dx;
      float ink = 0, expanded = 0;
      const auto layer = [&](float distance, float alpha) {
        ink = std::max(ink, alpha * std::clamp(0.5f - distance, 0.0f, 1.0f));
        expanded = std::max(expanded, alpha * std::clamp(0.5f + border - distance, 0.0f, 1.0f));
      };
      if (inner.opacity) layer(inner.Distance(u, v, style.tee), inner.opacity);
      if (outer.opacity) layer(outer.Distance(u, v, style.tee), outer.opacity);
      if (dot || ring) {
        const float distance = std::sqrt(dx * dx + dy * dy);
        if (dot) layer(distance - dot, Opacity(style.dot_opacity));
        if (ring) layer(std::abs(distance - radius) - ring, 1);
      }
      for (int c = 0; c < 3; ++c) pixel[c] = Byte(((style.rgb >> (c * 8)) & 255) * ink * opacity);
      pixel[3] = Byte((ink + edge * (expanded - ink)) * opacity * 255);
    }
  }
  return true;
}

struct CrosshairHud::Impl {
  HWND owner = nullptr;
  HWND window = nullptr;
  CrosshairStyle style;
  CrosshairBitmap image;
  RECT last{};
  POINT source{};
  ULONGLONG next = 0;

  ~Impl() {
    if (window && GetWindow(window, GW_OWNER) == owner) DestroyWindow(window);
  }

  void Hide() {
    if (window && IsWindowVisible(window)) ShowWindow(window, SW_HIDE);
    next = 0;
  }
};

CrosshairHud::CrosshairHud() = default;
CrosshairHud::~CrosshairHud() = default;

void CrosshairHud::Close() { impl_.reset(); }

void CrosshairHud::Update(HWND game, const CrosshairStyle& style) {
  if (!style.enabled || style.opacity <= 0 || !IsWindow(game)) {
    Close();
    return;
  }
  if (impl_ && impl_->owner != game) Close();
  if (GetForegroundWindow() != game || !IsWindowVisible(game) || IsIconic(game)) {
    if (impl_) impl_->Hide();
    return;
  }
  if (!impl_) impl_ = std::make_unique<Impl>();
  auto& hud = *impl_;
  const auto now = GetTickCount64();
  const bool changed = hud.style != style;
  if (!changed && now < hud.next) return;
  hud.next = now + 30;
  hud.owner = game;
  if (changed) {
    hud.style = style;
    hud.last = {};
    if (!RenderCrosshair(style, 1.0f, &hud.image)) {
      hud.Hide();
      return;
    }
  }
  if (hud.image.pixels.empty()) return;
  RECT client{};
  POINT screen{};
  if (!GetClientRect(game, &client) || !ClientToScreen(game, &screen)) {
    hud.Hide();
    return;
  }
  const LONG x = client.right / 2 - hud.image.width / 2 + std::clamp(style.offset_x, -160, 160);
  const LONG y = client.bottom / 2 - hud.image.height / 2 + std::clamp(style.offset_y, -160, 160);
  const RECT desired{x, y, x + hud.image.width, y + hud.image.height};
  RECT visible{};
  if (!IntersectRect(&visible, &client, &desired)) {
    hud.Hide();
    return;
  }
  const POINT source{visible.left - x, visible.top - y};
  OffsetRect(&visible, screen.x, screen.y);
  if (!hud.window) {
    hud.window = CreateWindowExW(WS_EX_LAYERED | WS_EX_TRANSPARENT | WS_EX_NOACTIVATE | WS_EX_TOOLWINDOW,
                                 L"STATIC", L"", WS_POPUP | WS_DISABLED, 0, 0, 1, 1, game, nullptr,
                                 GetModuleHandleW(nullptr), nullptr);
    if (!hud.window) return;
  }
  if (changed || !EqualRect(&visible, &hud.last) || source.x != hud.source.x || source.y != hud.source.y) {
    if (!Upload(hud.window, hud.image, {visible.left, visible.top}, source,
                {visible.right - visible.left, visible.bottom - visible.top})) {
      hud.Hide();
      return;
    }
    hud.last = visible;
    hud.source = source;
  }
  if (!IsWindowVisible(hud.window)) ShowWindow(hud.window, SW_SHOWNOACTIVATE);
}

}
