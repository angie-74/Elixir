#include "elixir_runtime/discord_presence.h"

#include <windows.h>
#include <gtest/gtest.h>
#include <nlohmann/json.hpp>

#include <array>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

#include "runtime/roblox_experience_launch_request.h"

namespace elixir::runtime {
namespace {

namespace mr = mocktail::runtime;
using Phase = mr::RobloxExperiencePresencePhase;
using nlohmann::json;
using namespace std::chrono_literals;

constexpr std::uint32_t kHandshake = 0, kFrame = 1, kPing = 3, kPong = 4;
constexpr char kJob[] = "0b1c2d3e-0000-4000-8000-000000000001";
constexpr char kClient[] = "123456789012345678";

class FakeDiscord {
 public:
  enum class Action { kAccept, kPing, kReject, kDisconnect, kIgnore, kRejectBoth, kWrongNonce };

  explicit FakeDiscord(const std::wstring& prefix, Action action) : action_(action) {
    const auto name = prefix + L"0";
    pipe_ = CreateNamedPipeW(name.c_str(), PIPE_ACCESS_DUPLEX | FILE_FLAG_FIRST_PIPE_INSTANCE,
                             PIPE_TYPE_BYTE | PIPE_READMODE_BYTE | PIPE_WAIT | PIPE_REJECT_REMOTE_CLIENTS,
                             1, 65536, 65536, 0, nullptr);
    if (pipe_ != INVALID_HANDLE_VALUE) worker_ = std::thread([this] { Serve(); });
  }

  ~FakeDiscord() {
    if (!worker_.joinable()) return;
    stopping_ = true;
    while (WaitForSingleObject(worker_.native_handle(), 10) == WAIT_TIMEOUT) {
      CancelSynchronousIo(worker_.native_handle());
    }
    worker_.join();
    CloseHandle(pipe_);
  }

  bool valid() const { return pipe_ != INVALID_HANDLE_VALUE; }

  bool Wait(std::uint32_t op, std::size_t count, std::chrono::milliseconds timeout = 8s) {
    std::unique_lock lock(mutex_);
    return changed_.wait_for(lock, timeout, [&] { return frames_[op].size() >= count; });
  }

  json Frame(std::uint32_t op, std::size_t index = 0) {
    std::lock_guard lock(mutex_);
    return frames_.at(op).at(index);
  }

  json Activity(std::size_t index = 0) {
    auto message = Frame(kFrame, index);
    EXPECT_EQ(message["cmd"], "SET_ACTIVITY");
    EXPECT_EQ(message["args"]["pid"], GetCurrentProcessId());
    EXPECT_TRUE(message["nonce"].is_string());
    EXPECT_TRUE(message["args"].contains("activity"));
    return message["args"]["activity"];
  }

 private:
  bool Read(void* data, DWORD size) {
    auto* cursor = static_cast<char*>(data);
    while (size) {
      DWORD received = 0;
      if (!ReadFile(pipe_, cursor, size, &received, nullptr) || !received) return false;
      cursor += received;
      size -= received;
    }
    return true;
  }

  bool Send(std::uint32_t op, const json& value) {
    const auto text = value.dump();
    const DWORD size = static_cast<DWORD>(text.size());
    const std::uint32_t header[] = {op, size};
    DWORD sent = 0;
    return WriteFile(pipe_, header, sizeof(header), &sent, nullptr) && sent == sizeof(header) &&
           WriteFile(pipe_, text.data(), size, &sent, nullptr) && sent == size;
  }

