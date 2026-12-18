// Copyright 2026 Elixir Project Authors
// Licensed under the Apache License, Version 2.0

#include "core/apk_component.h"

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <optional>

#include "core/json.h"
#include "core/paths.h"
#include "update/apk_abi.h"
#include "core/process.h"
#include "core/sha256.h"
#include "core/util.h"
#include "core/i18n.h"

namespace elixir::launcher {

namespace {

constexpr DWORD kToolTimeoutMs = 10 * 60 * 1000;
namespace apk = mocktail::update;

constexpr wchar_t kComponentBroken[] = ELIXIR_TR(L"Part of Elixir isn’t working. Reinstall Elixir and try again.");
constexpr wchar_t kNotRoblox[] = ELIXIR_TR(L"The file isn’t Roblox, or it’s damaged.");
constexpr wchar_t kNotOfficial[] = ELIXIR_TR(L"This isn’t an official Roblox file.");
constexpr wchar_t kInstallFailed[] = ELIXIR_TR(L"Try again.");
constexpr wchar_t kWrongAbi[] = ELIXIR_TR(L"This Roblox file doesn’t contain the selected architecture.");

class LocalApk {
 public:
  LocalApk() = default;
  LocalApk(const LocalApk&) = delete;
  LocalApk& operator=(const LocalApk&) = delete;
  ~LocalApk() { Close(); }

  void Close() {
    if (file_ != INVALID_HANDLE_VALUE) {
      CloseHandle(file_);
      file_ = INVALID_HANDLE_VALUE;
    }
    if (!pin_.empty()) {
      DeleteFileW(pin_.c_str());
      pin_.clear();
    }
  }

  bool Hold(const std::wstring& path, std::wstring* error) {
    file_ = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING,
                        FILE_FLAG_OPEN_REPARSE_POINT, nullptr);
    BY_HANDLE_FILE_INFORMATION info{};
    if (file_ == INVALID_HANDLE_VALUE || GetFileType(file_) != FILE_TYPE_DISK ||
        !GetFileInformationByHandle(file_, &info) ||
        (info.dwFileAttributes & (FILE_ATTRIBUTE_DIRECTORY | FILE_ATTRIBUTE_REPARSE_POINT))) {
      *error = T(L"Choose a regular APK file that isn’t being edited.");
      return false;
    }
    return Sha256File(path, &digest, error);
  }

  bool Pin(ApkComponent& installer, const std::wstring& path, const std::wstring& pin,
           std::string_view expected, std::string_view signer, std::wstring* error) {
    if (!IsSha256Hex(expected) || !IsSha256Hex(signer) || !Hold(path, error) ||
        !Sha256Equal(digest, expected)) {
      *error = T(L"The APK changed. Choose the file again and check its SHA-256.");
      return false;
    }
    Json manifest = Json::MakeObject();
    manifest.Set("schema_version", 1);
    manifest.Set("package", kRobloxPackage);
    Json keys = Json::MakeArray();
    keys.Push(std::string(signer));
    manifest.Set("trusted_sha256", std::move(keys));
    if (!AtomicWriteFile(pin, manifest.Dump(), AtomicWriteBackup::kNone, error)) return false;
    pin_ = pin;
    installer.trust_manifest = pin_;
    return true;
  }

  std::string digest;

