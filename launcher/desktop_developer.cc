// Copyright 2026 Elixir Project Authors
// Licensed under the Apache License, Version 2.0
#include "ui/app.h"

#include <algorithm>
#include <cstdio>
#include <cstring>
#include <cwchar>
#include <cwctype>
#include <filesystem>
#include <string.h>
#include <string>
#include <system_error>
#include <vector>

#include "core/link_request.h"
#include "core/paths.h"
#include "core/util.h"

namespace elixir::launcher::ui {
namespace {

constexpr std::size_t kDevOutputLimit = 64 * 1024;
constexpr std::uint64_t kDevCatLimit = 64 * 1024;
constexpr std::size_t kDevMaxLine = 8192;

struct DevMount {
  std::wstring virt;
  std::wstring real;
  bool writable = false;
};

std::vector<std::wstring> DevSplit(const std::wstring& virt) {
  std::vector<std::wstring> parts;
  std::size_t i = 0;
  while (i < virt.size()) {
    while (i < virt.size() && virt[i] == L'/') ++i;
    const std::size_t start = i;
    while (i < virt.size() && virt[i] != L'/') ++i;
    if (i > start) parts.push_back(virt.substr(start, i - start));
  }
  return parts;
}

// Lexically resolves a device path against the current directory. Device paths
// never climb above "/" and Windows path syntax is rejected.
std::wstring DevNormalize(std::wstring_view cwd, std::wstring_view input) {
  if (input.find(L'\\') != std::wstring_view::npos || input.find(L':') != std::wstring_view::npos) return {};
  std::wstring combined;
  if (input.empty()) {
    combined = std::wstring(cwd);
  } else if (input.front() == L'/') {
    combined = std::wstring(input);
  } else {
    combined = (cwd == L"/" ? std::wstring(L"/") : std::wstring(cwd) + L"/") + std::wstring(input);
  }
  std::vector<std::wstring> parts;
  for (std::wstring& part : DevSplit(combined)) {
    if (part == L".") continue;
    if (part == L"..") {
      if (!parts.empty()) parts.pop_back();
      continue;
    }
    parts.push_back(std::move(part));
  }
  std::wstring out;
  for (const auto& part : parts) {
    out += L'/';
    out += part;
  }
  return out.empty() ? std::wstring(L"/") : out;
}

struct DevFs {
  std::vector<DevMount> mounts;

  const DevMount* Match(const std::wstring& virt) const {
    const DevMount* best = nullptr;
    for (const auto& mount : mounts) {
      if (virt == mount.virt || (virt.size() > mount.virt.size() &&
                                 virt.compare(0, mount.virt.size(), mount.virt) == 0 &&
                                 virt[mount.virt.size()] == L'/')) {
        if (!best || mount.virt.size() > best->virt.size()) best = &mount;
      }
    }
    return best;
  }

  bool Resolve(const std::wstring& virt, std::wstring* real, bool* writable) const {
    const DevMount* mount = Match(virt);
    if (!mount) return false;
    std::wstring path = mount->real;
    for (const auto& part : DevSplit(virt.substr(mount->virt.size()))) path = JoinPath(path, part);
    if (real) *real = path;
    if (writable) *writable = mount->writable;
    return true;
  }

  bool IsMountRoot(const std::wstring& virt) const {
    for (const auto& mount : mounts) {
      if (mount.virt == virt) return true;
    }
    return false;
  }

  std::vector<std::wstring> VirtualChildren(const std::wstring& virt) const {
    const auto target = DevSplit(virt);
    std::vector<std::wstring> names;
    for (const auto& mount : mounts) {
      const auto parts = DevSplit(mount.virt);
      if (parts.size() <= target.size()) continue;
      bool match = true;
      for (std::size_t i = 0; i < target.size(); ++i) {
        if (parts[i] != target[i]) {
          match = false;
          break;
        }
      }
      if (!match) continue;
      if (std::find(names.begin(), names.end(), parts[target.size()]) == names.end()) {
        names.push_back(parts[target.size()]);
      }
    }
    std::sort(names.begin(), names.end(),
              [](const std::wstring& a, const std::wstring& b) { return _wcsicmp(a.c_str(), b.c_str()) < 0; });
    return names;
  }