  bool Receive() {
    std::uint32_t header[2]{};
    if (!Read(header, sizeof(header)) || header[0] >= frames_.size() || header[1] > 65536) return false;
    std::string text(header[1], '\0');
    if (!Read(text.data(), header[1])) return false;
    auto message = json::parse(text, nullptr, false);
    if (!message.is_object()) return false;
    const auto op = header[0];
    std::size_t count = 0;
    {
      std::lock_guard lock(mutex_);
      if (frames_[op].size() >= 32) return false;
      frames_[op].push_back(message);
      count = frames_[op].size();
    }
    changed_.notify_all();
    if (op == kHandshake) {
      if (!Send(kFrame, {{"cmd", "DISPATCH"}, {"evt", "READY"}, {"data", {{"v", 1}}}, {"nonce", nullptr}})) return false;
      return action_ != Action::kPing || Send(kPing, {{"nonce", "fixture-ping"}});
    }
    if (op != kFrame) return op == kPong;
    json reply = {{"cmd", "SET_ACTIVITY"}, {"nonce", message["nonce"]}, {"data", json::object()}};
    if (action_ == Action::kWrongNonce) reply["nonce"] = "unrelated";
    if (action_ == Action::kRejectBoth && count <= 2) {
      reply["evt"] = "ERROR";
      reply["data"] = {{"code", 4000}, {"message", "fixture"}};
    }
    if (count == 1) {
      if (action_ == Action::kDisconnect) return false;
      if (action_ == Action::kIgnore) return true;
      if (action_ == Action::kReject) {
        reply["evt"] = "ERROR";
        reply["data"] = {{"code", 4000}, {"message", "fixture"}};
      }
    }
    return Send(kFrame, reply);
  }

  void Serve() {
    while (!stopping_) {
      if (!ConnectNamedPipe(pipe_, nullptr) && GetLastError() != ERROR_PIPE_CONNECTED) return;
      while (!stopping_ && Receive()) {}
      DisconnectNamedPipe(pipe_);
    }
  }

  HANDLE pipe_ = INVALID_HANDLE_VALUE;
  const Action action_;
  std::array<std::vector<json>, 5> frames_;
  std::mutex mutex_;
  std::condition_variable changed_;
  std::atomic<bool> stopping_{false};
  std::thread worker_;
};

class FakeWeb : public mocktail::services::HttpClient {
 public:
  std::atomic<DWORD> delay_ms{0};
  mocktail::services::HttpResponse Get(const mocktail::services::HttpRequest& request) override {
    std::lock_guard<std::mutex> lock(mutex_);
    if (const auto delay = delay_ms.exchange(0)) Sleep(delay);
    requests_.push_back(request);
    const auto answer = [](const char* body) { return mocktail::services::HttpResponse(true, 200, body, ""); };
    if (request.url == "https://apis.roblox.com/universes/v1/places/4242/universe") return answer(R"({"universeId":77})");
    if (request.url == "https://games.roblox.com/v1/games?universeIds=77") {
      return answer(R"({"data":[{"name":"Test Experience","creator":{"name":"TestCreator"}}]})");
    }
    if (request.url.rfind("https://thumbnails.roblox.com/v1/games/icons?universeIds=77&", 0) == 0) {
      return answer(R"({"data":[{"state":"Completed","imageUrl":"https://tr.rbxcdn.com/icon/512/512/Image/Png"}]})");
    }
    if (request.url.rfind("https://thumbnails.roblox.com/v1/assets?assetIds=555&", 0) == 0) {
      return answer(R"({"data":[{"state":"Completed","imageUrl":"https://tr.rbxcdn.com/asset/512/512/Image/Png"}]})");
    }
    return mocktail::services::HttpResponse(true, 404, "", "");
  }

  std::vector<mocktail::services::HttpRequest> requests() {
    std::lock_guard<std::mutex> lock(mutex_);
    return requests_;
  }

 private:
  std::mutex mutex_;
  std::vector<mocktail::services::HttpRequest> requests_;
};

class DiscordPresenceTest : public testing::Test {
 protected:
  void SetUp() override {
    static std::atomic<unsigned> serial{0};
    options.application_id = kClient;
    options.pipe_prefix = LR"(\\.\pipe\elixir-presence-fixture-)" + std::to_wstring(GetCurrentProcessId()) +
                          L"-" + std::to_wstring(++serial) + L"-";
    options.http = web;
    request.place_id = 4242;
    request.game_instance_id = kJob;
  }

  void Connect(FakeDiscord::Action action = FakeDiscord::Action::kAccept) {
    pipe = std::make_unique<FakeDiscord>(options.pipe_prefix, action);
    ASSERT_TRUE(pipe->valid());
    presence = std::make_unique<DiscordPresence>(options);
    presence->Start();
  }

  void Notify(Phase phase) {
    const auto observer = presence->observer();
    ASSERT_TRUE(observer.valid());
    observer.notify(observer.context, phase, phase == Phase::kBrowsing ? nullptr : &request);
  }

  std::shared_ptr<FakeWeb> web = std::make_shared<FakeWeb>();
  DiscordPresenceOptions options;
  mr::RobloxExperienceLaunchRequest request;
  std::unique_ptr<FakeDiscord> pipe;
  std::unique_ptr<DiscordPresence> presence;
};

TEST(BloxstrapRpc, TakesMessagesByBloxstrapsRules) {
  BloxstrapRpcUpdate update;
  ASSERT_TRUE(ParseBloxstrapRpc(
      R"({"command":"SetRichPresence","data":{"details":"Round 3","timeStart":1795558251,"smallImage":{"clear":true}}})",
      &update));
  EXPECT_EQ(update.details.value_or(""), "Round 3");
  EXPECT_FALSE(update.state.has_value());
  EXPECT_EQ(update.time_start.value_or(0), 1795558251u);
  EXPECT_TRUE(update.small_image.present && update.small_image.clear);
  EXPECT_FALSE(update.large_image.present);
  EXPECT_FALSE(ParseBloxstrapRpc(R"({"command":"SetRichPresence","data":{"details":5}})", &update));
  EXPECT_FALSE(ParseBloxstrapRpc(R"({"command":"SetRichPresence","data":{"timeStart":-1}})", &update));
  EXPECT_FALSE(ParseBloxstrapRpc(R"({"command":"SetRichPresence","data":{"largeImage":{"assetId":"1"}}})", &update));
  ASSERT_TRUE(ParseBloxstrapRpc(R"({"command":"SetRichPresence","data":{"details":")" + std::string(129, 'x') +
                                    R"(","state":"ok"}})",
                                &update));
  EXPECT_FALSE(update.details.has_value());
  EXPECT_EQ(update.state.value_or(""), "ok");
  ASSERT_TRUE(ParseBloxstrapRpc(R"({"command":"SetLaunchData","data":"lobby=2"})", &update));
  EXPECT_TRUE(update.set_launch_data);
  EXPECT_EQ(update.launch_data, "lobby=2");
  EXPECT_FALSE(ParseBloxstrapRpc(R"({"command":"SetLaunchData","data":")" + std::string(201, 'x') + R"("})", &update));
  EXPECT_FALSE(ParseBloxstrapRpc(R"({"command":"Other","data":{}})", &update));
  EXPECT_FALSE(ParseBloxstrapRpc(R"({"command":"","data":{}})", &update));
  EXPECT_FALSE(ParseBloxstrapRpc("not json", &update));
}

