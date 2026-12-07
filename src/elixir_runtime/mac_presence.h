// Copyright 2026 Elixir Project Authors
// Licensed under the Apache License, Version 2.0
#ifndef ELIXIR_RUNTIME_MAC_PRESENCE_H_
#define ELIXIR_RUNTIME_MAC_PRESENCE_H_

#include <atomic>
#include <cstdint>
#include <mutex>
#include <string>
#include <string_view>

#include "runtime/roblox_experience_presence.h"

namespace elixir::runtime {

struct MacJoinReport {
  std::int64_t place = 0;
  std::int64_t universe = 0;
  long long user = 0;
};

bool ParseMacJoinReport(std::string_view line, MacJoinReport* report);
bool IsMacLeaveLine(std::string_view line);
bool IsMacConnectedLine(std::string_view line);
bool MacLineSeconds(std::string_view line, double* seconds);

enum class MacServerKind { kUnknown, kPublic, kPrivate, kReserved };
bool MacServerKindOf(std::string_view line, MacServerKind* kind);
const char* MacJoinOrigin(MacServerKind kind);

std::string MacLineForLog(std::string_view line);

inline constexpr double kMacJoinReportWaitSeconds = 20.0;

class MacPresence final {
 public:
  explicit MacPresence(mocktail::runtime::RobloxExperiencePresenceObserver observer,
                       std::atomic<long long>* user_out = nullptr);

  void OnLine(std::string_view line);
  long long user() const { return user_.load(); }
  bool in_game() const { return in_game_.load(); }

 private:
  void Notify(mocktail::runtime::RobloxExperiencePresencePhase phase, bool with_request);

  mocktail::runtime::RobloxExperiencePresenceObserver observer_;
  std::mutex mutex_;
  mocktail::runtime::RobloxExperienceLaunchRequest request_;
  mocktail::runtime::RobloxExperiencePresencePhase phase_ = mocktail::runtime::RobloxExperiencePresencePhase::kBrowsing;
  bool announced_ = false;
  MacServerKind next_kind_ = MacServerKind::kUnknown;
  double connected_at_ = -1.0;
  std::atomic<long long>* user_out_ = nullptr;
  std::atomic<long long> user_{0};
  std::atomic<bool> in_game_{false};
};

}

#endif
