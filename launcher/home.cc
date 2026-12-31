#include "ui/app.h"
#include "graphics/renderer_choice.h"
#include "graphics/bundled_drivers.h"
#include "core/mods.h"
#include "core/util.h"

namespace elixir::launcher::ui {

namespace {
bool MergePreferences(Json& current, const Json& patch) {
  if (!patch.is_object() || !current.is_object()) return false;
  for (const auto& [key, value] : patch.members()) {
    const auto* field = current.Find(key);
    if (!field || field->type() != value.type()) return false;
    Json next = *field;
    if (value.is_object() && !MergePreferences(next, value)) return false;
    current.Set(key, value.is_object() ? next : value);
  }
  return true;
}
}

void App::PlayDesktopProfile(std::string join) {
  if (switching_ || opening_window_ || runtime_.stopping || overlay_.open || play_after_roblox_install_) {
    ShowToast(L"Finish the current action before opening Roblox.");
    return;
  }
  RefreshInstanceAccounts();
  const auto primary = SignedInAccountId(paths_.data_root);
  if (desktop_profile_.empty()) desktop_profile_ = InitialDesktopProfile(instance_accounts_, primary);
  std::vector<DesktopWindow> windows;
  if (runtime_.running) windows.push_back({1, runtime_.pid, primary});
  for (const auto& extra : extra_windows_) {
    if (WaitForSingleObject(extra.process, 0) != WAIT_TIMEOUT) continue;
    windows.push_back({extra.number, extra.pid, SignedInAccountId(InstancePaths(paths_, extra.number).data_root)});
  }
  const bool busy = PrimaryInUse();
  const auto route = ResolveDesktopPlay(desktop_profile_, primary, busy, instance_accounts_, windows);
  std::optional<PendingJoin> request;
  if (!join.empty()) request = PendingJoin{std::move(join), GetTickCount64()};
  switch (route.kind) {
    case DesktopRoute::Kind::kPrimary:
      if (request) {
        OnLinkRequest(std::move(request->request));
      } else if (!UpdateBeforePlaying()) {
        Play();
      }
      break;
    case DesktopRoute::Kind::kWindow:
      UseDesktopWindow(windows[route.index], std::move(request));
      break;
    case DesktopRoute::Kind::kSaved:
      StartAccount(static_cast<int>(route.index), busy ? AccountTarget::kNewInstance : AccountTarget::kPlay,
                   std::move(request));
      break;
    case DesktopRoute::Kind::kUnavailable:
      desktop_profiles_requested_ = true;
      BringToFront();
      ShowToast(L"Select an available profile to play.");
      break;
  }
}

void App::UseDesktopWindow(DesktopWindow target, std::optional<PendingJoin> join, bool confirmed) {
  if (switching_ || opening_window_ || runtime_.stopping ||
      (join && GetTickCount64() - join->received > kPendingJoinMaxAgeMs)) {
    ShowToast(L"Choose the game again.");
    return;
  }
  auto* extra = target.number > 1 ? FindExtra(target.pid) : nullptr;
  const bool alive = target.number == 1 ?
      runtime_.running && runtime_.pid == target.pid && WaitForSingleObject(runtime_.process, 0) == WAIT_TIMEOUT :
      extra && extra->number == target.number && extra->window_shown && extra->connected &&
      extra->ipc_pipe && !extra->join && WaitForSingleObject(extra->process, 0) == WAIT_TIMEOUT;
  if (!alive) {
    ShowToast(L"That Roblox window is unavailable. Try again in a moment.");
    return;
  }
  const auto root = extra ? InstancePaths(paths_, target.number).data_root : paths_.data_root;
  if (target.account != SignedInAccountId(root)) {
    ShowToast(L"The account in that window changed. Select a profile again.");
    return;
  }
  if (!join) {
    struct Search {
      DWORD pid;
      HWND window = nullptr;
    } search{target.pid};
    EnumWindows([](HWND hwnd, LPARAM value) -> BOOL {
      auto& match = *reinterpret_cast<Search*>(value);
      DWORD pid = 0;
      GetWindowThreadProcessId(hwnd, &pid);
      if (pid != match.pid || !IsWindowVisible(hwnd) || GetWindow(hwnd, GW_OWNER)) return TRUE;
      match.window = hwnd;
      return FALSE;
    }, reinterpret_cast<LPARAM>(&search));
    const HWND window = search.window;
    if (!window) {
      ShowToast(L"Roblox is starting.");
      return;
    }
    if (IsIconic(window)) ShowWindowAsync(window, SW_RESTORE);
    if (!SetForegroundWindow(window)) FlashWindow(window, TRUE);
    return;
  }
  if (!confirmed && (extra ? extra->in_game : runtime_.in_game)) {
    desktop_leave_window_ = target;
    desktop_join_ = std::move(join);
    Overlay prompt;
    prompt.id = L"desktop.leave";
    prompt.title = L"Leave this experience?";
    prompt.body = L"Roblox " + std::to_wstring(target.number) + L" will leave its current game and join the one you chose.";
    prompt.actions = {{L"desktop.confirm", L"Join", ButtonStyle::kPlay}, {L"overlay.close", L"Stay"}};
    ShowOverlay(std::move(prompt));
    return;
  }
  if (extra) {
    extra->join = std::move(join);
    SendExtraJoin(*extra);
  } else {
    DropPendingJoin();
    pending_join_ = std::move(join);
    SendPendingJoin();
  }
}

std::string App::HomeAction(std::string_view request) {
  std::string error;
  const auto data = Json::Parse(request, &error);
  if (!data || !data->is_object()) return R"({"error":"Invalid launcher request"})";
  const std::string action = data->GetString("action");
  if (action == "play" || action == "replay" || action == "play-place" ||
      action == "add-account")
    RefreshMotionSetting();
  if (action == "flags-read" || action == "flags-save") return DesktopFlags(*data);
  if (action == "global-read" || action == "global-save") return DesktopGlobal(*data);
  if (action == "about-read" || action == "about-report") return DesktopAbout(*data);
  if (action.rfind("install-", 0) == 0) return DesktopInstall(*data);
  if (action.rfind("shortcuts-", 0) == 0) return DesktopShortcuts(*data);
  if (action.rfind("dev-", 0) == 0) return DesktopDeveloper(*data);
  const auto account_selection_busy = [this] {
    return overlay_.open || account_picker_.open() || AccountMenuOpen() || opening_window_ ||
           switching_ || preparing_assets_ || putting_assets_back_ || runtime_.stopping ||
           launch_progress_.open() || !desktop_progress_.empty();
  };
  const auto add_profiles = [this](Json& response, bool list) {
    Json rows = Json::MakeArray();
    Json active;
    int open = 0;
    for (const auto& row : instance_accounts_) {
      const auto use = QueryAccountUse(row.account.id);
      if (!list && use == AccountUse::kNotOpen) continue;
      Json profile = Json::MakeObject();
      profile.Set("id", WideToUtf8(row.account.id));
      profile.Set("username", WideToUtf8(row.account.username));
      profile.Set("displayName", WideToUtf8(row.account.display_name));
      profile.Set("status", use == AccountUse::kInGame ? "in-game" : use == AccountUse::kOpen ? "open" : "saved");
      if (use != AccountUse::kNotOpen && ++open == 1) active = profile;
      if (list) rows.Push(std::move(profile));
    }
    response.Set("activeProfile", open == 1 ? std::move(active) : Json());
    if (list) response.Set("accounts", std::move(rows));
  };
  if (action == "select-profile") {
    const auto text = data->GetString("id");
    if (!DesktopProfileId(text)) return R"({"error":"Choose a Roblox account."})";
    const auto id = Utf8ToWide(text);
    if (account_selection_busy() || play_after_roblox_install_ || pending_join_ || update_.play_when_checked)
      return R"({"error":"Finish the current launch before switching profiles."})";
    RefreshInstanceAccounts();
    if (std::none_of(instance_accounts_.begin(), instance_accounts_.end(),
                     [&](const AccountRow& row) { return row.account.id == id; }))
      return R"({"error":"That profile is unavailable. Refresh the list and try again."})";
    if (!AtomicWriteFile(JoinPath(paths_.data_root, kDesktopProfileFile), text, AtomicWriteBackup::kNone, nullptr))
      return R"({"error":"Could not save the selected profile. Check the Elixir data folder and try again."})";
    desktop_profile_ = id;
    desktop_profiles_requested_ = false;
    return "{}";
  }
  if (action == "accounts") {
    if (!account_selection_busy()) RefreshInstanceAccounts();
    Json result = Json::MakeObject();
    add_profiles(result, true);
    if (!instance_accounts_.empty()) {
      const auto current = SignedInAccountId(paths_.data_root);
      if (desktop_profile_.empty()) desktop_profile_ = InitialDesktopProfile(instance_accounts_, current);
      if (!current.empty() && std::any_of(instance_accounts_.begin(), instance_accounts_.end(),
          [&](const AccountRow& row) { return row.account.id == current; })) {
        result.Set("signedInId", WideToUtf8(current));
      }
    }
    result.Set("profileChoice", WideToUtf8(desktop_profile_));
    return result.Dump(-1);
  }
  if (action == "devices") {
    const auto devices = [](const std::vector<AudioDevice>& list) {
      Json items = Json::MakeArray();
      for (const auto& device : list) {
        Json item = Json::MakeObject();
        item.Set("id", WideToUtf8(device.id));
        item.Set("name", WideToUtf8(device.name));
        items.Push(std::move(item));
      }
      return items;
    };
    Json output = Json::MakeObject();
    output.Set("outputs", devices(audio_devices_));
    output.Set("inputs", devices(audio_input_devices_));
    return output.Dump(-1);
  }
  if (action == "add-account") {
    if (!RobloxReady() || config_.installed.package != kRobloxPackage || !PathIsFile(paths_.runtime_exe))
      return R"({"error":"Install Roblox before adding an account."})";
    if (account_selection_busy() || pending_join_ || play_after_roblox_install_ ||
        (runtime_.running && !runtime_.window_shown) || PackageWorkRunning() || RobloxUpdateRunning() ||
        cache_.clearing || update_.play_when_checked || update_.stage == UpdateFlow::Stage::kDownloading ||
        update_.stage == UpdateFlow::Stage::kInstalling)
      return R"({"error":"Finish the current action before adding an account."})";
    const auto target = PrimaryInUse() ? AccountTarget::kNewInstance : AccountTarget::kPlay;
    StartAccount(static_cast<int>(instance_accounts_.size()), target);
  } else if (action == "launch-cancel") {
    if (desktop_can_cancel_ && runtime_.running && !runtime_.window_shown) {
      CloseLaunchProgress();
      StopRuntime();
    }
  } else if (action == "prompt") {
    const auto index = data->GetInt("index", -1);
    if (!overlay_.open || desktop_prompt_ != data->GetInt("serial", -1) || index < 0 ||
        static_cast<std::size_t>(index) >= overlay_.actions.size())
      return R"({"error":"This prompt has already changed."})";
    const auto id = overlay_.actions[static_cast<std::size_t>(index)].id;
    if (id == L"desktop.confirm" && desktop_leave_window_ && desktop_join_) {
      auto target = *desktop_leave_window_;
      auto join = std::move(desktop_join_);
      CloseOverlay();
      UseDesktopWindow(std::move(target), std::move(join), true);
    } else {
      OnOverlayAction(id);
    }
  } else if (action == "attach") {
    if (const auto window = reinterpret_cast<HWND>(data->GetInt("hwnd", 0))) {
      if (!OwnsDesktopWindow(window)) return R"({"error":"The launcher window is no longer available."})";
      if (window != home_window_) {
        home_window_ = window;
        hidden_for_game_ = false;
        SyncLauncherVisibility();
      }
    }
    if (!activity_.loaded && !activity_.loading) RefreshActivity();
  } else if (action == "activity") {
    if (!activity_.loading) RefreshActivity();
  } else if (action == "replay") {
    if (account_selection_busy() || pending_join_ || update_.play_when_checked || (runtime_.running && !runtime_.window_shown))
      return R"({"error":"Wait for the current launch to finish."})";
    const auto place = data->GetString("place");
    const auto& games = activity_.games;
    const auto found = std::find_if(games.begin(), games.end(), [&](const ActivityGame& game) {
      return std::to_string(game.place_id) == place;
    });
    if (found == games.end()) return R"({"error":"This game is no longer in your activity."})";
    if (!RobloxReady()) return R"({"error":"Install Roblox for Android before playing."})";
    const bool same = data->GetBool("sameServer", false);
    if (same && !IsActivityServerId(found->job_id)) return R"({"error":"This server is no longer available."})";
    JoinActivityGame(static_cast<std::size_t>(found - games.begin()), same);
  } else if (action == "save") {
    const Json* patch = data->Find("patch");
    if (patch == nullptr || !patch->is_object()) return R"({"error":"Missing preferences"})";
    Json merged = ConfigToJson(config_);
    for (const auto& [key, value] : patch->members()) {
      if (key == "audio" || key == "mods" || key == "graphics" || key == "windows" || key == "integrations" ||
          key == "updates" || key == "performance") {
        Json field = *merged.Find(key);
        if (!MergePreferences(field, value)) return R"({"error":"Invalid preference"})";
        merged.Set(key, std::move(field));
      } else if (key == "roblox") {
        Json roblox = *merged.Find("roblox");
        roblox.Set("auto_update", value.GetBool("auto_update", config_.roblox.auto_update));
        merged.Set(key, std::move(roblox));
      } else {
        return R"({"error":"Unknown preference"})";
      }
    }
    std::vector<std::string> warnings;
    auto next = ConfigFromJson(merged, &warnings);
    if (!warnings.empty()) return R"({"error":"Check the selected settings."})";
    std::wstring reason;
    if (!store_.Save(next, &reason)) return "{\"error\":" + JsonQuote(WideToUtf8(reason)) + "}";
    config_ = std::move(next);
    save_error_.clear();
    Invalidate();
  } else if (action == "play" || action == "update" || action == "play-place") {
    const bool play = action != "update";
    const bool from_place = action == "play-place";
    if (play && (account_selection_busy() || pending_join_ || update_.play_when_checked ||
                 (runtime_.running && !runtime_.window_shown && !from_place)))
      return R"({"error":"Wait for the current launch or account selection to finish."})";
    LinkRequest link;
    if (from_place) {
      const auto place = data->GetString("place");
      if (place.empty() || place.size() > 19 || place[0] == '0' ||
          place.find_first_not_of("0123456789") != std::string::npos)
        return R"({"error":"Choose a valid Roblox place."})";
      link = ParseLink(L"roblox://experiences/start?placeId=" + Utf8ToWide(place));
      if (link.kind != LinkRequestKind::kJoin || std::to_string(link.place_id) != place)
        return R"({"error":"Choose a valid Roblox place."})";
    }
    if (!play || !RobloxReady()) {
      if (RobloxUpdateRunning() || PackageWorkRunning() || cache_.clearing) {
        return R"({"error":"Wait for the current installation to finish."})";
      }
      if (!RobloxUpdatePossible()) return R"({"error":"The Android installer is missing."})";
      play_after_roblox_install_ = play;
      install_join_.reset();
      if (from_place) install_join_ = PendingJoin{std::move(link.join), GetTickCount64()};
      StartRobloxUpdate(false);
    } else if (!PathIsFile(paths_.runtime_exe)) {
      Play();
    } else if (!runtime_.running && (PackageWorkRunning() || RobloxUpdateRunning() || cache_.clearing ||
               update_.stage == UpdateFlow::Stage::kDownloading || update_.stage == UpdateFlow::Stage::kInstalling)) {
      return R"({"error":"Wait for the current launch or installation to finish."})";
    } else {
      PlayDesktopProfile(std::move(link.join));
    }
  } else if (action == "history-remove") {
    const auto place = data->GetString("place");
    const auto& games = activity_.games;
    const auto found = std::find_if(games.begin(), games.end(), [&](const ActivityGame& game) {
      return std::to_string(game.place_id) == place;
    });
    if (found == games.end()) return R"({"error":"This game is no longer in your activity."})";
    RemoveActivityRow(static_cast<std::size_t>(found - games.begin()));
  } else if (action == "history-clear") {
    ClearActivityHistory();
  } else if (action == "font-pick") {
    ChooseCustomFont();
  } else if (action == "font-remove") {
    RemoveCustomFontMod();
  } else if (action == "mods") {
    const auto path = ModsDirectory(paths_);
    std::wstring reason;
    if (!EnsureDirectory(path, &reason)) return "{\"error\":" + JsonQuote(WideToUtf8(reason)) + "}";
    OpenPath(path);
  }
  Json result = Json::MakeObject();
  if (action == "state" || action == "attach") add_profiles(result, false);
  if (desktop_profiles_requested_ && !overlay_.open && (action == "state" || action == "attach" ||
      action == "play" || action == "play-place" || action == "replay")) {
    result.Set("profilesRequested", true);
    desktop_profiles_requested_ = false;
  }
  if (!desktop_page_.empty() && !overlay_.open && (action == "state" || action == "attach")) {
    result.Set("page", desktop_page_);
    desktop_page_.clear();
  }
  if (options_.home && overlay_.open) {
    Json prompt = Json::MakeObject();
    prompt.Set("serial", desktop_prompt_);
    prompt.Set("title", WideToUtf8(overlay_.title));
    prompt.Set("body", WideToUtf8(overlay_.body));
    prompt.Set("detail", WideToUtf8(overlay_.detail));
    Json actions = Json::MakeArray();
    for (std::size_t index = 0; index < overlay_.actions.size(); ++index) {
      const auto& button = overlay_.actions[index];
      Json item = Json::MakeObject();
      item.Set("label", WideToUtf8(button.label));
      item.Set("cancel", button.id == L"overlay.close");
      if (button.id == L"overlay.install") item.Set("page", "Installation");
      if (button.id == L"overlay.crashes") item.Set("page", "About");
      actions.Push(std::move(item));
    }
    prompt.Set("actions", std::move(actions));
    result.Set("prompt", std::move(prompt));
  }
  result.Set("config", ConfigToJson(config_));
  result.Set("running", HasPlayWindows());
  if (runtime_.running && !runtime_.stopping) {
    const auto& applied = runtime_.discord_settings;
    const auto& saved = config_.integrations;
    const bool details_changed = applied.discord_show_game != saved.discord_show_game ||
        (saved.discord_show_game && (applied.discord_join_button != saved.discord_join_button ||
         applied.discord_allow_game_presence != saved.discord_allow_game_presence));
    result.Set("discordStatus", runtime_.discord_status);
    result.Set("discordRestartRequired", applied.discord_rich_presence != saved.discord_rich_presence ||
               (saved.discord_rich_presence && details_changed));
  } else {
    result.Set("discordStatus", runtime_.running ? "stopping" : "closed");
  }
  result.Set("busy", RobloxUpdateRunning() || PackageWorkRunning() || preparing_assets_ || switching_ || opening_window_ ||
                     !desktop_progress_.empty() || update_.stage == UpdateFlow::Stage::kDownloading ||
                     update_.stage == UpdateFlow::Stage::kInstalling);
  result.Set("canCancelLaunch", desktop_can_cancel_);
  result.Set("status", WideToUtf8(!desktop_progress_.empty() ? desktop_progress_ : RobloxUpdateRunning() ? RobloxUpdateStatus()
      : roblox_update_.stage == RobloxUpdateFlow::Stage::kFailed ? roblox_update_.error : toast_));
  if (!save_error_.empty()) result.Set("error", WideToUtf8(save_error_));
  if (!mods_.message.empty()) result.Set("fontMessage", WideToUtf8(mods_.message));
  Json cards = Json::MakeArray();
  for (const auto& gpu : graphics_cards_) {
    Json card = Json::MakeObject();
    card.Set("id", gpu.id);
    card.Set("name", WideToUtf8(gpu.name));
    cards.Push(std::move(card));
  }
  result.Set("cards", std::move(cards));
#if defined(ELIXIR_CLIENT_RENDERERS)
  result.Set("angleAvailable", true);
  result.Set("dozenAvailable", true);
#else
  result.Set("angleAvailable", graphics::HasProvider(graphics::Provider::Angle) || _wgetenv(L"ELIXIR_ANGLE_DIR") != nullptr);
  result.Set("dozenAvailable", graphics::HasProvider(graphics::Provider::Dozen));
#endif
  if (graphics::DevelopmentRenderers()) {
    result.Set("developmentRenderers", true);
    result.Set("glesAvailable", _wgetenv(L"ELIXIR_GLES_DIR") != nullptr);
  }
  if (activity_.loaded) {
    const auto now = UnixNow();
    if (!activity_.games.empty()) {
      const auto user_id = activity_.games.front().user_id;
      if (user_id > 0) result.Set("lastProfileId", std::to_string(user_id));
      if (const auto* account = ActivityAccount(user_id))
        result.Set("lastProfile", WideToUtf8(SavedAccountName(*account)));
    }
    Json recent = Json::MakeArray();
    for (const auto& game : activity_.games) {
      Json entry = Json::MakeObject();
      entry.Set("place", std::to_string(game.place_id));
      entry.Set("universe", std::to_string(game.universe_id));
      if (!game.icon_file.empty()) entry.Set("icon", std::to_string(game.universe_id));
      entry.Set("title", game.name.empty() ? "Place " + std::to_string(game.place_id) : WideToUtf8(game.name));
      entry.Set("creator", WideToUtf8(game.creator));
      entry.Set("day", WideToUtf8(ActivityDay(game.last_played, now)));
      entry.Set("duration", WideToUtf8(ActivityDuration(game.seconds)));
      entry.Set("seconds", static_cast<std::int64_t>(game.seconds));
      entry.Set("playing", game.playing);
      entry.Set("rejoin", IsActivityServerId(game.job_id));
      recent.Push(std::move(entry));
    }
    result.Set("activity", std::move(recent));
  }
  result.Set("progress", RobloxUpdateRunning() ? roblox_update_.percent : -1);
  return result.Dump(-1);
}

}
