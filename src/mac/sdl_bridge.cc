// Copyright 2026 Elixir Project Authors
// Licensed under the Apache License, Version 2.0
#include "mac/sdl_bridge.h"

#include "mac/bridge_rules.h"

#include <windows.h>

#include <map>
#include <mutex>
#include <string>
#include <utility>
#include <vector>

#include <SDL3/SDL.h>
#define SDL_MAIN_NOIMPL
#include <SDL3/SDL_main.h>
#include <SDL3/SDL_vulkan.h>

extern "C" {
#include "dynapi/SDL_dynapi_unsupported.h"
#include "core/SDL_core_unsupported.h"
#include "video/SDL_video_unsupported.h"
}

#include "abi/sysv_abi.h"
#include "bionic/vfs.h"
#include "platform/windows/guest_tls.h"

namespace {

using elixir::abi::SysvFn;

void EnterGuest() noexcept {
  if (elixir::platform::CurrentGuestThread() == nullptr) elixir::platform::EnsureGuestThread();
}

template <typename Signature>
struct Bound {
  SysvFn<Signature> function;
  void* userdata;
};

template <typename Signature>
void SDLCALL DeleteBound(void*, void* value) {
  delete static_cast<Bound<Signature>*>(value);
}

template <typename Signature>
bool KeepWith(SDL_PropertiesID properties, const char* name, Bound<Signature>* bound) {
  return SDL_SetPointerPropertyWithCleanup(properties, name, bound, &DeleteBound<Signature>, nullptr);
}

using EventFilter = bool(void*, SDL_Event*);
std::mutex g_watch_lock;
std::map<std::pair<void*, void*>, Bound<EventFilter>*> g_watches;

bool SDLCALL HostEventWatch(void* userdata, SDL_Event* event) {
  auto* bound = static_cast<Bound<EventFilter>*>(userdata);
  EnterGuest();
  return bound->function(bound->userdata, event);
}

using AudioCallback = void(void*, SDL_AudioStream*, int, int);

void SDLCALL HostAudioCallback(void* userdata, SDL_AudioStream* stream, int additional, int total) {
  auto* bound = static_cast<Bound<AudioCallback>*>(userdata);
  EnterGuest();
  bound->function(bound->userdata, stream, additional, total);
}

using AudioComplete = void(void*, const void*, int);

void SDLCALL HostAudioComplete(void* userdata, const void* buffer, int length) {
  auto* bound = static_cast<Bound<AudioComplete>*>(userdata);
  EnterGuest();
  bound->function(bound->userdata, buffer, length);
  delete bound;
}

using MainThreadCall = void(void*);

void SDLCALL HostMainThreadCall(void* userdata) {
  auto* bound = static_cast<Bound<MainThreadCall>*>(userdata);
  const Bound<MainThreadCall> copy = *bound;
  delete bound;
  EnterGuest();
  copy.function(copy.userdata);
}

using HitTest = SDL_HitTestResult(SDL_Window*, const SDL_Point*, void*);

SDL_HitTestResult SDLCALL HostHitTest(SDL_Window* window, const SDL_Point* area, void* data) {
  auto* bound = static_cast<Bound<HitTest>*>(data);
  EnterGuest();
  return bound->function(window, area, bound->userdata);
}

using DialogCallback = void(void*, const char* const*, int);

std::string GuestPathOf(const char* host_path) {
  std::string guest = elixir::bionic::vfs::HostToGuest(host_path);
  return guest.empty() ? std::string(host_path) : guest;
}

std::string HostPathOf(const char* guest_path) {
  if (guest_path == nullptr || guest_path[0] != '/') return guest_path != nullptr ? guest_path : "";
  std::string host;
  int error = 0;
  if (!elixir::bionic::vfs::ResolveToHost(guest_path, &host, &error)) return {};
  return host;
}

void SDLCALL HostDialogCallback(void* userdata, const char* const* files, int filter) {
  auto* bound = static_cast<Bound<DialogCallback>*>(userdata);
  const Bound<DialogCallback> copy = *bound;
  delete bound;
  EnterGuest();
  if (files == nullptr) {
    copy.function(copy.userdata, nullptr, filter);
    return;
  }
  std::vector<std::string> converted;
  for (const char* const* file = files; *file != nullptr; ++file) converted.push_back(GuestPathOf(*file));
  std::vector<const char*> pointers;
  for (const std::string& path : converted) pointers.push_back(path.c_str());
  pointers.push_back(nullptr);
  copy.function(copy.userdata, pointers.data(), filter);
}

Bound<DialogCallback>* NewDialog(SysvFn<DialogCallback> callback, void* userdata) {
  return new Bound<DialogCallback>{callback, userdata};
}

using TrayCallback = void(void*, SDL_TrayEntry*);
std::mutex g_tray_lock;
std::map<SDL_TrayEntry*, Bound<TrayCallback>*> g_tray_callbacks;

void SDLCALL HostTrayCallback(void* userdata, SDL_TrayEntry* entry) {
  auto* bound = static_cast<Bound<TrayCallback>*>(userdata);
  EnterGuest();
  bound->function(bound->userdata, entry);
}

struct GuestJoystick {
  void* userdata;
  SysvFn<void(void*)> update;
  SysvFn<void(void*, int)> set_player_index;
  SysvFn<bool(void*, Uint16, Uint16)> rumble;
  SysvFn<bool(void*, Uint16, Uint16)> rumble_triggers;
  SysvFn<bool(void*, Uint8, Uint8, Uint8)> set_led;
  SysvFn<bool(void*, const void*, int)> send_effect;
  SysvFn<bool(void*, bool)> set_sensors_enabled;
  SysvFn<void(void*)> cleanup;
};

void SDLCALL HostJoystickUpdate(void* userdata) {
  auto* guest = static_cast<GuestJoystick*>(userdata);
  EnterGuest();
  guest->update(guest->userdata);
}
void SDLCALL HostJoystickSetPlayerIndex(void* userdata, int index) {
  auto* guest = static_cast<GuestJoystick*>(userdata);
  EnterGuest();
  guest->set_player_index(guest->userdata, index);
}
bool SDLCALL HostJoystickRumble(void* userdata, Uint16 low, Uint16 high) {
  auto* guest = static_cast<GuestJoystick*>(userdata);
  EnterGuest();
  return guest->rumble(guest->userdata, low, high);
}
bool SDLCALL HostJoystickRumbleTriggers(void* userdata, Uint16 left, Uint16 right) {
  auto* guest = static_cast<GuestJoystick*>(userdata);
  EnterGuest();
  return guest->rumble_triggers(guest->userdata, left, right);
}
bool SDLCALL HostJoystickSetLed(void* userdata, Uint8 red, Uint8 green, Uint8 blue) {
  auto* guest = static_cast<GuestJoystick*>(userdata);
  EnterGuest();
  return guest->set_led(guest->userdata, red, green, blue);
}
bool SDLCALL HostJoystickSendEffect(void* userdata, const void* data, int size) {
  auto* guest = static_cast<GuestJoystick*>(userdata);
  EnterGuest();
  return guest->send_effect(guest->userdata, data, size);
}
bool SDLCALL HostJoystickSetSensorsEnabled(void* userdata, bool enabled) {
  auto* guest = static_cast<GuestJoystick*>(userdata);
  EnterGuest();
  return guest->set_sensors_enabled(guest->userdata, enabled);
}
void SDLCALL HostJoystickCleanup(void* userdata) {
  auto* guest = static_cast<GuestJoystick*>(userdata);
  if (guest->cleanup != nullptr) {
    EnterGuest();
    guest->cleanup(guest->userdata);
  }
  delete guest;
}

struct TlsValue {
  SysvFn<void(void*)> destructor;
  void* value;
};

void SDLCALL HostTlsDestructor(void* stored) {
  auto* slot = static_cast<TlsValue*>(stored);
  if (slot == nullptr) return;
  if (slot->destructor != nullptr && slot->value != nullptr) {
    EnterGuest();
    slot->destructor(slot->value);
  }
  delete slot;
}

bool SDLCALL ParkOnWindowEvent(void*, SDL_Event* event) {
  if (event->type < SDL_EVENT_WINDOW_FIRST || event->type > SDL_EVENT_WINDOW_LAST) return true;
  if (event->type == SDL_EVENT_WINDOW_DESTROYED) return true;
  SDL_Window* window = SDL_GetWindowFromID(event->window.windowID);
  if (window == nullptr) return true;
  const auto hwnd = static_cast<HWND>(
      SDL_GetPointerProperty(SDL_GetWindowProperties(window), SDL_PROP_WINDOW_WIN32_HWND_POINTER, nullptr));
  RECT rect{};
  if (hwnd == nullptr || !GetWindowRect(hwnd, &rect) || rect.left <= -20000) return true;
  SetWindowPos(hwnd, HWND_BOTTOM, -30000, -30000, 0, 0, SWP_NOSIZE | SWP_NOACTIVATE);
  return true;
}

#define ELIXIR_SDL_THUNK(rc, fn, params, args, ret) \
  ELIXIR_SYSV rc elixir_sdl_##fn params { ret fn args; }
#include "mac/generated/sdl_sysv_thunks.inc"
#undef ELIXIR_SDL_THUNK

ELIXIR_SYSV bool elixir_sdl_SDL_AddEventWatch(SysvFn<EventFilter> filter, void* userdata) {
  if (filter == nullptr) return SDL_SetError("Parameter 'filter' is invalid");
  auto* bound = new Bound<EventFilter>{filter, userdata};
  if (!SDL_AddEventWatch(&HostEventWatch, bound)) {
    delete bound;
    return false;
  }
  Bound<EventFilter>* replaced = nullptr;
  {
    std::lock_guard<std::mutex> lock(g_watch_lock);
    auto& slot = g_watches[{reinterpret_cast<void*>(filter), userdata}];
    replaced = slot;
    slot = bound;
  }
  if (replaced != nullptr) {
    SDL_RemoveEventWatch(&HostEventWatch, replaced);
    delete replaced;
  }
  return true;
}

ELIXIR_SYSV void elixir_sdl_SDL_RemoveEventWatch(SysvFn<EventFilter> filter, void* userdata) {
  Bound<EventFilter>* bound = nullptr;
  {
    std::lock_guard<std::mutex> lock(g_watch_lock);
    const auto found = g_watches.find({reinterpret_cast<void*>(filter), userdata});
    if (found == g_watches.end()) return;
    bound = found->second;
    g_watches.erase(found);
  }
  SDL_RemoveEventWatch(&HostEventWatch, bound);
  delete bound;
}

std::mutex g_audio_lock;
std::string g_playback_name;
std::string g_recording_name;
bool g_recording_allowed = true;

bool RecordingRefused(SDL_AudioDeviceID device) {
  if (device == SDL_AUDIO_DEVICE_DEFAULT_PLAYBACK) return false;
  if (device != SDL_AUDIO_DEVICE_DEFAULT_RECORDING && SDL_IsAudioDevicePlayback(device)) return false;
  std::lock_guard<std::mutex> lock(g_audio_lock);
  return !g_recording_allowed;
}

SDL_AudioDeviceID PreferredAudioDevice(SDL_AudioDeviceID asked) {
  const bool playback = asked == SDL_AUDIO_DEVICE_DEFAULT_PLAYBACK;
  if (!playback && asked != SDL_AUDIO_DEVICE_DEFAULT_RECORDING) return asked;
  std::string wanted;
  {
    std::lock_guard<std::mutex> lock(g_audio_lock);
    wanted = playback ? g_playback_name : g_recording_name;
  }
  if (wanted.empty()) return asked;
  int count = 0;
  SDL_AudioDeviceID* devices = playback ? SDL_GetAudioPlaybackDevices(&count) : SDL_GetAudioRecordingDevices(&count);
  if (devices == nullptr) return asked;
  std::vector<std::string> names;
  for (int i = 0; i < count; ++i) {
    const char* name = SDL_GetAudioDeviceName(devices[i]);
    names.emplace_back(name != nullptr ? name : "");
  }
  const std::size_t index = elixir::mac::PickAudioDevice(names, wanted);
  const SDL_AudioDeviceID chosen = index < names.size() ? devices[index] : asked;
  SDL_free(devices);
  return chosen;
}

ELIXIR_SYSV SDL_AudioDeviceID elixir_sdl_SDL_OpenAudioDevice(SDL_AudioDeviceID device, const SDL_AudioSpec* spec) {
  if (RecordingRefused(device)) {
    SDL_SetError("the microphone is switched off in Elixir's settings");
    return 0;
  }
  return SDL_OpenAudioDevice(PreferredAudioDevice(device), spec);
}

ELIXIR_SYSV bool elixir_sdl_SDL_OpenURL(const char* url) {
  if (url == nullptr || !elixir::mac::IsWebAddress(url)) return SDL_SetError("only web addresses are opened");
  return SDL_OpenURL(url);
}

ELIXIR_SYSV SDL_AudioStream* elixir_sdl_SDL_OpenAudioDeviceStream(SDL_AudioDeviceID device, const SDL_AudioSpec* spec,
                                                                  SysvFn<AudioCallback> callback, void* userdata) {
  if (RecordingRefused(device)) {
    SDL_SetError("the microphone is switched off in Elixir's settings");
    return nullptr;
  }
  device = PreferredAudioDevice(device);
  if (callback == nullptr) return SDL_OpenAudioDeviceStream(device, spec, nullptr, userdata);
  auto* bound = new Bound<AudioCallback>{callback, userdata};
  SDL_AudioStream* stream = SDL_OpenAudioDeviceStream(device, spec, &HostAudioCallback, bound);
  if (stream == nullptr) {
    delete bound;
    return nullptr;
  }
  KeepWith(SDL_GetAudioStreamProperties(stream), "elixir.callback.device", bound);
  return stream;
}

bool SetStreamCallback(SDL_AudioStream* stream, SysvFn<AudioCallback> callback, void* userdata, bool get) {
  const char* name = get ? "elixir.callback.get" : "elixir.callback.put";
  const auto set = get ? &SDL_SetAudioStreamGetCallback : &SDL_SetAudioStreamPutCallback;
  if (callback == nullptr) {
    const bool done = set(stream, nullptr, nullptr);
    if (done) SDL_ClearProperty(SDL_GetAudioStreamProperties(stream), name);
    return done;
  }
  auto* bound = new Bound<AudioCallback>{callback, userdata};
  if (!set(stream, &HostAudioCallback, bound)) {
    delete bound;
    return false;
  }
  KeepWith(SDL_GetAudioStreamProperties(stream), name, bound);
  return true;
}

ELIXIR_SYSV bool elixir_sdl_SDL_SetAudioStreamGetCallback(SDL_AudioStream* stream, SysvFn<AudioCallback> callback,
                                                          void* userdata) {
  return SetStreamCallback(stream, callback, userdata, true);
}

ELIXIR_SYSV bool elixir_sdl_SDL_SetAudioStreamPutCallback(SDL_AudioStream* stream, SysvFn<AudioCallback> callback,
                                                          void* userdata) {
  return SetStreamCallback(stream, callback, userdata, false);
}

ELIXIR_SYSV bool elixir_sdl_SDL_PutAudioStreamDataNoCopy(SDL_AudioStream* stream, const void* buffer, int length,
                                                         SysvFn<AudioComplete> callback, void* userdata) {
  if (callback == nullptr) return SDL_PutAudioStreamDataNoCopy(stream, buffer, length, nullptr, userdata);
  auto* bound = new Bound<AudioComplete>{callback, userdata};
  if (!SDL_PutAudioStreamDataNoCopy(stream, buffer, length, &HostAudioComplete, bound)) {
    delete bound;
    return false;
  }
  return true;
}

ELIXIR_SYSV bool elixir_sdl_SDL_RunOnMainThread(SysvFn<MainThreadCall> callback, void* userdata, bool wait_complete) {
  if (callback == nullptr) return SDL_SetError("Parameter 'callback' is invalid");
  auto* bound = new Bound<MainThreadCall>{callback, userdata};
  if (!SDL_RunOnMainThread(&HostMainThreadCall, bound, wait_complete)) {
    delete bound;
    return false;
  }
  return true;
}

ELIXIR_SYSV bool elixir_sdl_SDL_SetWindowHitTest(SDL_Window* window, SysvFn<HitTest> callback, void* data) {
  const SDL_PropertiesID properties = SDL_GetWindowProperties(window);
  if (callback == nullptr) {
    const bool done = SDL_SetWindowHitTest(window, nullptr, nullptr);
    if (done && properties != 0) SDL_ClearProperty(properties, "elixir.callback.hit_test");
    return done;
  }
  auto* bound = new Bound<HitTest>{callback, data};
  if (!SDL_SetWindowHitTest(window, &HostHitTest, bound)) {
    delete bound;
    return false;
  }
  KeepWith(properties, "elixir.callback.hit_test", bound);
  return true;
}

ELIXIR_SYSV void elixir_sdl_SDL_ShowOpenFileDialog(SysvFn<DialogCallback> callback, void* userdata, SDL_Window* window,
                                                   const SDL_DialogFileFilter* filters, int filter_count,
                                                   const char* default_location, bool allow_many) {
  if (callback == nullptr) return;
  const std::string location = HostPathOf(default_location);
  SDL_ShowOpenFileDialog(&HostDialogCallback, NewDialog(callback, userdata), window, filters, filter_count,
                         location.empty() ? nullptr : location.c_str(), allow_many);
}

ELIXIR_SYSV void elixir_sdl_SDL_ShowSaveFileDialog(SysvFn<DialogCallback> callback, void* userdata, SDL_Window* window,
                                                   const SDL_DialogFileFilter* filters, int filter_count,
                                                   const char* default_location) {
  if (callback == nullptr) return;
  const std::string location = HostPathOf(default_location);
  SDL_ShowSaveFileDialog(&HostDialogCallback, NewDialog(callback, userdata), window, filters, filter_count,
                         location.empty() ? nullptr : location.c_str());
}

ELIXIR_SYSV void elixir_sdl_SDL_ShowOpenFolderDialog(SysvFn<DialogCallback> callback, void* userdata,
                                                     SDL_Window* window, const char* default_location,
                                                     bool allow_many) {
  if (callback == nullptr) return;
  const std::string location = HostPathOf(default_location);
  SDL_ShowOpenFolderDialog(&HostDialogCallback, NewDialog(callback, userdata), window,
                           location.empty() ? nullptr : location.c_str(), allow_many);
}

ELIXIR_SYSV void elixir_sdl_SDL_SetTrayEntryCallback(SDL_TrayEntry* entry, SysvFn<TrayCallback> callback,
                                                     void* userdata) {
  Bound<TrayCallback>* bound = callback != nullptr ? new Bound<TrayCallback>{callback, userdata} : nullptr;
  SDL_SetTrayEntryCallback(entry, bound != nullptr ? &HostTrayCallback : nullptr, bound);
  Bound<TrayCallback>* replaced = nullptr;
  {
    std::lock_guard<std::mutex> lock(g_tray_lock);
    auto& slot = g_tray_callbacks[entry];
    replaced = slot;
    slot = bound;
    if (bound == nullptr) g_tray_callbacks.erase(entry);
  }
  delete replaced;
}

ELIXIR_SYSV SDL_JoystickID elixir_sdl_SDL_AttachVirtualJoystick(const SDL_VirtualJoystickDesc* description) {
  if (description == nullptr || description->version < sizeof(SDL_VirtualJoystickDesc)) {
    return SDL_AttachVirtualJoystick(description);
  }
  using elixir::abi::SysvFn;
  auto* guest = new GuestJoystick{};
  guest->userdata = description->userdata;
  guest->update = reinterpret_cast<SysvFn<void(void*)>>(description->Update);
  guest->set_player_index = reinterpret_cast<SysvFn<void(void*, int)>>(description->SetPlayerIndex);
  guest->rumble = reinterpret_cast<SysvFn<bool(void*, Uint16, Uint16)>>(description->Rumble);
  guest->rumble_triggers = reinterpret_cast<SysvFn<bool(void*, Uint16, Uint16)>>(description->RumbleTriggers);
  guest->set_led = reinterpret_cast<SysvFn<bool(void*, Uint8, Uint8, Uint8)>>(description->SetLED);
  guest->send_effect = reinterpret_cast<SysvFn<bool(void*, const void*, int)>>(description->SendEffect);
  guest->set_sensors_enabled = reinterpret_cast<SysvFn<bool(void*, bool)>>(description->SetSensorsEnabled);
  guest->cleanup = reinterpret_cast<SysvFn<void(void*)>>(description->Cleanup);
  SDL_VirtualJoystickDesc host = *description;
  host.userdata = guest;
  host.Update = guest->update != nullptr ? &HostJoystickUpdate : nullptr;
  host.SetPlayerIndex = guest->set_player_index != nullptr ? &HostJoystickSetPlayerIndex : nullptr;
  host.Rumble = guest->rumble != nullptr ? &HostJoystickRumble : nullptr;
  host.RumbleTriggers = guest->rumble_triggers != nullptr ? &HostJoystickRumbleTriggers : nullptr;
  host.SetLED = guest->set_led != nullptr ? &HostJoystickSetLed : nullptr;
  host.SendEffect = guest->send_effect != nullptr ? &HostJoystickSendEffect : nullptr;
  host.SetSensorsEnabled = guest->set_sensors_enabled != nullptr ? &HostJoystickSetSensorsEnabled : nullptr;
  host.Cleanup = &HostJoystickCleanup;
  const SDL_JoystickID id = SDL_AttachVirtualJoystick(&host);
  if (id == 0) delete guest;
  return id;
}

ELIXIR_SYSV bool elixir_sdl_SDL_SetTLS(SDL_TLSID* id, const void* value, SysvFn<void(void*)> destructor) {
  auto* previous = static_cast<TlsValue*>(SDL_GetTLS(id));
  auto* slot = new TlsValue{destructor, const_cast<void*>(value)};
  if (!SDL_SetTLS(id, slot, &HostTlsDestructor)) {
    delete slot;
    return false;
  }
  delete previous;
  return true;
}

ELIXIR_SYSV void* elixir_sdl_SDL_GetTLS(SDL_TLSID* id) {
  auto* slot = static_cast<TlsValue*>(SDL_GetTLS(id));
  return slot != nullptr ? slot->value : nullptr;
}

ELIXIR_SYSV bool elixir_sdl_SDL_GL_LoadLibrary(const char*) {
  return SDL_SetError("Windows' OpenGL is not offered to a program for Linux");
}

ELIXIR_SYSV bool elixir_sdl_SDL_Vulkan_LoadLibrary(const char*) { return SDL_Vulkan_LoadLibrary(nullptr); }

struct Entry {
  const char* name;
  void* address;
};

#define ELIXIR_SDL_THUNK(rc, fn, params, args, ret) {#fn, reinterpret_cast<void*>(&elixir_sdl_##fn)},
const Entry kPassedOn[] = {
#include "mac/generated/sdl_sysv_thunks.inc"
};
#undef ELIXIR_SDL_THUNK

#define ELIXIR_SDL_BY_HAND(fn) {#fn, reinterpret_cast<void*>(&elixir_sdl_##fn)}
const Entry kByHand[] = {
    ELIXIR_SDL_BY_HAND(SDL_AddEventWatch),
    ELIXIR_SDL_BY_HAND(SDL_RemoveEventWatch),
    ELIXIR_SDL_BY_HAND(SDL_OpenAudioDeviceStream),
    ELIXIR_SDL_BY_HAND(SDL_OpenAudioDevice),
    ELIXIR_SDL_BY_HAND(SDL_OpenURL),
    ELIXIR_SDL_BY_HAND(SDL_SetAudioStreamGetCallback),
    ELIXIR_SDL_BY_HAND(SDL_SetAudioStreamPutCallback),
    ELIXIR_SDL_BY_HAND(SDL_PutAudioStreamDataNoCopy),
    ELIXIR_SDL_BY_HAND(SDL_RunOnMainThread),
    ELIXIR_SDL_BY_HAND(SDL_SetWindowHitTest),
    ELIXIR_SDL_BY_HAND(SDL_ShowOpenFileDialog),
    ELIXIR_SDL_BY_HAND(SDL_ShowSaveFileDialog),
    ELIXIR_SDL_BY_HAND(SDL_ShowOpenFolderDialog),
    ELIXIR_SDL_BY_HAND(SDL_SetTrayEntryCallback),
    ELIXIR_SDL_BY_HAND(SDL_AttachVirtualJoystick),
    ELIXIR_SDL_BY_HAND(SDL_SetTLS),
    ELIXIR_SDL_BY_HAND(SDL_GetTLS),
    ELIXIR_SDL_BY_HAND(SDL_GL_LoadLibrary),
    ELIXIR_SDL_BY_HAND(SDL_Vulkan_LoadLibrary),
};
#undef ELIXIR_SDL_BY_HAND

}