TEST(BloxstrapRpc, ReadsOnlyTheGamesOutputLines) {
  EXPECT_EQ(BloxstrapRpcPayload("2026-11-24T10:00:00.000Z,1.5,1a2b,6 [FLog::CreatorOutput] [BloxstrapRPC] "
                                "{\"command\":\"x\"}\r"),
            "{\"command\":\"x\"}");
  EXPECT_EQ(BloxstrapRpcPayload("[FLog::Output] [BloxstrapRPC] {\"command\":\"x\"}"), "");
  EXPECT_EQ(BloxstrapRpcPayload("[FLog::CreatorOutput] hello"), "");
}

TEST(DiscordPresence, JoinLinksOnlyForRealServerIds) {
  EXPECT_EQ(RobloxJoinUrl(189707, "0b1c2d3e-0000-4000-8000-000000000001"),
            "https://www.roblox.com/games/start?placeId=189707&gameInstanceId=0b1c2d3e-0000-4000-8000-000000000001");
  EXPECT_EQ(RobloxJoinUrl(189707, ""), "");
  EXPECT_EQ(RobloxJoinUrl(189707, "0b1c2d3e-0000-4000-8000-00000000000&x=1"), "");
  EXPECT_EQ(RobloxJoinUrl(0, "0b1c2d3e-0000-4000-8000-000000000001"), "");
}

