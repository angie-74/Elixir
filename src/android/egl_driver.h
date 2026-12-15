#pragma once

#include <cstdint>

namespace elixir::android {
using EglPresentHook = void (*)(bool lost);
void SetEglPresentHook(EglPresentHook hook);
std::uint64_t EglFrames();
const char* SelectedEglDriver();
}
