// Copyright 2026 Elixir Project Authors
// Licensed under the Apache License, Version 2.0
#include "elixir_runtime/background_window.h"

#include <windows.h>

#include <atomic>

namespace elixir::runtime {
namespace {

constexpr DWORD kWatchMilliseconds = 200;

std::atomic<int> g_fps{0};
std::atomic<bool> g_background{false};
std::atomic<std::uint64_t> g_paced{0};
BackgroundOptions g_options;
BackgroundMute g_mute = nullptr;
BackgroundProbe g_probe = nullptr;
HANDLE g_stop = nullptr;
HANDLE g_thread = nullptr;

std::int64_t NowMicroseconds() {
  LARGE_INTEGER frequency{}, counter{};
  QueryPerformanceFrequency(&frequency);
  QueryPerformanceCounter(&counter);
  return counter.QuadPart / frequency.QuadPart * 1000000 +
         counter.QuadPart % frequency.QuadPart * 1000000 / frequency.QuadPart;
}

DWORD WINAPI Watch(void*) {
  bool muted = false;
  for (;;) {
    const bool behind = g_probe(g_background.load(std::memory_order_relaxed));
    g_background.store(behind, std::memory_order_relaxed);
    const bool mute = behind && g_options.mute;
    if (mute != muted && g_mute != nullptr) g_mute(mute);
    muted = mute;
    if (WaitForSingleObject(g_stop, kWatchMilliseconds) != WAIT_TIMEOUT) break;
  }
  if (muted && g_mute != nullptr) g_mute(false);
  return 0;
}

}

std::int64_t FramePacer::Delay(std::int64_t now_us, std::int64_t interval_us) {
  if (interval_us <= 0) {
    next_us_ = 0;
    return 0;
  }
  if (next_us_ == 0 || now_us >= next_us_ + interval_us) {
    next_us_ = now_us + interval_us;
    return 0;
  }
  const std::int64_t wait = next_us_ > now_us ? next_us_ - now_us : 0;
  next_us_ += interval_us;
  return wait;
}

std::string DescribeBackgroundOptions(const BackgroundOptions& options) {
  if (!options.Any()) return "background: a window that is not in front runs as one that is";
  std::string text = "background: while another program is in front, this window ";
  if (options.fps > 0) text += "draws at most " + std::to_string(options.fps) + " frames a second";
  if (options.fps > 0 && options.mute) text += " and ";
  if (options.mute) text += "makes no sound";
  return text;
}

bool AnotherProgramIsInFront(bool before) {
  const HWND front = GetForegroundWindow();
  if (front == nullptr) return before;
  DWORD process = 0;
  GetWindowThreadProcessId(front, &process);
  return process != GetCurrentProcessId();
}

void StartBackgroundWatch(const BackgroundOptions& options, BackgroundMute mute, BackgroundProbe probe) {
  StopBackgroundWatch();
  if (!options.Any() || probe == nullptr) return;
  g_options = options;
  g_options.fps = options.fps <= 0 ? 0 : (options.fps < kBackgroundFpsLeast ? kBackgroundFpsLeast
                                                                             : (options.fps > kBackgroundFpsMost
                                                                                    ? kBackgroundFpsMost
                                                                                    : options.fps));
  g_mute = mute;
  g_probe = probe;
  g_background.store(false, std::memory_order_relaxed);
  g_fps.store(g_options.fps, std::memory_order_relaxed);
  g_stop = CreateEventW(nullptr, TRUE, FALSE, nullptr);
  if (g_stop == nullptr) return;
  g_thread = CreateThread(nullptr, 64 * 1024, &Watch, nullptr, STACK_SIZE_PARAM_IS_A_RESERVATION, nullptr);
  if (g_thread == nullptr) {
    CloseHandle(g_stop);
    g_stop = nullptr;
    g_fps.store(0, std::memory_order_relaxed);
  }
}

void StopBackgroundWatch() {
  if (g_thread != nullptr) {
    SetEvent(g_stop);
    WaitForSingleObject(g_thread, INFINITE);
    CloseHandle(g_thread);
    g_thread = nullptr;
  }
  if (g_stop != nullptr) {
    CloseHandle(g_stop);
    g_stop = nullptr;
  }
  g_fps.store(0, std::memory_order_relaxed);
  g_background.store(false, std::memory_order_relaxed);
}

bool WindowInBackground() { return g_background.load(std::memory_order_relaxed); }

std::uint64_t BackgroundFramesPaced() { return g_paced.load(std::memory_order_relaxed); }

void PaceBackgroundFrame() {
  thread_local FramePacer pacer;
  thread_local bool pacing = false;
  const int fps = g_fps.load(std::memory_order_relaxed);
  if (fps <= 0 || !g_background.load(std::memory_order_relaxed)) {
    if (pacing) {
      pacer.Reset();
      pacing = false;
    }
    return;
  }
  pacing = true;
  g_paced.fetch_add(1, std::memory_order_relaxed);
  const std::int64_t wait = pacer.Delay(NowMicroseconds(), 1000000 / fps);
  if (wait >= 1000) Sleep(static_cast<DWORD>(wait / 1000));
}

}
