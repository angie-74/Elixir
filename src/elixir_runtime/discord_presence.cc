// Copyright 2026 Elixir Project Authors
// Licensed under the Apache License, Version 2.0
#include "elixir_runtime/discord_presence.h"

#include <windows.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <deque>
#include <map>
#include <mutex>
#include <thread>

#include <nlohmann/json.hpp>

#include "elixir_runtime/activity_journal.h"
#include "elixir_runtime/host_log.h"
#include "runtime/roblox_experience_launch_request.h"

namespace elixir::runtime {
namespace {

namespace mr = mocktail::runtime;
using nlohmann::json;

constexpr std::size_t kTextLimit = 128;
constexpr std::size_t kMaxQueuedLines = 16;
constexpr std::size_t kMaxCachedAssets = 20;

std::int64_t UnixNow() {
  return std::chrono::duration_cast<std::chrono::seconds>(std::chrono::system_clock::now().time_since_epoch()).count();
}

std::size_t Characters(std::string_view text) {
  std::size_t count = 0;
  for (const char c : text) count += (static_cast<unsigned char>(c) & 0xC0) != 0x80;
  return count;
}

bool IsRobloxImageUrl(std::string_view url) {
  constexpr std::string_view kScheme = "https://";
  constexpr std::string_view kCdn = ".rbxcdn.com";
  if (url.size() > 512 || url.substr(0, kScheme.size()) != kScheme) return false;
  for (const char c : url) {
    if (static_cast<unsigned char>(c) <= 0x20 || c == 0x7F) return false;
  }
  const std::string_view rest = url.substr(kScheme.size());
  const std::string_view host = rest.substr(0, rest.find('/'));
  for (const char c : host) {
    if (!(c >= 'a' && c <= 'z') && !(c >= '0' && c <= '9') && c != '.' && c != '-') return false;
  }
  return host.size() > kCdn.size() && host.substr(host.size() - kCdn.size()) == kCdn;
}

const json* Member(const json* object, const char* key) {
  if (object == nullptr || !object->is_object()) return nullptr;
  const auto found = object->find(key);
  return found == object->end() ? nullptr : &*found;
}

std::string StringAt(const json* object, const char* key) {
  const json* value = Member(object, key);
  return value != nullptr && value->is_string() ? value->get<std::string>() : std::string();
}

std::uint64_t UnsignedAt(const json* object, const char* key) {
  const json* value = Member(object, key);
  return value != nullptr && value->is_number_unsigned() ? value->get<std::uint64_t>() : 0;
}

const json* FirstData(const std::optional<json>& body) {
  const json* data = body ? Member(&*body, "data") : nullptr;
  return data != nullptr && data->is_array() && !data->empty() ? &(*data)[0] : nullptr;
}

bool ParseImage(const json& value, BloxstrapRpcImage* image) {
  if (value.is_null()) return true;
  if (!value.is_object()) return false;
  image->present = true;
  for (const auto& item : value.items()) {
    const std::string& key = item.key();
    const json& member = item.value();
    if (member.is_null()) continue;
    if (key == "assetId") {
      if (!member.is_number_unsigned()) return false;
      image->asset_id = member.get<std::uint64_t>();
    } else if (key == "hoverText") {
      if (!member.is_string()) return false;
      if (Characters(member.get_ref<const std::string&>()) <= kTextLimit) image->hover_text = member.get<std::string>();
    } else if (key == "clear" || key == "reset") {
      if (!member.is_boolean()) return false;
      (key == "clear" ? image->clear : image->reset) = member.get<bool>();
    }
  }
  return true;
}

bool ParseJoiningGame(std::string_view line, std::string* job_id, std::int64_t* place_id) {
  constexpr std::string_view kMarker = "! Joining game '";
  constexpr std::string_view kPlace = "' place ";
  const std::size_t at = line.find(kMarker);
  if (at == std::string_view::npos) return false;
  std::string_view rest = line.substr(at + kMarker.size());
  if (rest.size() < 36 + kPlace.size() || rest.substr(36, kPlace.size()) != kPlace) return false;
  const std::string_view job = rest.substr(0, 36);
  rest.remove_prefix(36 + kPlace.size());
  std::int64_t place = 0;
  std::size_t digits = 0;
  while (digits < rest.size() && digits < 18 && rest[digits] >= '0' && rest[digits] <= '9') {
    place = place * 10 + (rest[digits] - '0');
    ++digits;
  }
  if (digits == 0 || place <= 0) return false;
  *job_id = std::string(job);
  *place_id = place;
  return true;
}

struct RpcClient;
using RpcEvent = void (*)(void*, unsigned, unsigned);
extern "C" RpcClient* elixir_rpc_create(const char*, std::size_t, const wchar_t*, std::size_t, void*, RpcEvent);
extern "C" bool elixir_rpc_update(const RpcClient*, const char*, std::size_t, unsigned);
extern "C" void elixir_rpc_destroy(RpcClient*);

std::string ActivityInput(const DiscordActivity& a) {
  return json{{"details", a.details}, {"state", a.state}, {"start", a.start}, {"end", a.end},
              {"large_image", a.large_image}, {"large_text", a.large_text}, {"small_image", a.small_image},
              {"small_text", a.small_text}, {"buttons", a.buttons}}
      .dump(-1, ' ', false, json::error_handler_t::replace);
}

}

bool DiscordActivity::operator==(const DiscordActivity& other) const {
  return details == other.details && state == other.state && start == other.start && end == other.end &&
         large_image == other.large_image && large_text == other.large_text && small_image == other.small_image &&
         small_text == other.small_text && buttons == other.buttons;
}

bool ParseBloxstrapRpc(std::string_view text, BloxstrapRpcUpdate* update) {
  if (update == nullptr) return false;
  *update = BloxstrapRpcUpdate{};
  const json message = json::parse(text.begin(), text.end(), nullptr, false);
  if (message.is_discarded() || !message.is_object()) return false;
  const json* command = Member(&message, "command");
  if (command == nullptr || !command->is_string() || command->get_ref<const std::string&>().empty()) return false;
  const std::string& name = command->get_ref<const std::string&>();
  const json* data = Member(&message, "data");
  if (name == "SetLaunchData") {
    if (data == nullptr || !data->is_string() || Characters(data->get_ref<const std::string&>()) > 200) return false;
    update->set_launch_data = true;
    update->launch_data = data->get<std::string>();
    return true;
  }
  if (name != "SetRichPresence" || data == nullptr || !data->is_object()) return false;
  for (const auto& item : data->items()) {
    const std::string& key = item.key();
    const json& member = item.value();
    if (key == "details" || key == "state") {
      if (member.is_null()) continue;
      if (!member.is_string()) return false;
      if (Characters(member.get_ref<const std::string&>()) > kTextLimit) continue;
      (key == "details" ? update->details : update->state) = member.get<std::string>();
    } else if (key == "timeStart" || key == "timeEnd") {
      if (member.is_null()) continue;
      if (!member.is_number_unsigned()) return false;
      (key == "timeStart" ? update->time_start : update->time_end) = member.get<std::uint64_t>();
    } else if (key == "smallImage" || key == "largeImage") {
      if (!ParseImage(member, key == "smallImage" ? &update->small_image : &update->large_image)) return false;
    }
  }
  return true;
}

std::string_view BloxstrapRpcPayload(std::string_view line) {
  constexpr std::string_view kMarker = "[BloxstrapRPC] ";
  if (line.find("[FLog::CreatorOutput]") == std::string_view::npos) return {};
  const std::size_t at = line.find(kMarker);
  if (at == std::string_view::npos) return {};
  std::string_view payload = line.substr(at + kMarker.size());
  while (!payload.empty() && (payload.back() == '\r' || payload.back() == '\n' || payload.back() == ' ')) {
    payload.remove_suffix(1);
  }
  return payload;
}

std::string RobloxJoinUrl(std::int64_t place_id, std::string_view job_id) {
  if (place_id <= 0 || job_id.size() != 36) return {};
  for (const char c : job_id) {
    const bool hex = (c >= '0' && c <= '9') || (c >= 'a' && c <= 'f') || (c >= 'A' && c <= 'F');
    if (!hex && c != '-') return {};
  }
  return "https://www.roblox.com/games/start?placeId=" + std::to_string(place_id) +
         "&gameInstanceId=" + std::string(job_id);
}

class DiscordPresence::Impl {
 public:
  explicit Impl(DiscordPresenceOptions options) : options_(std::move(options)) {
    stop_ = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    wake_ = CreateEventW(nullptr, FALSE, FALSE, nullptr);
  }