TEST_F(DiscordPresenceTest, PublishesPublicGameHandlesPingAndClearsWhenBrowsing) {
  options.join_button = true;
  request.game_instance_id.clear();
  ASSERT_NO_FATAL_FAILURE(Connect(FakeDiscord::Action::kPing));
  Notify(Phase::kJoining);
  EXPECT_FALSE(pipe->Wait(kHandshake, 1, 250ms));
  presence->OnGuestLine("Roblox", "[FLog::Output] ! Joining game '0b1c2d3e-0000-4000-8000-000000000001' place 4242 at 127.0.0.1");
  Notify(Phase::kPlaying);
  ASSERT_TRUE(pipe->Wait(kFrame, 1));
  ASSERT_TRUE(pipe->Wait(kPong, 1));
  EXPECT_EQ(pipe->Frame(kHandshake)["v"], 1);
  EXPECT_EQ(pipe->Frame(kHandshake)["client_id"], kClient);
  EXPECT_EQ(pipe->Frame(kPong)["nonce"], "fixture-ping");
  EXPECT_TRUE(presence->connected());
  auto activity = pipe->Activity();
  EXPECT_EQ(activity["type"], 0);
  EXPECT_EQ(activity["status_display_type"], 2);
  EXPECT_EQ(activity["details"], "Test Experience");
  EXPECT_EQ(activity["state"], "by TestCreator");
  EXPECT_EQ(activity["assets"]["large_image"], "https://tr.rbxcdn.com/icon/512/512/Image/Png");
  EXPECT_EQ(activity["assets"]["large_text"], "Test Experience");
  EXPECT_GT(activity["timestamps"]["start"].get<std::int64_t>(), 1000000000000LL);
  ASSERT_EQ(activity["buttons"].size(), 2u);
  EXPECT_EQ(activity["buttons"][0]["label"], "Join server");
  EXPECT_EQ(activity["buttons"][0]["url"], RobloxJoinUrl(4242, kJob));
  EXPECT_EQ(activity["buttons"][1]["url"], "https://www.roblox.com/games/4242");

  presence->OnGuestLine("Roblox", R"([FLog::CreatorOutput] [BloxstrapRPC] {"command":"SetRichPresence","data":{"details":"Round 3","state":"<reset>","timeStart":1795558251,"largeImage":{"assetId":555,"hoverText":"Map"}}})");
  ASSERT_TRUE(pipe->Wait(kFrame, 2));
  activity = pipe->Activity(1);
  EXPECT_EQ(activity["details"], "Round 3");
  EXPECT_EQ(activity["state"], "by TestCreator");
  EXPECT_EQ(activity["timestamps"]["start"], 1795558251000LL);
  EXPECT_EQ(activity["assets"]["large_image"], "https://tr.rbxcdn.com/asset/512/512/Image/Png");
  EXPECT_EQ(activity["assets"]["large_text"], "Map");
  Notify(Phase::kBrowsing);
  ASSERT_TRUE(pipe->Wait(kFrame, 3));
  EXPECT_TRUE(pipe->Activity(2).is_null());
  presence->Stop();
  for (const auto& query : web->requests()) {
    EXPECT_TRUE(query.headers.empty());
    EXPECT_FALSE(query.follow_redirects);
  }
}

TEST_F(DiscordPresenceTest, HidingGamesSuppressesMetadataAndCreatorText) {
  options.show_game = false;
  options.join_button = true;
  ASSERT_NO_FATAL_FAILURE(Connect());
  Notify(Phase::kPlaying);
  ASSERT_TRUE(pipe->Wait(kFrame, 1));
  auto activity = pipe->Activity();
  ASSERT_TRUE(activity.is_object());
  EXPECT_TRUE(activity["timestamps"]["start"].is_number_integer());
  for (const auto* key : {"details", "state", "buttons", "assets"}) EXPECT_FALSE(activity.contains(key));
  presence->OnGuestLine("Roblox", R"([FLog::CreatorOutput] [BloxstrapRPC] {"command":"SetRichPresence","data":{"details":"Hidden"}})");
  Notify(Phase::kBrowsing);
  ASSERT_TRUE(pipe->Wait(kFrame, 2));
  EXPECT_TRUE(pipe->Activity(1).is_null());
  presence->Stop();
  EXPECT_TRUE(web->requests().empty());
}

