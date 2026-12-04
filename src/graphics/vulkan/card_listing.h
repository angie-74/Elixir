// Copyright 2026 Elixir Project Authors
// Licensed under the Apache License, Version 2.0
#ifndef ELIXIR_GRAPHICS_VULKAN_CARD_LISTING_H_
#define ELIXIR_GRAPHICS_VULKAN_CARD_LISTING_H_

#include <windows.h>

namespace elixir::vulkan {

inline constexpr const wchar_t* kCardSwitchingLayerSwitches[] = {L"DISABLE_LAYER_AMD_SWITCHABLE_GRAPHICS_1",
                                                                 L"DISABLE_LAYER_NV_OPTIMUS_1"};
inline constexpr wchar_t kCardOrderVariable[] = L"ELIXIR_GPU_ORDER";
inline constexpr wchar_t kCardOrderOfTheLoader[] = L"loader";

inline bool EnvironmentHasVariable(const wchar_t* name) {
  SetLastError(ERROR_SUCCESS);
  return GetEnvironmentVariableW(name, nullptr, 0) != 0 || GetLastError() != ERROR_ENVVAR_NOT_FOUND;
}

inline bool CardSwitchingIsLeftToTheDrivers() {
  wchar_t order[16] = {};
  const DWORD length = GetEnvironmentVariableW(kCardOrderVariable, order, 16);
  return length > 0 && length < 16 && lstrcmpW(order, kCardOrderOfTheLoader) == 0;
}

inline int ListEveryGraphicsCard() {
  if (CardSwitchingIsLeftToTheDrivers()) return 0;
  int switched = 0;
  for (const wchar_t* name : kCardSwitchingLayerSwitches) {
    if (EnvironmentHasVariable(name)) continue;
    if (SetEnvironmentVariableW(name, L"1")) ++switched;
  }
  return switched;
}

}

#endif