namespace elixir::mac {

void PrepareHostSdl() {
  SDL_SetMainReady();
  SDL_SetHint(SDL_HINT_VIDEO_DRIVER, "windows");
}

void SetPreferredAudioDevices(const std::string& playback_name, const std::string& recording_name,
                              bool recording_allowed) {
  std::lock_guard<std::mutex> lock(g_audio_lock);
  g_playback_name = playback_name;
  g_recording_name = recording_name;
  g_recording_allowed = recording_allowed;
}

void ParkWindowsOffScreen() {
  SDL_SetHintWithPriority(SDL_HINT_WINDOW_ACTIVATE_WHEN_SHOWN, "0", SDL_HINT_OVERRIDE);
  SDL_SetHintWithPriority(SDL_HINT_WINDOW_ACTIVATE_WHEN_RAISED, "0", SDL_HINT_OVERRIDE);
  SDL_SetHintWithPriority(SDL_HINT_JOYSTICK_ALLOW_BACKGROUND_EVENTS, "0", SDL_HINT_OVERRIDE);
  SDL_AddEventWatch(&ParkOnWindowEvent, nullptr);
}

std::size_t RegisterSdlExports(std::unordered_map<std::string, void*>& exports) {
  std::size_t count = 0;
  for (const Entry& entry : kPassedOn) {
    exports[entry.name] = entry.address;
    ++count;
  }
  for (const Entry& entry : kByHand) {
    exports[entry.name] = entry.address;
    ++count;
  }
  return count;
}

}