TEST_F(DiscordPresenceTest, DisablingJoinAndCreatorOverridesKeepsOnlyThePublicLink) {
  options.join_button = false;
  options.game_presence = false;
  ASSERT_NO_FATAL_FAILURE(Connect());
  Notify(Phase::kPlaying);
  ASSERT_TRUE(pipe->Wait(kFrame, 1));
  auto activity = pipe->Activity();
  ASSERT_EQ(activity["buttons"].size(), 1u);
  EXPECT_EQ(activity["buttons"][0]["url"], "https://www.roblox.com/games/4242");
  EXPECT_EQ(activity.dump().find(kJob), std::string::npos);
  presence->OnGuestLine("Roblox", R"([FLog::CreatorOutput] [BloxstrapRPC] {"command":"SetRichPresence","data":{"details":"Hidden"}})");
  Notify(Phase::kBrowsing);
  ASSERT_TRUE(pipe->Wait(kFrame, 2));
  EXPECT_TRUE(pipe->Activity(1).is_null());
}

TEST_F(DiscordPresenceTest, PrivateAndReservedGamesNeverExposeJoinData) {
  options.join_button = true;
  ASSERT_NO_FATAL_FAILURE(Connect());
  for (unsigned index = 0; index < 2; ++index) {
    request.access_code = index ? "" : "fixture-private";
    request.reserved_server_access_code = index ? "fixture-reserved" : "";
    Notify(Phase::kPlaying);
    ASSERT_TRUE(pipe->Wait(kFrame, index + 1));
    auto activity = pipe->Activity(index);
    EXPECT_EQ(activity["state"], index ? "In a reserved server" : "In a private server");
    ASSERT_EQ(activity["buttons"].size(), 1u);
    EXPECT_EQ(activity["buttons"][0]["label"], "See game page");
    const auto payload = pipe->Frame(kFrame, index).dump();
    EXPECT_EQ(payload.find("fixture-private"), std::string::npos);
    EXPECT_EQ(payload.find("fixture-reserved"), std::string::npos);
    EXPECT_EQ(payload.find(kJob), std::string::npos);
  }
}

TEST_F(DiscordPresenceTest, RejectedRichAssetsFallBackToText) {
  options.join_button = true;
  ASSERT_NO_FATAL_FAILURE(Connect(FakeDiscord::Action::kReject));
  Notify(Phase::kPlaying);
  ASSERT_TRUE(pipe->Wait(kFrame, 2));
  const auto original = pipe->Activity();
  const auto retry = pipe->Activity(1);
  ASSERT_TRUE(original.contains("buttons") && original.contains("assets"));
  EXPECT_EQ(retry.at("details"), original.at("details"));
  EXPECT_FALSE(retry.contains("assets"));
  EXPECT_FALSE(retry.contains("buttons"));
}

TEST_F(DiscordPresenceTest, ReplaysTheLatestActivityAfterDisconnect) {
  ASSERT_NO_FATAL_FAILURE(Connect(FakeDiscord::Action::kDisconnect));
  Notify(Phase::kPlaying);
  ASSERT_TRUE(pipe->Wait(kHandshake, 2));
  ASSERT_TRUE(pipe->Wait(kFrame, 2));
  EXPECT_EQ(pipe->Activity(), pipe->Activity(1));
  EXPECT_TRUE(presence->connected());
}

TEST_F(DiscordPresenceTest, MissingAcknowledgementReconnectsAndReplays) {
  ASSERT_NO_FATAL_FAILURE(Connect(FakeDiscord::Action::kIgnore));
  Notify(Phase::kPlaying);
  ASSERT_TRUE(pipe->Wait(kFrame, 1));
  ASSERT_TRUE(pipe->Wait(kHandshake, 2, 10s));
  ASSERT_TRUE(pipe->Wait(kFrame, 2));
  EXPECT_EQ(pipe->Activity(), pipe->Activity(1));
}

