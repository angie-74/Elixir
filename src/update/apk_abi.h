#pragma once

#include <string_view>

namespace mocktail::update {

struct ApkAbi {
  std::string_view name;
  std::string_view split;
  std::string_view split_file;
  std::string_view split_hash_key;
  std::string_view engine;
  unsigned machine;
};

inline constexpr ApkAbi kApkX64{"x86_64", "config.x86_64", "split_config.x86_64.apk",
                                 "x86_64_split_apk", "lib/x86_64/libroblox.so", 62};
inline constexpr ApkAbi kApkArm64{"arm64-v8a", "config.arm64_v8a", "split_config.arm64_v8a.apk",
                                   "arm64_v8a_split_apk", "lib/arm64-v8a/libroblox.so", 183};

inline constexpr const ApkAbi* FindApkAbi(std::string_view name) {
  if (name == kApkX64.name) return &kApkX64;
  if (name == kApkArm64.name) return &kApkArm64;
  return nullptr;
}

}
