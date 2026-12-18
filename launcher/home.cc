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

void App::ChooseDesktopWindow(std::string join) {
  RefreshInstanceAccounts();
  desktop_targets_.clear();
  desktop_join_.reset();
  const bool playing = !join.empty();
  if (playing) desktop_join_ = PendingJoin{std::move(join), GetTickCount64()};
  Overlay picker;
  picker.id = L"desktop.targets";
  picker.title = L"Choose an account";
  if (!runtime_.running && PrimaryInUse() && extra_windows_.empty()) {
    picker.body = L"Roblox is running separately. Choose another account to open a new window.";
  } else if (runtime_.running || !extra_windows_.empty()) {
    picker.body = playing ? L"Join in an open window or start another one." : L"Open Roblox in another window.";
  }
  const auto add = [&](DesktopTarget target, std::wstring label) {
    desktop_targets_.push_back(std::move(target));
    picker.actions.push_back({L"desktop.select", std::move(label)});
  };
  const auto open = [&](int number, DWORD pid, const std::wstring& root) {
    const auto id = SignedInAccountId(root);
    std::wstring label = L"Roblox " + std::to_wstring(number);
    for (const auto& row : instance_accounts_) {
      if (row.account.id == id) label += L" · " + SavedAccountLabel(row.account);
    }
    add({number, pid, id}, std::move(label));
  };
  if (playing) {
    if (runtime_.running) open(1, runtime_.pid, paths_.data_root);
    for (const auto& extra : extra_windows_) {
      if (extra.window_shown && extra.connected && extra.ipc_pipe && !extra.join &&
          WaitForSingleObject(extra.process, 0) == WAIT_TIMEOUT)
        open(extra.number, extra.pid, InstancePaths(paths_, extra.number).data_root);
    }
  }
  for (const auto& row : instance_accounts_) {
    if (row.use != AccountUse::kNotOpen) continue;
    add({0, 0, row.account.id}, SavedAccountLabel(row.account));
  }
  add({}, L"Add account");
  picker.actions.push_back({L"overlay.close", L"Cancel"});
  ShowOverlay(std::move(picker));
}

void App::SelectDesktopWindow(std::size_t index) {
  if (index >= desktop_targets_.size()) return;
  const auto target = desktop_targets_[index];
  const bool confirmed = overlay_.id == L"desktop.leave";
  auto join = std::move(desktop_join_);
  CloseOverlay();
  if (switching_ || opening_window_ || runtime_.stopping ||
      (join && GetTickCount64() - join->received > kPendingJoinMaxAgeMs)) {
    ShowToast(L"Choose the game and account again.");
    return;
  }
  if (target.number > 0) {
    auto* extra = target.number > 1 ? FindExtra(target.pid) : nullptr;
    const bool alive = target.number == 1 ? runtime_.running && runtime_.pid == target.pid :
        extra && extra->number == target.number && extra->connected && extra->ipc_pipe && !extra->join &&
        WaitForSingleObject(extra->process, 0) == WAIT_TIMEOUT;
    if (!join || !alive) {
      ShowToast(L"That window is no longer available. Choose another window.");
      return;
    }
    const auto root = extra ? InstancePaths(paths_, target.number).data_root : paths_.data_root;
    if (!target.account.empty() && target.account != SignedInAccountId(root)) {
      ShowToast(L"The account in that window changed. Choose it again.");
      return;
    }
    if (!extra) {
      OnLinkRequest(std::move(join->request));
      return;
    }
    if (extra->in_game && !confirmed) {
      desktop_targets_ = {target};
      desktop_join_ = std::move(join);
      Overlay prompt;
      prompt.id = L"desktop.leave";
      prompt.title = L"Leave this experience?";
      prompt.body = L"Roblox " + std::to_wstring(extra->number) + L" will leave its current game and join the one you chose.";
      prompt.actions = {{L"desktop.select", L"Join", ButtonStyle::kPlay}, {L"overlay.close", L"Stay"}};
      ShowOverlay(std::move(prompt));
      return;
    }
    extra->join = std::move(join);
    SendExtraJoin(*extra);
    return;
  }
  RefreshInstanceAccounts();
  int row = static_cast<int>(instance_accounts_.size());
  if (!target.account.empty()) {
    const auto it = std::find_if(instance_accounts_.begin(), instance_accounts_.end(),
                                 [&](const auto& entry) { return entry.account.id == target.account; });
    if (it == instance_accounts_.end() || it->use != AccountUse::kNotOpen) {
      ShowToast(L"That account is no longer available. Choose an account again.");
      return;
    }
    row = static_cast<int>(it - instance_accounts_.begin());
  }
  StartAccount(row, PrimaryInUse() ? AccountTarget::kNewInstance : AccountTarget::kPlay, std::move(join));
}

