// Copyright 2026 Elixir Project Authors
// Licensed under the Apache License, Version 2.0
#ifndef ELIXIR_RUNTIME_BACKGROUND_WINDOW_H_
#define ELIXIR_RUNTIME_BACKGROUND_WINDOW_H_

#include <cstdint>
#include <string>

#include "elixir_runtime/window_limits.h"

namespace elixir::runtime {

struct BackgroundOptions {
  int fps = 0;
  bool mute = false;
  bool Any() const { return fps > 0 || mute; }
};

class FramePacer {
 public:
  std::int64_t Delay(std::int64_t now_us, std::int64_t interval_us);
  void Reset() { next_us_ = 0; }

 private:
  std::int64_t next_us_ = 0;
};

using BackgroundMute = void (*)(bool muted);
using BackgroundProbe = bool (*)(bool before);

std::string DescribeBackgroundOptions(const BackgroundOptions& options);
bool AnotherProgramIsInFront(bool before);
void StartBackgroundWatch(const BackgroundOptions& options, BackgroundMute mute,
                          BackgroundProbe probe = &AnotherProgramIsInFront);
void StopBackgroundWatch();
bool WindowInBackground();
std::uint64_t BackgroundFramesPaced();
void SetWindowMinimized(bool minimized);
void PaceBackgroundFrame();

}

#endif
