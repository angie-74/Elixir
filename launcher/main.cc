// Copyright 2026 Elixir Project Authors
// Licensed under the Apache License, Version 2.0
#include <windows.h>
#include <commctrl.h>
#include <objbase.h>
#include <shellapi.h>
#include <shobjidl.h>

#include <iostream>
#include <optional>
#include <string>
#include <vector>

#include "apk_tool.h"
#include "core/bundle.h"
#include "core/installer.h"
#include "core/instance.h"
#include "core/link_request.h"
#include "core/paths.h"
#include "core/notices.h"
#include "core/sha256.h"
#include "resource.h"
#include "core/process.h"
#include "core/update.h"
#include "core/util.h"
#include "core/i18n.h"
#include "platform/windows/app_user_model_id.h"
#include "ui/app.h"
#if defined(ELIXIR_HAS_WEBVIEW)
#include "webview/webview_host_windows.h"
#endif

#ifndef ELIXIR_VERSION
#define ELIXIR_VERSION "0.0.0"
#endif

int RunDesktop(elixir::launcher::ui::App& app, const std::wstring& path, const std::wstring& root,
               const std::wstring& page);

namespace {

using namespace elixir::launcher;

constexpr wchar_t kVersion[] = L"" ELIXIR_VERSION;
constexpr int kInstallCancelled = 1602;
constexpr int kInstallFailed = 1603;
constexpr int kCancelled = 1223;

struct StartFlags {
  bool install = false;
  bool settings = false;
  bool player = false;
  bool uninstall = false;
  bool quiet = false;
  bool upgrade = false;
};

bool IsFlag(std::wstring_view argument, const wchar_t* flag) {
  if (argument == flag) return true;
  return argument.size() > 1 && argument[0] == L'-' && argument.substr(1) == flag;
}

std::optional<LinkRequest> TakeLinkArgument(int argc, LPWSTR* argv) {
  std::optional<LinkRequest> request;
  for (int i = 1; argv != nullptr && i < argc; ++i) {
    if (std::wstring_view(argv[i]) != kOpenLinkFlag) continue;
    request = LinkRequest{};
    if (argc == 3 && i == 1) {
      std::wstring link = argv[2];
      SecureZeroMemory(argv[2], wcslen(argv[2]) * sizeof(wchar_t));
      WipeLinkFromCommandLine();
      *request = ParseLink(link);
      Wipe(&link);
    } else {
      WipeLinkFromCommandLine();
      for (int j = i + 1; j < argc; ++j) SecureZeroMemory(argv[j], wcslen(argv[j]) * sizeof(wchar_t));
    }
    break;
  }
  return request;
}

int RunRuntime(int argc, LPWSTR* argv) {
  UseBuiltInPrograms(ExecutablePath());
  auto paths = CurrentLauncherPaths();
  std::vector<std::wstring> args(argv + 2, argv + argc);
  bool has_root = false;
  bool has_guest = false;
  for (std::size_t i = 0; i + 1 < args.size(); ++i) {
    if (args[i] == L"--data-dir") {
      paths = LauncherPathsForDataRoot(paths.exe_dir, args[i + 1], paths.portable);
      has_root = true;
    }
    if (args[i] == L"--guest-runtime") has_guest = true;
  }
  std::wstring error;
  if (!EnsureBundledFiles(paths.bundle_dir, &error)) {
    std::wcerr << error << L'\n';
    return 1;
  }
  if (!has_root) args.insert(args.end(), {L"--data-dir", paths.data_root});
  if (!has_guest) args.insert(args.end(), {L"--guest-runtime", paths.guest_runtime_dir});
  auto command = BuildCommandLine(paths.runtime_exe, args);
  STARTUPINFOW startup{};
  startup.cb = sizeof(startup);
  PROCESS_INFORMATION process{};
  if (!CreateProcessW(paths.runtime_exe.c_str(), command.data(), nullptr, nullptr, TRUE,
                      CREATE_UNICODE_ENVIRONMENT, nullptr, nullptr, &startup, &process)) {
    std::wcerr << ErrorCause(GetLastError()) << L'\n';
    return 1;
  }
  CloseHandle(process.hThread);
  DWORD code = 1;
  if (WaitForSingleObject(process.hProcess, INFINITE) == WAIT_OBJECT_0) GetExitCodeProcess(process.hProcess, &code);
  CloseHandle(process.hProcess);
  return static_cast<int>(code);
}

int RunApkTool(int argc, LPWSTR* argv) {
  std::vector<std::string> arguments;
  for (int i = 2; i < argc; ++i) arguments.push_back(WideToUtf8(argv[i]));
  std::ios::sync_with_stdio(false);
  const int code = elixir::apk_tool::Run(arguments, std::cout, std::cerr);
  std::cout.flush();
  std::cerr.flush();
  return code;
}

int RunWindow(ui::App& app) {
  MSG message{};
  while (GetMessageW(&message, nullptr, 0, 0) > 0) {
    if (app.TranslateLaunchMenu(&message)) continue;
    TranslateMessage(&message);
    DispatchMessageW(&message);
  }
  return static_cast<int>(message.wParam);
}

ui::PromptResult Ask(ui::PromptSpec prompt) {
  ui::AppOptions options;
  options.mode = ui::AppMode::kPrompt;
  options.prompt = std::move(prompt);
  ui::App app(options);
  if (!app.Create()) return {};
  RunWindow(app);
  return app.prompt_result();
}

bool AskYesNo(const std::wstring& text) {
  ui::PromptSpec prompt;
  prompt.text = text;
  prompt.buttons = {T(L"Yes"), T(L"No")};
  return Ask(std::move(prompt)).button == 0;
}

void Tell(const std::wstring& text) {
  ui::PromptSpec prompt;
  prompt.text = text;
  prompt.buttons = {T(L"OK")};
  Ask(std::move(prompt));
}

void ShowBox(const std::wstring& text, UINT icon) {
  UINT flags = icon | MB_OK;
  if (CurrentLanguageIsRightToLeft()) flags |= MB_RTLREADING | MB_RIGHT;
  MessageBoxW(nullptr, text.c_str(), L"Elixir", flags);
}

bool StartProgram(const std::wstring& program, const std::vector<std::wstring>& arguments) {
  std::wstring command = BuildCommandLine(program, arguments);
  STARTUPINFOW startup{};
  startup.cb = sizeof(startup);
  PROCESS_INFORMATION process{};
  const std::wstring directory = ParentDirectory(program);
  if (!CreateProcessW(program.c_str(), command.data(), nullptr, nullptr, FALSE, 0, nullptr, directory.c_str(),
                      &startup, &process)) {
    return false;
  }
  AllowSetForegroundWindow(process.dwProcessId);
  CloseHandle(process.hThread);
  CloseHandle(process.hProcess);
  return true;
}

std::vector<std::wstring> ArgumentsWithout(int argc, LPWSTR* argv, const wchar_t* dropped) {
  std::vector<std::wstring> arguments;
  for (int i = 1; argv != nullptr && i < argc; ++i) {
    if (IsFlag(argv[i], dropped)) continue;
    if (std::wstring_view(argv[i]) == kWaitFlag) {
      ++i;
      continue;
    }
    arguments.emplace_back(argv[i]);
  }
  return arguments;
}

void WaitForProcess(DWORD pid) {
  if (pid == 0 || pid == GetCurrentProcessId()) return;
  HANDLE process = OpenProcess(SYNCHRONIZE, FALSE, pid);
  if (process == nullptr) return;
  WaitForSingleObject(process, 15000);
  CloseHandle(process);
}

struct NamedLock {
  HANDLE handle = nullptr;
  bool owned = false;
  explicit NamedLock(const wchar_t* name) {
    handle = CreateMutexW(nullptr, TRUE, name);
    owned = handle != nullptr && GetLastError() != ERROR_ALREADY_EXISTS;
  }
  ~NamedLock() {
    if (handle == nullptr) return;
    if (owned) ReleaseMutex(handle);
    CloseHandle(handle);
  }
};

int RunUninstall(const InstallEnvironment& environment, const std::wstring& location, bool quiet) {
  if (location.empty()) {
    if (!quiet) Tell(T(L"You must first install Elixir before uninstalling."));
    return kInstallFailed;
  }
  NamedLock lock(L"Local\\Elixir.Uninstaller");
  if (!lock.owned) {
    if (!quiet) Tell(T(L"Please wait for uninstallation to finish."));
    return 0;
  }
  bool keep_data = true;
  if (!quiet) {
    ui::PromptSpec prompt;
    prompt.heading = T(L"Uninstall Elixir");
    prompt.text = TF(L"Uninstalling will remove Elixir from your system, and automatically reconfigure the default "
                     L"Roblox launcher if it’s still installed.\n\n"
                     L"The uninstall process may not be able to fully clean up itself, so you may need to manually "
                     L"clean up leftover files where Elixir was installed.\n\n"
                     L"Elixir was installed at “{0}”.",
                     location);
    prompt.checkbox = T(L"Keep my settings and mods");
    prompt.checkbox_note =
        T(L"They’ll be kept where Elixir was installed, and will automatically be restored on a reinstall.");
    prompt.checked = true;
    prompt.buttons = {T(L"Uninstall"), T(L"Cancel")};
    const ui::PromptResult result = Ask(std::move(prompt));
    if (result.button != 0) return 0;
    keep_data = result.checked;
  }
  const std::wstring installed = InstalledExecutable(location);
  const std::vector<DWORD> running = ProcessesRunning(installed);
  if (!running.empty()) {
    if (!quiet && IsAnyRuntimeProcessRunning()) {
      ui::PromptSpec prompt;
      prompt.text =
          T(L"Roblox is currently running, but must be closed before uninstalling Elixir. Would you like to close "
          L"Roblox now?");
      prompt.buttons = {T(L"OK"), T(L"Cancel")};
      if (Ask(std::move(prompt)).button != 0) return kCancelled;
    }
    StopProcesses(running);
  }
  UninstallRequest request;
  request.location = location;
  request.keep_data = keep_data;
  UninstallElixir(request, environment);
  if (PathsEqual(ExecutablePath(), installed)) {
    StartDelayedDelete(location);
  } else {
    DeleteFileW(installed.c_str());
    RemoveDirectoryW(location.c_str());
  }
  if (!quiet) Tell(T(L"Elixir has successfully uninstalled"));
  return 0;
}

int RunInstall(const InstallEnvironment& environment, const StartFlags& flags, int argc, LPWSTR* argv) {
  NamedLock lock(L"Local\\Elixir.Installer");
  if (!lock.owned) {
    if (!flags.quiet) Tell(T(L"Please wait for installation to finish."));
    return 0;
  }
  if (flags.quiet) {
    InstallRequest request;
    request.source = ExecutablePath();
    request.location = DefaultInstallLocation(environment);
    request.version = kVersion;
    std::wstring error;
    if (!InstallElixir(request, environment, &error)) return kInstallFailed;
    StartProgram(InstalledExecutable(request.location), ArgumentsWithout(argc, argv, kQuietFlag));
    return 0;
  }
  ui::AppOptions options;
  options.mode = ui::AppMode::kInstaller;
  options.install_environment = environment;
  options.install_source = ExecutablePath();
  ui::InstallerOutcome outcome;
  {
    ui::App app(options);
    if (!app.Create()) {
      ShowBox(T(L"Elixir couldn’t open its window."), MB_ICONERROR);
      return kInstallFailed;
    }
    RunWindow(app);
    outcome = app.installer_outcome();
  }
  if (!outcome.finished) return kInstallCancelled;
  const std::wstring installed = InstalledExecutable(outcome.location);
  if (outcome.action == ui::InstallerAction::kSettings) StartProgram(installed, {kSettingsFlag});
  if (outcome.action == ui::InstallerAction::kLaunch) StartProgram(installed, {kPlayerFlag});
  return 0;
}

enum class UpgradeOutcome { kNotNeeded, kUpgraded, kDeclined, kFailed };

UpgradeOutcome HandleUpgrade(const InstallEnvironment& environment, const std::wstring& location,
                             const StartFlags& flags) {
  const std::wstring running = ExecutablePath();
  const std::wstring installed = InstalledExecutable(location);
  if (!PathIsFile(installed)) {
    return CopyFileW(running.c_str(), installed.c_str(), FALSE) ? UpgradeOutcome::kUpgraded : UpgradeOutcome::kFailed;
  }
  const UpgradeNeed need = CheckUpgrade(running, location, kVersion);
  if (!need.differs) return UpgradeOutcome::kNotNeeded;
  const bool automatic = flags.upgrade || IsAutomaticUpgradeSource(running, location, environment);
  if (need.older && !flags.quiet &&
      !AskYesNo(T(L"The version of Elixir you’ve launched is older than the version you currently have installed.\n"
                L"Issues may occur and your settings may be altered. A reinstall is recommended.\n"
                L"Are you sure you want to continue?"))) {
    return UpgradeOutcome::kDeclined;
  }
  if (!automatic && !flags.quiet &&
      !AskYesNo(T(L"The version of Elixir you’ve launched is different to the version you currently have installed.\n"
                L"Would you like to upgrade your currently installed version?"))) {
    return UpgradeOutcome::kDeclined;
  }
  std::wstring error;
  if (!UpgradeInstalledCopy(running, location, kVersion, environment, &error)) {
    if (!flags.quiet) Tell(error);
    return UpgradeOutcome::kFailed;
  }
  if (!flags.quiet && !automatic) Tell(TF(L"Elixir has been upgraded to v{0}", kVersion));
  return UpgradeOutcome::kUpgraded;
}

}