std::string App::HomeAction(std::string_view request) {
  std::string error;
  const auto data = Json::Parse(request, &error);
  if (!data || !data->is_object()) return R"({"error":"Invalid launcher request"})";
  const std::string action = data->GetString("action");
  if (action == "play" || action == "replay" || action == "play-place" ||
      action == "account-picker" || action == "add-account")
    RefreshMotionSetting();
  if (action == "flags-read" || action == "flags-save") return DesktopFlags(*data);
  if (action == "global-read" || action == "global-save") return DesktopGlobal(*data);
  if (action == "about-read" || action == "about-report") return DesktopAbout(*data);
  if (action.rfind("install-", 0) == 0) return DesktopInstall(*data);
  if (action.rfind("shortcuts-", 0) == 0) return DesktopShortcuts(*data);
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
  if (action == "accounts") {
    if (!account_selection_busy()) RefreshInstanceAccounts();
    Json result = Json::MakeObject();
    add_profiles(result, true);
    if (!instance_accounts_.empty()) {
      const auto current = SignedInAccountId(paths_.data_root);
      if (!current.empty() && std::any_of(instance_accounts_.begin(), instance_accounts_.end(),
          [&](const AccountRow& row) { return row.account.id == current; })) {
        result.Set("signedInId", WideToUtf8(current));
      }
    }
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
    if (id == L"desktop.select") SelectDesktopWindow(static_cast<std::size_t>(index));
    else OnOverlayAction(id);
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
    if (account_selection_busy() || (runtime_.running && !runtime_.window_shown))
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
  } else if (action == "play" || action == "update" || action == "play-place" || action == "account-picker") {
    const bool play = action != "update";
    const bool from_place = action == "play-place";
    const bool choose = action == "account-picker";
    if (play && (account_selection_busy() || (runtime_.running && !runtime_.window_shown && !from_place)))
      return R"({"error":"Wait for the current launch or account selection to finish."})";
    if (choose && (!RobloxReady() || !PathIsFile(paths_.runtime_exe)))
      return R"({"error":"Install Roblox before choosing an account to play."})";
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
    if (from_place || choose) {
      if (overlay_.open) return R"({"error":"Answer the current prompt first."})";
      if (!runtime_.running && (PackageWorkRunning() || RobloxUpdateRunning() || cache_.clearing ||
          preparing_assets_ || putting_assets_back_ || !desktop_progress_.empty() ||
          update_.stage == UpdateFlow::Stage::kDownloading || update_.stage == UpdateFlow::Stage::kInstalling))
        return R"({"error":"Wait for the current launch or installation to finish."})";
    }
    if (play && (runtime_.running ? runtime_.window_shown : HasPlayWindows())) {
      ChooseDesktopWindow(std::move(link.join));
    } else if (from_place && runtime_.running) {
      OnLinkRequest(std::move(link.join));
    } else if (from_place && (!RobloxReady() || !PathIsFile(paths_.runtime_exe))) {
      Play();
    } else if (!play || !RobloxReady()) {
      if (RobloxUpdateRunning() || PackageWorkRunning() || cache_.clearing) {
        return R"({"error":"Wait for the current installation to finish."})";
      }
      if (!RobloxUpdatePossible()) return R"({"error":"The Android installer is missing."})";
      play_after_roblox_install_ = play;
      StartRobloxUpdate(false);
    } else if (choose || from_place || !UpdateBeforePlaying()) {
      int focus = 0;
      if (choose || PlayAccountChoice(&focus)) {
        ChooseDesktopWindow(std::move(link.join));
      } else if (from_place) {
        OnLinkRequest(std::move(link.join));
      } else {
        Play();
      }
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
  if (action == "state" || action == "attach" || action == "account-picker") add_profiles(result, false);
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
      if (overlay_.id == L"desktop.targets" && button.id == L"desktop.select" && index < desktop_targets_.size()) {
        const auto& target = desktop_targets_[index];
        item.Set("kind", target.number == 0 && target.account.empty() ? "add-account" : "account");
        if (!target.account.empty()) item.Set("userId", WideToUtf8(target.account));
      }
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
