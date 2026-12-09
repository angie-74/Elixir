// Copyright 2026 Elixir Project Authors
// Licensed under the Apache License, Version 2.0
#include "elixir_runtime/mac_client.h"

#include <windows.h>

#include <tlhelp32.h>

#include <algorithm>
#include <atomic>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <functional>
#include <map>
#include <mutex>
#include <string>
#include <string_view>
#include <system_error>
#include <thread>
#include <vector>

#include "bionic/core/core.h"
#include "bionic/files/files.h"
#include "bionic/net.h"
#include "bionic/runtime.h"
#include "elixir/core_api.h"
#include "elixir_runtime/frame_times.h"
#include "elixir_runtime/graphics_share.h"
#include "elixir_runtime/host_log.h"
#include "elixir_runtime/mac_presence.h"
#include "elixir_runtime/process_tuning.h"
#include "elixir_runtime/text.h"
#include "graphics/vulkan/guest_vulkan.h"
#include "mac/engine_host.h"
#include "mac/host_exports.h"
#include "mac/process_audio.h"
#include "mac/sdl_bridge.h"
#include "platform/windows/crash_reporter.h"
#include "platform/windows/guest_tls.h"
#include "runtime/mod_paths.h"

namespace elixir::runtime {
namespace {

std::atomic<bool> g_first_frame{false};
std::atomic<ULONGLONG> g_started_ms{0};
std::mutex g_scale_mutex;
bool g_scale_ready = false;
bool g_scale_waits = false;
float g_scale_waiting = 1.0f;
float g_stretch_waiting = 1.0f;

void DrawAtScale(float scale, float stretch) {
  const bool scale_changes = mac::WindowRenderScale() != scale;
  const bool stretch_changes = mac::WindowRenderStretch() != stretch;
  if (!scale_changes && !stretch_changes) return;
  mac::SetWindowRenderScale(scale, stretch);
  if (scale_changes) {
    Log(scale < 1.0f ? "resolution scale: the game is drawn at " +
                           std::to_string(static_cast<int>(scale * 100.0f + 0.5f)) + "% of the window's size"
                     : std::string("resolution scale: Roblox's own pages are drawn at the window's size again"));
  }
  if (stretch_changes) {
    Log(stretch < 1.0f ? "stretch: the game is drawn " +
                             std::to_string(static_cast<int>((1.0f - stretch) * 100.0f + 0.5f)) +
                             "% narrower and stretched to the window's width"
                       : std::string("stretch: Roblox's own pages are drawn at the window's width again"));
  }
}

void ScaleGames(float scale, float stretch, bool in_game) {
  const bool scales = scale > 0.0f && scale < 1.0f;
  const bool stretches = stretch > 0.0f && stretch < 1.0f;
  if (!scales && !stretches) return;
  const float wanted_scale = in_game && scales ? scale : 1.0f;
  const float wanted_stretch = in_game && stretches ? stretch : 1.0f;
  {
    std::lock_guard<std::mutex> lock(g_scale_mutex);
    if (!g_scale_ready) {
      g_scale_waits = true;
      g_scale_waiting = wanted_scale;
      g_stretch_waiting = wanted_stretch;
      return;
    }
  }
  DrawAtScale(wanted_scale, wanted_stretch);
}

constexpr std::int64_t kFrameStopUs = 25000;

struct FramePace {
  std::atomic<std::int64_t> last_us{0};
  std::atomic<std::int64_t> longest_us{0};
  std::atomic<std::uint32_t> stops{0};
  FrameTimes times;
};
FramePace g_pace;

std::int64_t NowMicroseconds() {
  static const std::int64_t frequency = [] {
    LARGE_INTEGER value{};
    QueryPerformanceFrequency(&value);
    return value.QuadPart > 0 ? value.QuadPart : 1;
  }();
  LARGE_INTEGER counter{};
  QueryPerformanceCounter(&counter);
  return counter.QuadPart / frequency * 1000000 + counter.QuadPart % frequency * 1000000 / frequency;
}

void NoteFramePace() {
  const std::int64_t now = NowMicroseconds();
  const std::int64_t last = g_pace.last_us.exchange(now, std::memory_order_relaxed);
  if (last == 0) return;
  const std::int64_t gap = now - last;
  g_pace.times.Add(gap);
  if (gap > g_pace.longest_us.load(std::memory_order_relaxed)) g_pace.longest_us.store(gap, std::memory_order_relaxed);
  if (gap >= kFrameStopUs) g_pace.stops.fetch_add(1, std::memory_order_relaxed);
}

std::string TakeFramePace() {
  const std::int64_t longest = g_pace.longest_us.exchange(0, std::memory_order_relaxed);
  const std::uint32_t stops = g_pace.stops.exchange(0, std::memory_order_relaxed);
  const std::string times = DescribeFrameTimes(g_pace.times.Take());
  if (longest == 0) return {};
  std::string text = "load: frames: the longest wait between two was " + std::to_string(longest / 1000) + " ms; " +
                     std::to_string(stops) + " wait(s) of " + std::to_string(kFrameStopUs / 1000) + " ms or more";
  if (!times.empty()) text += "; " + times;
  return text;
}

constexpr ULONGLONG kFrontCheckMs = 200;
std::atomic<ULONGLONG> g_front_checked_ms{0};
std::atomic<bool> g_always_in_front{false};

void FollowTheWindowInFront() {
  const ULONGLONG now = GetTickCount64();
  ULONGLONG checked = g_front_checked_ms.load(std::memory_order_relaxed);
  const bool check = now - checked >= kFrontCheckMs &&
                     g_front_checked_ms.compare_exchange_strong(checked, now, std::memory_order_relaxed);
  if (check) {
    SetWindowInFront(g_always_in_front.load(std::memory_order_relaxed) || !AnotherProgramIsInFront(!WindowInFront()));
  }
  FollowWindowInGamesClass();
  if (!check) return;
  const std::string note = TakeGamesClassNote();
  if (!note.empty()) Log(note);
}

void OnPresent(VkResult result) {
  PaceBackgroundFrame();
  if (result != VK_SUCCESS && result != VK_SUBOPTIMAL_KHR) return;
  NoteFramePace();
  FollowTheWindowInFront();
  if (g_first_frame.exchange(true)) return;
  const ULONGLONG elapsed = GetTickCount64() - g_started_ms.load();
  Log("first frame presented " + std::to_string(elapsed) + " ms after the Mac engine was started");
  EmitEvent(1, "first-frame", std::to_string(elapsed) + " ms");
  bool waits = false;
  float scale = 1.0f;
  float stretch = 1.0f;
  {
    std::lock_guard<std::mutex> lock(g_scale_mutex);
    g_scale_ready = true;
    waits = g_scale_waits;
    scale = g_scale_waiting;
    stretch = g_stretch_waiting;
    g_scale_waits = false;
  }
  if (waits) {
    try {
      std::thread([scale, stretch] { DrawAtScale(scale, stretch); }).detach();
    } catch (const std::system_error&) {
    }
  }
}

void DescribeCode(std::uintptr_t address, char* text, std::size_t size) {
  std::snprintf(text, size, "%s", platform::DescribeAddress(address).c_str());
}

void ReportHandledFault(void* pointers, const char* reason) { platform::ReportHandledException(pointers, reason); }

void Stage(const char* name, const std::string& detail) {
  Log(std::string("mac: ") + name + ": " + detail);
  EmitEvent(1, name, detail);
}

void Note(const std::string& line) { Log("mac: " + line); }

std::function<void()> g_at_end;

constexpr DWORD kLongestEndStepMs = 5000;

void RunAtEnd() {
  static std::atomic<bool> ran{false};
  if (!g_at_end || ran.exchange(true)) return;
  try {
    std::thread step([] { g_at_end(); });
    if (WaitForSingleObject(step.native_handle(), kLongestEndStepMs) == WAIT_OBJECT_0) {
      step.join();
    } else {
      Log("mac: the last step before ending took too long and was left behind");
      step.detach();
    }
  } catch (const std::system_error&) {
    g_at_end();
  }
}

std::atomic<bool> g_stopping{false};

void OnGuestExit() {
  if (g_stopping.load()) return;
  Log(std::string("mac: Roblox's Mac client ended its own process; ") +
      std::to_string(vulkan::PresentedFrameCount()) + " frame(s) were presented");
  EmitEvent(3, "ended", "the Mac client quit");
  FlushHostLog();
}

constexpr std::size_t kLongestLogLine = 64 * 1024;

class OutputReader {
 public:
  using LineSink = void (*)(void* context, std::string_view line);

