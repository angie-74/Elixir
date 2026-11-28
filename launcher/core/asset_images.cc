// Copyright 2026 Elixir Project Authors
// Licensed under the Apache License, Version 2.0

#include "core/asset_images.h"

#include <windows.h>
#include <objbase.h>
#include <shlwapi.h>
#include <wincodec.h>
#include <wrl/client.h>

#include <algorithm>
#include <cmath>

namespace elixir::launcher {

namespace {

using Microsoft::WRL::ComPtr;

class ComScope {
 public:
  ComScope() : entered_(SUCCEEDED(CoInitializeEx(nullptr, COINIT_MULTITHREADED))) {}
  ~ComScope() {
    if (entered_) CoUninitialize();
  }
  ComScope(const ComScope&) = delete;
  ComScope& operator=(const ComScope&) = delete;

 private:
  bool entered_;
};

bool DecodeStream(IWICImagingFactory* factory, IStream* stream, Picture* out) {
  ComPtr<IWICBitmapDecoder> decoder;
  if (FAILED(factory->CreateDecoderFromStream(stream, nullptr, WICDecodeMetadataCacheOnDemand, &decoder))) return false;
  ComPtr<IWICBitmapFrameDecode> frame;
  if (FAILED(decoder->GetFrame(0, &frame))) return false;
  UINT width = 0;
  UINT height = 0;
  if (FAILED(frame->GetSize(&width, &height)) || width == 0 || height == 0) return false;
  if (width > kMaxPictureSide || height > kMaxPictureSide) return false;
  ComPtr<IWICFormatConverter> converter;
  if (FAILED(factory->CreateFormatConverter(&converter))) return false;
  if (FAILED(converter->Initialize(frame.Get(), GUID_WICPixelFormat32bppRGBA, WICBitmapDitherTypeNone, nullptr, 0.0,
                                   WICBitmapPaletteTypeCustom))) {
    return false;
  }
  out->width = width;
  out->height = height;
  out->rgba.assign(static_cast<std::size_t>(width) * height * 4, 0);
  return SUCCEEDED(converter->CopyPixels(nullptr, width * 4, static_cast<UINT>(out->rgba.size()), out->rgba.data()));
}

bool CreateFactory(ComPtr<IWICImagingFactory>* factory) {
  return SUCCEEDED(CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(factory->GetAddressOf())));
}

struct Span {
  std::uint32_t first = 0;
  std::uint32_t last = 0;
  float first_weight = 1.0f;
  float last_weight = 1.0f;
};

std::vector<Span> SpansFor(std::uint32_t source, std::uint32_t target) {
  std::vector<Span> spans(target);
  const double ratio = static_cast<double>(source) / target;
  for (std::uint32_t i = 0; i < target; ++i) {
    Span& span = spans[i];
    if (ratio >= 1.0) {
      const double begin = i * ratio;
      const double end = std::min(static_cast<double>(source), (i + 1) * ratio);
      span.first = std::min(source - 1, static_cast<std::uint32_t>(begin));
      span.last = std::min(source - 1, static_cast<std::uint32_t>(std::ceil(end)) - 1);
      if (span.last < span.first) span.last = span.first;
      span.first_weight = static_cast<float>(std::min(end, span.first + 1.0) - begin);
      span.last_weight = span.last == span.first ? 0.0f : static_cast<float>(end - span.last);
    } else {
      const double center = (i + 0.5) * ratio - 0.5;
      const double base = std::floor(center);
      const double fraction = center - base;
      const std::int64_t low = static_cast<std::int64_t>(base);
      span.first = static_cast<std::uint32_t>(std::clamp<std::int64_t>(low, 0, source - 1));
      span.last = static_cast<std::uint32_t>(std::clamp<std::int64_t>(low + 1, 0, source - 1));
      span.first_weight = static_cast<float>(1.0 - fraction);
      span.last_weight = span.last == span.first ? 0.0f : static_cast<float>(fraction);
      if (span.last == span.first) span.first_weight = 1.0f;
    }
  }
  return spans;
}

float SpanWeight(const Span& span, std::uint32_t index) {
  if (index == span.first) return span.first_weight;
  if (index == span.last) return span.last_weight;
  return 1.0f;
}

}

bool DecodePicture(std::string_view bytes, Picture* out) {
  if (bytes.empty() || bytes.size() > (256u << 20)) return false;
  ComScope com;
  ComPtr<IWICImagingFactory> factory;
  if (!CreateFactory(&factory)) return false;
  ComPtr<IStream> stream;
  stream.Attach(SHCreateMemStream(reinterpret_cast<const BYTE*>(bytes.data()), static_cast<UINT>(bytes.size())));
  if (!stream) return false;
  return DecodeStream(factory.Get(), stream.Get(), out);
}

bool DecodePictureFile(const std::wstring& path, Picture* out) {
  ComScope com;
  ComPtr<IWICImagingFactory> factory;
  if (!CreateFactory(&factory)) return false;
  ComPtr<IStream> stream;
  if (FAILED(SHCreateStreamOnFileEx(path.c_str(), STGM_READ | STGM_SHARE_DENY_NONE, FILE_ATTRIBUTE_NORMAL, FALSE, nullptr,
                                    &stream))) {
    return false;
  }
  return DecodeStream(factory.Get(), stream.Get(), out);
}

