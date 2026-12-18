// Copyright 2026 Elixir Project Authors
// Licensed under the Apache License, Version 2.0
#include <windows.h>

#include <algorithm>
#include <system_error>
#include <thread>

#include "core/asset_put_back.h"
#include "core/instances.h"
#include "core/process.h"
#include "core/roblox_links.h"
#include "core/util.h"
#include "core/i18n.h"
#include "ui/app.h"

namespace elixir::launcher::ui {

namespace {

bool PublicGameJoin(const std::string& request) {
  std::string error;
  const auto data = Json::Parse(request, &error);
  return data && data->is_object() && data->GetInt("placeId", 0) > 0 &&
         (data->members().size() == 1 ||
          (data->members().size() == 2 && IsActivityServerId(data->GetString("gameInstanceId"))));
}

}

bool App::PrimaryInUse() const {
  return runtime_.running || DataFolderInUse(paths_.data_root);
}

bool App::HasPlayWindows() const {
  return !extra_windows_.empty() || PrimaryInUse();
}

void App::PostInstanceMessage(InstanceMessage message) {
  PostToWindow(hwnd_, this, [this, message = std::move(message)]() mutable {
    if (message.kind == InstanceMessageKind::kLink && runtime_.running) {
      OnLinkRequest(std::move(message.payload), true);
      return;
    }
    if (options_.home && message.kind != InstanceMessageKind::kLink) {
      if (message.kind == InstanceMessageKind::kOpenPage) desktop_page_ = message.payload;
      BringToFront();
      return;
    }
    if (message.kind == InstanceMessageKind::kActivate && IsWindowVisible(launch_menu_.hwnd())) {
      HWND menu = launch_menu_.hwnd();
      ShowWindow(menu, IsIconic(menu) ? SW_RESTORE : SW_SHOW);
      SetForegroundWindow(menu);
      return;
    }
    BringToFront();
    if (message.kind == InstanceMessageKind::kLink) OnLinkRequest(std::move(message.payload), true);
    if (message.kind == InstanceMessageKind::kOpenPage && !message.payload.empty()) {
      Page target{};
      if (PageFromKey(message.payload, &target)) Navigate(target);
    }
  });
}

void App::OpenLink(LinkRequest request) {
  PostToWindow(hwnd_, this, [this, request = std::move(request)]() mutable {
    switch (request.kind) {
      case LinkRequestKind::kJoin:
        OnLinkRequest(std::move(request.join), true);
        break;
      case LinkRequestKind::kOpenApp:
        break;
      case LinkRequestKind::kInvalid:
        ShowToast(T(L"This Roblox link can’t be opened in Elixir."));
        break;
    }
  });
}

void App::SetDesktopProcess(DWORD pid) {
  desktop_process_ = pid;
  home_window_ = nullptr;
  hidden_for_game_ = false;
}

bool App::OwnsDesktopWindow(HWND window) const {
  DWORD owner = 0;
  return options_.home && window && desktop_process_ && GetWindowThreadProcessId(window, &owner) &&
         owner == desktop_process_ && GetAncestor(window, GA_ROOT) == window && window != hwnd_;
}

void App::SyncLauncherVisibility() {
  const bool hide = runtime_.running && runtime_.window_shown && !runtime_.stopping &&
                    !runtime_.launcher_requested && !overlay_.open;
  if (hide == hidden_for_game_) return;
  const HWND target = options_.home ? home_window_ : hwnd_;
  if (!target || (options_.home && !OwnsDesktopWindow(target))) return;
  if (hide && !options_.home && !IsWindowVisible(target)) return;
  const int command = hide ? SW_HIDE : options_.offscreen ? SW_SHOWNOACTIVATE : IsIconic(target) ? SW_RESTORE : SW_SHOW;
  if (GetWindowThreadProcessId(target, nullptr) == GetCurrentThreadId()) {
    ShowWindow(target, command);
  } else if (!ShowWindowAsync(target, command)) {
    return;
  }
  hidden_for_game_ = hide;
}

void App::BringToFront() {
  runtime_.launcher_requested = runtime_.running;
  hidden_for_game_ = false;
  if (options_.home) {
    if (OwnsDesktopWindow(home_window_)) {
      ShowWindow(home_window_, options_.offscreen ? SW_SHOWNOACTIVATE : IsIconic(home_window_) ? SW_RESTORE : SW_SHOW);
      if (!options_.offscreen) SetForegroundWindow(home_window_);
    }
    return;
  }
  if (hwnd_ == nullptr) return;
  account_picker_.Close();
  if (launch_menu_.hwnd()) ShowWindow(launch_menu_.hwnd(), SW_HIDE);
  play_from_menu_ = false;
  StartLauncherServices();
  ShowWindow(hwnd_, IsIconic(hwnd_) ? SW_RESTORE : SW_SHOW);
  SetForegroundWindow(hwnd_);
}

void App::OnLinkRequest(std::string launch_request, bool from_browser) {
  if (options_.home && from_browser) {
    if (opening_window_ || switching_ || overlay_.open || pending_join_ || play_after_roblox_install_ ||
        preparing_assets_ || putting_assets_back_ || runtime_.stopping || update_.play_when_checked) {
      Wipe(&launch_request);
      ShowToast(L"Finish the current action, then open the game link again.");
      return;
    }
    if (PublicGameJoin(launch_request) && (runtime_.running || (RobloxReady() && PathIsFile(paths_.runtime_exe)))) {
      PlayDesktopProfile(std::move(launch_request));
      return;
    }
    if ((!runtime_.running && PrimaryInUse()) || (!desktop_profile_.empty() && desktop_profile_ != L"local" &&
        desktop_profile_ != SignedInAccountId(paths_.data_root))) {
      Wipe(&launch_request);
      BringToFront();
      ShowToast(L"Open this link with the primary Roblox account.");
      return;
    }
  }
  DropPendingJoin();
  pending_join_ = PendingJoin{std::move(launch_request), GetTickCount64()};
  SecureZeroMemory(launch_request.data(), launch_request.capacity());
  if (runtime_.running) {
    if (runtime_.stopping) {
      DropPendingJoin();
      ShowToast(T(L"Roblox is closing. Open the link again in a moment."));
      return;
    }
    if (runtime_.in_game) {
      Overlay overlay;
      overlay.id = L"join.leave";
      overlay.status = 1;
      overlay.title = T(L"Leave this experience?");
      overlay.body = T(L"Roblox will leave the experience you’re in and join the one you opened.");
      overlay.actions = {{L"join.confirm", T(L"Join"), ButtonStyle::kPlay},
                         {L"overlay.close", T(L"Stay"), ButtonStyle::kStandard}};
      ShowOverlay(std::move(overlay));
      return;
    }
    SendPendingJoin();
    return;
  }
  Play();
}

bool App::OnLinkOverlayAction(const std::wstring& id) {
  if (id != L"join.confirm") return false;
  SendPendingJoin();
  CloseOverlay();
  return true;
}

void App::SendPendingJoin() {
  if (!pending_join_ || !runtime_.running || !runtime_.connected || runtime_.stopping) return;
  PendingJoin join = std::move(*pending_join_);
  pending_join_.reset();
  if (GetTickCount64() - join.received > kPendingJoinMaxAgeMs) {
    SecureZeroMemory(join.request.data(), join.request.capacity());
    return;
  }
  const bool sent = SendRuntimeJoin(runtime_.ipc_pipe, join.request);
  SecureZeroMemory(join.request.data(), join.request.capacity());
  if (sent) {
    runtime_.launcher_requested = false;
    SyncLauncherVisibility();
  } else if (hidden_for_game_) {
    BringToFront();
  }
  ShowToast(sent ? T(L"Joining the experience…") : T(L"Couldn’t join the experience. Open the link again."));
}

void App::DropPendingJoin() {
  if (!pending_join_) return;
  SecureZeroMemory(pending_join_->request.data(), pending_join_->request.capacity());
  pending_join_.reset();
}

void App::OnJoinEvent(const std::string& state) {
  if (state == "in-game") {
    runtime_.in_game = true;
  } else if (state == "left") {
    runtime_.in_game = false;
  } else if (state == "waiting-for-sign-in") {
    ShowToast(T(L"Sign in to Roblox to join the experience."));
  } else if (state == "busy") {
    ShowToast(T(L"Roblox is busy. Open the link again in a moment."));
  } else if (state == "rejected") {
    ShowToast(T(L"Roblox couldn’t join that experience."));
  }
  if (state == "in-game" || state == "left") RefreshActivity();
}

App::ExtraWindow* App::FindExtra(DWORD pid) {
  for (auto& window : extra_windows_) {
    if (window.pid == pid) return &window;
  }
  return nullptr;
}

int App::FreeWindowNumber() {
  for (int number = 2; number <= kMaxRobloxWindows; ++number) {
    const bool ours = std::any_of(extra_windows_.begin(), extra_windows_.end(),
                                  [number](const ExtraWindow& window) { return window.number == number; });
    if (!ours && !DataFolderInUse(InstancePaths(paths_, number).data_root)) return number;
  }
  return 0;
}

void App::RefreshInstanceAccounts() {
  instance_accounts_.clear();
  for (SavedAccount& account : ListSavedAccounts(paths_.accounts_dir)) {
    const AccountUse use = QueryAccountUse(account.id);
    instance_accounts_.push_back(InstanceAccountRow{std::move(account), use});
  }
  if (account_picker_.open()) {
    if (instance_accounts_.empty()) {
      account_picker_.Close();
    } else {
      account_picker_.SetRows(instance_accounts_);
    }
  }
}

void App::PrefetchAccountPictures() {
  RefreshInstanceAccounts();
  RefreshAccountPictures();
}

void App::RefreshAccountPictures(int more_rounds, bool wait_first) {
  constexpr ULONGLONG kCheckEveryMs = 60000;
  constexpr DWORD kPendingWaitMs = 700;
  const HttpGetFunction get = WebGet();
  if (!get || account_pictures_loading_ || instance_accounts_.empty()) return;
  const bool missing = std::any_of(instance_accounts_.begin(), instance_accounts_.end(),
                                   [](const InstanceAccountRow& row) { return row.account.picture_file.empty(); });
  const ULONGLONG now = GetTickCount64();
  if (!wait_first && !missing && account_pictures_checked_ != 0 && now - account_pictures_checked_ < kCheckEveryMs) {
    return;
  }
  account_pictures_loading_ = true;
  account_pictures_checked_ = now;
  std::vector<SavedAccount> accounts;
  for (const InstanceAccountRow& row : instance_accounts_) accounts.push_back(row.account);
  const std::wstring folder = paths_.accounts_dir;
  RunInBackground([this, folder, accounts, get, more_rounds, wait_first]() -> std::function<void()> {
    if (wait_first) Sleep(kPendingWaitMs);
    bool pending = false;
    const int changed = elixir::launcher::RefreshAccountPictures(folder, accounts, get, &pending);
    return [this, changed, pending, more_rounds] {
      account_pictures_loading_ = false;
      if (changed > 0) {
        RefreshInstanceAccounts();
        if (activity_.loaded) RefreshActivity();
        Invalidate();
      }
      if (pending && more_rounds > 0) RefreshAccountPictures(more_rounds - 1, true);
    };
  });
}

void App::ChooseInstanceAccount() {
  if (!runtime_.running || runtime_.stopping || opening_window_) return;
  if (MenuOpen(kInstanceAccountControl)) {
    CloseMenu();
    return;
  }
  RefreshInstanceAccounts();
  if (instance_accounts_.empty()) {
    OpenAnotherWindow();
    return;
  }
  SetMenu(kInstanceAccountControl, 0, static_cast<int>(instance_accounts_.size()) + 1);
  RefreshAccountPictures();
}

bool App::PlayAccountChoice(int* focus) {
  if (runtime_.running || !PathIsFile(paths_.runtime_exe) || !RobloxReady() || switching_) return false;
  RefreshInstanceAccounts();
  const int count = static_cast<int>(instance_accounts_.size());
  const std::wstring current = SignedInAccountId(paths_.data_root);
  const bool unknown = current.empty() && HasSavedSignIn(paths_.data_root);
  const bool another = count == 1 && !unknown && instance_accounts_[0].account.id != current;
  if (count < 2 && !another) return false;
  *focus = 0;
  for (int i = 0; i < count; ++i) {
    if (instance_accounts_[static_cast<std::size_t>(i)].account.id == current) *focus = i;
  }
  return true;
}

void App::ChoosePlayAccount() {
  if (runtime_.running) return;
  if (MenuOpen(kPlayAccountControl)) {
    CloseMenu();
    return;
  }
  int focus = 0;
  if (!PlayAccountChoice(&focus)) {
    Play();
    return;
  }
  SetMenu(kPlayAccountControl, focus, static_cast<int>(instance_accounts_.size()) + 1);
  RefreshAccountPictures();
}

void App::OfferLaunchAccounts(int focus) {
  const HWND button = GetDlgItem(launch_menu_.hwnd(), kLaunchMenuPlayId);
  AccountPicker::Request request;
  request.owner = launch_menu_.hwnd();
  request.anchor = button;
  request.rows = instance_accounts_;
  request.focus = focus;
  request.keyboard = launch_by_keyboard_ ||
                     (button != nullptr && (SendMessageW(button, WM_QUERYUISTATE, 0, 0) & UISF_HIDEFOCUS) == 0);
  request.motion = motion_enabled_ && !options_.test_mode;
  request.offscreen = options_.offscreen;
  request.accent = state_.control_accent_rgb;
  request.on_open = [this](int row) { StartAccount(row, AccountTarget::kLaunchMenu); };
  request.on_remove = [this](int row) { RemoveLaunchAccount(row); };
  if (!account_picker_.Show(std::move(request))) {
    ShowWindow(launch_menu_.hwnd(), SW_HIDE);
    PlayFromMenu();
    return;
  }
  RefreshAccountPictures();
}

void App::PlayWith(const InstanceAccount& account, const std::wstring& account_id) {
  if (runtime_.running) return;
  if (PrimaryInUse()) {
    auto join = std::move(pending_join_);
    pending_join_.reset();
    OpenAnotherWindow(account, std::move(join));
    return;
  }
  std::wstring error;
  if (!PrepareMainAccount(paths_, account, account_id, &error)) {
    DropPendingJoin();
    ShowToast(TF(L"Couldn’t switch accounts: {0}.", error));
    return;
  }
  Play();
}

void App::PlayFromMenuWith(const InstanceAccount& account, const std::wstring& account_id) {
  if (runtime_.running) return;
  std::wstring error;
  if (!PrepareMainAccount(paths_, account, account_id, &error)) {
    BringToFront();
    ShowToast(TF(L"Couldn’t switch accounts: {0}.", error));
    return;
  }
  ShowWindow(launch_menu_.hwnd(), SW_HIDE);
  PlayFromMenu();
}

void App::StartInstanceWith(int row) {
  if (row < 0 || row > static_cast<int>(instance_accounts_.size()) || !AccountMenuOpen()) return;
  const AccountTarget target = MenuOpen(kPlayAccountControl) ? AccountTarget::kPlay : AccountTarget::kNewInstance;
  CloseMenu();
  StartAccount(row, target);
}

void App::StartAccount(int row, AccountTarget target, std::optional<PendingJoin> join) {
  const int count = static_cast<int>(instance_accounts_.size());
  if (row < 0 || row > count) return;
  InstanceAccount account;
  AccountUse use = AccountUse::kNotOpen;
  std::wstring name;
  std::wstring id;
  if (row < count) {
    const SavedAccount& saved = instance_accounts_[static_cast<std::size_t>(row)].account;
    account.sign_in = InstanceSignIn::kSavedAccount;
    account.session_file = saved.session_file;
    use = QueryAccountUse(saved.id);
    name = SavedAccountName(saved);
    id = saved.id;
  } else {
    account.sign_in = InstanceSignIn::kSignedOut;
  }
  if (target == AccountTarget::kLaunchMenu) account_picker_.Close();
  if (join && use != AccountUse::kNotOpen) {
    ShowToast(L"That account is already open. Select its window to join.");
    return;
  }
  if (use == AccountUse::kNotOpen) {
    if (target == AccountTarget::kLaunchMenu) {
      PlayFromMenuWith(account, id);
    } else if (target == AccountTarget::kPlay) {
      if (join) {
        DropPendingJoin();
        pending_join_ = std::move(join);
      }
      PlayWith(account, id);
    } else {
      OpenAnotherWindow(account, std::move(join));
    }
    return;
  }
  pending_instance_account_ = account;
  pending_account_id_ = id;
  pending_account_for_play_ = target != AccountTarget::kNewInstance;
  Overlay overlay;
  overlay.id = L"instance.in-use";
  overlay.status = 1;
  if (use == AccountUse::kInGame) {
    overlay.title = TF(L"{0} is in a game", name);
    overlay.body = T(L"This account is playing in another Roblox window. If the new window joins a game too, "
                   L"Roblox disconnects the other one.");
  } else {
    overlay.title = TF(L"{0} is already open", name);
    overlay.body = T(L"This account is signed in in another Roblox window. If both join a game, Roblox "
                   L"disconnects one of them.");
  }
  overlay.actions = {{L"instance.open", T(L"Open anyway"), ButtonStyle::kStandard},
                     {L"overlay.close", T(L"Cancel"), ButtonStyle::kStandard}};
  ShowOverlay(std::move(overlay));
  if (target == AccountTarget::kLaunchMenu) BringToFront();
}

bool App::OnInstanceOverlayAction(const std::wstring& id) {
  if (id != L"instance.open") return false;
  const InstanceAccount account = pending_instance_account_;
  const std::wstring account_id = pending_account_id_;
  const bool for_play = pending_account_for_play_;
  pending_instance_account_ = {};
  pending_account_id_.clear();
  pending_account_for_play_ = false;
  CloseOverlay();
  if (account.sign_in == InstanceSignIn::kKeep) return true;
  if (for_play) {
    PlayWith(account, account_id);
  } else {
    OpenAnotherWindow(account);
  }
  return true;
}

void App::RemoveInstanceAccount(int row) {
  if (row < 0 || row >= static_cast<int>(instance_accounts_.size()) || !AccountMenuOpen()) return;
  const std::wstring control = menu_control_;
  const SavedAccount account = instance_accounts_[static_cast<std::size_t>(row)].account;
  std::wstring error;
  if (!RemoveSavedAccount(paths_.accounts_dir, account.id, &error)) {
    ShowToast(error);
    return;
  }
  RefreshInstanceAccounts();
  const int count = static_cast<int>(instance_accounts_.size());
  if (count == 0) {
    CloseMenu();
  } else {
    SetMenu(control, std::min(row, count), count + 1);
  }
  ShowToast(TF(L"Removed {0}.", SavedAccountLabel(account)));
}

void App::RemoveLaunchAccount(int row) {
  if (row < 0 || row >= static_cast<int>(instance_accounts_.size()) || !account_picker_.open()) return;
  const std::wstring id = instance_accounts_[static_cast<std::size_t>(row)].account.id;
  std::wstring error;
  if (!RemoveSavedAccount(paths_.accounts_dir, id, &error)) {
    BringToFront();
    ShowToast(error);
    return;
  }
  RefreshInstanceAccounts();
  account_picker_.Focus(std::min(row, static_cast<int>(instance_accounts_.size())));
}

void App::OpenAnotherWindow(InstanceAccount account, std::optional<PendingJoin> join) {
  if (runtime_.stopping || opening_window_) return;
  const int number = FreeWindowNumber();
  if (number == 0) {
    ShowToast(TF(L"Elixir opens up to {0} Roblox instances.", kMaxRobloxWindows));
    return;
  }
  opening_window_ = true;
  Invalidate();
  const LauncherConfig config = config_;
  const LauncherPaths paths = paths_;
  RunInBackground([this, config, paths, number, account, join = std::move(join)]() mutable -> std::function<void()> {
    std::wstring error;
    const bool prepared = PrepareInstance(config, paths, number, &error, account);
    if (prepared) {
      PutBackReplacedAssets(InstancePaths(paths, number));
    }
    return [this, number, prepared, error, join = std::move(join)]() mutable {
      opening_window_ = false;
      if (!prepared) {
        ShowToast(TF(L"Couldn’t open another Roblox instance: {0}.", error));
        return;
      }
      LaunchExtra(number, std::move(join));
    };
  });
}

void App::LaunchExtra(int number, std::optional<PendingJoin> join, ULONGLONG last_restart) {
  if (options_.test_mode) return;
  const RuntimeLaunch launch = LaunchInstance(config_, paths_, number);
  if (!launch.ok) {
    ShowToast(launch.error.empty() ? T(L"Couldn’t open another Roblox instance.")
                                   : TF(L"Couldn’t open another Roblox window. {0}", launch.error));
    return;
  }
  HANDLE pipe = nullptr;
  HANDLE process = nullptr;
  const HANDLE self = GetCurrentProcess();
  const auto failed = [&] {
    if (pipe) CloseHandle(pipe);
    if (process) CloseHandle(process);
    CloseHandle(launch.ipc_pipe);
    CloseHandle(launch.process);
    ShowToast(TF(L"Roblox instance {0} opened, but Elixir couldn’t connect. Close that window and try again.", number));
  };
  if (!DuplicateHandle(self, launch.process, self, &process, SYNCHRONIZE | PROCESS_QUERY_LIMITED_INFORMATION, FALSE, 0) ||
      !DuplicateHandle(self, launch.ipc_pipe, self, &pipe, 0, FALSE, DUPLICATE_SAME_ACCESS)) {
    failed();
    return;
  }
  try {
    std::thread([target = this, hwnd = hwnd_, pid = launch.pid, pipe, process] {
      bool exiting = false;
      ReadRuntimeEvents(pipe, process, [&](const RuntimeEvent& event) {
        if (event.event == "exit") exiting = true;
        PostToWindow(hwnd, target, [target, pid, event] { target->OnExtraEvent(pid, event); });
      });
      CloseHandle(pipe);
      if (!exiting && WaitForSingleObject(process, 0) == WAIT_TIMEOUT) {
        PostToWindow(hwnd, target, [target, pid] { target->OnExtraEvent(pid, {"disconnected", ""}); });
      }
      DWORD code = 0;
      if (WaitForSingleObject(process, INFINITE) == WAIT_OBJECT_0) GetExitCodeProcess(process, &code);
      CloseHandle(process);
      PostToWindow(hwnd, target, [target, pid, code] { target->OnExtraExit(pid, code); });
    }).detach();
  } catch (const std::system_error&) {
    failed();
    return;
  }
  extra_windows_.push_back({number, launch.process, launch.ipc_pipe, launch.pid, false, false, false,
                            last_restart, std::move(join)});
  AllowSetForegroundWindow(launch.pid);
  ShowToast(TF(L"Opening Roblox instance {0}…", number));
}

void App::SendExtraJoin(ExtraWindow& window) {
  if (!window.join) return;
  if (window.ipc_pipe && !window.connected) return;
  PendingJoin join = std::move(*window.join);
  window.join.reset();
  if (GetTickCount64() - join.received > kPendingJoinMaxAgeMs) {
    Wipe(&join.request);
    ShowToast(T(L"This join request expired. Choose the experience again."));
    return;
  }
  const bool valid = PublicGameJoin(join.request) && ValidateJoinRequest(&join.request, nullptr);
  const bool sent = valid && SendRuntimeJoin(window.ipc_pipe, join.request);
  Wipe(&join.request);
  ShowToast(sent ? TF(L"Joining in Roblox instance {0}…", window.number)
                 : TF(L"Couldn’t join in Roblox instance {0}. Choose the experience again.", window.number));
}

void App::OnExtraEvent(DWORD pid, const RuntimeEvent& event) {
  auto* window = FindExtra(pid);
  if (!window) return;
  if (event.event == "host") {
    window->connected = true;
    SendExtraJoin(*window);
  } else if (event.event == "first-frame") {
    window->window_shown = true;
  } else if (event.event == "join") {
    if (event.detail == "in-game" || event.detail == "left") {
      window->in_game = event.detail == "in-game";
      RefreshActivity();
    } else if (event.detail == "waiting-for-sign-in") {
      ShowToast(TF(L"Sign in to Roblox instance {0} to join the experience.", window->number));
    } else if (event.detail == "busy" || event.detail == "rejected") {
      ShowToast(TF(L"Roblox instance {0} couldn’t join. Choose the experience again.", window->number));
    }
  } else if (event.event == "disconnected") {
    window->connected = false;
    if (window->ipc_pipe) CloseHandle(window->ipc_pipe);
    window->ipc_pipe = nullptr;
    window->join.reset();
    ShowToast(TF(L"Elixir lost its connection to Roblox instance {0}. Reopen that window to join.", window->number));
  }
  Invalidate();
}

void App::OnExtraExit(DWORD pid, DWORD code) {
  const auto it = std::find_if(extra_windows_.begin(), extra_windows_.end(),
                               [pid](const ExtraWindow& window) { return window.pid == pid; });
  if (it == extra_windows_.end()) return;
  const int number = it->number;
  const auto now = GetTickCount64();
  const bool restart = it->ipc_pipe && ShouldRestartRuntime(code, false, now, it->last_restart);
  auto join = std::move(it->join);
  if (it->ipc_pipe) CloseHandle(it->ipc_pipe);
  if (it->process) CloseHandle(it->process);
  extra_windows_.erase(it);
  if (restart) {
    LaunchExtra(number, std::move(join), now);
  } else if (code || join) {
    const auto meaning = code ? RuntimeExitMeaning(code) : T(L"Choose the experience again to join.");
    ShowToast(TF(L"Roblox instance {0} closed. {1}", number,
                 meaning.empty() ? T(L"Open another Roblox window to try again.") : meaning));
  }
  RefreshActivity();
  Invalidate();
}

}