  bool Start(LineSink sink, void* context) {
    if (!CreatePipe(&read_, &write_, nullptr, 1 << 20)) return false;
    previous_ = GetStdHandle(STD_OUTPUT_HANDLE);
    if (!SetStdHandle(STD_OUTPUT_HANDLE, write_)) {
      CloseHandle(read_);
      CloseHandle(write_);
      read_ = write_ = nullptr;
      return false;
    }
    sink_ = sink;
    context_ = context;
    thread_ = std::thread([this] { Run(); });
    return true;
  }

  void Stop() {
    if (write_ == nullptr) return;
    SetStdHandle(STD_OUTPUT_HANDLE, previous_);
    CloseHandle(write_);
    write_ = nullptr;
    stopping_.store(true);
    if (thread_.joinable()) {
      CancelSynchronousIo(thread_.native_handle());
      thread_.join();
    }
    CloseHandle(read_);
    read_ = nullptr;
  }

 private:
  void Emit(std::string_view line) {
    if (!line.empty() && line.back() == '\r') line.remove_suffix(1);
    if (!line.empty() && sink_ != nullptr) sink_(context_, line);
  }

  void Run() {
    std::string pending;
    char buffer[8192];
    DWORD read = 0;
    while (!stopping_.load() && ReadFile(read_, buffer, sizeof(buffer), &read, nullptr) && read != 0) {
      pending.append(buffer, read);
      std::size_t start = 0;
      for (;;) {
        const std::size_t end = pending.find('\n', start);
        if (end == std::string::npos) break;
        Emit(std::string_view(pending).substr(start, end - start));
        start = end + 1;
      }
      pending.erase(0, start);
      if (pending.size() > kLongestLogLine) {
        Emit(pending);
        pending.clear();
      }
    }
    Emit(pending);
  }