  ~Impl() {
    Stop();
    if (stop_ != nullptr) CloseHandle(stop_);
    if (wake_ != nullptr) CloseHandle(wake_);
  }

  void Start() {
    if (worker_.joinable() || stop_ == nullptr || wake_ == nullptr) return;
    ResetEvent(stop_);
    client_.reset(elixir_rpc_create(options_.application_id.data(), options_.application_id.size(),
                                    options_.pipe_prefix.data(), options_.pipe_prefix.size(), this, &Impl::RpcStatus));
    if (!client_) {
      Log("discord: unable to start Rich Presence");
      EmitEvent(3, "discord", "rejected");
      return;
    }
    EmitEvent(3, "discord", "idle");
    worker_ = std::thread([this] { Run(); });
    AddGuestLineObserver(&Impl::GuestLine, this);
  }

  void Stop() {
    if (!worker_.joinable()) return;
    RemoveGuestLineObserver(&Impl::GuestLine, this);
    SetEvent(stop_);
    worker_.join();
    std::lock_guard<std::mutex> lock(mutex_);
    client_.reset();
    playing_ = false;
    shared_ = {};
    lines_.clear();
    game_ = {};
    overrides_ = {};
    joined_line_job_.clear();
    joined_line_place_ = 0;
    connected_ = false;
    last_activity_.reset();
    delayed_ = false;
  }

