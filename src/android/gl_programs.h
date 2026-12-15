#pragma once

namespace elixir::android::gles {

void* ProgramThunk(const char* name) noexcept;
unsigned ProgramCacheHits() noexcept;
void RegisterProgramContext(void* context, void* shared) noexcept;
void ForgetProgramContext(void* context) noexcept;
void ClearProgramContexts() noexcept;

}
