#pragma once

#include <cstdlib>
#include <string_view>

namespace elixir::graphics {
inline bool DevelopmentRenderers() {
  const auto flag = std::getenv("ELIXIR_DEVELOPMENT_RENDERERS");
  return flag && std::string_view(flag) == "1";
}

inline bool IsGlesRenderer(std::string_view name) {
  return name == "angle-d3d11" || name == "angle-vulkan" || name == "warp" || name == "native";
}

inline bool ValidRenderer(std::string_view name) {
  return name == "vulkan" || name == "auto" || name == "dozen" || IsGlesRenderer(name);
}
}