TEST_F(DiscordPresenceTest, DoesNotReuseTheLastServersJoinLink) {
  options.join_button = true;
  ASSERT_NO_FATAL_FAILURE(Connect());
  request.game_instance_id.clear();
  Notify(Phase::kJoining);
  presence->OnGuestLine("Roblox", std::string("! Joining game '") + kJob + "' place 4242");
  Notify(Phase::kPlaying);
  ASSERT_TRUE(pipe->Wait(kFrame, 1));
  EXPECT_EQ(pipe->Activity()["buttons"].size(), 2u);
  Notify(Phase::kBrowsing);
  Notify(Phase::kJoining);
  Notify(Phase::kPlaying);
  ASSERT_TRUE(pipe->Wait(kFrame, 3));
  EXPECT_TRUE(pipe->Activity(1).is_null());
  EXPECT_EQ(pipe->Activity(2)["buttons"].size(), 1u);
  EXPECT_EQ(pipe->Activity(2).dump().find(kJob), std::string::npos);
}

TEST_F(DiscordPresenceTest, OnlyMatchingAcknowledgementsCountAsPublished) {
  ASSERT_NO_FATAL_FAILURE(Connect(FakeDiscord::Action::kWrongNonce));
  Notify(Phase::kPlaying);
  ASSERT_TRUE(pipe->Wait(kFrame, 1));
  EXPECT_FALSE(pipe->Wait(kFrame, 2, 200ms));
  EXPECT_EQ(presence->activities_sent(), 0u);
}

TEST_F(DiscordPresenceTest, ASecondRejectionClearsTheActivity) {
  ASSERT_NO_FATAL_FAILURE(Connect(FakeDiscord::Action::kRejectBoth));
  Notify(Phase::kPlaying);
  ASSERT_TRUE(pipe->Wait(kFrame, 3));
  EXPECT_TRUE(pipe->Activity(2).is_null());
  EXPECT_EQ(presence->activities_sent(), 0u);
}

TEST_F(DiscordPresenceTest, ShutdownClearsThePublishedGame) {
  ASSERT_NO_FATAL_FAILURE(Connect());
  Notify(Phase::kPlaying);
  ASSERT_TRUE(pipe->Wait(kFrame, 1));
  for (int i = 0; i < 100 && !presence->activities_sent(); ++i) Sleep(10);
  EXPECT_EQ(presence->activities_sent(), 1u);
  presence->Stop();
  ASSERT_TRUE(pipe->Wait(kFrame, 2));
  EXPECT_TRUE(pipe->Activity(1).is_null());
}

TEST_F(DiscordPresenceTest, PublishesWhileMetadataIsSlowThenUpdatesTheTitle) {
  web->delay_ms = 1400;
  ASSERT_NO_FATAL_FAILURE(Connect());
  Notify(Phase::kPlaying);
  ASSERT_TRUE(pipe->Wait(kFrame, 1));
  EXPECT_EQ(pipe->Activity()["details"], "a Roblox experience");
  ASSERT_TRUE(pipe->Wait(kFrame, 2));
  EXPECT_EQ(pipe->Activity(1)["details"], "Test Experience");
  EXPECT_EQ(pipe->Activity(1)["timestamps"], pipe->Activity()["timestamps"]);
}

TEST_F(DiscordPresenceTest, FollowingAPlayerDoesNotPublishAServerId) {
  options.join_button = true;
  request.user_id = 12345;
  ASSERT_NO_FATAL_FAILURE(Connect());
  Notify(Phase::kPlaying);
  ASSERT_TRUE(pipe->Wait(kFrame, 1));
  EXPECT_EQ(pipe->Activity()["buttons"].size(), 1u);
  EXPECT_EQ(pipe->Frame(kFrame).dump().find(kJob), std::string::npos);
}

TEST_F(DiscordPresenceTest, MissingPipeDoesNotDelayShutdown) {
  presence = std::make_unique<DiscordPresence>(options);
  presence->Start();
  Notify(Phase::kPlaying);
  std::this_thread::sleep_for(250ms);
  EXPECT_FALSE(presence->connected());
  const auto start = std::chrono::steady_clock::now();
  presence->Stop();
  EXPECT_LT(std::chrono::steady_clock::now() - start, 2s);
}

}
}
