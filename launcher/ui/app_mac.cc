// Copyright 2026 Elixir Project Authors
// Licensed under the Apache License, Version 2.0
#include "ui/app.h"

#include <algorithm>

#include "core/i18n.h"
#include "core/mac_client.h"
#include "core/util.h"
#include "ui/theme.h"

namespace elixir::launcher::ui {
namespace {

constexpr std::uint64_t kAboutRobloxBytes = 165ull * 1024 * 1024;

}

bool App::RobloxReady() const { return RobloxIsInstalled(config_, paths_); }

bool App::MacOffered() const { return MacSupportAvailable() || config_.platform == kPlatformMac; }

void App::ChoosePlatform(int index) {
  const std::string chosen = index == 1 ? kPlatformMac : kPlatformAndroid;
  if (chosen == config_.platform || runtime_.running || PackageWorkRunning() || MacInstallRunning()) return;
  config_.platform = chosen;
  paths_.mac_client = chosen == kPlatformMac;
  SaveConfig();
  RefreshGlobalSettings();
  if (chosen == kPlatformMac && !mac_install_.asked) CheckMacVersion();
  Invalidate();
}

std::wstring App::MacInstallStatus() const {
  const auto with_percent = [this](const std::wstring& text) {
    return mac_install_.percent >= 0 ? TF(L"{0} {1}%", text, std::min(mac_install_.percent, 100)) : text;
  };
  switch (mac_install_.phase) {
    case MacStage::kChecking: return T(L"Looking for the newest Roblox…");
    case MacStage::kEngine:
    case MacStage::kSystemFiles: return with_percent(T(L"Downloading what the macOS client needs…"));
    case MacStage::kRoblox: return with_percent(T(L"Downloading Roblox…"));
    case MacStage::kUnpacking: return T(L"Installing Roblox…");
  }
  return {};
}

void App::CheckMacVersion() {
  if (mac_install_.checking || MacInstallRunning()) return;
  if (options_.test_mode && !options_.mac_latest_probe) return;
  mac_install_.asked = true;
  mac_install_.checking = true;
  const auto probe = options_.mac_latest_probe;
  RunInBackground([this, probe]() -> std::function<void()> {
    MacLatest latest = probe ? probe() : FetchLatestMacClient(nullptr);
    return [this, latest = std::move(latest)] {
      mac_install_.checking = false;
      mac_install_.latest = latest;
      mac_install_.checked_tick = GetTickCount64();
      Invalidate();
      if (mac_install_.play_when_checked) {
        mac_install_.play_when_checked = false;
        mac_install_.checked_for_play = true;
        CloseLaunchProgress();
        Play();
      }
    };
  });
  Invalidate();
}

bool App::MacUpdateBeforePlaying() {
  if (config_.platform != kPlatformMac || runtime_.running) return false;
  if (MacInstallRunning()) {
    ShowToast(T(L"Roblox is being updated. Press Play again in a moment."));
    return true;
  }
  if (MacEngineStale(config_) && !mac_install_.engine_refresh_failed &&
      (!options_.test_mode || options_.mac_install_version_runner)) {
    play_after_roblox_install_ = true;
    Navigate(Page::kInstall);
    StartMacEngineRefresh();
    if (MacInstallRunning()) {
      if (hwnd_ != nullptr && !options_.offscreen && !options_.test_mode) {
        ShowWindow(hwnd_, SW_SHOWNORMAL);
        SetForegroundWindow(hwnd_);
      }
      return true;
    }
    play_after_roblox_install_ = false;
  }
  if (options_.test_mode && !options_.mac_latest_probe) return false;
  const bool just_checked = mac_install_.checked_for_play;
  mac_install_.checked_for_play = false;
  const bool fresh = just_checked || (mac_install_.checked_tick != 0 &&
                                      GetTickCount64() - mac_install_.checked_tick < options_.mac_check_fresh_ms);
  if (!fresh) {
    mac_install_.play_when_checked = true;
    CheckMacVersion();
    if (!mac_install_.checking) {
      mac_install_.play_when_checked = false;
      return false;
    }
    ShowLaunchProgress(T(L"Looking for the newest Roblox…"), false);
    return true;
  }
  const bool newer = mac_install_.latest.ok && !mac_install_.latest.upload.empty() &&
                     mac_install_.latest.upload != config_.mac.upload &&
                     mac_install_.latest.upload != config_.mac_skipped;
  if (!newer) return false;
  play_after_roblox_install_ = true;
  Navigate(Page::kInstall);
  StartMacInstall();
  if (!MacInstallRunning()) {
    play_after_roblox_install_ = false;
    return false;
  }
  if (hwnd_ != nullptr && !options_.offscreen && !options_.test_mode) {
    ShowWindow(hwnd_, SW_SHOWNORMAL);
    SetForegroundWindow(hwnd_);
  }
  return true;
}

std::string App::NewestMacUploadKnown() const {
  if (mac_install_.latest.ok && !mac_install_.latest.upload.empty()) return mac_install_.latest.upload;
  if (!mac_list_.list.latest_upload.empty()) return mac_list_.list.latest_upload;
  return mac_list_.list.versions.empty() ? std::string() : mac_list_.list.versions.front().upload;
}

void App::StartMacEngineRefresh() {
  if (!MacEngineStale(config_)) return;
  if (options_.test_mode && !options_.mac_install_version_runner) return;
  update::MacClientVersion installed;
  installed.version = config_.mac.version;
  installed.upload = config_.mac.upload;
  StartMacInstall(&installed);
  if (MacInstallRunning()) mac_install_.engine_only = true;
}

void App::StartMacInstall(const update::MacClientVersion* wanted) {
  if (MacInstallRunning() || PackageWorkRunning() || cache_.clearing || runtime_.running) return;
  mac_install_.engine_only = false;
  mac_install_.stage = MacInstallFlow::Stage::kRunning;
  mac_install_.phase = MacStage::kChecking;
  mac_install_.percent = -1;
  mac_install_.error.clear();
  mac_install_.installed_now = false;
  mac_install_.chosen = wanted != nullptr;
  mac_install_.newest_at_start = wanted != nullptr ? NewestMacUploadKnown() : std::string();
  mac_install_.cancel = std::make_shared<std::atomic<bool>>(false);
  const auto cancel = mac_install_.cancel;
  const auto runner = options_.mac_install_runner;
  const auto version_runner = options_.mac_install_version_runner;
  const std::optional<update::MacClientVersion> chosen =
      wanted != nullptr ? std::optional<update::MacClientVersion>(*wanted) : std::nullopt;
  const LauncherPaths paths = paths_;
  const MacInstalled current = config_.mac;
  HWND hwnd = hwnd_;
  RunInBackground([this, paths, current, cancel, runner, version_runner, chosen, hwnd]() -> std::function<void()> {
    struct Shown {
      MacStage stage = MacStage::kChecking;
      int percent = -2;
    };
    const auto shown = std::make_shared<Shown>();
    const MacProgressCallback progress = [this, hwnd, cancel, shown](const MacProgress& now) {
      const int percent = now.total > 0 ? static_cast<int>(now.done * 100 / now.total) : -1;
      if (shown->stage == now.stage && shown->percent == percent) return;
      shown->stage = now.stage;
      shown->percent = percent;
      const MacStage stage = now.stage;
      PostToWindow(hwnd, this, [this, stage, percent, cancel] {
        if (mac_install_.cancel != cancel) return;
        mac_install_.phase = stage;
        mac_install_.percent = percent;
        Invalidate();
      });
    };
    MacInstallResult result;
    if (chosen) {
      result = version_runner ? version_runner(paths, current, *chosen, progress, cancel.get())
                              : InstallMacClient(paths, current, progress, cancel.get(), &*chosen);
    } else {
      result = runner ? runner(paths, current, progress, cancel.get())
                      : InstallMacClient(paths, current, progress, cancel.get());
    }
    return [this, result = std::move(result), cancel] {
      if (mac_install_.cancel != cancel) return;
      FinishMacInstall(result);
    };
  });
  Invalidate();
}

void App::FinishMacInstall(const MacInstallResult& result) {
  mac_install_.cancel.reset();
  mac_install_.stage = MacInstallFlow::Stage::kIdle;
  mac_install_.percent = -1;
  const bool play = play_after_roblox_install_;
  play_after_roblox_install_ = false;
  const bool chosen = mac_install_.chosen;
  const bool engine_only = mac_install_.engine_only;
  const std::string newest = mac_install_.newest_at_start;
  mac_install_.chosen = false;
  mac_install_.engine_only = false;
  mac_install_.newest_at_start.clear();
  if (!result.log.empty()) AppendMacInstallLog(result.log);
  if (result.cancelled) {
    if (engine_only) mac_install_.engine_refresh_failed = true;
    Invalidate();
    return;
  }
  if (!result.ok) {
    mac_install_.stage = MacInstallFlow::Stage::kFailed;
    mac_install_.error = result.error.empty() ? std::wstring(T(L"Couldn’t update Roblox.")) : result.error;
    if (engine_only) {
      mac_install_.engine_refresh_failed = true;
      if (play) {
        play_from_menu_ = true;
        Play();
      }
    }
    Invalidate();
    return;
  }
  if (engine_only) {
    config_.mac = result.installed;
    SaveConfig();
    mac_install_.installed_now = false;
    if (play) {
      play_from_menu_ = true;
      Play();
    }
    Invalidate();
    return;
  }
  const bool changed = !result.already_current;
  if (config_.mac.present() && config_.mac.upload != result.installed.upload) config_.mac_previous = config_.mac;
  if (config_.mac_previous.upload == result.installed.upload) config_.mac_previous = MacInstalled{};
  const bool older_on_purpose = chosen && !newest.empty() && newest != result.installed.upload;
  config_.mac_skipped = older_on_purpose ? newest : std::string();
  config_.mac = result.installed;
  SaveConfig();
  if (!older_on_purpose) {
    mac_install_.latest.ok = true;
    mac_install_.latest.version = result.installed.version;
    mac_install_.latest.upload = result.installed.upload;
    mac_install_.latest.error.clear();
  }
  mac_install_.checked_tick = GetTickCount64();
  mac_install_.installed_now = changed;
  if (play) {
    play_from_menu_ = true;
    Play();
  }
  Invalidate();
}

void App::AskRollBackMac() {
  const MacInstalled& previous = config_.mac_previous;
  if (!previous.present()) return;
  Overlay overlay;
  overlay.id = L"mac.rollback";
  overlay.status = 1;
  overlay.title = TF(L"Go back to Roblox {0}?", Utf8ToWide(previous.version));
  overlay.body = T(L"Your Roblox data stays as it is.");
  overlay.actions = {{L"overlay.mac.rollback", T(L"Roll back"), ButtonStyle::kStandard},
                     {L"overlay.close", T(L"Cancel"), ButtonStyle::kStandard}};
  ShowOverlay(std::move(overlay));
}

void App::RollBackMac() {
  const MacInstalled previous = config_.mac_previous;
  const MacInstalled current = config_.mac;
  if (!previous.present() || !current.present()) return;
  if (runtime_.running || RuntimeRunningNow() || PackageWorkRunning() || MacInstallRunning()) {
    ShowToast(T(L"Close Roblox and wait for any install to finish, then try again."));
    return;
  }
  if (!MacClientOnDisk(previous)) {
    ShowToast(TF(L"Roblox {0} is no longer available. Nothing was changed.", Utf8ToWide(previous.version)));
    return;
  }
  const std::string skipped = config_.mac_skipped;
  config_.mac = previous;
  config_.mac.engine = current.engine;
  config_.mac_previous = current;
  config_.mac_skipped = current.upload;
  SaveConfig();
  if (!save_error_.empty()) {
    config_.mac = current;
    config_.mac_previous = previous;
    config_.mac_skipped = skipped;
    ShowToast(T(L"Couldn’t roll back. Free up disk space and try again."));
    Invalidate();
    return;
  }
  mac_install_.installed_now = false;
  ShowToast(TF(L"Back on Roblox {0}.", Utf8ToWide(previous.version)));
  Invalidate();
}

void App::LoadMacVersions() {
  using Stage = MacVersionListView::Stage;
  if (mac_list_.stage == Stage::kLoading) return;
  const auto probe = options_.mac_versions_probe;
  if (options_.test_mode && !probe) return;
  mac_list_.stage = Stage::kLoading;
  mac_list_.cancel = std::make_shared<std::atomic<bool>>(false);
  const auto cancel = mac_list_.cancel;
  const LauncherPaths paths = paths_;
  RunInBackground([this, cancel, probe, paths]() -> std::function<void()> {
    MacVersionList list = probe ? probe() : FetchMacVersionList(paths, cancel.get());
    return [this, list = std::move(list), cancel]() mutable {
      if (mac_list_.cancel != cancel) return;
      mac_list_.cancel.reset();
      for (MacListedVersion& version : list.versions) {
        if (version.checked) continue;
        for (const MacListedVersion& before : mac_list_.list.versions) {
          if (before.upload != version.upload || !before.checked) continue;
          if (before.verdict != update::MacRemoteVerdict::kGone) continue;
          version.checked = true;
          version.verdict = before.verdict;
        }
      }
      mac_list_.list = std::move(list);
      mac_list_.stage = mac_list_.list.ok ? Stage::kListed : Stage::kFailed;
      Invalidate();
    };
  });
  Invalidate();
}

void App::CheckMacVersionRow(const std::string& upload) {
  if (mac_list_.checking) return;
  const auto probe = options_.mac_archive_probe;
  if (options_.test_mode && !probe) return;
  mac_list_.checking = true;
  if (!mac_list_.check_cancel) mac_list_.check_cancel = std::make_shared<std::atomic<bool>>(false);
  const auto cancel = mac_list_.check_cancel;
  const LauncherPaths paths = paths_;
  RunInBackground([this, probe, paths, upload, cancel]() -> std::function<void()> {
    const update::MacRemoteVerdict verdict = probe ? probe(upload) : CheckMacVersionArchive(paths, upload, cancel.get());
    return [this, upload, verdict] {
      mac_list_.checking = false;
      for (MacListedVersion& version : mac_list_.list.versions) {
        if (version.upload != upload) continue;
        version.checked = true;
        version.verdict = verdict;
      }
      Invalidate();
    };
  });
}

void App::InstallSelectedMacVersion() {
  if (MacInstallRunning() || PackageWorkRunning() || cache_.clearing || runtime_.running) return;
  if (!MacSupportAvailable()) return;
  for (const MacListedVersion& version : mac_list_.list.versions) {
    if (version.upload != mac_list_.selected) continue;
    update::MacClientVersion wanted;
    wanted.version = version.version;
    wanted.upload = version.upload;
    StartMacInstall(&wanted);
    return;
  }
}

void App::AppendMacInstallLog(const std::string& log) {
  std::wstring error;
  if (!EnsureDirectory(paths_.logs_dir, &error)) return;
  const std::wstring file = JoinPath(paths_.logs_dir, L"mac-install.log");
  HANDLE handle = CreateFileW(file.c_str(), FILE_APPEND_DATA, FILE_SHARE_READ, nullptr, OPEN_ALWAYS,
                              FILE_ATTRIBUTE_NORMAL, nullptr);
  if (handle == INVALID_HANDLE_VALUE) return;
  const std::string text = "== " + UtcIsoTimestamp() + "\n" + log;
  DWORD written = 0;
  WriteFile(handle, text.data(), static_cast<DWORD>(text.size()), &written, nullptr);
  CloseHandle(handle);
}

float App::BuildPlatformChoice(Ui& ui, float x, float y, float width, D2D1_RECT_F* button, bool* open) {
  const float cx = x + theme::kCardPadding;
  const float cw = width - 2.0f * theme::kCardPadding;
  BeginOptions();
  float cy = SettingRow(ui, cx, y, cw, T(L"Platform"), T(L"The Roblox client Elixir runs."), std::min(240.0f, cw),
                        32.0f, button, true);
  const int index = config_.platform == kPlatformMac ? 1 : 0;
  *open = MenuOpen(kPlatformControl);
  const bool can_change = !runtime_.running && !PackageWorkRunning() && !MacInstallRunning();
  const bool was_open = *open;
  if (ui.ComboBox(kPlatformControl, *button, T(L"Platform"), index == 1 ? T(L"macOS (Intel)") : T(L"Android"),
                  was_open, can_change)) {
    Defer([this, was_open, index] { SetMenu(kPlatformControl, was_open ? -1 : index, 2); });
  }
  return EndOptions(cy) + 24.0f;
}

void App::BuildPlatformMenu(Ui& ui, const D2D1_RECT_F& button) {
  const std::vector<std::wstring> names{T(L"Android"), T(L"macOS (Intel)")};
  const int chosen = MenuPanel(ui, kPlatformControl, button, names, config_.platform == kPlatformMac ? 1 : 0);
  if (chosen >= 0) {
    Defer([this, chosen] {
      CloseMenu();
      ChoosePlatform(chosen);
    });
  }
}

float App::BuildMacInstall(Ui& ui, float x, float y, float width) {
  if (!mac_install_.asked && !mac_install_.checking) {
    mac_install_.asked = true;
    Defer([this] { CheckMacVersion(); });
  }
  y = SectionTitle(ui, x, y, width, T(L"Roblox for macOS"));
  const float cx = x + theme::kCardPadding;
  const float cw = width - 2.0f * theme::kCardPadding;
  const bool installed = MacClientReady(config_, paths_);
  const bool running = MacInstallRunning();
  const bool failed = mac_install_.stage == MacInstallFlow::Stage::kFailed;
  const bool can_install = MacSupportAvailable();
  const MacLatest& latest = mac_install_.latest;
  bool newer = false;
  std::wstring status;
  if (running) {
    status = MacInstallStatus();
  } else if (failed) {
    status = installed ? TF(L"Roblox wasn’t updated. {0}", mac_install_.error) : mac_install_.error;
  } else if (!can_install) {
    status = T(L"This version of Elixir can’t install the macOS client.");
  } else if (mac_install_.checking) {
    status = T(L"Checking for Roblox updates…");
  } else if (latest.ok && installed) {
    newer = latest.upload != config_.mac.upload;
    status = newer ? TF(L"Roblox {0} is available.", Utf8ToWide(latest.version)) : std::wstring(T(L"Roblox is up to date."));
  } else if (!latest.ok && !latest.error.empty() && installed) {
    status = latest.error;
  } else if (!installed) {
    const MacPaths mac = MacPathsOf(paths_);
    std::uint64_t bytes = kAboutRobloxBytes;
    if (!MacEngineInstalled(mac, MacEngineId())) bytes += MacEngineFile().size;
    if (!MacSystemFilesPresent(mac)) bytes += MacSystemFilesSize();
    status = TF(L"About {0} to download.", FormatByteSize(bytes));
  } else {
    status = T(L"Check for a newer version of Roblox.");
  }
  const bool newer_known = latest.ok && installed && latest.upload != config_.mac.upload;
  const bool engine_stale = installed && MacEngineStale(config_);
  const bool engine_alone = engine_stale && !newer_known;
  if (engine_alone && !running && !failed && !mac_install_.checking) {
    status = T(L"An update for the macOS client is ready.");
  }
  const std::wstring title = installed ? TF(L"Installed Roblox {0}", Utf8ToWide(config_.mac.version))
                                       : std::wstring(T(L"Roblox isn’t installed"));
  const bool offer_install = can_install && (!installed || newer || failed || engine_stale);
  const std::wstring& label = running ? T(L"Cancel")
                              : offer_install ? (installed ? T(L"Update now") : T(L"Download and install"))
                                              : T(L"Check now");
  const wchar_t icon = running ? 0 : offer_install ? glyph::kDownload : glyph::kRefresh;
  const float button_width =
      std::max({ui.ButtonWidth(T(L"Cancel")), ui.ButtonWidth(T(L"Check now"), glyph::kRefresh),
                ui.ButtonWidth(T(L"Update now"), glyph::kDownload),
                installed ? 0.0f : ui.ButtonWidth(T(L"Download and install"), glyph::kDownload)});
  D2D1_RECT_F control{};
  BeginOptions();
  float cy = SettingRow(ui, cx, y, cw, title, status, button_width, 32.0f, &control, true);
  const bool other_work = PackageWorkRunning() || cache_.clearing || runtime_.running;
  if (running) {
    if (ui.Button(L"mac.install.cancel", control, label, ButtonStyle::kStandard)) {
      if (mac_install_.cancel) *mac_install_.cancel = true;
    }
  } else if (offer_install) {
    if (ui.Button(L"mac.install.start", control, label, ButtonStyle::kStandard, !other_work, icon,
                  title + L". " + status)) {
      Defer([this, engine_alone] {
        mac_install_.engine_refresh_failed = false;
        if (engine_alone) {
          StartMacEngineRefresh();
        } else {
          StartMacInstall();
        }
      });
    }
  } else if (ui.Button(L"mac.install.check", control, label, ButtonStyle::kStandard,
                       can_install && !mac_install_.checking, icon, title + L". " + status)) {
    Defer([this] { CheckMacVersion(); });
  }
  const MacInstalled& previous = config_.mac_previous;
  if (installed && previous.present() && previous.upload != config_.mac.upload) {
    const bool on_disk = MacClientOnDisk(previous);
    const float back_width = ui.ButtonWidth(T(L"Roll back"));
    cy = SettingRow(ui, cx, cy, cw, TF(L"Roll back to Roblox {0}", Utf8ToWide(previous.version)),
                    on_disk ? T(L"Goes back to the version you had before the last update.")
                            : T(L"That version is no longer available."),
                    back_width, 32.0f, &control, false);
    if (ui.Button(L"mac.rollback", control, T(L"Roll back"), ButtonStyle::kStandard,
                  on_disk && !other_work && !running)) {
      Defer([this] { AskRollBackMac(); });
    }
  }
  y = EndOptions(cy) + 16.0f;
  if (mac_install_.installed_now && installed && !running) {
    y = Banner(ui, x, y, width, 0, TF(L"Roblox {0} is installed", Utf8ToWide(config_.mac.version)),
               T(L"Press Play to start.")) +
        16.0f;
  }
  if (can_install) y = BuildMacVersions(ui, x, y + 8.0f, width) + 16.0f;
  return y;
}

}