std::string EncodePng(const Picture& picture) {
  std::string out;
  if (picture.empty() || picture.rgba.size() != static_cast<std::size_t>(picture.width) * picture.height * 4) return out;
  ComScope com;
  ComPtr<IWICImagingFactory> factory;
  if (!CreateFactory(&factory)) return out;
  ComPtr<IStream> stream;
  if (FAILED(CreateStreamOnHGlobal(nullptr, TRUE, &stream))) return out;
  ComPtr<IWICBitmapEncoder> encoder;
  if (FAILED(factory->CreateEncoder(GUID_ContainerFormatPng, nullptr, &encoder))) return out;
  if (FAILED(encoder->Initialize(stream.Get(), WICBitmapEncoderNoCache))) return out;
  ComPtr<IWICBitmapFrameEncode> frame;
  if (FAILED(encoder->CreateNewFrame(&frame, nullptr)) || FAILED(frame->Initialize(nullptr))) return out;
  if (FAILED(frame->SetSize(picture.width, picture.height))) return out;
  WICPixelFormatGUID format = GUID_WICPixelFormat32bppBGRA;
  if (FAILED(frame->SetPixelFormat(&format)) || !IsEqualGUID(format, GUID_WICPixelFormat32bppBGRA)) return out;
  std::vector<std::uint8_t> bgra(picture.rgba.size());
  for (std::size_t i = 0; i < bgra.size(); i += 4) {
    bgra[i] = picture.rgba[i + 2];
    bgra[i + 1] = picture.rgba[i + 1];
    bgra[i + 2] = picture.rgba[i];
    bgra[i + 3] = picture.rgba[i + 3];
  }
  if (FAILED(frame->WritePixels(picture.height, picture.width * 4, static_cast<UINT>(bgra.size()), bgra.data()))) return out;
  if (FAILED(frame->Commit()) || FAILED(encoder->Commit())) return out;
  STATSTG stat{};
  if (FAILED(stream->Stat(&stat, STATFLAG_NONAME)) || stat.cbSize.QuadPart > (512ll << 20)) return out;
  const LARGE_INTEGER start{};
  if (FAILED(stream->Seek(start, STREAM_SEEK_SET, nullptr))) return out;
  out.assign(static_cast<std::size_t>(stat.cbSize.QuadPart), '\0');
  ULONG read = 0;
  if (FAILED(stream->Read(out.data(), static_cast<ULONG>(out.size()), &read)) || read != out.size()) out.clear();
  return out;
}

Picture ResizePicture(const Picture& source, std::uint32_t width, std::uint32_t height) {
  Picture out;
  if (source.empty() || width == 0 || height == 0) return out;
  if (source.width == width && source.height == height) return source;
  const std::vector<Span> columns = SpansFor(source.width, width);
  const std::vector<Span> rows = SpansFor(source.height, height);
  out.width = width;
  out.height = height;
  out.rgba.assign(static_cast<std::size_t>(width) * height * 4, 0);
  for (std::uint32_t y = 0; y < height; ++y) {
    const Span& row = rows[y];
    for (std::uint32_t x = 0; x < width; ++x) {
      const Span& column = columns[x];
      float sum[3] = {0.0f, 0.0f, 0.0f};
      float alpha = 0.0f;
      float total = 0.0f;
      for (std::uint32_t sy = row.first; sy <= row.last; ++sy) {
        const float wy = SpanWeight(row, sy);
        if (wy <= 0.0f) continue;
        const std::uint8_t* line = source.rgba.data() + static_cast<std::size_t>(sy) * source.width * 4;
        for (std::uint32_t sx = column.first; sx <= column.last; ++sx) {
          const float weight = wy * SpanWeight(column, sx);
          if (weight <= 0.0f) continue;
          const std::uint8_t* pixel = line + static_cast<std::size_t>(sx) * 4;
          const float opacity = pixel[3] * weight;
          sum[0] += pixel[0] * opacity;
          sum[1] += pixel[1] * opacity;
          sum[2] += pixel[2] * opacity;
          alpha += opacity;
          total += weight;
        }
      }
      std::uint8_t* target = out.rgba.data() + (static_cast<std::size_t>(y) * width + x) * 4;
      if (alpha > 0.0f) {
        for (int c = 0; c < 3; ++c) target[c] = static_cast<std::uint8_t>(std::clamp(sum[c] / alpha + 0.5f, 0.0f, 255.0f));
      } else {
        const std::uint8_t* first = source.rgba.data() + (static_cast<std::size_t>(row.first) * source.width + column.first) * 4;
        target[0] = first[0];
        target[1] = first[1];
        target[2] = first[2];
      }
      target[3] = total > 0.0f ? static_cast<std::uint8_t>(std::clamp(alpha / total + 0.5f, 0.0f, 255.0f)) : 0;
    }
  }
  return out;
}

Picture FitPicture(const Picture& source, std::uint32_t side) {
  if (source.empty() || side == 0) return {};
  const std::uint32_t longest = std::max(source.width, source.height);
  if (longest <= side) return source;
  const std::uint32_t width = std::max<std::uint32_t>(1, static_cast<std::uint32_t>(static_cast<std::uint64_t>(source.width) * side / longest));
  const std::uint32_t height = std::max<std::uint32_t>(1, static_cast<std::uint32_t>(static_cast<std::uint64_t>(source.height) * side / longest));
  return ResizePicture(source, width, height);
}

}