  static void Notify(void* context, mr::RobloxExperiencePresencePhase phase,
                     const mr::RobloxExperienceLaunchRequest* request) {
    auto& self = *static_cast<Impl*>(context);
    try {
      std::lock_guard<std::mutex> lock(self.mutex_);
      Shared& shared = self.shared_;
      if (phase != mr::RobloxExperiencePresencePhase::kPlaying) {
        ++shared.visit;
        self.lines_.clear();
      }
      if (phase != mr::RobloxExperiencePresencePhase::kPlaying && self.client_) {
        elixir_rpc_update(self.client_.get(), nullptr, 0, 0);
        self.last_activity_.reset();
        self.delayed_ = false;
        EmitEvent(3, "discord", "idle");
      }
      self.playing_ = phase == mr::RobloxExperiencePresencePhase::kPlaying;
      shared.phase = phase;
      if (request != nullptr) {
        shared.place_id = request->place_id;
        shared.request_job_id = request->game_instance_id;
        const std::string& origin = request->join_attempt_origin;
        shared.server = origin == kJoinSeenInClientLog                                    ? Server::kUnknown
                        : origin == kPublicJoinSeenInClientLog                            ? Server::kPublic
                        : origin == kPrivateJoinSeenInClientLog                           ? Server::kPrivate
                        : origin == kReservedJoinSeenInClientLog                          ? Server::kReserved
                        : !request->reserved_server_access_code.empty()                   ? Server::kReserved
                        : !request->access_code.empty() || !request->link_code.empty() ? Server::kPrivate
                                                                                        : request->user_id != 0 ? Server::kUnknown : Server::kPublic;
      }
      ++shared.revision;
    } catch (...) {
      return;
    }
    SetEvent(self.wake_);
  }

  static void GuestLine(void* context, const char* tag, std::string_view message) {
    static_cast<Impl*>(context)->OnGuestLine(tag != nullptr ? tag : "", message);
  }

