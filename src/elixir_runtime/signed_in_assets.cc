// Copyright 2026 Elixir Project Authors
// Licensed under the Apache License, Version 2.0
//
// The request for a texture pack follows rbxcache (MIT), Copyright (c) 2026 pirxcy.

#include "elixir_runtime/signed_in_assets.h"

#include <windows.h>

#include <string_view>
#include <utility>
#include <vector>

#include "elixir_runtime/roblox_session_store.h"
#include "elixir_runtime/winhttp_client.h"
#include "services/http_client.h"

namespace elixir::runtime {

namespace {

namespace ms = mocktail::services;

constexpr std::string_view kAssetAddress = "https://assetdelivery.roblox.com/v1/asset/?id=";
constexpr std::string_view kTexturePacks =
    R"([{"format":"ktx2","majorVersion":"8","fidelity":"/////AE="},{"format":"ktx2","majorVersion":"7rdo","fidelity":"/////AE="}])";
constexpr std::string_view kAllowedHostEnding = ".rbxcdn.com";
constexpr long kTimeoutMs = 40000;

std::string Base64ForQuery(std::string_view text) {
  static constexpr char kDigits[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
  std::string out;
  const auto put = [&out](char digit) {
    if (digit == '+') {
      out += "%2B";
    } else if (digit == '/') {
      out += "%2F";
    } else if (digit == '=') {
      out += "%3D";
    } else {
      out.push_back(digit);
    }
  };
  for (std::size_t i = 0; i < text.size(); i += 3) {
    const unsigned a = static_cast<unsigned char>(text[i]);
    const unsigned b = i + 1 < text.size() ? static_cast<unsigned char>(text[i + 1]) : 0;
    const unsigned c = i + 2 < text.size() ? static_cast<unsigned char>(text[i + 2]) : 0;
    put(kDigits[a >> 2]);
    put(kDigits[((a & 3) << 4) | (b >> 4)]);
    put(i + 1 < text.size() ? kDigits[((b & 15) << 2) | (c >> 6)] : '=');
    put(i + 2 < text.size() ? kDigits[c & 63] : '=');
  }
  return out;
}

void Wipe(std::string* text) {
  if (!text->empty()) SecureZeroMemory(text->data(), text->size());
  text->clear();
}

std::string LocationOf(const std::vector<std::string>& headers) {
  for (const std::string& header : headers) {
    if (header.size() < 10) continue;
    bool matches = true;
    constexpr std::string_view name = "location:";
    for (std::size_t i = 0; i < name.size() && matches; ++i) {
      const char c = header[i];
      matches = (c >= 'A' && c <= 'Z' ? static_cast<char>(c - 'A' + 'a') : c) == name[i];
    }
    if (!matches) continue;
    std::size_t begin = name.size();
    while (begin < header.size() && (header[begin] == ' ' || header[begin] == '\t')) ++begin;
    return header.substr(begin);
  }
  return {};
}

bool IsRobloxCdn(std::string_view address) {
  constexpr std::string_view scheme = "https://";
  if (address.size() <= scheme.size() || address.substr(0, scheme.size()) != scheme) return false;
  const std::size_t end = address.find_first_of("/?#", scheme.size());
  const std::string_view host = address.substr(scheme.size(), end == std::string_view::npos ? end : end - scheme.size());
  if (host.find('@') != std::string_view::npos || host.find(':') != std::string_view::npos) return false;
  return host.size() > kAllowedHostEnding.size() &&
         host.substr(host.size() - kAllowedHostEnding.size()) == kAllowedHostEnding;
}

}

bool HasRobloxSignIn(const std::filesystem::path& auth_folder) {
  std::string credential;
  const RobloxSessionStore store(auth_folder / kRobloxSessionFileName);
  const bool found = store.Load(&credential) == RobloxSessionStore::LoadResult::kFound &&
                     RobloxSessionStore::IsCanonical(credential);
  Wipe(&credential);
  return found;
}

SignedInAsset FetchSignedInAsset(const std::filesystem::path& auth_folder, ms::HttpClient& http,
                                 const SignedInAssetRequest& request) {
  SignedInAsset result;
  if (request.asset == 0) return result;
  std::string credential;
  const RobloxSessionStore store(auth_folder / kRobloxSessionFileName);
  if (store.Load(&credential) != RobloxSessionStore::LoadResult::kFound || !RobloxSessionStore::IsCanonical(credential)) {
    Wipe(&credential);
    return result;
  }
  result.signed_in = true;
  ms::HttpRequest first;
  first.url = std::string(kAssetAddress) + std::to_string(request.asset);
  if (request.texture_pack) first.url += "&contentRepresentationPriorityList=" + Base64ForQuery(kTexturePacks);
  first.timeout_ms = kTimeoutMs;
  first.maximum_body_bytes = request.maximum_bytes;
  first.follow_redirects = false;
  if (request.place != 0) first.headers.push_back("Roblox-Place-Id: " + std::to_string(request.place));
  first.headers.push_back("Cookie: " + credential);
  Wipe(&credential);
  ms::HttpResponse response = http.Get(first);
  for (std::string& header : first.headers) Wipe(&header);
  const std::string location = LocationOf(response.headers);
  for (std::string& header : response.headers) Wipe(&header);
  if (!response.transport_ok) return result;
  result.status = response.status_code;
  if (response.status_code >= 300 && response.status_code < 400) {
    if (!IsRobloxCdn(location)) {
      result.status = 0;
      return result;
    }
    ms::HttpRequest second;
    second.url = location;
    second.timeout_ms = kTimeoutMs;
    second.maximum_body_bytes = request.maximum_bytes;
    second.follow_redirects = false;
    response = http.Get(second);
    if (!response.transport_ok) {
      result.status = 0;
      return result;
    }
    result.status = response.status_code;
  }
  if (result.status == 200) result.body = std::move(response.body);
  return result;
}

SignedInAsset FetchSignedInAsset(const std::filesystem::path& auth_folder, const SignedInAssetRequest& request) {
  WinHttpClient http;
  return FetchSignedInAsset(auth_folder, http, request);
}

}
