// Copyright 2026 Elixir Project Authors
// Licensed under the Apache License, Version 2.0
#ifndef ELIXIR_RUNTIME_WINDOW_LIMITS_H_
#define ELIXIR_RUNTIME_WINDOW_LIMITS_H_

namespace elixir {

inline constexpr int kBackgroundFpsLeast = 5;
inline constexpr int kBackgroundFpsMost = 60;
inline constexpr int kBackgroundFpsStep = 5;
inline constexpr int kBackgroundFpsDefault = 15;

inline constexpr int kMemoryLimitLeastMb = 512;
inline constexpr int kMemoryLimitMostMb = 8192;
inline constexpr int kMemoryLimitStepMb = 256;
inline constexpr int kMemoryLimitDefaultMb = 2048;

}

#endif