  void OnGuestLine(std::string_view tag, std::string_view message) {
    if (tag != "Roblox") return;
    const bool rpc = options_.show_game && options_.game_presence &&
                     message.find("[BloxstrapRPC]") != std::string_view::npos;
    const bool joining = message.find("! Joining game '") != std::string_view::npos;
    if (!rpc && !joining) return;
    try {
      std::lock_guard<std::mutex> lock(mutex_);
      if (lines_.size() >= kMaxQueuedLines) return;
      lines_.emplace_back(message.substr(0, 4096));
    } catch (...) {
      return;
    }
    SetEvent(wake_);
  }

  bool connected() const { return connected_.load(); }
  unsigned activities_sent() const { return activities_sent_.load(); }

 private:
  enum class Server { kPublic, kPrivate, kReserved, kUnknown };

  struct Shared {
    mr::RobloxExperiencePresencePhase phase = mr::RobloxExperiencePresencePhase::kBrowsing;
    std::int64_t place_id = 0;
    std::string request_job_id;
    Server server = Server::kPublic;
    unsigned revision = 0;
    unsigned visit = 0;
  };

  struct Game {
    bool in_game = false;
    std::int64_t place_id = 0;
    std::string job_id;
    Server server = Server::kPublic;
    std::int64_t joined_at = 0;
  };

  struct GameInfo {
    bool done = false;
    std::string name;
    std::string creator;
    std::string icon;
    unsigned failures = 0;
    ULONGLONG retry_at = 0;
  };

  struct ImageOverride {
    bool set = false;
    bool clear = false;
    std::uint64_t asset_id = 0;
    std::optional<std::string> text;
  };

  struct Overrides {
    std::optional<std::string> details;
    std::optional<std::string> state;
    std::optional<std::int64_t> start;
    std::optional<std::int64_t> end;
    ImageOverride small;
    ImageOverride large;
    ULONGLONG last_ms = 0;
  };

  void Run() {
    unsigned seen_revision = 0;
    unsigned seen_visit = 0;
    DWORD wait = INFINITE;
    for (;;) {
      const HANDLE handles[2] = {stop_, wake_};
      if (WaitForMultipleObjects(2, handles, FALSE, wait) == WAIT_OBJECT_0) break;
      Shared shared;
      std::deque<std::string> lines;
      {
        std::lock_guard<std::mutex> lock(mutex_);
        shared = shared_;
        lines.swap(lines_);
      }
      if (seen_visit != shared.visit) {
        seen_visit = shared.visit;
        game_ = {};
        overrides_ = {};
        joined_line_place_ = 0;
        joined_line_job_.clear();
      }
      const bool changed = shared.revision != seen_revision;
      if (changed) {
        seen_revision = shared.revision;
        OnPhase(shared);
      }
      for (const std::string& message : lines) OnLog(message);
      if (changed && game_.in_game) {
        if (!connected_.load()) EmitEvent(3, "discord", "connecting");
        Publish(seen_revision, true);
      }
      if (connected_.load() && game_.in_game) {
        FetchWhatIsMissing();
        if (WaitForSingleObject(stop_, 0) == WAIT_OBJECT_0) break;
        Publish(seen_revision, false);
      }
      wait = game_.in_game && connected_.load() ? 1000 : INFINITE;
    }
  }

  void OnPhase(const Shared& shared) {
    switch (shared.phase) {
      case mr::RobloxExperiencePresencePhase::kBrowsing:
      case mr::RobloxExperiencePresencePhase::kJoining:
        if (game_.in_game) Log("discord: the experience ended");
        game_ = Game{};
        overrides_ = Overrides{};
        break;
      case mr::RobloxExperiencePresencePhase::kPlaying: {
        const bool same = game_.in_game && game_.place_id == shared.place_id;
        game_.in_game = true;
        game_.place_id = shared.place_id;
        game_.server = shared.server;
        game_.job_id = !shared.request_job_id.empty()           ? shared.request_job_id
                       : joined_line_place_ == shared.place_id ? joined_line_job_
                                                               : std::string();
        joined_line_place_ = 0;
        joined_line_job_.clear();
        if (!same) {
          game_.joined_at = UnixNow();
          overrides_ = Overrides{};
          Log("discord: playing place " + std::to_string(shared.place_id));
        }
        break;
      }
    }
  }