  bool DirExists(const std::wstring& virt) const {
    if (virt == L"/" || IsMountRoot(virt)) return true;
    if (!VirtualChildren(virt).empty()) return true;
    std::wstring real;
    return Resolve(virt, &real, nullptr) && PathIsDirectory(real);
  }
};

std::vector<std::string> DevTokenize(std::string_view line, bool* ok) {
  std::vector<std::string> tokens;
  std::string current;
  bool in_word = false, single = false, dbl = false, escape = false;
  const auto flush = [&] {
    if (in_word) {
      tokens.push_back(current);
      current.clear();
      in_word = false;
    }
  };
  for (std::size_t i = 0; i < line.size(); ++i) {
    const char c = line[i];
    if (escape) {
      current.push_back(c);
      in_word = true;
      escape = false;
      continue;
    }
    if (single) {
      if (c == '\'') single = false;
      else current.push_back(c);
      in_word = true;
      continue;
    }
    if (dbl) {
      if (c == '"') {
        dbl = false;
      } else if (c == '\\' && i + 1 < line.size() &&
                 (line[i + 1] == '"' || line[i + 1] == '\\' || line[i + 1] == '$' || line[i + 1] == '`')) {
        current.push_back(line[++i]);
      } else {
        current.push_back(c);
      }
      in_word = true;
      continue;
    }
    if (c == '\\') {
      escape = true;
      in_word = true;
      continue;
    }
    if (c == '\'') {
      single = true;
      in_word = true;
      continue;
    }
    if (c == '"') {
      dbl = true;
      in_word = true;
      continue;
    }
    if (c == '>') {
      flush();
      if (i + 1 < line.size() && line[i + 1] == '>') {
        tokens.push_back(">>");
        ++i;
      } else {
        tokens.push_back(">");
      }
      continue;
    }
    if (c == ' ' || c == '\t' || c == '\r' || c == '\n') {
      flush();
      continue;
    }
    current.push_back(c);
    in_word = true;
  }
  if (single || dbl || escape) {
    *ok = false;
    return {};
  }
  flush();
  *ok = true;
  return tokens;
}

std::string DevSanitize(std::string_view text) {
  std::string out;
  out.reserve(text.size());
  for (std::size_t i = 0; i < text.size();) {
    const unsigned char c = static_cast<unsigned char>(text[i]);
    if (c == '\n' || c == '\t') {
      out.push_back(static_cast<char>(c));
      ++i;
    } else if (c == '\r') {
      ++i;
    } else if (c < 0x20 || c == 0x7f) {
      out.push_back(' ');
      ++i;
    } else if (c < 0x80) {
      out.push_back(static_cast<char>(c));
      ++i;
    } else {
      const std::size_t len = c >= 0xf0 && c <= 0xf4 ? 4 : c >= 0xe0 ? 3 : c >= 0xc2 ? 2 : 0;
      bool valid = len && i + len <= text.size();
      for (std::size_t k = 1; valid && k < len; ++k) {
        if ((static_cast<unsigned char>(text[i + k]) & 0xc0) != 0x80) valid = false;
      }
      if (valid && c == 0xe0 && static_cast<unsigned char>(text[i + 1]) < 0xa0) valid = false;
      if (valid && c == 0xed && static_cast<unsigned char>(text[i + 1]) >= 0xa0) valid = false;
      if (valid && c == 0xf0 && static_cast<unsigned char>(text[i + 1]) < 0x90) valid = false;
      if (valid && c == 0xf4 && static_cast<unsigned char>(text[i + 1]) >= 0x90) valid = false;
      if (valid) {
        out.append(text.substr(i, len));
        i += len;
      } else {
        out.push_back('?');
        ++i;
      }
    }
  }
  return out;
}

std::string DevLongLine(bool directory, std::uint64_t size, const FILETIME& modified, std::string name) {
  char prefix[160];
  const std::string when = WideToUtf8(FormatFileTimeLocal(modified));
  std::snprintf(prefix, sizeof(prefix), "%s %10llu  %s  ", directory ? "drwxr-xr-x" : "-rw-r--r--",
                static_cast<unsigned long long>(size), when.c_str());
  return std::string(prefix) + std::move(name);
}

std::string DevLongFile(const std::wstring& real, const std::wstring& name) {
  WIN32_FILE_ATTRIBUTE_DATA data{};
  if (!GetFileAttributesExW(real.c_str(), GetFileExInfoStandard, &data)) return "-rw-r--r--          -  " + WideToUtf8(name);
  const std::uint64_t size = (static_cast<std::uint64_t>(data.nFileSizeHigh) << 32) | data.nFileSizeLow;
  return DevLongLine(false, size, data.ftLastWriteTime, WideToUtf8(name));
}

bool DevListReal(const std::wstring& real, bool long_format, std::vector<std::string>* lines) {
  WIN32_FIND_DATAW data{};
  const std::wstring pattern = JoinPath(real, L"*");
  HANDLE find = FindFirstFileW(pattern.c_str(), &data);
  if (find == INVALID_HANDLE_VALUE) return GetLastError() == ERROR_FILE_NOT_FOUND;
  struct Entry {
    std::wstring name;
    bool directory;
    std::uint64_t size;
    FILETIME modified;
  };
  std::vector<Entry> entries;
  do {
    if (std::wcscmp(data.cFileName, L".") == 0 || std::wcscmp(data.cFileName, L"..") == 0) continue;
    entries.push_back(Entry{data.cFileName, (data.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) != 0,
                            (static_cast<std::uint64_t>(data.nFileSizeHigh) << 32) | data.nFileSizeLow,
                            data.ftLastWriteTime});
  } while (FindNextFileW(find, &data));
  FindClose(find);
  std::sort(entries.begin(), entries.end(), [](const Entry& a, const Entry& b) {
    return _wcsicmp(a.name.c_str(), b.name.c_str()) < 0;
  });
  if (entries.empty()) return true;
  if (long_format) {
    for (const auto& entry : entries) {
      lines->push_back(DevLongLine(entry.directory, entry.size, entry.modified, WideToUtf8(entry.name)));
    }
    return true;
  }
  std::string row;
  for (std::size_t i = 0; i < entries.size(); ++i) {
    if (i) row += "  ";
    row += WideToUtf8(entries[i].name);
  }
  lines->push_back(std::move(row));
  return true;
}

// Accepts roblox:// links, roblox.com game URLs and numeric place IDs.
LinkRequest DevParseLink(std::wstring_view input) {
  LinkRequest link = ParseLink(input);
  if (link.kind != LinkRequestKind::kInvalid) return link;
  std::string text = ToLowerAscii(TrimAscii(WideToUtf8(input)));
  for (const char* prefix : {"https://", "http://"}) {
    if (text.rfind(prefix, 0) == 0) {
      text = text.substr(std::strlen(prefix));
      break;
    }
  }
  if (text.rfind("www.", 0) == 0) text = text.substr(4);
  else if (text.rfind("m.", 0) == 0) text = text.substr(2);
  std::string place;
  const std::string games = "roblox.com/games/";
  if (text.rfind(games, 0) == 0) {
    for (std::size_t i = games.size(); i < text.size() && text[i] >= '0' && text[i] <= '9'; ++i) place.push_back(text[i]);
  } else if (!text.empty() && text.size() <= 19 && text.find_first_not_of("0123456789") == std::string::npos) {
    place = text;
  }
  if (place.empty() || place.size() > 19 || place[0] == '0') return LinkRequest{};
  return ParseLink(L"roblox://experiences/start?placeId=" + Utf8ToWide(place));
}

void DevHelp(std::vector<std::string>* out) {
  for (const char* line : {
           "Elixir ADB shell commands:",
           "  adb devices                           list connected devices",
           "  adb shell <command>                   run a shell command (the prefix is optional)",
           "  adb install [-r] <file>               verify and install an APK, APKM or XAPK",
           "  am start [-n <component>] [-d <uri>]  start Roblox, optionally joining a game link",
           "  am force-stop com.roblox.client       stop Roblox",
           "  pm list packages [-f]                 list installed packages",
           "  pm path com.roblox.client             show the installed package files",
           "  pm install <file>                     verify and install an APK, APKM or XAPK",
           "  elixir play | stop | status | install <file>",
           "Files:",
           "  ls [-l] [path]   cd [path]   pwd   cat <file>   mkdir [-p] <dir>",
           "  rm [-r] [-f] <path>   touch <file>   echo <text> [> file | >> file]",
           "Mounts: /sdcard and /data/local/tmp are writable; /data/data/com.roblox.client and",
           "  /data/app/com.roblox.client are read-only.",
           "Other: getprop [key]   uname [-a]   whoami   id   date   uptime   clear",
       }) {
    out->push_back(line);
  }
}

}  // namespace

std::string App::DesktopDeveloper(const Json& request) {
  if (request.GetString("action") != "dev-shell") {
    Json error = Json::MakeObject();
    error.Set("error", "Unknown developer action.");
    return error.Dump(-1);
  }

  std::vector<std::string> out;
  int exit_code = 0;
  bool clear = false;
  const auto finish = [&]() -> std::string {
    std::string text;
    for (const auto& line : out) {
      if (line.empty()) continue;
      text += line;
      if (!text.empty() && text.back() != '\n') text += '\n';
    }
    if (text.size() > kDevOutputLimit) {
      text.resize(kDevOutputLimit);
      text += "\n… output truncated\n";
    }
    Json result = Json::MakeObject();
    result.Set("output", text);
    result.Set("cwd", WideToUtf8(dev_cwd_));
    result.Set("exitCode", exit_code);
    if (clear) result.Set("clear", true);
    return result.Dump(-1);
  };
  const auto lower = [](const std::string& value) { return ToLowerAscii(value); };

  DevFs fs;
  const std::wstring package = Utf8ToWide(kRobloxPackage);
  fs.mounts.push_back(DevMount{L"/sdcard", JoinPath(paths_.data_root, L"sdcard"), true});
  fs.mounts.push_back(DevMount{L"/data/local/tmp", JoinPath(paths_.data_root, L"tmp"), true});
  fs.mounts.push_back(DevMount{L"/data/data/" + package, JoinPath(JoinPath(paths_.data_root, L"data"), package), false});
  fs.mounts.push_back(DevMount{L"/data/app/" + package, JoinPath(paths_.apps_dir, package), false});
  const std::wstring requested_cwd = DevNormalize(L"/", Utf8ToWide(request.GetString("cwd", "/")));
  dev_cwd_ = (!requested_cwd.empty() && fs.DirExists(requested_cwd)) ? requested_cwd : L"/";

  const std::string line = request.GetString("line");
  if (line.size() > kDevMaxLine) {
    out.push_back("Error: command is too long.");
    exit_code = 1;
    return finish();
  }
  bool tokens_ok = true;
  const std::vector<std::string> tokens = DevTokenize(line, &tokens_ok);
  if (!tokens_ok) {
    out.push_back("Syntax error: unmatched quote.");
    exit_code = 2;
    return finish();
  }
  if (tokens.empty()) return finish();

  const bool installed_ok = config_.installed.package == kRobloxPackage && config_.installed.present();
  const std::wstring installed_dir = Utf8ToWide(config_.installed.install_dir);
  const std::wstring short_component = L"com.roblox.client/.startup.LauncherAliasMain";

  const auto installed_path = [&]() {
    return L"/data/app/" + package + L"/" + std::to_wstring(config_.installed.version_code);
  };

  const auto launch_roblox = [&](const std::wstring& component, const std::string& join, bool has_join,
                                 const std::wstring& data) {
    std::string intent = "Starting: Intent { cmp=" + WideToUtf8(component);
    if (!data.empty()) intent += " dat=" + WideToUtf8(data);
    intent += " }";
    if (!RobloxReady() || !PathIsFile(paths_.runtime_exe)) {
      out.push_back(intent);
      out.push_back("Error: Roblox is not installed. Install it in Elixir or run `elixir install <file>`.");
      exit_code = 1;
      return;
    }
    if (switching_ || opening_window_ || runtime_.stopping || overlay_.open || preparing_assets_ ||
        putting_assets_back_ || play_after_roblox_install_ || PackageWorkRunning() || RobloxUpdateRunning() ||
        cache_.clearing || update_.stage == UpdateFlow::Stage::kDownloading ||
        update_.stage == UpdateFlow::Stage::kInstalling) {
      out.push_back("Error: Roblox is busy. Finish the current action and try again.");
      exit_code = 1;
      return;
    }
    out.push_back(intent);
    const bool was_running = runtime_.running;
    PlayDesktopProfile(has_join ? join : std::string());
    out.push_back(was_running ? "Sent to Roblox." : "Launched Roblox.");
  };

  const auto stop_roblox = [&]() {
    if (runtime_.running && !runtime_.stopping) StopRuntime();
    for (const auto& extra : extra_windows_) {
      if (!extra.pid) continue;
      EnumWindows(
          [](HWND window, LPARAM target) -> BOOL {
            DWORD owner = 0;
            GetWindowThreadProcessId(window, &owner);
            if (owner == static_cast<DWORD>(target)) PostMessageW(window, WM_CLOSE, 0, 0);
            return TRUE;
          },
          static_cast<LPARAM>(extra.pid));
    }
  };

  const auto start_install = [&](const std::string& token) {
    if (token.empty()) {
      out.push_back("Error: specify an APK, APKM or XAPK file.");
      exit_code = 1;
      return;
    }
    const std::wstring requested = Utf8ToWide(token);
    std::wstring real;
    if (requested.size() >= 3 && std::iswalpha(requested[0]) && requested[1] == L':' &&
        (requested[2] == L'\\' || requested[2] == L'/')) {
      real = requested;
    } else {
      const std::wstring virt = DevNormalize(dev_cwd_, requested);
      if (virt.empty() || !fs.Resolve(virt, &real, nullptr)) {
        out.push_back("Error: cannot open '" + token + "': No such file or directory");
        exit_code = 1;
        return;
      }
    }
    const std::string extension = ToLowerAscii(WideToUtf8(ExtensionOf(real)));
    if (extension != ".apk" && extension != ".apkm" && extension != ".xapk") {
      out.push_back("Error: unsupported file type. Choose an .apk, .apkm or .xapk file.");
      exit_code = 1;
      return;
    }
    if (!PathIsFile(real)) {
      out.push_back("Error: cannot open '" + token + "': No such file or directory");
      exit_code = 1;
      return;
    }
    if (!apk_.configured || !apk_.found) {
      out.push_back("Error: the Android installer component is missing.");
      exit_code = 1;
      return;
    }
    if (PackageWorkRunning() || RobloxUpdateRunning() || cache_.clearing) {
      out.push_back("Error: another installation or update is already running.");
      exit_code = 1;
      return;
    }
    roblox_update_ = {};
    install_ = {};
    install_.file = real;
    install_.size = 0;
    for (const std::wstring& file : CompanionApkFiles(real, config_.roblox.abi)) {
      WIN32_FILE_ATTRIBUTE_DATA data{};
      if (GetFileAttributesExW(file.c_str(), GetFileExInfoStandard, &data)) {
        install_.size += (static_cast<std::uint64_t>(data.nFileSizeHigh) << 32) | data.nFileSizeLow;
      }
    }
    StartValidation(config_.roblox.allow_unofficial_apks);
    out.push_back("Validating " + DevSanitize(WideToUtf8(FileNameOf(real))) + "…");
    out.push_back("Review the result under Developer → Custom Roblox APK.");
  };

  const auto status_lines = [&]() {
    out.push_back("device: elixir-x64 (Windows x86_64)");
    out.push_back("android: 14 (API 34, provided by Elixir)");
    out.push_back("roblox: " + (installed_ok ? config_.installed.version_name + " (build " +
                                                                    std::to_string(config_.installed.version_code) + ")"
                                                             : std::string("not installed")));
    std::string state = runtime_.running ? (runtime_.stopping ? "stopping" : "running") : "stopped";
    if (PackageWorkRunning()) state = "installing a package";
    else if (RobloxUpdateRunning()) state = "updating Roblox";
    else if (switching_) state = "switching versions";
    out.push_back("state: " + state);
    out.push_back("abi: x86_64");
    out.push_back("data folder: " + WideToUtf8(paths_.data_root));
  };

  // Strip an optional "adb" wrapper; "adb shell" runs the rest as a shell command.
  std::string cmd;
  std::size_t argi = 0;
  if (lower(tokens[0]) == "adb") {
    std::size_t at = 1;
    while (at < tokens.size()) {
      if (tokens[at] == "-s" || tokens[at] == "-H" || tokens[at] == "-P") {
        at += 2;
      } else if (tokens[at] == "-d" || tokens[at] == "-e") {
        ++at;
      } else {
        break;
      }
    }
    if (at >= tokens.size()) {
      out.push_back("adb: no command. Try `adb devices`, `adb shell <command>` or `adb install <file>`.");
      exit_code = 1;
      return finish();
    }
    const std::string sub = lower(tokens[at]);
    if (sub == "shell") {
      ++at;
      if (at >= tokens.size()) {
        out.push_back("This is already an interactive shell at " + WideToUtf8(dev_cwd_) + ". Type a command directly.");
        return finish();
      }
      cmd = lower(tokens[at]);
      argi = at + 1;
    } else if (sub == "devices") {
      out.push_back("List of devices attached");
      out.push_back("elixir-x64\tdevice");
      return finish();
    } else if (sub == "version") {
      out.push_back("Android Debug Bridge version 1.0.41 (Elixir shell)");
      return finish();
    } else if (sub == "get-state") {
      out.push_back("device");
      return finish();
    } else if (sub == "install") {
      cmd = "install";
      argi = at + 1;
    } else if (sub == "uninstall") {
      out.push_back("Failure [uninstall is not supported by Elixir]");
      exit_code = 1;
      return finish();
    } else {
      out.push_back("adb: unknown command " + tokens[at]);
      exit_code = 1;
      return finish();
    }
  } else {
    cmd = lower(tokens[0]);
    argi = 1;
  }

  if (cmd == "help" || (cmd == "elixir" && (argi >= tokens.size() || lower(tokens[argi]) == "help"))) {
    DevHelp(&out);
  } else if (cmd == "clear" || cmd == "cls") {
    clear = true;
  } else if (cmd == "exit" || cmd == "logout") {
    out.push_back("This shell runs inside Elixir. Close the Elixir window to exit.");
  } else if (cmd == "sh" || cmd == "bash") {
    out.push_back("This is already an interactive shell. Type a command directly.");
  } else if (cmd == "pwd") {
    out.push_back(WideToUtf8(dev_cwd_));
  } else if (cmd == "cd") {
    const std::wstring target = argi < tokens.size() ? Utf8ToWide(tokens[argi]) : std::wstring(L"/");
    const std::wstring virt = DevNormalize(dev_cwd_, target);
    if (virt.empty() || !fs.DirExists(virt)) {
      out.push_back("cd: " + DevSanitize(WideToUtf8(target)) + ": No such file or directory");
      exit_code = 1;
    } else {
      dev_cwd_ = virt;
    }
  } else if (cmd == "ls") {
    bool long_format = false;
    std::vector<std::string> operands;
    for (std::size_t i = argi; i < tokens.size(); ++i) {
      const std::string& token = tokens[i];
      if (token.size() > 1 && token[0] == '-') {
        for (std::size_t k = 1; k < token.size(); ++k) {
          if (token[k] == 'l') long_format = true;
          else if (token[k] != 'a' && token[k] != '1') {
            out.push_back("ls: invalid option -- '" + std::string(1, token[k]) + "'");
            exit_code = 1;
            return finish();
          }
        }
      } else {
        operands.push_back(token);
      }
    }
    if (operands.empty()) operands.push_back(".");
    for (const std::string& operand : operands) {
      const std::wstring virt = DevNormalize(dev_cwd_, Utf8ToWide(operand));
      std::wstring real;
      bool writable = false;
      const bool mapped = !virt.empty() && fs.Resolve(virt, &real, &writable);
      if (mapped && PathIsFile(real)) {
        out.push_back(long_format ? DevLongFile(real, FileNameOf(real)) : WideToUtf8(FileNameOf(real)));
        continue;
      }
      if (mapped && PathIsDirectory(real)) {
        if (operands.size() > 1) out.push_back(operand + ":");
        std::vector<std::string> lines;
        DevListReal(real, long_format, &lines);
        out.insert(out.end(), lines.begin(), lines.end());
        continue;
      }
      if (!mapped) {
        const auto children = fs.VirtualChildren(virt);
        if (!children.empty()) {
          if (operands.size() > 1) out.push_back(operand + ":");
          if (long_format) {
            for (const auto& child : children) out.push_back("drwxr-xr-x          -  " + WideToUtf8(child));
          } else {
            std::string row;
            for (std::size_t k = 0; k < children.size(); ++k) {
              if (k) row += "  ";
              row += WideToUtf8(children[k]);
            }
            out.push_back(row);
          }
          continue;
        }
      }
      if (mapped && fs.IsMountRoot(virt)) {
        if (operands.size() > 1) out.push_back(operand + ":");
        continue;
      }
      out.push_back("ls: " + operand + ": No such file or directory");
      exit_code = 1;
    }
  } else if (cmd == "cat") {
    if (argi >= tokens.size()) {
      out.push_back("cat: missing operand");
      exit_code = 1;
    }
    for (std::size_t i = argi; i < tokens.size(); ++i) {
      const std::wstring virt = DevNormalize(dev_cwd_, Utf8ToWide(tokens[i]));
      std::wstring real;
      if (virt.empty() || !fs.Resolve(virt, &real, nullptr) || !PathIsFile(real)) {
        out.push_back("cat: " + tokens[i] + ": No such file or directory");
        exit_code = 1;
        continue;
      }
      std::string data;
      std::wstring error;
      if (!ReadFileBytes(real, &data, &error, kDevCatLimit + 1)) {
        out.push_back("cat: " + tokens[i] + ": " + (error.empty() ? "Cannot read file" : WideToUtf8(error)));
        exit_code = 1;
        continue;
      }
      bool truncated = false;
      if (data.size() > kDevCatLimit) {
        data.resize(kDevCatLimit);
        truncated = true;
      }
      std::string clean = DevSanitize(data);
      while (!clean.empty() && clean.back() == '\n') clean.pop_back();
      if (truncated) clean += "\n… (truncated)";
      out.push_back(clean);
    }
  } else if (cmd == "mkdir") {
    bool parents = false;
    std::vector<std::string> operands;
    for (std::size_t i = argi; i < tokens.size(); ++i) {
      if (tokens[i] == "-p") parents = true;
      else if (!tokens[i].empty() && tokens[i][0] == '-') {
        out.push_back("mkdir: invalid option -- '" + tokens[i] + "'");
        exit_code = 1;
        return finish();
      } else operands.push_back(tokens[i]);
    }
    if (operands.empty()) {
      out.push_back("mkdir: missing operand");
      exit_code = 1;
    }
    for (const std::string& operand : operands) {
      const std::wstring virt = DevNormalize(dev_cwd_, Utf8ToWide(operand));
      std::wstring real;
      bool writable = false;
      if (virt.empty() || !fs.Resolve(virt, &real, &writable) || !writable) {
        out.push_back("mkdir: '" + operand + "': Permission denied");
        exit_code = 1;
        continue;
      }
      if (PathIsDirectory(real)) {
        if (!parents) {
          out.push_back("mkdir: '" + operand + "': File exists");
          exit_code = 1;
        }
        continue;
      }
      std::error_code ec;
      if (parents) {
        std::filesystem::create_directories(std::filesystem::path(real), ec);
      } else {
        std::filesystem::create_directory(std::filesystem::path(real), ec);
      }
      if (ec) {
        out.push_back("mkdir: '" + operand + "': " + ec.message());
        exit_code = 1;
      }
    }
  } else if (cmd == "rm") {
    bool recursive = false, force = false;
    std::vector<std::string> operands;
    for (std::size_t i = argi; i < tokens.size(); ++i) {
      const std::string& token = tokens[i];
      if (token.size() > 1 && token[0] == '-') {
        for (std::size_t k = 1; k < token.size(); ++k) {
          if (token[k] == 'r' || token[k] == 'R') recursive = true;
          else if (token[k] == 'f') force = true;
          else {
            out.push_back("rm: invalid option -- '" + std::string(1, token[k]) + "'");
            exit_code = 1;
            return finish();
          }
        }
      } else {
        operands.push_back(token);
      }
    }
    if (operands.empty()) {
      if (!force) {
        out.push_back("rm: missing operand");
        exit_code = 1;
      }
    }
    for (const std::string& operand : operands) {
      const std::wstring virt = DevNormalize(dev_cwd_, Utf8ToWide(operand));
      std::wstring real;
      bool writable = false;
      if (virt.empty() || fs.IsMountRoot(virt) || !fs.Resolve(virt, &real, &writable) || !writable) {
        out.push_back("rm: '" + operand + "': Permission denied");
        exit_code = 1;
        continue;
      }
      const DWORD attributes = GetFileAttributesW(real.c_str());
      if (attributes == INVALID_FILE_ATTRIBUTES) {
        if (!force) {
          out.push_back("rm: '" + operand + "': No such file or directory");
          exit_code = 1;
        }
        continue;
      }
      if (attributes & FILE_ATTRIBUTE_DIRECTORY) {
        if (!recursive) {
          out.push_back("rm: '" + operand + "': Is a directory");
          exit_code = 1;
          continue;
        }
        DeleteDirectoryTree(real);
      } else if (!DeleteFileEntry(real, attributes)) {
        out.push_back("rm: '" + operand + "': Could not remove");
        exit_code = 1;
      }
    }
  } else if (cmd == "touch") {
    if (argi >= tokens.size()) {
      out.push_back("touch: missing operand");
      exit_code = 1;
    }
    for (std::size_t i = argi; i < tokens.size(); ++i) {
      const std::wstring virt = DevNormalize(dev_cwd_, Utf8ToWide(tokens[i]));
      std::wstring real;
      bool writable = false;
      if (virt.empty() || !fs.Resolve(virt, &real, &writable) || !writable) {
        out.push_back("touch: '" + tokens[i] + "': Permission denied");
        exit_code = 1;
        continue;
      }
      HANDLE handle = CreateFileW(real.c_str(), FILE_WRITE_ATTRIBUTES,
                                  FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr, OPEN_ALWAYS,
                                  FILE_ATTRIBUTE_NORMAL, nullptr);
      if (handle == INVALID_HANDLE_VALUE) {
        out.push_back("touch: '" + tokens[i] + "': " + WideToUtf8(Win32ErrorText(GetLastError())));
        exit_code = 1;
      } else {
        CloseHandle(handle);
      }
    }
  } else if (cmd == "echo") {
    std::size_t redirect = tokens.size();
    for (std::size_t i = argi; i < tokens.size(); ++i) {
      if (tokens[i] == ">" || tokens[i] == ">>") {
        redirect = i;
        break;
      }
    }
    std::string text;
    for (std::size_t i = argi; i < redirect; ++i) {
      if (i > argi) text += ' ';
      text += tokens[i];
    }
    text = DevSanitize(text);
    if (redirect == tokens.size()) {
      out.push_back(text);
    } else if (redirect + 1 >= tokens.size()) {
      out.push_back("echo: missing file operand after '" + tokens[redirect] + "'");
      exit_code = 1;
    } else {
      const bool append = tokens[redirect] == ">>";
      const std::string& target = tokens[redirect + 1];
      const std::wstring virt = DevNormalize(dev_cwd_, Utf8ToWide(target));
      std::wstring real;
      bool writable = false;
      if (virt.empty() || !fs.Resolve(virt, &real, &writable) || !writable) {
        out.push_back("echo: '" + target + "': Permission denied");
        exit_code = 1;
      } else {
        std::string content;
        if (append && PathIsFile(real)) ReadFileBytes(real, &content, nullptr, kDevCatLimit);
        content += text;
        content += '\n';
        std::wstring error;
        if (!AtomicWriteFile(real, content, AtomicWriteBackup::kNone, &error)) {
          out.push_back("echo: '" + target + "': " + (error.empty() ? "Cannot write file" : WideToUtf8(error)));
          exit_code = 1;
        }
      }
    }
  } else if (cmd == "whoami") {
    out.push_back("shell");
  } else if (cmd == "id") {
    out.push_back("uid=2000(shell) gid=2000(shell) groups=2000(shell)");
  } else if (cmd == "uname") {
    bool all = false;
    char option = 0;
    for (std::size_t i = argi; i < tokens.size(); ++i) {
      if (tokens[i] == "-a") all = true;
      else if (tokens[i] == "-r") option = 'r';
      else if (tokens[i] == "-m") option = 'm';
      else if (tokens[i] == "-n") option = 'n';
      else if (tokens[i] == "-s") option = 's';
    }
    if (all) out.push_back("Linux elixir 6.8.0-elixir #1 SMP PREEMPT_DYNAMIC x86_64 Elixir");
    else if (option == 'r') out.push_back("6.8.0-elixir");
    else if (option == 'm') out.push_back("x86_64");
    else if (option == 'n') out.push_back("elixir");
    else out.push_back("Linux");
  } else if (cmd == "getprop") {
    struct Prop {
      const char* key;
      const char* value;
    };
    static const Prop kProps[] = {
        {"ro.product.model", "Elixir x86_64"},
        {"ro.product.brand", "Elixir"},
        {"ro.product.manufacturer", "Elixir"},
        {"ro.product.device", "elixir"},
        {"ro.product.name", "elixir_x86_64"},
        {"ro.product.cpu.abi", "x86_64"},
        {"ro.product.cpu.abilist", "x86_64"},
        {"ro.build.version.release", "14"},
        {"ro.build.version.sdk", "34"},
        {"ro.build.type", "userdebug"},
        {"ro.build.tags", "dev-keys"},
        {"ro.debuggable", "1"},
        {"ro.serialno", "elixir-x64"},
        {"ro.hardware", "elixir"},
        {"ro.kernel.qemu", "0"},
    };
    if (argi >= tokens.size()) {
      for (const auto& prop : kProps) out.push_back(std::string("[") + prop.key + "]: [" + prop.value + "]");
    } else {
      const std::string& key = tokens[argi];
      for (const auto& prop : kProps) {
        if (key == prop.key) {
          out.push_back(prop.value);
          break;
        }
      }
    }
  } else if (cmd == "date") {
    SYSTEMTIME now{};
    GetLocalTime(&now);
    static constexpr const char* kDays[] = {"Sun", "Mon", "Tue", "Wed", "Thu", "Fri", "Sat"};
    static constexpr const char* kMonths[] = {"Jan", "Feb", "Mar", "Apr", "May", "Jun",
                                              "Jul", "Aug", "Sep", "Oct", "Nov", "Dec"};
    char text[64];
    std::snprintf(text, sizeof(text), "%s %s %2u %02u:%02u:%02u %04u",
                  kDays[now.wDayOfWeek % 7], kMonths[(now.wMonth + 11) % 12], static_cast<unsigned>(now.wDay),
                  static_cast<unsigned>(now.wHour), static_cast<unsigned>(now.wMinute),
                  static_cast<unsigned>(now.wSecond), static_cast<unsigned>(now.wYear));
    out.push_back(text);
  } else if (cmd == "uptime") {
    const unsigned long long total = GetTickCount64() / 1000;
    const unsigned long long days = total / 86400;
    const unsigned long long hours = (total % 86400) / 3600;
    const unsigned long long minutes = (total % 3600) / 60;
    const unsigned long long seconds = total % 60;
    char text[96];
    std::snprintf(text, sizeof(text), "up %llu days, %02llu:%02llu:%02llu", days, hours, minutes, seconds);
    out.push_back(text);
  } else if (cmd == "install" || (cmd == "elixir" && argi < tokens.size() && lower(tokens[argi]) == "install")) {
    std::size_t start = cmd == "install" ? argi : argi + 1;
    std::string path;
    for (std::size_t i = start; i < tokens.size(); ++i) {
      if (!tokens[i].empty() && tokens[i][0] == '-') continue;
      path = tokens[i];
      break;
    }
    start_install(path);
  } else if (cmd == "pm") {
    const std::string sub = argi < tokens.size() ? lower(tokens[argi]) : "";
    if (sub == "list" && argi + 1 < tokens.size() && lower(tokens[argi + 1]) == "packages") {
      bool full = false;
      std::string filter;
      for (std::size_t i = argi + 2; i < tokens.size(); ++i) {
        if (tokens[i] == "-f") full = true;
        else if (tokens[i].size() > 1 && tokens[i][0] == '-') continue;
        else filter = tokens[i];
      }
      if (installed_ok && (filter.empty() || std::string(kRobloxPackage).find(filter) != std::string::npos)) {
        const std::string name = kRobloxPackage;
        if (full) out.push_back("package:" + WideToUtf8(installed_path()) + "/base.apk=" + name);
        else out.push_back("package:" + name);
      }
    } else if (sub == "path") {
      const std::string name = argi + 1 < tokens.size() ? tokens[argi + 1] : "";
      if (name != kRobloxPackage || !installed_ok) {
        out.push_back("Error: package " + (name.empty() ? std::string(kRobloxPackage) : name) + " was not found.");
        exit_code = 1;
      } else {
        out.push_back("package:" + WideToUtf8(installed_path()) + "/base.apk");
        if (PathIsFile(JoinPath(installed_dir, L"split_config.x86_64.apk")))
          out.push_back("package:" + WideToUtf8(installed_path()) + "/split_config.x86_64.apk");
      }
    } else if (sub == "install") {
      std::string path;
      for (std::size_t i = argi + 1; i < tokens.size(); ++i) {
        if (!tokens[i].empty() && tokens[i][0] == '-') continue;
        path = tokens[i];
        break;
      }
      start_install(path);
    } else {
      out.push_back("pm: unknown command '" + sub + "'. Try `pm list packages`, `pm path com.roblox.client` or `pm install <file>`.");
      exit_code = 1;
    }
  } else if (cmd == "am") {
    const std::string sub = argi < tokens.size() ? lower(tokens[argi]) : "";
    if (sub == "start") {
      std::wstring component;
      std::wstring data_uri;
      std::wstring package_filter;
      bool has_start_target = false;
      for (std::size_t i = argi + 1; i < tokens.size(); ++i) {
        const std::string& arg = tokens[i];
        if (arg == "-n" || arg == "-d" || arg == "-a" || arg == "-p" || arg == "-c" || arg == "-f" || arg == "-t") {
          if (i + 1 >= tokens.size()) {
            out.push_back("Error: option " + arg + " requires a value.");
            exit_code = 1;
            return finish();
          }
          const std::string& value = tokens[++i];
          if (arg == "-n") {
            component = Utf8ToWide(value);
            has_start_target = true;
          } else if (arg == "-d") {
            data_uri = Utf8ToWide(value);
            has_start_target = true;
          } else if (arg == "-p") {
            package_filter = Utf8ToWide(value);
            has_start_target = true;
          }
        } else if (arg == "--es" || arg == "--ez" || arg == "--ei" || arg == "--el" || arg == "--esa" || arg == "--esn") {
          if (i + 2 >= tokens.size()) {
            out.push_back("Error: option " + arg + " requires two values.");
            exit_code = 1;
            return finish();
          }
          i += 2;
        } else if (arg == "--activity-clear-top" || arg == "--activity-clear-task" || arg == "--activity-new-task" ||
                   arg == "--activity-no-user-action" || arg == "-W" || arg == "-S") {
          continue;
        } else if (!arg.empty() && arg[0] == '-') {
          out.push_back("Error: unknown option " + arg);
          exit_code = 1;
          return finish();
        }
      }
      if (!has_start_target) {
        out.push_back("Usage: am start [-n <package>/<activity>] [-a <action>] [-d <uri>] [-p <package>]");
        exit_code = 1;
        return finish();
      }
      if (!component.empty()) {
        const std::size_t slash = component.find(L'/');
        if (slash == std::wstring::npos || slash + 1 >= component.size()) {
          out.push_back("Error: bad component name: " + WideToUtf8(component));
          exit_code = 1;
          return finish();
        }
        const std::wstring pkg = component.substr(0, slash);
        std::wstring activity = component.substr(slash + 1);
        if (activity.front() == L'.') activity = pkg + activity;
        const bool known = pkg == package && activity == L"com.roblox.client.startup.LauncherAliasMain";
        if (!known) {
          out.push_back("Starting: Intent { cmp=" + WideToUtf8(component) + " }");
          out.push_back("Error type 3");
          out.push_back("Error: Activity class {" + WideToUtf8(component) + "} does not exist.");
          exit_code = 1;
          return finish();
        }
      } else if (!package_filter.empty() && package_filter != package) {
        out.push_back("Starting: Intent { }");
        out.push_back("Error type 3");
        out.push_back("Error: package " + WideToUtf8(package_filter) + " does not exist.");
        exit_code = 1;
        return finish();
      }
      std::string join;
      bool has_join = false;
      if (!data_uri.empty()) {
        LinkRequest link = DevParseLink(data_uri);
        if (link.kind == LinkRequestKind::kInvalid) {
          out.push_back("Error: unsupported intent URI: " + DevSanitize(WideToUtf8(data_uri)));
          exit_code = 1;
          return finish();
        }
        if (link.kind == LinkRequestKind::kJoin) {
          join = std::move(link.join);
          has_join = true;
        } else {
          Wipe(&link.join);
        }
      }
      launch_roblox(component.empty() ? short_component : component, join, has_join, data_uri);
    } else if (sub == "force-stop" || sub == "kill") {
      const std::string name = argi + 1 < tokens.size() ? tokens[argi + 1] : "";
      if (name != kRobloxPackage) {
        out.push_back("Error: package " + (name.empty() ? std::string(kRobloxPackage) : name) + " was not found.");
        exit_code = 1;
      } else {
        stop_roblox();
      }
    } else if (sub == "broadcast") {
      out.push_back("Error: am broadcast is not supported by Elixir.");
      exit_code = 1;
    } else {
      out.push_back("am: unknown command '" + sub + "'. Try `am start -n com.roblox.client/.startup.LauncherAliasMain` or `am force-stop com.roblox.client`.");
      exit_code = 1;
    }
  } else if (cmd == "elixir") {
    const std::string sub = argi < tokens.size() ? lower(tokens[argi]) : "";
    if (sub.empty() || sub == "help") {
      DevHelp(&out);
    } else if (sub == "status") {
      status_lines();
    } else if (sub == "play") {
      launch_roblox(short_component, std::string(), false, L"");
    } else if (sub == "stop") {
      if (runtime_.running) {
        stop_roblox();
        out.push_back("Stopping Roblox.");
      } else {
        out.push_back("Roblox is not running.");
      }
    } else {
      out.push_back("elixir: unknown command '" + tokens[argi] + "'. Try `help`.");
      exit_code = 1;
    }
  } else {
    out.push_back(DevSanitize(tokens[0]) + ": command not found");
    exit_code = 127;
  }
  return finish();
}

}  // namespace elixir::launcher::ui
