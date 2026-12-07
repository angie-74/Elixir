// Copyright 2026 Elixir Project Authors
// Licensed under the Apache License, Version 2.0
#include "elixir_runtime/mac_presence.h"

#include "elixir_runtime/activity_journal.h"

namespace elixir::runtime {
namespace {

namespace mr = mocktail::runtime;

constexpr std::string_view kJoinReport = "Report game_join_loadtime:";
constexpr std::string_view kConnected = "Connection accepted from";
constexpr std::string_view kDisconnected = "Time to disconnect replication data";
constexpr std::string_view kLeft = "leaveUGCGameInternal";

bool NumberAfter(std::string_view line, std::string_view key, std::int64_t* value) {
  std::size_t at = 0;
  while ((at = line.find(key, at)) != std::string_view::npos) {
    const bool starts_word = at == 0 || line[at - 1] == ' ' || line[at - 1] == ',' || line[at - 1] == ':';
    std::size_t digit = at + key.size();
    if (starts_word && digit < line.size() && line[digit] >= '0' && line[digit] <= '9') {
      std::int64_t number = 0;
      std::size_t count = 0;
      while (digit < line.size() && count < 18 && line[digit] >= '0' && line[digit] <= '9') {
        number = number * 10 + (line[digit] - '0');
        ++digit;
        ++count;
      }
      *value = number;
      return true;
    }
    at += key.size();
  }
  return false;
}

}

bool ParseMacJoinReport(std::string_view line, MacJoinReport* report) {
  const std::size_t at = line.find(kJoinReport);
  if (at == std::string_view::npos) return false;
  const std::string_view rest = line.substr(at + kJoinReport.size());
  MacJoinReport found;
  std::int64_t user = 0;
  NumberAfter(rest, "placeid:", &found.place);
  NumberAfter(rest, "universeid:", &found.universe);
  if (NumberAfter(rest, "userid:", &user)) found.user = user;
  if (found.place <= 0 && found.universe <= 0 && found.user <= 0) return false;
  *report = found;
  return true;
}

bool IsMacLeaveLine(std::string_view line) {
  return line.find(kDisconnected) != std::string_view::npos || line.find(kLeft) != std::string_view::npos;
}

bool IsMacConnectedLine(std::string_view line) { return line.find(kConnected) != std::string_view::npos; }

bool MacServerKindOf(std::string_view line, MacServerKind* kind) {
  const auto has = [line](std::string_view part) { return line.find(part) != std::string_view::npos; };
  if (has("joinGamePostPrivateServer") || has("/join-private-game")) {
    *kind = MacServerKind::kPrivate;
    return true;
  }
  if (has("initiateTeleportToReservedServer") || has("/join-reserved-game")) {
    *kind = MacServerKind::kReserved;
    return true;
  }
  if (has("/play-with-user")) {
    *kind = MacServerKind::kUnknown;
    return true;
  }
  constexpr std::string_view kJoinGame = "/join-game";
  const std::size_t at = line.find(kJoinGame);
  const char after = at != std::string_view::npos && at + kJoinGame.size() < line.size() ? line[at + kJoinGame.size()] : ' ';
  const bool plain = at != std::string_view::npos && !(after >= 'a' && after <= 'z') && after != '-';
  if (has("joinGamePostStandard") || has("/join-game-instance") || plain) {
    *kind = MacServerKind::kPublic;
    return true;
  }
  return false;
}

const char* MacJoinOrigin(MacServerKind kind) {
  switch (kind) {
    case MacServerKind::kPublic: return kPublicJoinSeenInClientLog;
    case MacServerKind::kPrivate: return kPrivateJoinSeenInClientLog;
    case MacServerKind::kReserved: return kReservedJoinSeenInClientLog;
    case MacServerKind::kUnknown: break;
  }
  return kJoinSeenInClientLog;
}

namespace {

constexpr std::string_view kHidden = "<hidden>";
constexpr std::string_view kSensitive[] = {"ticket", "token",     "accesscode", "linkcode", "cookie",     "authorization",
                                           "password", "secret",  "roblosecurity", "session", "nonce",   "signature",
                                           "csrf",     "credential", "passcode",  "launchdata", "otp"};

char LowerCase(char c) { return c >= 'A' && c <= 'Z' ? static_cast<char>(c + 32) : c; }

bool NameChar(char c) {
  return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '_' || c == '-' || c == '.';
}

bool SensitiveName(std::string_view name) {
  std::string lower(name);
  for (char& c : lower) c = LowerCase(c);
  for (const std::string_view part : kSensitive) {
    if (lower.find(part) != std::string::npos) return true;
  }
  return false;
}

bool StartsWithAt(std::string_view text, std::size_t at, std::string_view part) {
  return text.size() - at >= part.size() && text.substr(at, part.size()) == part;
}

std::size_t BodyEnd(std::string_view text) {
  for (std::size_t i = 0; i + 5 <= text.size(); ++i) {
    if (LowerCase(text[i]) == 'b' && LowerCase(text[i + 1]) == 'o' && LowerCase(text[i + 2]) == 'd' &&
        LowerCase(text[i + 3]) == 'y' && text[i + 4] == ':') {
      return i + 5;
    }
  }
  return std::string_view::npos;
}

}

std::string MacLineForLog(std::string_view line) {
  std::string out;
  out.reserve(line.size());
  const std::size_t body = BodyEnd(line);
  const std::string_view text = body == std::string_view::npos ? line : line.substr(0, body);
  std::size_t i = 0;
  while (i < text.size()) {
    if (StartsWithAt(text, i, "https://") || StartsWithAt(text, i, "http://") || StartsWithAt(text, i, "roblox://") ||
        StartsWithAt(text, i, "roblox-player:")) {
      std::size_t end = i;
      while (end < text.size() && text[end] != ' ' && text[end] != '"' && text[end] != '\'' && text[end] != '}' &&
             text[end] != ')' && text[end] != ']' && text[end] != ',' && text[end] != '>') {
        ++end;
      }
      const std::string_view url = text.substr(i, end - i);
      const std::size_t query = url.find_first_of("?#+");
      if (query == std::string_view::npos) {
        out.append(url);
      } else {
        out.append(url.substr(0, query + 1));
        out.append(kHidden);
      }
      i = end;
      continue;
    }
    const bool starts_name = NameChar(text[i]) && (i == 0 || !NameChar(text[i - 1]));
    if (!starts_name) {
      out.push_back(text[i++]);
      continue;
    }
    std::size_t end = i;
    while (end < text.size() && NameChar(text[end])) ++end;
    const std::string_view name = text.substr(i, end - i);
    out.append(name);
    i = end;
    if (!SensitiveName(name)) continue;
    std::size_t at = i;
    while (at < text.size() && text[at] == '\\') ++at;
    if (at < text.size() && (text[at] == '"' || text[at] == '\'')) ++at;
    while (at < text.size() && text[at] == ' ') ++at;
    if (at >= text.size() || (text[at] != ':' && text[at] != '=')) continue;
    ++at;
    while (at < text.size() && text[at] == ' ') ++at;
    std::size_t value = at;
    while (value < text.size() && text[value] == '\\') ++value;
    const char quote = value < text.size() && (text[value] == '"' || text[value] == '\'') ? text[value] : '\0';
    if (quote != '\0') at = value + 1;
    out.append(text.substr(i, at - i));
    std::size_t stop = at;
    if (quote != '\0') {
      while (stop < text.size() && text[stop] != quote && text[stop] != '\\') ++stop;
    } else {
      while (stop < text.size() && text[stop] != ',' && text[stop] != '&' && text[stop] != ';' && text[stop] != '}' &&
             text[stop] != ')' && text[stop] != ']' && text[stop] != '"') {
        ++stop;
      }
    }
    out.append(kHidden);
    i = stop;
  }
  if (body != std::string_view::npos) {
    out.push_back(' ');
    out.append(kHidden);
  }
  return out;
}

bool MacLineSeconds(std::string_view line, double* seconds) {
  const std::size_t first = line.find(',');
  if (first == std::string_view::npos || first > 40) return false;
  double whole = 0.0;
  double fraction = 0.0;
  double scale = 0.1;
  std::size_t at = first + 1;
  std::size_t digits = 0;
  while (at < line.size() && line[at] >= '0' && line[at] <= '9' && digits < 12) {
    whole = whole * 10.0 + (line[at] - '0');
    ++at;
    ++digits;
  }
  if (digits == 0) return false;
  if (at < line.size() && line[at] == '.') {
    ++at;
    while (at < line.size() && line[at] >= '0' && line[at] <= '9') {
      fraction += (line[at] - '0') * scale;
      scale *= 0.1;
      ++at;
    }
  }
  if (at >= line.size() || line[at] != ',') return false;
  *seconds = whole + fraction;
  return true;
}

MacPresence::MacPresence(mr::RobloxExperiencePresenceObserver observer, std::atomic<long long>* user_out)
    : observer_(observer), user_out_(user_out) {}

void MacPresence::Notify(mr::RobloxExperiencePresencePhase phase, bool with_request) {
  phase_ = phase;
  in_game_.store(phase != mr::RobloxExperiencePresencePhase::kBrowsing);
  if (observer_.valid()) observer_.notify(observer_.context, phase, with_request ? &request_ : nullptr);
}

void MacPresence::OnLine(std::string_view line) {
  std::string job;
  std::int64_t place = 0;
  MacJoinReport report;
  std::lock_guard<std::mutex> lock(mutex_);
  MacServerKind kind = MacServerKind::kUnknown;
  if (MacServerKindOf(line, &kind)) next_kind_ = kind;
  if (ParseJoiningGameLine(line, &job, &place)) {
    if (phase_ != mr::RobloxExperiencePresencePhase::kBrowsing && request_.game_instance_id != job) {
      Notify(mr::RobloxExperiencePresencePhase::kBrowsing, false);
    }
    request_ = mr::RobloxExperienceLaunchRequest{};
    request_.place_id = place;
    request_.game_instance_id = job;
    request_.join_attempt_origin = MacJoinOrigin(next_kind_);
    next_kind_ = MacServerKind::kUnknown;
    announced_ = false;
    connected_at_ = -1.0;
    Notify(mr::RobloxExperiencePresencePhase::kJoining, true);
    return;
  }
  const bool reported = ParseMacJoinReport(line, &report);
  if (reported) {
    if (report.user > 0) {
      user_.store(report.user);
      if (user_out_ != nullptr) user_out_->store(report.user);
    }
    if (request_.place_id == 0 && report.place > 0) request_.place_id = report.place;
  }
  const bool joining = phase_ == mr::RobloxExperiencePresencePhase::kJoining && !announced_;
  double now = 0.0;
  const bool timed = MacLineSeconds(line, &now);
  if (joining && !reported && IsMacConnectedLine(line)) connected_at_ = timed ? now : 0.0;
  const bool waited = joining && connected_at_ >= 0.0 && timed && now - connected_at_ >= kMacJoinReportWaitSeconds;
  if (joining && (reported || waited)) {
    announced_ = true;
    Notify(mr::RobloxExperiencePresencePhase::kPlaying, true);
    return;
  }
  if (IsMacLeaveLine(line) && phase_ != mr::RobloxExperiencePresencePhase::kBrowsing) {
    next_kind_ = MacServerKind::kUnknown;
    request_ = mr::RobloxExperienceLaunchRequest{};
    announced_ = false;
    connected_at_ = -1.0;
    Notify(mr::RobloxExperiencePresencePhase::kBrowsing, false);
  }
}

}