  void OnLog(std::string_view message) {
    while (!message.empty()) {
      const std::size_t end = message.find('\n');
      const std::string_view line = message.substr(0, end);
      message = end == std::string_view::npos ? std::string_view() : message.substr(end + 1);
      std::string job;
      std::int64_t place = 0;
      if (ParseJoiningGame(line, &job, &place)) {
        joined_line_job_ = job;
        joined_line_place_ = place;
        if (game_.in_game && game_.place_id == place && game_.job_id.empty()) game_.job_id = job;
        continue;
      }
      const std::string_view payload = BloxstrapRpcPayload(line);
      if (payload.empty() || !game_.in_game || !options_.show_game || !options_.game_presence) continue;
      const ULONGLONG now = GetTickCount64();
      if (overrides_.last_ms != 0 && now - overrides_.last_ms < 1000) continue;
      BloxstrapRpcUpdate update;
      if (!ParseBloxstrapRpc(payload, &update)) continue;
      overrides_.last_ms = now;
      Apply(update);
    }
  }

  void Apply(const BloxstrapRpcUpdate& update) {
    const auto text = [](std::optional<std::string>* target, const std::optional<std::string>& value) {
      if (value) *target = *value == "<reset>" ? std::nullopt : value;
    };
    text(&overrides_.details, update.details);
    text(&overrides_.state, update.state);
    if (update.time_start) overrides_.start = static_cast<std::int64_t>(std::min<std::uint64_t>(*update.time_start, 1ull << 40));
    if (update.time_end) overrides_.end = static_cast<std::int64_t>(std::min<std::uint64_t>(*update.time_end, 1ull << 40));
    const auto image = [](ImageOverride* target, const BloxstrapRpcImage& value) {
      if (!value.present) return;
      if (value.reset) {
        *target = ImageOverride{};
        return;
      }
      if (value.clear) {
        target->set = true;
        target->clear = true;
      } else if (value.asset_id != 0) {
        target->set = true;
        target->clear = false;
        target->asset_id = value.asset_id;
      }
      if (value.hover_text) target->text = *value.hover_text;
    };
    image(&overrides_.small, update.small_image);
    image(&overrides_.large, update.large_image);
  }

  std::optional<DiscordActivity> Desired() const {
    if (!game_.in_game) return std::nullopt;
    DiscordActivity activity;
    activity.start = game_.joined_at;
    if (!options_.show_game) return activity;
    const auto found = games_.find(game_.place_id);
    const GameInfo* info = found != games_.end() && found->second.done ? &found->second : nullptr;
    const std::string name = info != nullptr ? info->name : std::string("a Roblox experience");
    activity.details = name;
    activity.state = game_.server == Server::kPrivate    ? "In a private server"
                     : game_.server == Server::kReserved ? "In a reserved server"
                     : info != nullptr && !info->creator.empty() ? "by " + info->creator
                                                                 : std::string();
    if (info != nullptr && !info->icon.empty()) {
      activity.large_image = info->icon;
      activity.large_text = name;
    }
    if (options_.join_button && game_.server == Server::kPublic) {
      const std::string join = RobloxJoinUrl(game_.place_id, game_.job_id);
      if (!join.empty()) activity.buttons.emplace_back("Join server", join);
    }
    activity.buttons.emplace_back("See game page", "https://www.roblox.com/games/" + std::to_string(game_.place_id));
    if (overrides_.details) activity.details = *overrides_.details;
    if (overrides_.state) activity.state = *overrides_.state;
    if (overrides_.start) activity.start = *overrides_.start;
    if (overrides_.end) activity.end = *overrides_.end;
    const auto image = [this](const ImageOverride& override, std::string* url, std::string* text) {
      if (override.set && override.clear) {
        url->clear();
        text->clear();
      } else if (override.set) {
        const auto asset = assets_.find(override.asset_id);
        if (asset != assets_.end() && !asset->second.empty()) *url = asset->second;
      }
      if (override.text && !url->empty()) *text = *override.text;
    };
    image(overrides_.large, &activity.large_image, &activity.large_text);
    image(overrides_.small, &activity.small_image, &activity.small_text);
    return activity;
  }

