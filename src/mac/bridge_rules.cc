// Copyright 2026 Elixir Project Authors
// Licensed under the Apache License, Version 2.0
#include "mac/bridge_rules.h"

#include <utility>

namespace elixir::mac {

bool IsWebAddress(std::string_view text) {
  constexpr std::size_t kLongest = 2048;
  const auto starts = [text](std::string_view scheme) {
    if (text.size() <= scheme.size()) return false;
    for (std::size_t i = 0; i < scheme.size(); ++i) {
      const char c = text[i] >= 'A' && text[i] <= 'Z' ? static_cast<char>(text[i] + 32) : text[i];
      if (c != scheme[i]) return false;
    }
    return true;
  };
  if (text.size() > kLongest || (!starts("https://") && !starts("http://"))) return false;
  for (const char c : text) {
    const unsigned char byte = static_cast<unsigned char>(c);
    if (byte <= 0x20 || byte == 0x7F || c == '"' || c == '<' || c == '>' || c == '|' || c == '^' || c == '`' ||
        c == '\\') {
      return false;
    }
  }
  const std::size_t host = text.find("://") + 3;
  const char first = text[host];
  return (first >= 'a' && first <= 'z') || (first >= 'A' && first <= 'Z') || (first >= '0' && first <= '9');
}

namespace {

char LowerAscii(char c) { return c >= 'A' && c <= 'Z' ? static_cast<char>(c + 32) : c; }

bool StartsWithLower(std::string_view text, std::string_view lower) {
  if (text.size() < lower.size()) return false;
  for (std::size_t i = 0; i < lower.size(); ++i) {
    if (LowerAscii(text[i]) != lower[i]) return false;
  }
  return true;
}

constexpr std::string_view kOwnPagePrefix = "data:text/html";
constexpr std::size_t kLongestPageAddress = 8192;

}

bool IsSecurePage(std::string_view uri, SecurePage* page) {
  constexpr std::string_view kScheme = "https://";
  if (uri.size() > kLongestPageAddress || !StartsWithLower(uri, kScheme)) return false;
  for (const char c : uri) {
    const unsigned char byte = static_cast<unsigned char>(c);
    if (byte <= 0x20 || byte >= 0x7F || c == '\\') return false;
  }
  const std::string_view rest = uri.substr(kScheme.size());
  const std::string_view authority = rest.substr(0, rest.find_first_of("/?#"));
  if (authority.empty() || authority.find('@') != std::string_view::npos) return false;
  std::string_view host = authority;
  if (const std::size_t colon = authority.find(':'); colon != std::string_view::npos) {
    if (authority.substr(colon + 1) != "443") return false;
    host = authority.substr(0, colon);
  }
  if (host.empty() || host.size() > 253 || host.front() == '.' || host.back() == '.' || host.front() == '-') {
    return false;
  }
  std::string lowered;
  for (const char c : host) {
    const char lower = LowerAscii(c);
    if (!((lower >= 'a' && lower <= 'z') || (lower >= '0' && lower <= '9') || lower == '.' || lower == '-')) {
      return false;
    }
    lowered.push_back(lower);
  }
  if (lowered.find("..") != std::string::npos) return false;
  if (page != nullptr) {
    constexpr std::string_view kRoot = "roblox.com";
    page->roblox = lowered == kRoot || (lowered.size() > kRoot.size() &&
                                        lowered.compare(lowered.size() - kRoot.size(), kRoot.size(), kRoot) == 0 &&
                                        lowered[lowered.size() - kRoot.size() - 1] == '.');
    page->host = std::move(lowered);
  }
  return true;
}

bool PageMayLoad(std::string_view uri, bool own_page_pending) {
  if (uri == "about:blank") return true;
  if (own_page_pending && StartsWithLower(uri, kOwnPagePrefix)) return true;
  return IsSecurePage(uri);
}

bool FrameMayLoad(std::string_view uri) {
  return uri == "about:blank" || uri == "about:srcdoc" || IsSecurePage(uri);
}

bool PageMayUseHandlers(std::string_view source, bool own_page) {
  if (own_page) return true;
  SecurePage page;
  return IsSecurePage(source, &page) && page.roblox;
}

std::string PageForLog(std::string_view uri) {
  SecurePage page;
  if (IsSecurePage(uri, &page)) return "https://" + page.host;
  const std::size_t colon = uri.find(':');
  std::string scheme;
  if (colon != std::string_view::npos && colon <= 16) {
    for (const char c : uri.substr(0, colon)) {
      const char lower = LowerAscii(c);
      if (!((lower >= 'a' && lower <= 'z') || (lower >= '0' && lower <= '9') || lower == '+' || lower == '-' ||
            lower == '.')) {
        return "an address";
      }
      scheme.push_back(lower);
    }
  }
  return scheme.empty() ? std::string("an address") : scheme + ": address";
}

bool IsHandlerName(std::string_view name) {
  if (name.empty() || name.size() > 64) return false;
  for (const char c : name) {
    if (!((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '_')) return false;
  }
  return true;
}

std::string MessageHandlerScript(const std::vector<std::string>& names) {
  std::string list;
  for (const std::string& name : names) {
    if (!IsHandlerName(name)) continue;
    if (!list.empty()) list += ",";
    list += "\"" + name + "\"";
  }
  return "(function(){if(window.top!==window||!window.chrome||!window.chrome.webview){return;}"
         "var names=[" + list + "];var handlers={};"
         "names.forEach(function(name){handlers[name]={postMessage:function(body){"
         "window.chrome.webview.postMessage({handler:name,body:body===undefined?null:body});}};});"
         "if(!window.webkit){window.webkit={};}window.webkit.messageHandlers=handlers;})();";
}

namespace {

bool Narrower(float stretch) { return stretch > 0.0f && stretch < 1.0f; }

}

float SidewaysForGuest(float real, float stretch) { return Narrower(stretch) ? real * stretch : real; }

float SidewaysForWindows(float guest, float stretch) { return Narrower(stretch) ? guest / stretch : guest; }

float SidewaysForGuest(float real, float window_left, float stretch) {
  return Narrower(stretch) ? window_left + (real - window_left) * stretch : real;
}

float SidewaysForWindows(float guest, float window_left, float stretch) {
  return Narrower(stretch) ? window_left + (guest - window_left) / stretch : guest;
}

std::size_t PickAudioDevice(const std::vector<std::string>& names, std::string_view wanted) {
  if (wanted.empty()) return kNoAudioDevice;
  for (std::size_t i = 0; i < names.size(); ++i) {
    if (names[i] == wanted) return i;
  }
  const auto same = [](std::string_view a, std::string_view b) {
    if (a.size() != b.size()) return false;
    for (std::size_t i = 0; i < a.size(); ++i) {
      const char x = a[i] >= 'A' && a[i] <= 'Z' ? static_cast<char>(a[i] + 32) : a[i];
      const char y = b[i] >= 'A' && b[i] <= 'Z' ? static_cast<char>(b[i] + 32) : b[i];
      if (x != y) return false;
    }
    return true;
  };
  for (std::size_t i = 0; i < names.size(); ++i) {
    if (same(names[i], wanted)) return i;
  }
  return kNoAudioDevice;
}

}