int WINAPI wWinMain(HINSTANCE, HINSTANCE, PWSTR, int) {
  {
    int mode_argc = 0;
    LPWSTR* mode_argv = CommandLineToArgvW(GetCommandLineW(), &mode_argc);
    if (mode_argv != nullptr && mode_argc >= 2) {
      const std::wstring_view mode = mode_argv[1];
      if (mode == kRuntimeModeFlag) return RunRuntime(mode_argc, mode_argv);
      if (mode == kApkToolModeFlag) return RunApkTool(mode_argc, mode_argv);
#if defined(ELIXIR_HAS_WEBVIEW)
      if (mode == elixir::kWebViewModeFlag) return elixir::WebViewHostMain(mode_argc, mode_argv);
#endif
    }
    if (mode_argv != nullptr) LocalFree(mode_argv);
  }
  SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
  HeapSetInformation(nullptr, HeapEnableTerminationOnCorruption, nullptr, 0);
  SetDefaultDllDirectories(LOAD_LIBRARY_SEARCH_DEFAULT_DIRS);
  SetCurrentProcessExplicitAppUserModelID(elixir::kAppUserModelId);

  UseBuiltInPrograms(ExecutablePath());
  ui::AppOptions options;
  options.paths = CurrentLauncherPaths();
  options.home = true;
  options.show_command = SW_HIDE;
  std::wstring initial_page;
  StartFlags flags;
  bool data_dir_given = false;
  DWORD wait_pid = 0;
  int argc = 0;
  LPWSTR* argv = CommandLineToArgvW(GetCommandLineW(), &argc);
  bool has_link = false;
  for (int i = 1; argv != nullptr && i < argc; ++i) {
    const std::wstring_view argument = argv[i];
    if (argument == kOpenLinkFlag) {
      has_link = true;
      break;
    }
    if (IsFlag(argument, kSettingsFlag)) flags.settings = true;
    if (argument == L"--install") flags.install = true;
    if (IsFlag(argument, kPlayerFlag)) flags.player = true;
    if (IsFlag(argument, kUninstallFlag)) flags.uninstall = true;
    if (IsFlag(argument, kQuietFlag)) flags.quiet = true;
    if (IsFlag(argument, kUpgradeFlag)) flags.upgrade = true;
    if (i + 1 >= argc) continue;
    if (argument == L"--data-dir") {
      options.paths = LauncherPathsForDataRoot(options.paths.exe_dir, argv[++i], options.paths.portable);
      data_dir_given = true;
    } else if (argument == L"--page") {
      initial_page = argv[++i];
    } else if (argument == kWaitFlag) {
      wait_pid = wcstoul(argv[++i], nullptr, 10);
    }
  }
  WaitForProcess(wait_pid);

  if (FAILED(CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED | COINIT_DISABLE_OLE1DDE))) return 1;
  INITCOMMONCONTROLSEX controls{sizeof(controls), ICC_STANDARD_CLASSES};
  InitCommonControlsEx(&controls);
  LoadLocalesFromResources();
  SetLanguage(ResolveLanguage(SavedLanguage(options.paths.config_file)));

  if (!data_dir_given) {
    const InstallEnvironment environment = SystemInstallEnvironment();
    const std::wstring location = RegisteredInstallLocation(environment);
    if (!location.empty()) {
      SetLanguage(ResolveLanguage(
          SavedLanguage(LauncherPathsForDataRoot(options.paths.exe_dir, location, false).config_file)));
    }
    int code = -1;
    if (flags.uninstall) {
      code = RunUninstall(environment, location, flags.quiet);
    } else if (location.empty()) {
      // Elixir is an installed app: running it without an installation opens the installer.
      code = RunInstall(environment, flags, argc, argv);
    } else {
      const std::wstring installed = InstalledExecutable(location);
      const bool here = PathsEqual(ExecutablePath(), installed);
      if (!here) {
        // A copy started from anywhere else (Downloads, a temporary update folder) installs the
        // installed copy instead of running on its own. Updates from the update staging/temp
        // folders apply without asking; manual copies ask first.
        const UpgradeOutcome upgrade = HandleUpgrade(environment, location, flags);
        if (upgrade == UpgradeOutcome::kFailed) {
          code = 1;
        } else if (upgrade == UpgradeOutcome::kDeclined) {
          code = 0;
        } else {
          code = StartProgram(installed, ArgumentsWithout(argc, argv, kUpgradeFlag)) ? 0 : 1;
        }
      }
      options.paths = LauncherPathsForDataRoot(options.paths.exe_dir, location, false);
      options.installed = here;
      if (here) EnsureInstalledLinks(location, environment);
    }
    if (code >= 0) {
      if (argv != nullptr) LocalFree(argv);
      CoUninitialize();
      return code;
    }
  }

  std::optional<LinkRequest> link = has_link ? TakeLinkArgument(argc, argv) : std::nullopt;
  if (argv != nullptr) LocalFree(argv);
  SetBundleDirectory(options.paths.bundle_dir);
  options.launch_now = !link && flags.player;
  if (initial_page == L"installation") initial_page = L"install";
  ui::Page requested_page{};
  const bool have_page = !initial_page.empty() && ui::PageFromKey(WideToUtf8(initial_page), &requested_page);

  InstanceOwner instance;
  const std::wstring instance_key = InstanceKey(options.paths.data_root);
  if (!instance.Acquire(instance_key)) {
    if (link && link->kind == LinkRequestKind::kInvalid) {
      ShowBox(T(L"This Roblox link can’t be opened in Elixir."), MB_ICONINFORMATION);
    }
    InstanceMessage message{InstanceMessageKind::kActivate, {}};
    if (link || !initial_page.empty()) {
      message = {InstanceMessageKind::kOpenPage, have_page ? ui::PageKey(requested_page) : ""};
    }
    if (link && link->kind == LinkRequestKind::kJoin) {
      message = {InstanceMessageKind::kLink, std::move(link->join)};
      link->join.clear();
    }
    InstanceReply reply = InstanceReply::kDenied;
    std::wstring error;
    const bool sent = SendToInstanceOwner(instance_key, message, 30000, &reply, &error);
    const bool was_link = message.kind == InstanceMessageKind::kLink;
    Wipe(&message.payload);
    if (!sent) {
      ShowBox(was_link ? T(L"Elixir is open but didn’t answer. Open the link again.") : T(L"Elixir is already open."),
              MB_ICONINFORMATION);
    } else if (was_link && reply != InstanceReply::kAccepted) {
      ShowBox(reply == InstanceReply::kQueueFull ? T(L"Elixir is busy. Open the link again in a moment.")
                                                 : T(L"This Roblox link can’t be opened in Elixir."),
              MB_ICONINFORMATION);
    }
    CoUninitialize();
    return 0;
  }

  {
    std::wstring bundle_error;
    if (!EnsureBundledFiles(options.paths.bundle_dir, &bundle_error)) {
      if (!flags.quiet) Tell(bundle_error);
      return 1;
    }
  }

  CleanupAfterUpdate(options.paths.exe_dir);
  if (!PathsEqual(options.paths.exe_dir, options.paths.data_root)) CleanupAfterUpdate(options.paths.data_root);

  int exit_code = 0;
  {
    ui::App app(options);
    if (!app.Create()) {
      if (link) Wipe(&link->join);
      ShowBox(T(L"Elixir couldn’t open its window."), MB_ICONERROR);
      CoUninitialize();
      return 1;
    }
    if (link) {
      app.OpenLink(std::move(*link));
      link.reset();
    }
    std::wstring listen_error;
    instance.Listen(
        [&app](const InstanceMessage& message) {
          if (message.kind != InstanceMessageKind::kLink) {
            ui::Page target{};
            if (message.kind == InstanceMessageKind::kOpenPage && !message.payload.empty() &&
                !ui::PageFromKey(message.payload, &target)) return InstanceReply::kInvalid;
            app.PostInstanceMessage(message);
            return InstanceReply::kAccepted;
          }
          std::string join = message.payload;
          std::int64_t place_id = 0;
          if (!ValidateJoinRequest(&join, &place_id)) return InstanceReply::kInvalid;
          app.PostInstanceMessage({InstanceMessageKind::kLink, std::move(join)});
          return InstanceReply::kAccepted;
        },
        &listen_error);
    std::string desktop;
    std::wstring reason;
    const std::wstring path = JoinPath(options.paths.bundle_dir, L"Elixir.Desktop.exe");
    std::string hash;
    if (!LoadResourceText(IDR_DESKTOP, &desktop) ||
        ((!Sha256File(path, &hash, nullptr) || hash != Sha256Hex(desktop)) &&
         !AtomicWriteFile(path, desktop, AtomicWriteBackup::kNone, &reason))) {
      ShowBox(L"Could not prepare the Elixir desktop. " + reason, MB_ICONERROR);
      exit_code = 1;
    } else {
      std::string().swap(desktop);
      exit_code = RunDesktop(app, path, options.paths.data_root,
                             initial_page.empty() && flags.settings ? L"graphics" : initial_page);
      if (exit_code != 0) ShowBox(L"Elixir could not start the desktop window.", MB_ICONERROR);
    }
    instance.Stop();
  }
  CoUninitialize();
  return exit_code;
}