  std::optional<json> GetJson(const std::string& url) {
    if (!options_.http || WaitForSingleObject(stop_, 0) == WAIT_OBJECT_0) return std::nullopt;
    mocktail::services::HttpRequest request;
    request.url = url;
    request.timeout_ms = 2000;
    request.maximum_body_bytes = 256 * 1024;
    request.follow_redirects = false;
    const mocktail::services::HttpResponse response = options_.http->Get(request);
    if (!response.transport_ok || response.status_code != 200) return std::nullopt;
    json body = json::parse(response.body, nullptr, false);
    if (body.is_discarded()) return std::nullopt;
    return body;
  }

  bool FetchGame(std::int64_t place_id, GameInfo* info) {
    const std::optional<json> universe =
        GetJson("https://apis.roblox.com/universes/v1/places/" + std::to_string(place_id) + "/universe");
    const std::uint64_t universe_id = universe ? UnsignedAt(&*universe, "universeId") : 0;
    if (universe_id == 0) return false;
    const std::optional<json> games =
        GetJson("https://games.roblox.com/v1/games?universeIds=" + std::to_string(universe_id));
    const json* game = FirstData(games);
    if (game == nullptr) return false;
    info->name = StringAt(game, "name");
    info->creator = StringAt(Member(game, "creator"), "name");
    const std::optional<json> icons =
        GetJson("https://thumbnails.roblox.com/v1/games/icons?universeIds=" + std::to_string(universe_id) +
                "&returnPolicy=PlaceHolder&size=512x512&format=Png&isCircular=false");
    const std::string icon_url = StringAt(FirstData(icons), "imageUrl");
    if (IsRobloxImageUrl(icon_url)) info->icon = icon_url;
    return !info->name.empty();
  }

  std::string FetchAssetThumbnail(std::uint64_t asset_id) {
    for (int attempt = 1; attempt <= 3; ++attempt) {
      const std::optional<json> answer =
          GetJson("https://thumbnails.roblox.com/v1/assets?assetIds=" + std::to_string(asset_id) +
                  "&returnPolicy=PlaceHolder&size=512x512&format=Png&isCircular=false");
      const json* thumbnail = FirstData(answer);
      if (thumbnail == nullptr) return {};
      if (StringAt(thumbnail, "state") != "Pending") {
        const std::string url = StringAt(thumbnail, "imageUrl");
        return IsRobloxImageUrl(url) ? url : std::string();
      }
      if (WaitForSingleObject(stop_, 500u * attempt) == WAIT_OBJECT_0) return {};
    }
    return {};
  }

  void FetchWhatIsMissing() {
    if (!options_.http || !game_.in_game || !options_.show_game) return;
    GameInfo& info = games_[game_.place_id];
    const ULONGLONG now = GetTickCount64();
    if (!info.done && now >= info.retry_at) {
      if (FetchGame(game_.place_id, &info)) {
        info.done = true;
      } else {
        info.failures = std::min(info.failures + 1, 6u);
        info.retry_at = now + std::min<ULONGLONG>(300000, 10000ull << (info.failures - 1));
      }
    }
    for (const ImageOverride* image : {&overrides_.small, &overrides_.large}) {
      if (!image->set || image->clear || image->asset_id == 0 || assets_.count(image->asset_id) != 0) continue;
      const std::string url = FetchAssetThumbnail(image->asset_id);
      if (assets_.size() >= kMaxCachedAssets) assets_.erase(assets_.begin());
      assets_[image->asset_id] = url;
    }
  }