 private:
  HANDLE file_ = INVALID_HANDLE_VALUE;
  std::wstring pin_;
};

struct ToolRun {
  bool started = false;
  bool cancelled = false;
  DWORD exit_code = 0;
  std::string out;
  std::string err;
};

ToolRun RunTool(const ApkComponent& component, std::vector<std::wstring> arguments, std::string* log,
                const std::atomic<bool>* cancel) {
  if (!component.trust_manifest.empty()) {
    arguments.push_back(L"--trust");
    arguments.push_back(component.trust_manifest);
  }
  if (!component.mode_flag.empty()) arguments.insert(arguments.begin(), component.mode_flag);
  const CaptureResult capture =
      RunCaptured(component.path, arguments, ParentDirectory(component.path), {}, cancel, kToolTimeoutMs);
  *log += "$ " + WideToUtf8(FileNameOf(component.path));
  for (const std::wstring& argument : arguments) *log += " " + WideToUtf8(QuoteArgument(argument));
  *log += "\n";
  ToolRun run;
  run.started = capture.started;
  run.cancelled = capture.cancelled;
  run.exit_code = capture.exit_code;
  run.out = capture.stdout_text;
  run.err = capture.stderr_text;
  if (!capture.started) {
    *log += WideToUtf8(capture.error) + "\n\n";
    return run;
  }
  *log += capture.stdout_text;
  if (!capture.stdout_text.empty() && capture.stdout_text.back() != '\n') *log += "\n";
  *log += capture.stderr_text;
  if (!capture.stderr_text.empty() && capture.stderr_text.back() != '\n') *log += "\n";
  if (capture.timed_out) *log += "[stopped after 10 minutes]\n";
  if (capture.cancelled) *log += "[cancelled]\n";
  char code[48];
  std::snprintf(code, sizeof(code), "[exit code %lu]\n\n", static_cast<unsigned long>(capture.exit_code));
  *log += code;
  return run;
}

std::wstring ToolFailure(const ToolRun& run, const std::wstring& message) {
  if (!run.started) return T(kComponentBroken);
  if (run.cancelled) return L"Cancelled.";
  return message;
}

std::wstring InstallFailure(const std::wstring& cause) {
  return cause.empty() ? std::wstring(T(kInstallFailed)) : cause + L" " + T(kInstallFailed);
}

std::wstring InstallFailure(DWORD code) { return InstallFailure(ErrorCause(code)); }

std::vector<std::wstring> FindApks(const std::wstring& directory) {
  std::vector<std::wstring> apks;
  WIN32_FIND_DATAW data{};
  HANDLE find = FindFirstFileW(JoinPath(directory, L"*.apk").c_str(), &data);
  if (find == INVALID_HANDLE_VALUE) return apks;
  do {
    if (!(data.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) && ExtensionOf(data.cFileName) == L".apk") {
      apks.push_back(JoinPath(directory, data.cFileName));
    }
  } while (FindNextFileW(find, &data));
  FindClose(find);
  std::sort(apks.begin(), apks.end());
  return apks;
}

bool Contains(const std::vector<std::string>& values, std::string_view value) {
  return std::find(values.begin(), values.end(), value) != values.end();
}

void Report(const ApkProgressCallback& progress, int percent, std::string message) {
  if (progress) progress(ApkProgress{percent, std::move(message)});
}

std::wstring SafeSplitName(const std::string& split) {
  std::wstring name;
  for (const char c : split) {
    const bool allowed = (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '.' ||
                         c == '_' || c == '-';
    name.push_back(allowed ? static_cast<wchar_t>(c) : L'_');
  }
  return name.empty() ? L"unnamed" : name;
}

}

ApkComponent LocateApkComponent(const std::wstring& exe_dir) {
  ApkComponent component;
  if (!BuiltInProgram().empty()) {
    component.configured = true;
    component.found = true;
    component.path = BuiltInProgram();
    component.mode_flag = kApkToolModeFlag;
    const std::wstring bundled = JoinPath(BundleDirectory(), L"config\\roblox_signing_certificates.json");
    if (!BundleDirectory().empty() && PathIsFile(bundled)) component.trust_manifest = bundled;
    return component;
  }
#if defined(ELIXIR_APK_TOOL_NAME)
  component.configured = true;
  const std::wstring beside = JoinPath(exe_dir, Utf8ToWide(ELIXIR_APK_TOOL_NAME));
  if (PathIsFile(beside)) component.path = beside;
#if defined(ELIXIR_APK_TOOL_BUILD_PATH)
  if (component.path.empty()) {
    std::wstring built = Utf8ToWide(ELIXIR_APK_TOOL_BUILD_PATH);
    std::replace(built.begin(), built.end(), L'/', L'\\');
    if (PathIsFile(built)) component.path = built;
  }
#endif
  component.found = !component.path.empty();
  if (!component.found) component.explanation = T(L"Part of Elixir is missing. Reinstall Elixir to install Roblox.");
  const std::wstring trust = JoinPath(exe_dir, L"config\\roblox_signing_certificates.json");
  if (PathIsFile(trust)) component.trust_manifest = trust;
#else
  (void)exe_dir;
  component.explanation = T(L"This version of Elixir can’t install Roblox.");
#endif
  return component;
}

void CleanupApkWorkDirectory(const std::wstring& work_dir) {
  WIN32_FIND_DATAW data{};
  HANDLE find = FindFirstFileW(JoinPath(work_dir, L"*").c_str(), &data);
  if (find != INVALID_HANDLE_VALUE) {
    do {
      const std::wstring name = data.cFileName;
      const std::wstring child = JoinPath(work_dir, name);
      const bool directory = (data.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) != 0;
      if (directory && StartsWithI(name, L"xapk-")) {
        DeleteDirectoryTree(child);
      } else if (!directory && StartsWithI(name, L"elixir-archive-")) {
        DeleteFileW(child.c_str());
      }
    } while (FindNextFileW(find, &data));
    FindClose(find);
  }
  RemoveDirectoryW(work_dir.c_str());
}

std::wstring AppInstallDirectory(const std::wstring& apps_dir, const std::string& package, std::int64_t version_code,
                                 std::string_view abi) {
  if (!apk::FindApkAbi(abi)) return {};
  std::wstring safe;
  for (const char c : package) {
    const bool allowed =
        (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '.' || c == '_';
    safe.push_back(allowed ? static_cast<wchar_t>(c) : L'_');
  }
  while (!safe.empty() && safe.front() == L'.') safe.erase(safe.begin());
  if (safe.empty()) safe = L"unknown";
  auto root = JoinPath(apps_dir, safe);
  if (abi == apk::kApkArm64.name) root = JoinPath(root, L"arm64-v8a");
  return JoinPath(root, std::to_wstring(version_code));
}

bool ParseInspectReport(std::string_view json_text, ApkFileReport* report, std::string* error) {
  const auto json = Json::Parse(TrimAscii(json_text), error);
  if (!json || !json->is_object()) {
    if (json) *error = "inspect output is not a JSON object";
    return false;
  }
  ApkFileReport result;
  result.path = Utf8ToWide(json->GetString("path"));
  if (const Json* manifest = json->Find("manifest"); manifest != nullptr && manifest->is_object()) {
    result.package = manifest->GetString("package");
    result.version_name = manifest->GetString("version_name");
    const Json* code = manifest->Find("version_code");
    if (code != nullptr) {
      result.version_code =
          code->is_string() ? std::strtoll(code->string_ref().c_str(), nullptr, 10) : code->AsInt(0);
    }
    result.split = manifest->GetString("split");
    result.manifest_error = manifest->GetString("error");
  } else {
    result.manifest_error = "no manifest section in the report";
  }
  if (const Json* signature = json->Find("signature"); signature != nullptr && signature->is_object()) {
    result.signature_verified = signature->GetBool("verified", false);
    if (const Json* certificates = signature->Find("certificate_sha256"); certificates != nullptr) {
      if (certificates->is_array()) {
        for (const Json& certificate : certificates->items()) {
          if (certificate.is_string()) result.certificates.push_back(NormalizeSha256(certificate.string_ref()));
        }
      } else if (certificates->is_string()) {
        result.certificates.push_back(NormalizeSha256(certificates->string_ref()));
      }
    }
    result.trusted = signature->GetBool("trusted", false);
    result.trust_error = signature->GetString("trust_error");
    result.signature_error = signature->GetString("error");
  }
  if (const Json* abis = json->Find("native_abis"); abis != nullptr && abis->is_array()) {
    for (const Json& abi : abis->items()) {
      if (abi.is_string()) result.abis.push_back(abi.string_ref());
    }
  }
  if (const Json* libraries = json->Find("native_libraries"); libraries != nullptr && libraries->is_array()) {
    for (const Json& library : libraries->items()) {
      const auto entry = library.GetString("entry");
      const auto machine = library.GetInt("machine", 0);
      if (entry == apk::kApkX64.engine && machine == apk::kApkX64.machine) result.has_x86_64_engine = true;
      if (entry == apk::kApkArm64.engine && machine == apk::kApkArm64.machine) result.has_arm64_engine = true;
    }
  }
  *report = std::move(result);
  return true;
}

std::vector<std::string> ParseVerifyCertificates(std::string_view verify_stdout) {
  std::vector<std::string> certificates;
  std::size_t start = 0;
  while (start < verify_stdout.size()) {
    std::size_t end = verify_stdout.find('\n', start);
    if (end == std::string_view::npos) end = verify_stdout.size();
    const std::string line = TrimAscii(verify_stdout.substr(start, end - start));
    constexpr std::string_view kKey = "certificate_sha256:";
    if (line.rfind(kKey, 0) == 0) certificates.push_back(NormalizeSha256(TrimAscii(line.substr(kKey.size()))));
    start = end + 1;
  }
  return certificates;
}

std::string PrimaryAbi(const std::vector<std::string>& abis) {
  if (Contains(abis, apk::kApkX64.name)) return std::string(apk::kApkX64.name);
  if (Contains(abis, apk::kApkArm64.name)) return std::string(apk::kApkArm64.name);
  return abis.empty() ? std::string() : abis.front();
}

ApkResult ValidateApk(const ApkComponent& component, const std::wstring& input, const std::wstring& work_dir,
                      const ApkProgressCallback& progress, const std::atomic<bool>* cancel,
                      std::string_view abi, bool allow_unofficial) {
  ApkResult result;
  if (!apk::FindApkAbi(abi)) {
    result.error = T(kWrongAbi);
    return result;
  }
  result.metadata.abi = abi;
  if (!component.configured || !component.found) {
    result.component_missing = true;
    result.error = component.explanation;
    return result;
  }
  std::vector<std::wstring> apks;
  const std::wstring extension = ExtensionOf(input);
  if (extension == L".xapk" || extension == L".apkm") {
    Report(progress, 3, "Opening the file");
    wchar_t unique[64];
    std::swprintf(unique, 64, L"xapk-%ls-%lu", UtcFileStamp().c_str(), static_cast<unsigned long>(GetTickCount()));
    const std::wstring directory = JoinPath(work_dir, unique);
    if (!EnsureDirectory(directory, &result.error)) return result;
    const CaptureResult unpack = ExtractWithSystemTar(input, directory, cancel, kToolTimeoutMs);
    result.log += "$ tar -x -f " + WideToUtf8(QuoteArgument(input)) + "\n" + unpack.stdout_text + unpack.stderr_text;
    if (!unpack.started) result.log += WideToUtf8(unpack.error) + "\n";
    if (!unpack.started || unpack.exit_code != 0) {
      result.error = T(L"That file couldn’t be opened. It may be damaged. Choose another file.");
      return result;
    }
    apks = FindApks(directory);
    if (apks.empty()) {
      result.error = T(L"That file isn’t Roblox. Choose another file.");
      return result;
    }
  } else if (extension == L".apk") {
    apks.push_back(input);
  } else {
    result.error = T(L"That file isn’t Roblox. Choose another file.");
    return result;
  }
  LocalApk local;
  const bool local_choice = allow_unofficial && extension == L".apk" && apks.size() == 1;
  if (local_choice && !local.Hold(input, &result.error)) return result;
  ApkResult files = ValidateApkFiles(component, apks, progress, cancel, abi);
  if (!files.ok && local_choice && files.reports.size() == 1 && !(cancel && cancel->load())) {
    const auto& file = files.reports.front();
    if (file.package == kRobloxPackage && file.split.empty() && file.version_code > 0 && file.manifest_error.empty() &&
        file.signature_verified && !file.trusted && file.certificates.size() == 1 && IsSha256Hex(file.certificates.front()) &&
        file.trust_error.rfind("APK is not signed by a certificate pinned in ", 0) == 0) {
      if (!files.metadata.HasSelectedEngine() || !Contains(file.abis, abi)) {
        files.error = T(kWrongAbi);
      } else {
        files.metadata.signer_status = "Unofficial APK";
        files.metadata.signature_verified = true;
        files.metadata.local_sha256 = local.digest;
        files.error.clear();
        files.ok = true;
      }
    }
  }
  files.log = result.log + files.log;
  return files;
}

std::vector<std::wstring> CompanionApkFiles(const std::wstring& chosen, std::string_view abi) {
  const auto* target = apk::FindApkAbi(abi);
  if (!target) return {};
  const std::vector<std::wstring> only{chosen};
  const std::wstring name = FileNameOf(chosen);
  std::wstring lower = name;
  for (wchar_t& c : lower) {
    if (c >= L'A' && c <= L'Z') c = static_cast<wchar_t>(c - L'A' + L'a');
  }
  constexpr std::wstring_view kApk = L".apk";
  constexpr std::wstring_view kConfig = L"-config.";
  const auto engine_split = L"-" + Utf8ToWide(target->split);
  const auto split_name = Utf8ToWide(target->split_file);
  if (lower.size() <= kApk.size() || lower.compare(lower.size() - kApk.size(), kApk.size(), kApk) != 0) return only;
  std::wstring base;
  std::wstring split;
  const std::size_t config = lower.find(kConfig);
  if (lower == L"base.apk" || lower == L"split_config.x86_64.apk" || lower == L"split_config.arm64_v8a.apk") {
    base = L"base.apk";
    split = split_name;
  } else if (config != std::wstring::npos) {
    const std::size_t code = lower.find(L'-', config + kConfig.size());
    if (code == std::wstring::npos) return only;
    base = name.substr(0, config) + name.substr(code);
    split = name.substr(0, config) + engine_split + name.substr(code);
  } else {
    const std::size_t code = lower.rfind(L'-');
    if (code == std::wstring::npos || code == 0) return only;
    base = name;
    split = name.substr(0, code) + engine_split + name.substr(code);
  }
  const std::wstring folder = ParentDirectory(chosen);
  const std::wstring base_path = JoinPath(folder, base);
  const std::wstring split_path = JoinPath(folder, split);
  if (!PathIsFile(base_path) || !PathIsFile(split_path)) return only;
  return {base_path, split_path};
}

ApkResult ValidateApkFiles(const ApkComponent& component, const std::vector<std::wstring>& apks,
                           const ApkProgressCallback& progress, const std::atomic<bool>* cancel,
                           std::string_view abi) {
  ApkResult result;
  if (!apk::FindApkAbi(abi)) {
    result.error = T(kWrongAbi);
    return result;
  }
  result.metadata.abi = abi;
  if (!component.configured || !component.found) {
    result.component_missing = true;
    result.error = component.explanation;
    return result;
  }
  if (apks.empty()) {
    result.error = T(L"There’s no file to check.");
    return result;
  }
  std::vector<ApkFileReport> reports;
  for (std::size_t i = 0; i < apks.size(); ++i) {
    Report(progress, 5 + static_cast<int>(45 * i / apks.size()), "Reading the file");
    const ToolRun run = RunTool(component, {L"inspect", apks[i], L"--abi", Utf8ToWide(abi)}, &result.log, cancel);
    if (!run.started || run.exit_code != 0) {
      result.error = ToolFailure(run, T(kNotRoblox));
      return result;
    }
    ApkFileReport report;
    std::string parse_error;
    if (!ParseInspectReport(run.out, &report, &parse_error)) {
      result.error = T(kComponentBroken);
      return result;
    }
    report.path = apks[i];
    reports.push_back(std::move(report));
  }

  std::size_t base = reports.size();
  for (std::size_t i = 0; i < reports.size(); ++i) {
    if (reports[i].split.empty() || reports[i].split == "base") {
      if (base != reports.size()) {
        result.error = T(L"This file contains more than one base APK. Choose a single Roblox bundle.");
        return result;
      }
      base = i;
    }
  }
  if (base == reports.size()) {
    result.error = T(L"That file is only part of Roblox. Choose the full file.");
    return result;
  }
  const ApkFileReport& base_report = reports[base];
  if (base_report.package != kRobloxPackage) {
    result.error = T(kNotRoblox);
    return result;
  }
  ApkMetadata& metadata = result.metadata;
  metadata.package = base_report.package;
  metadata.version_code = base_report.version_code;
  metadata.version_name = base_report.version_name;
  metadata.apk_files.push_back(base_report.path);
  for (std::size_t i = 0; i < reports.size(); ++i) {
    const ApkFileReport& report = reports[i];
    if (report.package != metadata.package || report.version_code != metadata.version_code) {
      result.error = T(L"The parts of this file don’t match. Download it again.");
      return result;
    }
    if (i != base && Contains(metadata.splits, report.split)) {
      result.error = T(L"This file contains duplicate Roblox splits. Choose another bundle.");
      return result;
    }
    for (const std::string& abi : report.abis) {
      if (!Contains(metadata.abis, abi)) metadata.abis.push_back(abi);
    }
    if (report.has_x86_64_engine) metadata.has_x86_64_engine = true;
    if (report.has_arm64_engine) metadata.has_arm64_engine = true;
    if (i != base) {
      metadata.splits.push_back(report.split);
      metadata.apk_files.push_back(report.path);
    }
  }
  if (!base_report.certificates.empty()) metadata.signer_sha256 = base_report.certificates.front();
  result.reports = reports;

  bool all_verified = true;
  std::vector<std::string> base_signers;
  for (std::size_t i = 0; i < metadata.apk_files.size(); ++i) {
    const std::wstring& apk = metadata.apk_files[i];
    Report(progress, 55 + static_cast<int>(40 * i / metadata.apk_files.size()), "Checking the file");
    const ToolRun run = RunTool(component, {L"verify", apk}, &result.log, cancel);
    if (run.cancelled) {
      result.error = L"Cancelled.";
      return result;
    }
    if (!run.started || run.exit_code != 0) {
      all_verified = false;
      continue;
    }
    auto certificates = ParseVerifyCertificates(run.out);
    if (certificates.size() != 1 || !IsSha256Hex(certificates.front())) {
      all_verified = false;
    } else if (i == 0) {
      metadata.signer_sha256 = certificates.front();
      base_signers = std::move(certificates);
    } else if (!std::is_permutation(certificates.begin(), certificates.end(), base_signers.begin(), base_signers.end())) {
      all_verified = false;
      result.log += "split APK signing certificates differ from the base APK\n";
    }
  }
  metadata.signature_verified = all_verified;
  if (all_verified) {
    metadata.signer_status = "Official Roblox file";
    result.ok = true;
  } else {
    metadata.signer_status = "Not an official Roblox file";
    result.error = T(kNotOfficial);
  }
  Report(progress, 100, all_verified ? "Done" : "Check failed");
  return result;
}

ApkResult InstallApk(const ApkComponent& component, const ApkMetadata& validated, const std::wstring& apps_dir,
                     const ApkProgressCallback& progress, const std::atomic<bool>* cancel,
                     std::string_view approved_sha256) {
  ApkResult result;
  result.metadata = validated;
  if (!component.configured || !component.found) {
    result.component_missing = true;
    result.error = component.explanation;
    return result;
  }
  if (cancel && cancel->load()) {
    result.error = L"Cancelled.";
    return result;
  }
  if (!validated.signature_verified || validated.apk_files.empty()) {
    result.error = T(L"Choose a Roblox file with a valid APK signature.");
    return result;
  }
  const bool local = !validated.local_sha256.empty();
  if (validated.package != kRobloxPackage || validated.version_code <= 0) {
    result.error = T(kNotRoblox);
    return result;
  }
  if (local && (validated.apk_files.size() != 1 || !validated.splits.empty() || !IsSha256Hex(approved_sha256) ||
                !Sha256Equal(validated.local_sha256, approved_sha256))) {
    result.error = T(L"Confirm the selected unofficial APK before installing it.");
    return result;
  }
  const auto* target = apk::FindApkAbi(validated.abi);
  if (!target || !Contains(validated.abis, validated.abi) || !validated.HasSelectedEngine()) {
    result.error = T(kWrongAbi) + L" " + T(L"Choose another file.");
    return result;
  }
  std::wstring destination = AppInstallDirectory(apps_dir, validated.package, validated.version_code, validated.abi);
  if (local) destination += L"-local-" + Utf8ToWide(validated.local_sha256.substr(0, 20));
  const std::wstring staging = destination + L".installing-" + UtcFileStamp();
  if (!EnsureDirectory(staging, &result.error)) {
    result.error = InstallFailure(result.error);
    return result;
  }
  LocalApk approved;
  ApkComponent installer = component;
  const auto fail = [&](std::wstring message) {
    approved.Close();
    result.error = std::move(message);
    DeleteDirectoryTree(staging);
    return result;
  };

  std::vector<std::wstring> copies;
  for (std::size_t i = 0; i < validated.apk_files.size(); ++i) {
    const std::wstring name = i == 0 ? std::wstring(L"base.apk")
                                     : L"split_" + SafeSplitName(i - 1 < validated.splits.size()
                                                                     ? validated.splits[i - 1]
                                                                     : WideToUtf8(FileNameOf(validated.apk_files[i]))) +
                                           L".apk";
    const std::wstring copy = JoinPath(staging, name);
    Report(progress, 5 + static_cast<int>(25 * i / validated.apk_files.size()), "Copying Roblox");
    if (cancel && cancel->load()) return fail(L"Cancelled.");
    if (!CopyFileW(validated.apk_files[i].c_str(), copy.c_str(), TRUE)) return fail(InstallFailure(GetLastError()));
    copies.push_back(copy);
  }

  if (local && !approved.Pin(installer, copies.front(), JoinPath(staging, L".apk-signer.json"),
                             approved_sha256, validated.signer_sha256, &result.error))
    return fail(result.error);

  std::wstring native_source;
  for (std::size_t i = 0; i < copies.size(); ++i) {
    Report(progress, 35 + static_cast<int>(20 * i / copies.size()), "Checking Roblox");
    if (cancel && cancel->load()) return fail(L"Cancelled.");
    const ToolRun run = RunTool(installer, {L"inspect", copies[i], L"--abi", Utf8ToWide(validated.abi)}, &result.log, cancel);
    ApkFileReport report;
    std::string parse_error;
    if (!run.started || run.exit_code != 0) return fail(ToolFailure(run, T(kInstallFailed)));
    if (!ParseInspectReport(run.out, &report, &parse_error)) return fail(T(kComponentBroken));
    if (report.package != validated.package || report.version_code != validated.version_code ||
        (local && (!report.split.empty() || report.version_name != validated.version_name))) {
      return fail(T(L"The file changed after it was checked. Try again."));
    }
    if (!report.trusted || !report.signature_verified || report.certificates.size() != 1 ||
        !Contains(report.certificates, validated.signer_sha256)) {
      return fail(T(kNotOfficial));
    }
    const bool engine = target == &apk::kApkArm64 ? report.has_arm64_engine : report.has_x86_64_engine;
    if (engine && (i == 0 || report.split == target->split)) {
      if (!native_source.empty()) return fail(T(L"More than one Roblox engine matches the selected architecture."));
      native_source = copies[i];
    }
  }
  if (native_source.empty()) return fail(T(kWrongAbi));

  Report(progress, 60, "Unpacking Roblox");
  if (cancel && cancel->load()) return fail(L"Cancelled.");
  {
    const ToolRun run = RunTool(installer, {L"extract", native_source, JoinPath(staging, L"lib"), L"--abi",
                                            Utf8ToWide(validated.abi)}, &result.log, cancel);
    if (!run.started || run.exit_code != 0) return fail(ToolFailure(run, T(kInstallFailed)));
  }
  Report(progress, 70, "Unpacking Roblox’s content");
  if (cancel && cancel->load()) return fail(L"Cancelled.");
  {
    const ToolRun run = RunTool(installer, {L"extract", copies.front(), JoinPath(staging, L"assets"), L"--prefix",
                                            L"assets/"},
                                &result.log, cancel);
    if (!run.started || run.exit_code != 0) return fail(ToolFailure(run, T(kInstallFailed)));
    if (!PathIsDirectory(JoinPath(staging, L"assets")) && !EnsureDirectory(JoinPath(staging, L"assets"), &result.error)) {
      return fail(InstallFailure(result.error));
    }
  }
  for (const std::wstring& copy : copies) {
    if (copy == native_source || copy == copies.front()) continue;
    Report(progress, 80, "Checking Roblox");
    if (cancel && cancel->load()) return fail(L"Cancelled.");
    const ToolRun run = RunTool(component, {L"verify", copy}, &result.log, cancel);
    if (!run.started || run.exit_code != 0) return fail(ToolFailure(run, T(kInstallFailed)));
  }

  Json record = Json::MakeObject();
  record.Set("package", validated.package);
  record.Set("version_code", validated.version_code);
  record.Set("abi", validated.abi);
  record.Set("version_name", validated.version_name);
  record.Set("signer_sha256", validated.signer_sha256);
  if (local) record.Set("local_sha256", validated.local_sha256);
  Json abis = Json::MakeArray();
  for (const std::string& abi : validated.abis) abis.Push(abi);
  record.Set("abis", abis);
  Json split_apks = Json::MakeArray();
  for (std::size_t i = 1; i < copies.size(); ++i) split_apks.Push(WideToUtf8(FileNameOf(copies[i])));
  record.Set("split_apks", std::move(split_apks));
  record.Set("installed_at", UtcIsoTimestamp());
  record.Set("source", WideToUtf8(validated.apk_files.front()));
  std::wstring write_error;
  if (!AtomicWriteFile(JoinPath(staging, L"elixir-install.json"), record.Dump(), AtomicWriteBackup::kNone,
                       &write_error)) {
    return fail(InstallFailure(write_error));
  }

  approved.Close();
  Report(progress, 92, "Finishing up");
  if (cancel && cancel->load()) return fail(L"Cancelled.");
  std::wstring previous;
  if (PathIsDirectory(destination)) {
    previous = destination + L".old-" + UtcFileStamp();
    if (!MoveFileExW(destination.c_str(), previous.c_str(), 0)) return fail(InstallFailure(GetLastError()));
  }
  if (cancel && cancel->load()) {
    if (!previous.empty()) MoveFileExW(previous.c_str(), destination.c_str(), 0);
    return fail(L"Cancelled.");
  }
  if (!MoveFileExW(staging.c_str(), destination.c_str(), 0)) {
    const DWORD code = GetLastError();
    if (!previous.empty()) MoveFileExW(previous.c_str(), destination.c_str(), 0);
    return fail(InstallFailure(code));
  }
  if (!previous.empty()) DeleteDirectoryTree(previous);
  result.metadata.install_dir = WideToUtf8(destination);
  result.metadata.apk_files.clear();
  for (const std::wstring& copy : copies) {
    result.metadata.apk_files.push_back(JoinPath(destination, FileNameOf(copy)));
  }
  result.ok = true;
  Report(progress, 100, "Installed");
  return result;
}

ApkResult EnsureInstalledAssets(const ApkComponent& component, const std::wstring& install_dir,
                                const std::atomic<bool>* cancel, std::string_view local_sha256,
                                std::string_view signer) {
  ApkResult result;
  const std::wstring assets = JoinPath(install_dir, L"assets");
  if (PathIsDirectory(assets)) {
    result.ok = true;
    return result;
  }
  if (!component.configured || !component.found) {
    result.component_missing = true;
    result.error = component.explanation;
    return result;
  }
  const std::wstring base = JoinPath(install_dir, L"base.apk");
  if (!PathIsFile(base)) {
    result.error = T(L"Roblox isn’t installed correctly. Install it again.");
    return result;
  }
  const std::wstring staging = assets + L".extracting-" + UtcFileStamp();
  LocalApk approved;
  ApkComponent installer = component;
  if (!local_sha256.empty() && !approved.Pin(installer, base, staging + L".signer.json", local_sha256, signer, &result.error))
    return result;
  const ToolRun run = RunTool(installer, {L"extract", base, staging, L"--prefix", L"assets/"}, &result.log, cancel);
  if (!run.started || run.exit_code != 0) {
    DeleteDirectoryTree(staging);
    result.error = ToolFailure(run, T(L"Roblox couldn’t be prepared. Install it again."));
    return result;
  }
  if (!PathIsDirectory(staging) && !EnsureDirectory(staging, &result.error)) return result;
  if (!MoveFileExW(staging.c_str(), assets.c_str(), 0)) {
    const DWORD code = GetLastError();
    DeleteDirectoryTree(staging);
    if (PathIsDirectory(assets)) {
      result.ok = true;
      return result;
    }
    result.error = WithErrorCause(T(L"Roblox couldn’t be prepared."), code);
    return result;
  }
  result.ok = true;
  return result;
}

}
