#pragma once

#include <filesystem>

namespace elixir::android {

void ConfigureEglCache(const std::filesystem::path& directory);
void InstallEglCache(void* display, const char* backend, const char* egl_version, void* set_blob_funcs);
void ReleaseEglCache(void* display);
bool ProgramCacheAvailable();
void StoreProgram(const void* key, int key_size, const void* value, int size);
int ReadProgram(const void* key, int key_size, void* value, int capacity);

}