  static void RpcStatus(void* context, unsigned event, unsigned code) noexcept {
    auto& self = *static_cast<Impl*>(context);
    try {
      if (!self.playing_.load()) {
        if (event == 1) self.connected_ = true;
        if (event >= 6) self.connected_ = false;
        EmitEvent(3, "discord", "idle");
        return;
      }
      switch (event) {
        case 1:
          self.connected_ = true;
          Log("discord: connected, waiting for activity acknowledgement");
          EmitEvent(3, "discord", "connected");
          SetEvent(self.wake_);
          break;
        case 2:
        case 5:
          ++self.activities_sent_;
          Log(event == 5 ? "discord: text activity acknowledged" : "discord: activity acknowledged");
          EmitEvent(3, "discord", event == 5 ? "fallback" : "active");
          break;
        case 3:
          EmitEvent(3, "discord", "idle");
          break;
        case 4:
          Log("discord: rich activity rejected (code " + std::to_string(code) + "), trying text only");
          break;
        case 6:
          self.connected_ = false;
          Log("discord: request rejected (code " + std::to_string(code) + ")");
          EmitEvent(3, "discord", "rejected");
          break;
        case 7:
        case 8:
        case 9:
          self.connected_ = false;
          if (event == 7) Log("discord: acknowledgement timed out, reconnecting");
          if (event == 8) Log("discord: connection lost, reconnecting");
          if (event == 9) Log("discord: waiting for the Discord desktop app");
          EmitEvent(3, "discord", event == 9 ? "waiting" : "retrying");
          break;
      }
    } catch (...) {
    }
  }

  void Publish(unsigned revision, bool preliminary) {
    const auto desired = Desired();
    std::lock_guard<std::mutex> lock(mutex_);
    if (revision != shared_.revision || !client_) return;
    if (last_activity_ == desired && (!delayed_ || preliminary)) return;
    if (!desired) {
      elixir_rpc_update(client_.get(), nullptr, 0, 0);
      EmitEvent(3, "discord", "idle");
      last_activity_.reset();
      delayed_ = false;
      return;
    }
    const auto input = ActivityInput(*desired);
    const bool delay = preliminary && options_.show_game && options_.http;
    if (!elixir_rpc_update(client_.get(), input.data(), input.size(), delay ? 750 : 0)) {
      Log("discord: invalid activity");
      EmitEvent(3, "discord", "rejected");
      return;
    }
    last_activity_ = desired;
    delayed_ = delay;
  }

  const DiscordPresenceOptions options_;
  HANDLE stop_ = nullptr;
  HANDLE wake_ = nullptr;
  std::thread worker_;

  std::mutex mutex_;
  Shared shared_;
  std::deque<std::string> lines_;

  Game game_;
  Overrides overrides_;
  std::string joined_line_job_;
  std::int64_t joined_line_place_ = 0;
  std::map<std::int64_t, GameInfo> games_;
  std::map<std::uint64_t, std::string> assets_;
  std::unique_ptr<RpcClient, decltype(&elixir_rpc_destroy)> client_{nullptr, elixir_rpc_destroy};
  std::optional<DiscordActivity> last_activity_;
  bool delayed_ = false;
  std::atomic<unsigned> activities_sent_{0};
  std::atomic<bool> connected_{false};
  std::atomic<bool> playing_{false};
};

DiscordPresence::DiscordPresence(DiscordPresenceOptions options) : impl_(std::make_unique<Impl>(std::move(options))) {}

DiscordPresence::~DiscordPresence() = default;

void DiscordPresence::Start() { impl_->Start(); }

void DiscordPresence::Stop() { impl_->Stop(); }

mr::RobloxExperiencePresenceObserver DiscordPresence::observer() {
  return mr::RobloxExperiencePresenceObserver{impl_.get(), &Impl::Notify};
}

void DiscordPresence::OnGuestLine(std::string_view tag, std::string_view message) { impl_->OnGuestLine(tag, message); }

bool DiscordPresence::connected() const { return impl_->connected(); }

unsigned DiscordPresence::activities_sent() const { return impl_->activities_sent(); }

}
