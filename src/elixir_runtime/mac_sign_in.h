// Copyright 2026 Elixir Project Authors
// Licensed under the Apache License, Version 2.0
#ifndef ELIXIR_RUNTIME_MAC_SIGN_IN_H_
#define ELIXIR_RUNTIME_MAC_SIGN_IN_H_

#include <chrono>
#include <condition_variable>
#include <filesystem>
#include <functional>
#include <memory>
#include <mutex>
#include <string>
#include <string_view>
#include <thread>

#include "elixir_runtime/sign_in_identity.h"

namespace elixir::runtime {

class RobloxSessionStore;

inline constexpr wchar_t kMacGuestUser[] = L"u0_a100";
inline constexpr wchar_t kMacCookieFileName[] = L"com.roblox.RobloxPlayer.cookies.tsv";
inline constexpr wchar_t kMacSignedOutMarker[] = L"mac-signed-out";
inline constexpr wchar_t kMacSessionFileName[] = L"roblox-session-mac.dpapi";
inline constexpr wchar_t kMacAccountFileName[] = L"roblox-account-mac.json";
inline constexpr long long kMacRestoredSessionSeconds = 365LL * 24 * 60 * 60;

std::filesystem::path MacCookieFile(const std::filesystem::path& prefix);

bool MacSessionInJar(std::string_view jar, long long now_seconds, std::string* credential);
std::string MacJarWithSession(std::string_view jar, std::string_view credential, long long expires_seconds);
std::string MacJarWithoutSession(std::string_view jar);

class MacSignIn final {
 public:
  struct Options {
    std::filesystem::path cookie_file;
    std::filesystem::path marker_file;
    std::shared_ptr<RobloxSessionStore> store;
    SignInIdentity::Options identity;
    std::chrono::milliseconds poll{1000};
    int quiet_polls_before_signed_out = 3;
  };

  static std::unique_ptr<MacSignIn> Start(Options options);

  ~MacSignIn();
  MacSignIn(const MacSignIn&) = delete;
  MacSignIn& operator=(const MacSignIn&) = delete;

  void Finish();

  bool WaitUntilIdle(std::chrono::milliseconds timeout);

 private:
  enum class Seen {
    kUnavailable,
    kNothing,
    kSession,
  };

  MacSignIn() = default;

  void Prepare();
  void Watch();
  Seen Look(std::string* credential) const;
  void Take(Seen seen, const std::string& credential);
  void Note(const std::string& line) const;
  long long Now() const;

  std::filesystem::path cookie_file_;
  std::filesystem::path marker_file_;
  std::shared_ptr<RobloxSessionStore> store_;
  std::function<void(std::string_view)> log_;
  std::function<long long()> now_seconds_;
  std::chrono::milliseconds poll_{1000};
  int quiet_polls_before_signed_out_ = 3;
  std::unique_ptr<SignInIdentity> identity_;
  std::mutex mutex_;
  std::condition_variable wake_;
  std::thread watcher_;
  std::string last_;
  int quiet_polls_ = 0;
  bool stopping_ = false;
  bool finished_ = false;
};

}

#endif
