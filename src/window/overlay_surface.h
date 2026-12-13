#pragma once

#include <windows.h>
#include <d2d1.h>
#include <dcomp.h>
#include <dxgi1_2.h>
#include <wrl/client.h>

namespace elixir {

class OverlaySurface final {
 public:
  OverlaySurface() = default;
  ~OverlaySurface();
  OverlaySurface(const OverlaySurface&) = delete;
  OverlaySurface& operator=(const OverlaySurface&) = delete;

  bool Prepare(HWND window, ID2D1Factory* factory, D2D1_SIZE_U size);
  ID2D1RenderTarget* Target() const { return target_.Get(); }
  bool Present(HWND window);
  void Reset();

 private:
  bool Compose(HWND window, ID2D1Factory* factory, D2D1_SIZE_U size);
  bool Layer(HWND window, ID2D1Factory* factory, D2D1_SIZE_U size);

  Microsoft::WRL::ComPtr<IDCompositionDevice> composition_;
  Microsoft::WRL::ComPtr<IDCompositionTarget> root_;
  Microsoft::WRL::ComPtr<IDXGISwapChain1> swap_;
  Microsoft::WRL::ComPtr<ID2D1RenderTarget> target_;
  HDC dc_ = nullptr;
  HBITMAP bitmap_ = nullptr;
  HGDIOBJ previous_ = nullptr;
};

}