  HANDLE read_ = nullptr;
  HANDLE write_ = nullptr;
  HANDLE previous_ = nullptr;
  std::atomic<bool> stopping_{false};
  LineSink sink_ = nullptr;
  void* context_ = nullptr;
  std::thread thread_;
};

namespace mr = mocktail::runtime;

struct PresenceTap {
  mr::RobloxExperiencePresenceObserver next;
  std::function<void(bool in_game)> in_game_changed;
  float game_render_scale = 1.0f;
  float game_render_stretch = 1.0f;
};

void TryScaleOnSchedule(float scale, float stretch, const char* schedule) {
  char* rest = nullptr;
  const unsigned long after = std::strtoul(schedule, &rest, 10);
  const unsigned long lasting = rest != nullptr && *rest == ',' ? std::strtoul(rest + 1, nullptr, 10) : 0;
  std::thread([scale, stretch, after, lasting] {
    Sleep(after);
    ScaleGames(scale, stretch, true);
    if (lasting == 0) return;
    Sleep(lasting);
    ScaleGames(scale, stretch, false);
  }).detach();
}

void TryLinkOnSchedule(unsigned long after) {
  std::thread([after] {
    Sleep(after);
    mr::RobloxExperienceLaunchRequest request;
    request.place_id = 1818;
    const int answer = OfferMacJoin(request);
    Sleep(1500);
    Log("link join: the test link was answered with " + std::to_string(answer) + "; the Mac engine has taken " +
        std::to_string(mac::LinksDelivered()) + " link(s)");
  }).detach();
}

void TallyNetOnSchedule(unsigned long every_ms) {
  bionic::net::SetNetShapeTally(true);
  std::thread([every_ms] {
    std::uint64_t before[bionic::net::kNetTallies] = {};
    bionic::net::ReadNetTallies(before);
    std::uint64_t frames_before = vulkan::PresentedFrameCount();
    for (;;) {
      Sleep(every_ms);
      std::uint64_t now[bionic::net::kNetTallies] = {};
      bionic::net::ReadNetTallies(now);
      const std::uint64_t frames = vulkan::PresentedFrameCount();
      std::string line = "net: a second: " +
                         std::to_string((frames - frames_before) * 1000 / every_ms) + " frames";
      for (std::size_t i = 0; i < bionic::net::kNetTallies; ++i) {
        const std::uint64_t rate = (now[i] - before[i]) * 1000 / every_ms;
        if (rate != 0) line += std::string(", ") + bionic::net::NetTallyName(i) + " " + std::to_string(rate);
        before[i] = now[i];
      }
      frames_before = frames;
      Log(line);
      char shapes[4096];
      if (bionic::net::TakeNetShapes(14, shapes, sizeof(shapes)) != 0) {
        std::string_view rest(shapes);
        while (!rest.empty()) {
          const std::size_t end = rest.find('\n');
          const std::string_view one = rest.substr(0, end);
          if (!one.empty()) Log("net: in that time: " + std::string(one));
          if (end == std::string_view::npos) break;
          rest.remove_prefix(end + 1);
        }
      }
    }
  }).detach();
}

std::atomic<bool> g_in_game{false};

struct ThreadTimes {
  std::uint64_t kernel = 0;
  std::uint64_t user = 0;
};

std::uint64_t TicksOf(const FILETIME& time) {
  return (static_cast<std::uint64_t>(time.dwHighDateTime) << 32) | time.dwLowDateTime;
}

std::map<DWORD, ThreadTimes> ReadThreadTimes() {
  std::map<DWORD, ThreadTimes> times;
  const HANDLE snapshot = CreateToolhelp32Snapshot(TH32CS_SNAPTHREAD, 0);
  if (snapshot == INVALID_HANDLE_VALUE) return times;
  THREADENTRY32 entry{};
  entry.dwSize = sizeof(entry);
  const DWORD self = GetCurrentProcessId();
  for (BOOL more = Thread32First(snapshot, &entry); more; more = Thread32Next(snapshot, &entry)) {
    if (entry.th32OwnerProcessID != self) continue;
    const HANDLE thread = OpenThread(THREAD_QUERY_LIMITED_INFORMATION, FALSE, entry.th32ThreadID);
    if (thread == nullptr) continue;
    FILETIME created{};
    FILETIME exited{};
    FILETIME kernel{};
    FILETIME user{};
    if (GetThreadTimes(thread, &created, &exited, &kernel, &user)) {
      times[entry.th32ThreadID] = ThreadTimes{TicksOf(kernel), TicksOf(user)};
    }
    CloseHandle(thread);
  }
  CloseHandle(snapshot);
  return times;
}

std::string ThreadNameOf(DWORD id) {
  std::string name;
  const HANDLE thread = OpenThread(THREAD_QUERY_LIMITED_INFORMATION, FALSE, id);
  if (thread == nullptr) return name;
  PWSTR text = nullptr;
  if (SUCCEEDED(GetThreadDescription(thread, &text)) && text != nullptr) {
    constexpr std::size_t kLongestName = 28;
    for (const wchar_t* at = text; *at != 0 && name.size() < kLongestName; ++at) {
      name.push_back(*at >= 0x20 && *at < 0x7f ? static_cast<char>(*at) : '?');
    }
    LocalFree(text);
  }
  CloseHandle(thread);
  return name;
}

void ReportGameLoadOnSchedule() {
  try {
    std::thread([] {
      constexpr DWORD kSettleMs = 8000;
      constexpr ULONGLONG kSpanMs = 30000;
      constexpr std::size_t kThreadsNamed = 6;
      GraphicsShareMeter graphics;
      bool metered = false;
      std::uint64_t notes_said = 0;
      for (;;) {
        while (!g_in_game.load()) Sleep(1000);
        if (!metered) {
          graphics.Start();
          metered = true;
        }
        Sleep(kSettleMs);
        if (!g_in_game.load()) continue;
        const std::map<DWORD, ThreadTimes> before = ReadThreadTimes();
        const std::uint64_t frames_before = vulkan::PresentedFrameCount();
        vulkan::CallTimesReport();
        TakeFramePace();
        bionic::files::TakeMapsUse();
        bionic::MmStatisticsReport();
        graphics.TakeShares();
        const ULONGLONG started = GetTickCount64();
        bool whole = true;
        unsigned looks = 0;
        unsigned looks_in_front = 0;
        while (GetTickCount64() - started < kSpanMs) {
          Sleep(500);
          if (!g_in_game.load()) {
            whole = false;
            break;
          }
          ++looks;
          if (WindowInFront()) ++looks_in_front;
        }
        if (!whole) continue;
        const double span_ticks = static_cast<double>(GetTickCount64() - started) * 10000.0;
        const std::map<DWORD, ThreadTimes> after = ReadThreadTimes();
        const std::uint64_t frames = vulkan::PresentedFrameCount() - frames_before;
        struct Busy {
          DWORD id = 0;
          double all = 0.0;
          double kernel = 0.0;
        };
        std::vector<Busy> busy;
        double all = 0.0;
        double kernel = 0.0;
        for (const auto& [id, now] : after) {
          const auto was = before.find(id);
          const ThreadTimes from = was != before.end() ? was->second : ThreadTimes{};
          const double in_kernel = static_cast<double>(now.kernel - from.kernel);
          const double total = in_kernel + static_cast<double>(now.user - from.user);
          all += total;
          kernel += in_kernel;
          busy.push_back(Busy{id, total, in_kernel});
        }
        std::sort(busy.begin(), busy.end(), [](const Busy& a, const Busy& b) { return a.all > b.all; });
        const auto percent = [span_ticks](double ticks) {
          return std::to_string(static_cast<int>(ticks * 100.0 / span_ticks + 0.5)) + "%";
        };
        std::string line = "load: in a game, over " + std::to_string(kSpanMs / 1000) + " s: " +
                           std::to_string(frames * 1000 / kSpanMs) + " frames a second shown; the program used " +
                           percent(all) + " of one processor (" + percent(kernel) + " inside Windows) on " +
                           std::to_string(after.size()) + " threads; busiest:";
        for (std::size_t i = 0; i < busy.size() && i < kThreadsNamed; ++i) {
          const std::string name = ThreadNameOf(busy[i].id);
          line += std::string(i == 0 ? " " : ", ") + (name.empty() ? "thread " + std::to_string(busy[i].id) : name) +
                  " " + percent(busy[i].all) + " (" + percent(busy[i].kernel) + " inside Windows)";
        }
        Log(line);
        if (looks > 0) {
          const unsigned span_s = static_cast<unsigned>(kSpanMs / 1000);
          Log("load: window: in front for " + std::to_string((looks_in_front * span_s + looks / 2) / looks) + " of " +
              std::to_string(span_s) + " s");
        }
        const std::string card = GraphicsShareReport(AverageGraphicsShare(graphics.TakeShares()));
        if (!card.empty()) Log("load: " + card);
        const std::string calls = vulkan::CallTimesReport();
        if (!calls.empty()) Log("load: " + calls);
        const std::string pace = TakeFramePace();
        if (!pace.empty()) Log(pace);
        const bionic::files::MapsUse maps = bionic::files::TakeMapsUse();
        const std::string mapping = bionic::MmStatisticsReport();
        if (maps.built + maps.reused > 0 || !mapping.empty()) {
          Log("load: memory map: read " + std::to_string(maps.built + maps.reused) + " time(s) by Roblox's side, built anew " +
              std::to_string(maps.built) + " time(s) in " + std::to_string(maps.build_us / 1000) + " ms (the longest " +
              std::to_string(maps.longest_us / 1000) + " ms)" + (mapping.empty() ? std::string() : "; " + mapping));
        }
        const std::uint64_t notes = platform::DebuggerNotesOnOtherStacks();
        if (notes != notes_said) {
          notes_said = notes;
          Log("stacks: " + std::to_string(notes) + " note(s) meant for a debugger were raised so far while code ran on " +
              "a stack of Roblox's own, the first from " + platform::DescribeAddress(platform::FirstDebuggerNoteFrom()) +
              "; they were let through");
        }
      }
    }).detach();
  } catch (const std::system_error&) {
  }
}

void OnPresence(void* context, mr::RobloxExperiencePresencePhase phase,
                const mr::RobloxExperienceLaunchRequest* request) {
  auto* tap = static_cast<PresenceTap*>(context);
  EmitEvent(3, "join",
            phase == mr::RobloxExperiencePresencePhase::kJoining   ? "joining"
            : phase == mr::RobloxExperiencePresencePhase::kPlaying ? "in-game"
                                                                    : "left");
  const bool in_game = phase != mr::RobloxExperiencePresencePhase::kBrowsing;
  g_in_game.store(phase == mr::RobloxExperiencePresencePhase::kPlaying);
  ScaleGames(tap->game_render_scale, tap->game_render_stretch, in_game);
  if (tap->in_game_changed) tap->in_game_changed(in_game);
  if (tap->next.valid()) tap->next.notify(tap->next.context, phase, request);
}

void OnClientLine(void* context, std::string_view line) {
  const bool game_status = line.find("[BloxstrapRPC]") != std::string_view::npos;
  const std::string text = game_status ? std::string(line) : MacLineForLog(line);
  GuestLogSink(4, "Roblox", text.c_str());
  static_cast<MacPresence*>(context)->OnLine(line);
}

}

std::filesystem::path MacClientResources(const std::filesystem::path& app_dir) {
  return app_dir / kMacBundleName / L"Contents" / L"Resources";
}

bool MacModsMount(const MacClientRequest& request, bionic::vfs::Mount* mount) {
  std::error_code error;
  if (request.mods_dir.empty() || !std::filesystem::is_directory(request.mods_dir, error)) return false;
  mount->guest_prefix = std::string("/roblox/") + kMacBundleName + "/" + kMacResourcesInBundle;
  mount->host_path = MacClientResources(request.app_dir).generic_string();
  mount->read_only = true;
  mount->overlay_host_path = request.mods_dir.generic_string();
  mount->overlay_filter = &mods::IsReplaceable;
  return true;
}

MacClientLayout MacClientLayoutIn(const std::filesystem::path& shared_root, const std::filesystem::path& home) {
  MacClientLayout layout;
  layout.prefix = home.parent_path() / L"prefix";
  layout.system_files_cache = shared_root / L"system-files";
  layout.scratch = home.parent_path() / L"scratch";
  layout.web_data = home.parent_path() / L"webview";
  return layout;
}

std::string MacJoinLink(const mocktail::runtime::RobloxExperienceLaunchRequest& request) {
  if (request.place_id <= 0) return {};
  std::string link = "roblox://experiences/start?placeId=" + std::to_string(request.place_id);
  const auto number = [&link](const char* name, long long value) {
    if (value > 0) link += std::string("&") + name + "=" + std::to_string(value);
  };
  const auto text = [&link](const char* name, const std::string& value) {
    if (value.empty()) return;
    link += std::string("&") + name + "=";
    static const char kHex[] = "0123456789ABCDEF";
    for (const unsigned char c : value) {
      const bool plain = (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '-' ||
                         c == '.' || c == '_' || c == '~';
      if (plain) {
        link.push_back(static_cast<char>(c));
      } else {
        link.push_back('%');
        link.push_back(kHex[c >> 4]);
        link.push_back(kHex[c & 15]);
      }
    }
  };
  number("userId", request.user_id);
  number("conversationId", request.conversation_id);
  number("referredByPlayerId", request.referred_by_player_id);
  text("gameInstanceId", request.game_instance_id);
  text("reservedServerAccessCode", request.reserved_server_access_code);
  text("callId", request.call_id);
  text("referralPage", request.referral_page);
  text("accessCode", request.access_code);
  text("linkCode", request.link_code);
  text("launchData", request.launch_data);
  text("eventId", request.event_id);
  text("gameJoinContext", request.game_join_context);
  text("joinAttemptId", request.join_attempt_id);
  text("joinAttemptOrigin", request.join_attempt_origin);
  text("isoContext", request.iso_context);
  return link;
}

int OfferMacJoin(const mocktail::runtime::RobloxExperienceLaunchRequest& request) {
  if (g_first_frame.load() && !mac::LinksAreTaken()) {
    Log("link join: this Mac engine takes no link while Roblox runs; the link was not passed on");
    return ELIXIR_LAUNCH_UNAVAILABLE;
  }
  std::string link = MacJoinLink(request);
  if (link.empty()) return ELIXIR_LAUNCH_INVALID;
  if (!mac::OfferLink(std::move(link))) return ELIXIR_LAUNCH_BUSY;
  mac::WakeEventLoop();
  Log("link join: place " + std::to_string(request.place_id) + " is handed to the Mac client while it runs");
  EmitEvent(3, "join", "queued");
  return ELIXIR_LAUNCH_ACCEPTED;
}

std::filesystem::path MacClientFlagsFile(const std::filesystem::path& app_dir) {
  return app_dir / kMacBundleName / L"Contents" / L"MacOS" / L"ClientSettings" / L"ClientAppSettings.json";
}

bool WriteMacClientFlags(const std::filesystem::path& app_dir, const fflags::FlagSet& flags, std::string* error) {
  const std::filesystem::path file = MacClientFlagsFile(app_dir);
  std::error_code code;
  if (flags.flags().empty()) {
    std::filesystem::remove(file, code);
    std::filesystem::remove(file.parent_path(), code);
    return true;
  }
  std::filesystem::create_directories(file.parent_path(), code);
  if (code) {
    if (error != nullptr) *error = "cannot make " + NativeUtf8(file.parent_path()) + ": " + code.message();
    return false;
  }
  return fflags::SaveFlagsFile(file, flags, error);
}

std::string CheckMacClientRequest(const MacClientRequest& request) {
  std::error_code error;
  if (request.engine.empty() || !std::filesystem::is_regular_file(request.engine, error)) {
    return "the Mac engine is not installed (" + NativeUtf8(request.engine) + ")";
  }
  if (request.app_dir.empty() ||
      !std::filesystem::is_directory(request.app_dir / kMacBundleName / L"Contents" / L"MacOS", error)) {
    return "Roblox's Mac client is not installed (" + NativeUtf8(request.app_dir / kMacBundleName) + ")";
  }
  if (request.shared_root.empty() || request.home.empty()) return "no folder was named for the Mac client's files";
  return {};
}

int RunMacClient(const MacClientRequest& request, std::string* error) {
  const std::string problem = CheckMacClientRequest(request);
  if (!problem.empty()) {
    if (error != nullptr) *error = problem;
    return mac::kEngineExitMissing;
  }
  const MacClientLayout layout = MacClientLayoutIn(request.shared_root, request.home);
  std::error_code ignored;
  std::filesystem::remove_all(layout.scratch / L"tmp", ignored);
  for (const std::filesystem::path& folder :
       {layout.prefix, layout.system_files_cache, layout.scratch, request.home}) {
    std::filesystem::create_directories(folder, ignored);
  }

  mac::EngineHost host;
  host.engine = request.engine;
  host.guest_runtime = request.guest_runtime;
  host.scratch = layout.scratch;
  host.web_data = layout.web_data;
  host.park_windows = request.park_windows;
  host.mounts = {
      {"/roblox", request.app_dir.generic_string(), true},
      {"/prefix", layout.prefix.generic_string(), false},
      {"/home", request.home.generic_string(), false},
      {"/system-files", layout.system_files_cache.generic_string(), false},
  };
  host.environment = {
      {"HOME", "/home"},
      {"ROSEMARY_PREFIX", "/prefix"},
      {"ROSEMARY_PREFIX_SETUP", "fail"},
      {"ROSEMARY_ROOTFS_CACHE", "/system-files"},
      {"ROSEMARY_SERVER", "off"},
      {"ROSEMARY_DECORATIONS", "server"},
      {"ROSEMARY_MENU", "none"},
      {"ROSEMARY_COMMAND_KEY", "super+ctrl:edit"},
      {"ROSEMARY_STDOUT_BY_LINE", "1"},
      {"XDG_CACHE_HOME", "/home/.cache"},
      {"XDG_DATA_HOME", "/home/.local/share"},
  };
  if (request.shader_origins) host.environment.emplace_back("ROSEMARY_SHADER_ORIGIN", "1");
  if (request.told_refresh_hz > 0) {
    host.environment.emplace_back("ROSEMARY_SCREEN_REFRESH_RATE", std::to_string(request.told_refresh_hz));
  }
  bionic::vfs::Mount resources;
  if (MacModsMount(request, &resources)) {
    host.mounts.push_back(std::move(resources));
    Log("mods: files in " + NativeUtf8(request.mods_dir) +
        " replace Roblox's textures, sounds, fonts and sky images of the same path");
  }
  host.arguments = {"run", "--native", std::string("/roblox/") + kMacBundleName};
  host.arguments.insert(host.arguments.end(), request.client_arguments.begin(), request.client_arguments.end());
  host.log_sink = &GuestLogSink;
  host.log_flush = &FlushHostLog;
  host.describe_code = &DescribeCode;
  host.report_fault = &ReportHandledFault;
  host.stage = &Stage;
  host.note = &Note;

  bionic::files::KeepProcMaps(true);
  Log("mac: Roblox's Mac client in " + NativeUtf8(request.app_dir) + ", engine " + NativeUtf8(request.engine) +
      ", home " + NativeUtf8(request.home));
  PresenceTap tap;
  tap.next = request.presence;
  tap.in_game_changed = request.in_game_changed;
  tap.game_render_scale = request.game_render_scale;
  tap.game_render_stretch = request.game_render_stretch;
  if (const char* schedule = std::getenv("ELIXIR_MAC_TEST_SCALE_AFTER_MS"); schedule != nullptr && schedule[0] != 0) {
    TryScaleOnSchedule(request.game_render_scale, request.game_render_stretch, schedule);
  }
  if (const char* every = std::getenv("ELIXIR_NET_TALLY_MS"); every != nullptr && every[0] != 0) {
    TallyNetOnSchedule(std::max(250ul, std::strtoul(every, nullptr, 10)));
  }
  if (const char* after = std::getenv("ELIXIR_MAC_TEST_LINK_AFTER_MS"); after != nullptr && after[0] != 0) {
    TryLinkOnSchedule(std::strtoul(after, nullptr, 10));
  }
  if (const char* everywhere = std::getenv("ELIXIR_MAC_TEST_LOAD_REPORT"); everywhere != nullptr && everywhere[0] == '1') {
    g_in_game.store(true);
  }
  ReportGameLoadOnSchedule();
  MacPresence presence(mr::RobloxExperiencePresenceObserver{&tap, &OnPresence}, request.user.get());
  OutputReader reader;
  if (!reader.Start(&OnClientLine, &presence)) {
    Log("mac: the client's own log lines are not read (Windows error " + std::to_string(GetLastError()) +
        "), so Activity and Discord will not see what is played");
  }
  {
    const std::string output = mac::AudioEndpointName(request.audio_output);
    const std::string input = mac::AudioEndpointName(request.audio_input);
    const bool microphone = request.audio_input != "disabled";
    mac::SetPreferredAudioDevices(output, input, microphone);
    Log("mac: sound: output " + (output.empty() ? std::string("Windows' default") : output) + ", microphone " +
        (!microphone ? std::string("off") : input.empty() ? std::string("Windows' default") : input));
  }
  if (request.background.Any()) {
    Log(DescribeBackgroundOptions(request.background));
    StartBackgroundWatch(request.background, &mac::SetProcessAudioMuted);
  }
  wchar_t held_in_front[4] = {};
  g_always_in_front.store(GetEnvironmentVariableW(L"ELIXIR_TEST_WINDOW_IN_FRONT", held_in_front, 4) == 1 &&
                          held_in_front[0] == L'1');
  g_started_ms.store(GetTickCount64());
  vulkan::SetPresentHook(&OnPresent);
  g_at_end = request.at_end;
  bionic::core::AddEndingHook(&RunAtEnd);
  bionic::core::AddEndingHook(&OnGuestExit);
  const int result = mac::RunEngineOnItsOwnThread(host, error);
  RunAtEnd();
  vulkan::SetPresentHook(nullptr);
  SetWindowInFront(false);
  if (request.background.Any()) StopBackgroundWatch();
  reader.Stop();
  return result;
}

void StopMacClient() noexcept {
  if (g_stopping.exchange(true)) return;
  try {
    const std::string frames = std::to_string(vulkan::PresentedFrameCount()) + " frame(s) were presented";
    Log("mac: stop requested: Roblox's Mac client is ended without its own question; " + frames);
    RunAtEnd();
    EmitEvent(3, "stopped", "stop requested; " + frames);
    FlushHostLog();
  } catch (...) {
  }
  TerminateProcess(GetCurrentProcess(), 0);
}

void StopMacClientAfter(std::uint64_t milliseconds) {
  try {
    std::thread([milliseconds] {
      Sleep(static_cast<DWORD>(std::min<std::uint64_t>(milliseconds, 24ull * 60 * 60 * 1000)));
      StopMacClient();
    }).detach();
  } catch (const std::system_error&) {
  }
}

}
