#include "ui/app.h"

#include <algorithm>
#include <filesystem>

namespace elixir::launcher::ui {
namespace {

std::string InstallError(std::string_view message) {
  Json result = Json::MakeObject();
  result.Set("error", message);
  return result.Dump(-1);
}

std::string ShortText(std::string_view text, std::size_t limit) {
  if (text.size() <= limit) return std::string(text);
  while (limit && (static_cast<unsigned char>(text[limit]) & 0xc0) == 0x80) --limit;
  return std::string(text.substr(0, limit)) + "…";
}

}

std::string App::DesktopInstall(const Json& request) {
  using Local = InstallFlow::Stage;
  using Launcher = UpdateFlow::Stage;
  using Versions = RobloxVersionList::Stage;
  const auto action = request.GetString("action");
  const bool compact = request.GetBool("compact", false);
  const auto* target = request.Find("code");
  const auto code = target && target->is_integer() ? target->AsInt(0) : 0;
  const auto& current = config_.installed;
  const auto& previous = config_.roblox.previous;
  const auto& list = roblox_list_.list;
  const auto can_validate = apk_.configured && apk_.found;
  const auto can_download = RobloxUpdatePossible();
  const auto active = [&] {
    return RobloxUpdateRunning() || PackageWorkRunning() || cache_.clearing || preparing_assets_ ||
           putting_assets_back_ || update_.stage == Launcher::kDownloading || update_.stage == Launcher::kInstalling;
  };
  const auto cancellation = [&]() -> std::shared_ptr<std::atomic<bool>> {
    if (RobloxUpdateRunning()) return roblox_update_.cancel;
    if (install_.stage == Local::kValidating || install_.stage == Local::kInstalling) return install_.cancel;
    if (update_.stage == Launcher::kDownloading) return update_.cancel;
    return {};
  };
  const auto& metadata = install_.validation.metadata;
  const auto validated = [&] {
    return install_.stage == Local::kValidated && install_.validation.ok && metadata.signature_verified &&
           metadata.package == kRobloxPackage && metadata.abi == config_.roblox.abi &&
           (metadata.local_sha256.empty() || config_.roblox.allow_unofficial_apks) &&
           metadata.HasSelectedEngine() && metadata.version_code > 0;
  };
  if (action != "install-read") {
    if (!hwnd_) return InstallError("The launcher is still starting.");
    if (action != "install-abi" && request.GetString("abi", config_.roblox.abi) != config_.roblox.abi)
      return InstallError("The architecture changed. Refresh Installation before continuing.");
    if (action == "install-versions") {
      roblox_list_.asked = true;
      LoadRobloxVersions();
    } else if (action == "install-releases") {
      CheckForUpdates(request.GetBool("fresh", false));
    } else if (action == "install-cancel") {
      const auto cancel = cancellation();
      if (!cancel) return InstallError("There is no download or installation to cancel.");
      cancel->store(true);
    } else if (active()) {
      return InstallError("Wait for the current installation to finish.");
    } else if (action == "install-local-policy") {
      const auto* enabled = request.Find("enabled");
      if (!enabled || !enabled->is_bool()) return InstallError("Choose whether to allow unofficial APKs.");
      LauncherConfig next = config_;
      next.roblox.allow_unofficial_apks = enabled->AsBool(false);
      std::wstring reason;
      if (!store_.Save(next, &reason)) return InstallError(WideToUtf8(reason));
      config_ = std::move(next);
      save_error_.clear();
      install_ = {};
      Invalidate();
    } else if (action == "install-abi") {
      if (staged_roblox_ || opening_window_ || runtime_.stopping || pending_join_ || play_after_roblox_install_ ||
          launch_progress_.open() || !desktop_progress_.empty() || account_picker_.open() || AccountMenuOpen() ||
          HasPlayWindows() || RuntimeRunningNow()) {
        return InstallError("Close all Roblox windows before switching architectures.");
      }
      const auto desired = request.GetString("abi");
      if (desired != config_.roblox.abi) {
        LauncherConfig next = config_;
        if (!SelectAndroidAbi(next, desired)) return InstallError("This architecture is unavailable in this build.");
        std::wstring reason;
        if (!store_.Save(next, &reason)) return InstallError(WideToUtf8(reason));
        config_ = std::move(next);
        save_error_.clear();
        if (roblox_list_.cancel) roblox_list_.cancel->store(true);
        if (roblox_version_.pending) roblox_version_.pending->store(true);
        roblox_list_ = {};
        roblox_version_ = {};
        roblox_update_ = {};
        install_ = {};
        roblox_list_.asked = true;
        LoadRobloxVersions();
        Invalidate();
      }
    } else if (action == "install-version" || action == "install-latest") {
      if (!can_download) return InstallError("Roblox downloads are unavailable. Choose a local APK.");
      const RobloxRelease* release = nullptr;
      if (action == "install-version") {
        if (roblox_list_.stage != Versions::kListed || !list.ok || code <= 0)
          return InstallError("Refresh the Roblox version list and select a release.");
        const auto it = std::find_if(list.releases.begin(), list.releases.end(),
                                     [code](const auto& candidate) { return candidate.version_code == code; });
        if (it == list.releases.end()) return InstallError("That Roblox version is no longer listed.");
        if (code == current.version_code && current.local_sha256.empty())
          return InstallError("That Roblox version is already installed.");
        release = &*it;
      }
      install_ = {};
      StartRobloxUpdate(false, release);
    } else if (action == "install-validate") {
      const auto file = Utf8ToWide(request.GetString("path"));
      const auto extension = ExtensionOf(file);
      if (file.empty() || file.find(L'\0') != std::wstring::npos || !std::filesystem::path(file).is_absolute() ||
          file.size() < 3 || file[1] != L':' || file.find(L':', 2) != std::wstring::npos ||
          (extension != L".apk" && extension != L".apkm" && extension != L".xapk"))
        return InstallError("Choose a local APK, APKM or XAPK file.");
      if (!can_validate) return InstallError("The Android installer is missing.");
      if (!PathIsFile(file)) return InstallError("The selected package is no longer available.");
      roblox_update_ = {};
      install_ = {};
      install_.file = file;
      StartValidation(config_.roblox.allow_unofficial_apks);
    } else if (action == "install-local") {
      if (!validated() || code != metadata.version_code)
        return InstallError("Verify the selected Roblox package before installing it.");
      const auto accepted = request.GetString("approvedSha256");
      if (!metadata.local_sha256.empty() && accepted != metadata.local_sha256)
        return InstallError("Confirm this exact unofficial APK before installing it.");
      StartInstall(accepted);
    } else if (action == "install-rollback") {
      if (!current.present() || !previous.present() || current.package != kRobloxPackage ||
          previous.package != kRobloxPackage || code <= 0 || code != previous.version_code)
        return InstallError("The previous Roblox version has changed. Refresh before rolling back.");
      RollBackRoblox();
      if (!switching_) return InstallError(WideToUtf8(toast_));
      install_ = {};
      roblox_update_ = {};
    } else if (action == "install-update") {
      if (!options_.installed) return InstallError("Install Elixir before using launcher updates.");
      if (update_.stage != Launcher::kAvailable) return InstallError("Check for an Elixir update first.");
      if (runtime_.running || RuntimeRunningNow()) return InstallError("Close Roblox before updating Elixir.");
      DownloadUpdate();
    } else {
      return InstallError("Unknown installation action.");
    }
  }

  Json result = Json::MakeObject();
  result.Set("abi", config_.roblox.abi);
  result.Set("armAvailable", Arm64Available());
  result.Set("installed", current.version_name);
  result.Set("code", current.version_code);
  result.Set("previous", previous.version_name);
  result.Set("previousCode", previous.version_code);
  result.Set("previousRestoresData", !config_.roblox.previous_snapshot.empty());
  result.Set("staged", staged_roblox_ ? staged_roblox_->version_name : "");
  result.Set("stagedCode", staged_roblox_ ? staged_roblox_->version_code : 0);
  result.Set("running", HasPlayWindows() || runtime_.running || (hwnd_ && RuntimeRunning()));
  result.Set("autoUpdate", config_.roblox.auto_update);
  result.Set("allowLocalApks", config_.roblox.allow_unofficial_apks);
  result.Set("installedUnofficial", !current.local_sha256.empty());
  result.Set("busy", active());
  const auto cancel = cancellation();
  result.Set("canCancel", cancel && !cancel->load());
  result.Set("canDownload", can_download);
  result.Set("canValidate", can_validate);
  result.Set("file", WideToUtf8(FileNameOf(install_.file)));
  result.Set("validated", validated() ? metadata.version_name : "");
  result.Set("validatedCode", validated() ? metadata.version_code : 0);
  result.Set("validatedUnofficial", validated() && !metadata.local_sha256.empty());
  result.Set("validatedSigner", validated() ? metadata.signer_sha256 : "");
  result.Set("validatedSha256", validated() ? metadata.local_sha256 : "");
  std::string status = WideToUtf8(toast_);
  std::string problem;
  int percent = -1;
  if (switching_) {
    status = "Switching Roblox versions…";
  } else if (RobloxUpdateRunning()) {
    status = WideToUtf8(RobloxUpdateStatus());
    percent = roblox_update_.percent;
  } else if (install_.stage == Local::kValidating || install_.stage == Local::kInstalling) {
    status = install_.stage == Local::kValidating ? "Checking the package…" : "Installing Roblox…";
    percent = install_.progress.percent;
  } else if (roblox_update_.stage == RobloxUpdateFlow::Stage::kFailed) {
    problem = WideToUtf8(roblox_update_.error);
  } else if (install_.stage == Local::kRejected) {
    problem = WideToUtf8(install_.validation.error);
  } else if (install_.stage == Local::kInstallFailed) {
    problem = WideToUtf8(install_.install.error);
  } else if (install_.stage == Local::kValidated && !validated()) {
    problem = config_.roblox.abi == "arm64-v8a" ? "Choose a Roblox package with the ARM64 engine."
                                                : "Choose a Roblox package with the x86_64 engine.";
  }
  if (cancel && cancel->load()) status = "Cancelling…";
  result.Set("status", ShortText(status, 2048));
  result.Set("problem", ShortText(problem, 2048));
  result.Set("progress", std::clamp(percent, -1, 100));
  result.Set("versionsLoading", roblox_list_.stage == Versions::kLoading);
  result.Set("versionsError", ShortText(WideToUtf8(list.error), 2048));
  result.Set("pinned", list.pinned);

  const char* stage = "idle";
  switch (update_.stage) {
    case Launcher::kIdle: break;
    case Launcher::kChecking: stage = "checking"; break;
    case Launcher::kUpToDate: stage = "current"; break;
    case Launcher::kAvailable: stage = "available"; break;
    case Launcher::kDownloading: stage = "downloading"; break;
    case Launcher::kInstalling: stage = "installing"; break;
    case Launcher::kFailed: stage = "failed"; break;
  }
  result.Set("launcherStage", stage);
  result.Set("currentVersion", ELIXIR_VERSION);
  result.Set("launcherInstalled", options_.installed);
  result.Set("launcherAutoUpdate", config_.updates.auto_update);
  const bool target_known = update_.stage == Launcher::kAvailable || update_.stage == Launcher::kDownloading ||
                            update_.stage == Launcher::kInstalling;
  result.Set("launcherVersion", target_known ? update_.manifest.version : "");
  result.Set("launcherError", ShortText(WideToUtf8(update_.error), 2048));
  const auto progress = update_.stage == Launcher::kDownloading && update_.total
                            ? static_cast<int>(100.0 * std::min(update_.done, update_.total) / update_.total)
                            : -1;
  result.Set("launcherProgress", progress);
  if (compact) return result.Dump(-1);
  Json versions = Json::MakeArray();
  for (const auto& release : list.releases) {
    Json row = Json::MakeObject();
    row.Set("name", release.version_name);
    row.Set("code", release.version_code);
    row.Set("date", release.published_at.substr(0, 10));
    row.Set("bytes", static_cast<std::int64_t>(release.TotalSize()));
    versions.Push(std::move(row));
  }
  result.Set("versions", std::move(versions));
  Json history = Json::MakeArray();
  for (const auto& release : releases_.list) {
    Json row = Json::MakeObject();
    row.Set("version", release.version);
    row.Set("name", ShortText(release.name, 256));
    row.Set("date", release.published);
    row.Set("notes", ShortText(release.notes, 16384));
    row.Set("installed", CompareVersions(release.version, ELIXIR_VERSION) == 0);
    row.Set("prerelease", release.prerelease);
    history.Push(std::move(row));
  }
  result.Set("releases", std::move(history));
  const auto response = result.Dump(-1);
  if (response.size() > (1u << 20)) return InstallError("The version list is too large. Try refreshing.");
  return response;
}

}
