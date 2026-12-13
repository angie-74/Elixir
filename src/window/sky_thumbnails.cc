#include "window/sky_thumbnails.h"

#include <windows.h>
#include <wincodec.h>
#include <wrl/client.h>

#include <iterator>
#include <mutex>

#include "graphics/sky_names.h"

namespace elixir::overlay_art {
namespace {

using Microsoft::WRL::ComPtr;

struct Png {
  const BYTE* data;
  DWORD size;
};

#include "sky_thumbnails.inc"

static_assert(std::size(skies) == kSkyNames.size());

bool Decode(Png png, UINT width, UINT height, BYTE* pixels) {
  ComPtr<IWICImagingFactory> factory;
  ComPtr<IWICStream> stream;
  ComPtr<IWICBitmapDecoder> decoder;
  ComPtr<IWICBitmapFrameDecode> frame;
  ComPtr<IWICFormatConverter> converted;
  if (FAILED(CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER,
                              IID_PPV_ARGS(factory.GetAddressOf()))) ||
      FAILED(factory->CreateStream(&stream)) ||
      FAILED(stream->InitializeFromMemory(const_cast<BYTE*>(png.data), png.size)) ||
      FAILED(factory->CreateDecoderFromStream(stream.Get(), nullptr, WICDecodeMetadataCacheOnLoad, &decoder)) ||
      FAILED(decoder->GetFrame(0, &frame)) || FAILED(factory->CreateFormatConverter(&converted)) ||
      FAILED(converted->Initialize(frame.Get(), GUID_WICPixelFormat32bppPBGRA, WICBitmapDitherTypeNone, nullptr,
                                   0, WICBitmapPaletteTypeCustom))) {
    return false;
  }
  ComPtr<IWICBitmapScaler> scaled;
  UINT w = 0, h = 0;
  if (FAILED(converted->GetSize(&w, &h))) return false;
  IWICBitmapSource* source = converted.Get();
  if (w != width || h != height) {
    if (FAILED(factory->CreateBitmapScaler(&scaled)) ||
        FAILED(scaled->Initialize(source, width, height, WICBitmapInterpolationModeFant))) {
      return false;
    }
    source = scaled.Get();
  }
  return SUCCEEDED(source->CopyPixels(nullptr, width * 4, width * height * 4, pixels));
}

template <unsigned Width, unsigned Height>
struct Thumbnail {
  std::once_flag once;
  bool ready = false;
  BYTE pixels[Width * Height * 4]{};

  const BYTE* Load(Png image) {
    std::call_once(once, [&] {
      const HRESULT com = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
      if (SUCCEEDED(com) || com == RPC_E_CHANGED_MODE) ready = Decode(image, Width, Height, pixels);
      if (SUCCEEDED(com)) CoUninitialize();
    });
    return ready ? pixels : nullptr;
  }
};

}

const unsigned char* SkyPixels(int index) {
  if (index <= 0 || index > static_cast<int>(std::size(skies))) return nullptr;
  static Thumbnail<kSkyWidth, kSkyHeight> images[std::size(skies)];
  return images[index - 1].Load(skies[index - 1]);
}

const unsigned char* LogoPixels() {
  static Thumbnail<64, 64> logo;
  return logo.Load({png_logo, sizeof(png_logo)});
}

}
