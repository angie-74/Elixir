// Copyright 2026 Elixir Project Authors
// Licensed under the Apache License, Version 2.0
#ifndef ELIXIR_LAUNCHER_CORE_ASSET_PUT_BACK_H_
#define ELIXIR_LAUNCHER_CORE_ASSET_PUT_BACK_H_

#include "core/paths.h"

namespace elixir::launcher {

struct AssetPutBack {
  int restored = 0;
  int left = 0;
  int lost = 0;
  int failed = 0;
  bool in_use = false;
};

bool AssetLeftoversWait(const LauncherPaths& shared, const LauncherPaths& window);
AssetPutBack PutBackReplacedAssets(const LauncherPaths& window);
void RemoveAssetLeftovers(const LauncherPaths& shared);

}

#endif
