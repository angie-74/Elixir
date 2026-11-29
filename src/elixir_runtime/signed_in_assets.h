// Copyright 2026 Elixir Project Authors
// Licensed under the Apache License, Version 2.0
#ifndef ELIXIR_RUNTIME_SIGNED_IN_ASSETS_H_
#define ELIXIR_RUNTIME_SIGNED_IN_ASSETS_H_

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <string>

namespace mocktail::services {
class HttpClient;
}

namespace elixir::runtime {

inline constexpr wchar_t kRobloxSessionFileName[] = L"roblox-session.dpapi";
inline constexpr std::size_t kMaximumSignedInAssetBytes = 64u << 20;

struct SignedInAsset {
  bool signed_in = false;
  long status = 0;
  std::string body;
  std::string detail;
};

struct SignedInAssetRequest {
  std::uint64_t asset = 0;
  std::uint64_t place = 0;
  bool texture_pack = false;
  std::size_t maximum_bytes = kMaximumSignedInAssetBytes;
};

bool HasRobloxSignIn(const std::filesystem::path& auth_folder);

SignedInAsset FetchSignedInAsset(const std::filesystem::path& auth_folder, mocktail::services::HttpClient& http,
                                 const SignedInAssetRequest& request);

SignedInAsset FetchSignedInAsset(const std::filesystem::path& auth_folder, const SignedInAssetRequest& request);

}

#endif
