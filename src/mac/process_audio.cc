// Copyright 2026 Elixir Project Authors
// Licensed under the Apache License, Version 2.0
#include "mac/process_audio.h"

#include <windows.h>

#include <audiopolicy.h>
#include <mmdeviceapi.h>

#include <propsys.h>

#include <atomic>

namespace elixir::mac {
namespace {

std::atomic<int> g_sessions_muted{0};

constexpr PROPERTYKEY kFriendlyName = {{0xa45c254e, 0xdf1c, 0x4efd, {0x80, 0x20, 0x67, 0xd1, 0x46, 0xa8, 0x50, 0xe0}}, 14};

template <typename T>
void Release(T* object) {
  if (object != nullptr) object->Release();
}

}

std::string AudioEndpointName(const std::string& endpoint_id) {
  if (endpoint_id.empty() || endpoint_id == "default" || endpoint_id == "disabled") return {};
  const int wide_size = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, endpoint_id.data(),
                                            static_cast<int>(endpoint_id.size()), nullptr, 0);
  if (wide_size <= 0) return {};
  std::wstring id(static_cast<std::size_t>(wide_size), L'\0');
  MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, endpoint_id.data(), static_cast<int>(endpoint_id.size()),
                      id.data(), wide_size);
  std::string name;
  const HRESULT initialized = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
  IMMDeviceEnumerator* enumerator = nullptr;
  if (SUCCEEDED(CoCreateInstance(__uuidof(MMDeviceEnumerator), nullptr, CLSCTX_ALL, __uuidof(IMMDeviceEnumerator),
                                 reinterpret_cast<void**>(&enumerator)))) {
    IMMDevice* device = nullptr;
    IPropertyStore* store = nullptr;
    if (SUCCEEDED(enumerator->GetDevice(id.c_str(), &device)) &&
        SUCCEEDED(device->OpenPropertyStore(STGM_READ, &store))) {
      PROPVARIANT value;
      PropVariantInit(&value);
      if (SUCCEEDED(store->GetValue(kFriendlyName, &value)) && value.vt == VT_LPWSTR && value.pwszVal != nullptr) {
        const int size = WideCharToMultiByte(CP_UTF8, 0, value.pwszVal, -1, nullptr, 0, nullptr, nullptr);
        if (size > 1) {
          name.resize(static_cast<std::size_t>(size - 1));
          WideCharToMultiByte(CP_UTF8, 0, value.pwszVal, -1, name.data(), size, nullptr, nullptr);
        }
      }
      PropVariantClear(&value);
    }
    Release(store);
    Release(device);
  }
  Release(enumerator);
  if (SUCCEEDED(initialized)) CoUninitialize();
  return name;
}

void SetProcessAudioMuted(bool muted) {
  const HRESULT initialized = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
  int changed = 0;
  IMMDeviceEnumerator* enumerator = nullptr;
  if (SUCCEEDED(CoCreateInstance(__uuidof(MMDeviceEnumerator), nullptr, CLSCTX_ALL, __uuidof(IMMDeviceEnumerator),
                                 reinterpret_cast<void**>(&enumerator)))) {
    IMMDeviceCollection* devices = nullptr;
    UINT count = 0;
    if (SUCCEEDED(enumerator->EnumAudioEndpoints(eRender, DEVICE_STATE_ACTIVE, &devices)) &&
        SUCCEEDED(devices->GetCount(&count))) {
      for (UINT index = 0; index < count; ++index) {
        IMMDevice* device = nullptr;
        if (FAILED(devices->Item(index, &device))) continue;
        IAudioSessionManager* manager = nullptr;
        if (SUCCEEDED(device->Activate(__uuidof(IAudioSessionManager), CLSCTX_ALL, nullptr,
                                       reinterpret_cast<void**>(&manager)))) {
          ISimpleAudioVolume* volume = nullptr;
          if (SUCCEEDED(manager->GetSimpleAudioVolume(nullptr, FALSE, &volume))) {
            if (SUCCEEDED(volume->SetMute(muted ? TRUE : FALSE, nullptr))) ++changed;
          }
          Release(volume);
        }
        Release(manager);
        Release(device);
      }
    }
    Release(devices);
  }
  Release(enumerator);
  g_sessions_muted.store(muted ? changed : 0);
  if (SUCCEEDED(initialized)) CoUninitialize();
}

int ProcessAudioSessionsMuted() { return g_sessions_muted.load(); }

}
