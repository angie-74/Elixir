#include "window/overlay_surface.h"

#include <d3d11.h>

namespace elixir {
namespace {

using Microsoft::WRL::ComPtr;

D2D1_RENDER_TARGET_PROPERTIES Properties(D2D1_RENDER_TARGET_TYPE type) {
  return D2D1::RenderTargetProperties(type,
      D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED), 96, 96);
}

}

OverlaySurface::~OverlaySurface() { Reset(); }

void OverlaySurface::Reset() {
  target_.Reset();
  root_.Reset();
  swap_.Reset();
  composition_.Reset();
  if (previous_) SelectObject(dc_, previous_);
  if (bitmap_) DeleteObject(bitmap_);
  if (dc_) DeleteDC(dc_);
  previous_ = nullptr;
  bitmap_ = nullptr;
  dc_ = nullptr;
}

bool OverlaySurface::Compose(HWND window, ID2D1Factory* factory, D2D1_SIZE_U size) {
  if (!swap_) {
    ComPtr<ID3D11Device> device;
    ComPtr<IDXGIDevice> dxgi;
    ComPtr<IDXGIAdapter> adapter;
    ComPtr<IDXGIFactory2> presenter;
    if (FAILED(D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_HARDWARE, nullptr, D3D11_CREATE_DEVICE_BGRA_SUPPORT,
                                nullptr, 0, D3D11_SDK_VERSION, &device, nullptr, nullptr)) ||
        FAILED(device.As(&dxgi)) || FAILED(dxgi->GetAdapter(&adapter)) ||
        FAILED(adapter->GetParent(IID_PPV_ARGS(&presenter)))) return false;

    DXGI_SWAP_CHAIN_DESC1 desc{};
    desc.Width = size.width;
    desc.Height = size.height;
    desc.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
    desc.SampleDesc.Count = 1;
    desc.BufferCount = 2;
    desc.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
    desc.Scaling = DXGI_SCALING_STRETCH;
    desc.SwapEffect = DXGI_SWAP_EFFECT_FLIP_SEQUENTIAL;
    desc.AlphaMode = DXGI_ALPHA_MODE_PREMULTIPLIED;
    ComPtr<IDCompositionVisual> visual;
    if (FAILED(presenter->CreateSwapChainForComposition(device.Get(), &desc, nullptr, &swap_)) ||
        FAILED(DCompositionCreateDevice(dxgi.Get(), IID_PPV_ARGS(&composition_))) ||
        FAILED(composition_->CreateTargetForHwnd(window, TRUE, &root_)) ||
        FAILED(composition_->CreateVisual(&visual)) ||
        FAILED(visual->SetContent(swap_.Get())) || FAILED(root_->SetRoot(visual.Get())) ||
        FAILED(composition_->Commit())) return false;
  } else if (FAILED(swap_->ResizeBuffers(0, size.width, size.height, DXGI_FORMAT_UNKNOWN, 0))) {
    return false;
  }
  ComPtr<IDXGISurface> surface;
  return SUCCEEDED(swap_->GetBuffer(0, IID_PPV_ARGS(&surface))) &&
         SUCCEEDED(factory->CreateDxgiSurfaceRenderTarget(surface.Get(), Properties(D2D1_RENDER_TARGET_TYPE_DEFAULT), &target_));
}

bool OverlaySurface::Layer(HWND window, ID2D1Factory* factory, D2D1_SIZE_U size) {
  const auto style = GetWindowLongPtrW(window, GWL_EXSTYLE);
  if (!(style & WS_EX_LAYERED)) {
    if (!SetWindowLongPtrW(window, GWL_EXSTYLE, (style & ~WS_EX_NOREDIRECTIONBITMAP) | WS_EX_LAYERED)) return false;
    SetWindowPos(window, nullptr, 0, 0, 0, 0, SWP_FRAMECHANGED | SWP_NOMOVE | SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE);
  }
  BITMAPINFO info{};
  info.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
  info.bmiHeader.biWidth = static_cast<LONG>(size.width);
  info.bmiHeader.biHeight = -static_cast<LONG>(size.height);
  info.bmiHeader.biPlanes = 1;
  info.bmiHeader.biBitCount = 32;
  void* pixels = nullptr;
  dc_ = CreateCompatibleDC(nullptr);
  if (!dc_) return false;
  bitmap_ = CreateDIBSection(dc_, &info, DIB_RGB_COLORS, &pixels, nullptr, 0);
  if (!bitmap_ || !(previous_ = SelectObject(dc_, bitmap_))) return false;
  const RECT area{0, 0, info.bmiHeader.biWidth, -info.bmiHeader.biHeight};
  const auto props = Properties(D2D1_RENDER_TARGET_TYPE_SOFTWARE);
  ComPtr<ID2D1DCRenderTarget> renderer;
  if (FAILED(factory->CreateDCRenderTarget(&props, &renderer)) || FAILED(renderer->BindDC(dc_, &area))) return false;
  target_ = renderer;
  return true;
}

bool OverlaySurface::Prepare(HWND window, ID2D1Factory* factory, D2D1_SIZE_U size) {
  target_.Reset();
  if ((GetWindowLongPtrW(window, GWL_EXSTYLE) & WS_EX_LAYERED) || !Compose(window, factory, size)) {
    Reset();
    if (!Layer(window, factory, size)) {
      Reset();
      return false;
    }
  }
  target_->SetTextAntialiasMode(D2D1_TEXT_ANTIALIAS_MODE_GRAYSCALE);
  return true;
}

bool OverlaySurface::Present(HWND window) {
  if (swap_) return SUCCEEDED(swap_->Present(0, 0));
  if (!dc_ || !target_) return false;
  const auto pixels = target_->GetPixelSize();
  SIZE size{static_cast<LONG>(pixels.width), static_cast<LONG>(pixels.height)};
  POINT source{};
  BLENDFUNCTION blend{AC_SRC_OVER, 0, 255, AC_SRC_ALPHA};
  return UpdateLayeredWindow(window, nullptr, nullptr, &size, dc_, &source, 0, &blend, ULW_ALPHA) != FALSE;
}

}
