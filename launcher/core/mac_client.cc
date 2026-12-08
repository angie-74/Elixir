// Copyright 2026 Elixir Project Authors
// Licensed under the Apache License, Version 2.0
#include "core/mac_client.h"

#include <windows.h>

#include <algorithm>
#include <filesystem>

#include "core/i18n.h"
#include "core/roblox_download.h"
#include "core/sha256.h"
#include "core/util.h"
#include "platform/windows/unix_mode.h"
#include "update/http_download.h"
#include "update/mac_deployment.h"
#include "update/zip_archive.h"

#if !defined(ELIXIR_MAC_ENGINE_URL)
#define ELIXIR_MAC_ENGINE_URL ""
#endif
#if !defined(ELIXIR_MAC_ENGINE_SHA256)
#define ELIXIR_MAC_ENGINE_SHA256 ""
#endif
#if !defined(ELIXIR_MAC_ENGINE_SIZE)
#define ELIXIR_MAC_ENGINE_SIZE 0
#endif

namespace elixir::launcher {
namespace {

constexpr std::size_t kEngineIdLength = 16;
constexpr std::uint64_t kMostEngineBytes = 512ull * 1024 * 1024;
constexpr char kSystemFilesBase[] = "https://github.com/microlift/minidarwin/releases/download/v21.0.0/";

bool Cancelled(const std::atomic<bool>* cancel) { return cancel != nullptr && cancel->load(); }

void AppendLog(std::string* log, const std::string& line) { *log += line + "\n"; }

std::string FileNameOfUrl(std::string_view url) {
  const std::size_t slash = url.rfind('/');
  return std::string(slash == std::string_view::npos ? url : url.substr(slash + 1));
}

bool HasSize(const std::wstring& path, std::uint64_t size) {
  WIN32_FILE_ATTRIBUTE_DATA data{};
  if (!GetFileAttributesExW(path.c_str(), GetFileExInfoStandard, &data)) return false;
  if ((data.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) != 0) return false;
  return ((static_cast<std::uint64_t>(data.nFileSizeHigh) << 32) | data.nFileSizeLow) == size;
}

struct Fetched {
  bool ok = false;
  bool cancelled = false;
  std::wstring error;
};

Fetched FetchPinned(const MacFile& file, const std::wstring& destination, const std::vector<std::string>& hosts,
                    MacStage stage, int step, int steps, const MacProgressCallback& progress,
                    const std::atomic<bool>* cancel, std::string* log) {
  Fetched fetched;
  const auto report = [&](std::uint64_t done, std::uint64_t total) {
    if (progress) progress(MacProgress{stage, step, steps, done, total});
  };
  if (!IsSha256Hex(file.sha256) || file.size == 0 || file.url.empty()) {
    AppendLog(log, "refused " + file.name + ": it has no pinned address, size and digest");
    fetched.error = T(L"This version of Elixir can’t install the macOS client.");
    return fetched;
  }
  if (HasSize(destination, file.size)) {
    std::string measured;
    std::wstring hash_error;
    if (Sha256File(destination, &measured, &hash_error) && Sha256Equal(measured, file.sha256)) {
      AppendLog(log, "reused " + file.name + " (sha256 " + measured + " as pinned)");
      report(file.size, file.size);
      fetched.ok = true;
      return fetched;
    }
  }
  DeleteFileW(destination.c_str());
  std::wstring folder_error;
  if (!EnsureDirectory(ParentDirectory(destination), &folder_error)) {
    fetched.error = folder_error;
    return fetched;
  }
  mocktail::update::HttpTransferRequest request;
  request.url = file.url;
  request.allowed_hosts = hosts;
  request.maximum_bytes = static_cast<std::size_t>(file.size);
  request.transfer_timeout_ms = 0;
  request.cancel = cancel;
  request.progress = [&](std::uint64_t done, std::uint64_t total) { report(done, total > 0 ? total : file.size); };
  report(0, file.size);
  AppendLog(log, "GET " + file.url);
  const mocktail::update::HttpDownloadResult downloaded =
      mocktail::update::DownloadFile(request, std::filesystem::path(destination));
  if (!downloaded) {
    fetched.cancelled = downloaded.cancelled;
    fetched.error = downloaded.cancelled ? std::wstring(L"Cancelled.")
                                         : T(L"The download failed. Check your internet connection and try again.");
    AppendLog(log, "  failed: " + downloaded.error);
    return fetched;
  }
  std::string measured;
  std::wstring hash_error;
  if (downloaded.bytes_written != file.size || !Sha256File(destination, &measured, &hash_error) ||
      !Sha256Equal(measured, file.sha256)) {
    DeleteFileW(destination.c_str());
    AppendLog(log, "  rejected: " + std::to_string(downloaded.bytes_written) + " bytes, sha256 " +
                       (measured.empty() ? downloaded.sha256 : measured) + "; pinned " + std::to_string(file.size) +
                       " bytes, " + file.sha256);
    fetched.error = T(L"The download was damaged. Try again.");
    return fetched;
  }
  AppendLog(log, "  " + std::to_string(downloaded.bytes_written) + " bytes, sha256 " + measured + " as pinned");
  fetched.ok = true;
  return fetched;
}

bool MoveIntoPlace(const std::wstring& from, const std::wstring& to) {
  if (PathIsDirectory(to)) DeleteDirectoryTree(to);
  return MoveFileExW(from.c_str(), to.c_str(), MOVEFILE_WRITE_THROUGH) != FALSE;
}

std::wstring WidePathOf(std::string_view utf8) {
  std::wstring wide = Utf8ToWide(utf8);
  std::replace(wide.begin(), wide.end(), L'/', L'\\');
  while (!wide.empty() && wide.back() == L'\\') wide.pop_back();
  return wide;
}

}

MacPaths MacPathsOf(const LauncherPaths& paths) {
  MacPaths mac;
  mac.root = JoinPath(paths.data_root, L"mac");
  mac.engines = JoinPath(mac.root, L"engine");
  mac.system_files = JoinPath(mac.root, L"system-files");
  mac.apps = JoinPath(paths.apps_dir, L"mac");
  mac.downloads = JoinPath(paths.downloads_dir, L"mac");
  return mac;
}

const MacFile& MacEngineFile() {
  static const MacFile file = [] {
    MacFile engine;
    engine.url = ELIXIR_MAC_ENGINE_URL;
    engine.name = FileNameOfUrl(engine.url);
    engine.sha256 = NormalizeSha256(ELIXIR_MAC_ENGINE_SHA256);
    engine.size = static_cast<std::uint64_t>(ELIXIR_MAC_ENGINE_SIZE);
    return engine;
  }();
  return file;
}

bool MacSupportAvailable() {
  const MacFile& engine = MacEngineFile();
  return RobloxDownloadAvailable() && !engine.url.empty() && IsSha256Hex(engine.sha256) && engine.size > 0 &&
         engine.size <= kMostEngineBytes;
}

const std::vector<MacFile>& MacSystemFiles() {
  static const std::vector<MacFile> files = {
      {"minidarwin-rootfs-x86_64-r21.tar.gz", std::string(kSystemFilesBase) + "minidarwin-rootfs-x86_64-r21.tar.gz",
       "961ee958368ee7f343c4e9faafa0ff1c278035c68a1a0b1432cafcb12fb31060", 57274262},
      {"minidarwin-rootfs-x86_64-r21.manifest.yaml",
       std::string(kSystemFilesBase) + "minidarwin-rootfs-x86_64-r21.manifest.yaml",
       "191754ddf42c4165b06a1f8fb131301487be247655019e562560059abfce649f", 1955654},
  };
  return files;
}

std::uint64_t MacSystemFilesSize() {
  std::uint64_t total = 0;
  for (const MacFile& file : MacSystemFiles()) total += file.size;
  return total;
}

std::string MacEngineId() {
  const std::string& digest = MacEngineFile().sha256;
  return digest.size() >= kEngineIdLength ? digest.substr(0, kEngineIdLength) : std::string();
}

std::wstring MacEngineDirectory(const MacPaths& paths, std::string_view engine) {
  return JoinPath(paths.engines, Utf8ToWide(engine));
}

std::wstring MacEnginePath(const MacPaths& paths, std::string_view engine) {
  return JoinPath(MacEngineDirectory(paths, engine), kMacEngineFileName);
}

std::wstring MacSystemFilePath(const MacPaths& paths, const MacFile& file) {
  const bool manifest = file.name.size() > 5 && file.name.compare(file.name.size() - 5, 5, ".yaml") == 0;
  return JoinPath(JoinPath(paths.system_files, manifest ? L"manifests" : L"artifacts"),
                  Utf8ToWide(file.sha256) + (manifest ? L".yaml" : L".tar.gz"));
}

bool MacEngineInstalled(const MacPaths& paths, std::string_view engine) {
  if (engine.size() != kEngineIdLength ||
      !std::all_of(engine.begin(), engine.end(),
                   [](char c) { return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'f'); })) {
    return false;
  }
  return PathIsFile(MacEnginePath(paths, engine));
}

bool MacSystemFilesPresent(const MacPaths& paths) {
  for (const MacFile& file : MacSystemFiles()) {
    if (!HasSize(MacSystemFilePath(paths, file), file.size)) return false;
  }
  return true;
}

bool MacClientReady(const LauncherConfig& config, const LauncherPaths& paths) {
  if (!config.mac.present()) return false;
  const MacPaths mac = MacPathsOf(paths);
  const std::wstring bundle = JoinPath(Utf8ToWide(config.mac.install_dir), kMacBundleName);
  return PathIsDirectory(JoinPath(JoinPath(bundle, L"Contents"), L"MacOS")) &&
         MacEngineInstalled(mac, config.mac.engine) && MacSystemFilesPresent(mac);
}

bool MacEngineStale(const LauncherConfig& config) {
  return MacSupportAvailable() && config.mac.present() && config.mac.engine != MacEngineId();
}

std::wstring MacClientResourcesDirectory(const std::wstring& install_dir) {
  return JoinPath(JoinPath(JoinPath(install_dir, kMacBundleName), L"Contents"), L"Resources");
}

bool RobloxIsInstalled(const LauncherConfig& config, const LauncherPaths& paths) {
  return config.platform == kPlatformMac ? MacClientReady(config, paths) : config.installed.present();
}

std::string InstalledRobloxVersion(const LauncherConfig& config) {
  return config.platform == kPlatformMac ? config.mac.version : config.installed.version_name;
}

MacLatest FetchLatestMacClient(const std::atomic<bool>* cancel) {
  MacLatest latest;
  mocktail::update::HttpTransferRequest request;
  request.url = update::MacClientVersionUrl(update::MacProduct::kPlayer);
  request.allowed_hosts = update::MacVersionHosts();
  request.maximum_bytes = 64 * 1024;
  request.transfer_timeout_ms = 30000;
  request.cancel = cancel;
  const mocktail::update::HttpBytesResult answer = mocktail::update::DownloadBytes(request);
  if (!answer) {
    latest.error = T(L"Elixir couldn’t reach Roblox. Check your internet connection and try again.");
    return latest;
  }
  update::MacClientVersion version;
  std::string why;
  if (!update::ParseMacClientVersion(answer.bytes, &version, &why)) {
    latest.error = T(L"Elixir couldn’t reach Roblox. Check your internet connection and try again.");
    return latest;
  }
  latest.ok = true;
  latest.version = version.version;
  latest.upload = version.upload;
  return latest;
}

MacUnpackResult UnpackMacClient(const std::wstring& archive, const std::wstring& destination) {
  MacUnpackResult result;
  const std::filesystem::path archive_path(archive);
  update::MacBundle bundle;
  std::string why;
  if (!update::InspectMacArchive(archive_path, &bundle, &why)) {
    AppendLog(&result.log, "refused the archive: " + why);
    result.error = T(L"This isn’t Roblox’s macOS client.");
    return result;
  }
  AppendLog(&result.log, update::DescribeMacBundle(bundle));
  if (bundle.app != WideToUtf8(kMacBundleName) || bundle.identifier != kMacBundleIdentifier || !bundle.sealed) {
    AppendLog(&result.log, "refused the archive: it holds " + bundle.app + " (" + bundle.identifier + ")");
    result.error = T(L"This isn’t Roblox’s macOS client.");
    return result;
  }
  if (!bundle.RunsOn(update::MacArchitecture::kIntel)) {
    AppendLog(&result.log, "refused the archive: its program has no Intel code");
    result.error = T(L"This isn’t Roblox’s macOS client.");
    return result;
  }
  if (PathIsDirectory(destination)) DeleteDirectoryTree(destination);
  std::wstring folder_error;
  if (!EnsureDirectory(destination, &folder_error)) {
    result.error = folder_error;
    return result;
  }
  const std::string prefix = bundle.app + "/";
  const std::wstring bundle_folder = JoinPath(destination, kMacBundleName);
  std::size_t files = 0;
  std::string unpack_error;
  if (!mocktail::update::ExtractZipPrefix(archive_path, prefix, std::filesystem::path(bundle_folder),
                                          static_cast<std::size_t>(update::kMacMostUnpackedBytes), &files,
                                          &unpack_error)) {
    AppendLog(&result.log, "unpacking failed: " + unpack_error);
    DeleteDirectoryTree(destination);
    result.error = T(L"The download couldn’t be unpacked. Check that the disk has room and try again.");
    return result;
  }
  const mocktail::update::ZipListResult listed =
      mocktail::update::ListZipEntries(archive_path, update::kMacMostArchiveEntries);
  if (!listed) {
    AppendLog(&result.log, "the archive could not be listed again: " + listed.error);
    DeleteDirectoryTree(destination);
    result.error = T(L"The download couldn’t be unpacked. Check that the disk has room and try again.");
    return result;
  }
  std::size_t modes = 0;
  for (const mocktail::update::ZipEntry& entry : listed.entries) {
    if (!entry.has_unix_permissions || entry.symbolic_link) continue;
    if (entry.name.size() < prefix.size() || entry.name.compare(0, prefix.size(), prefix) != 0) continue;
    const std::wstring relative = WidePathOf(std::string_view(entry.name).substr(prefix.size()));
    const std::wstring target = relative.empty() ? bundle_folder : JoinPath(bundle_folder, relative);
    const platform::UnixFileKind kind =
        entry.directory ? platform::UnixFileKind::kDirectory : platform::UnixFileKind::kFile;
    if (!platform::WriteUnixModeByName(target, entry.unix_permissions, kind)) {
      AppendLog(&result.log, "could not keep the mode of " + entry.name + " (Windows error " +
                                 std::to_string(GetLastError()) + ")");
      DeleteDirectoryTree(destination);
      result.error = T(L"The download couldn’t be unpacked. Check that the disk has room and try again.");
      return result;
    }
    ++modes;
  }
  AppendLog(&result.log, "unpacked " + std::to_string(files) + " files; kept " + std::to_string(modes) +
                             " file modes");
  result.ok = true;
  result.version = bundle.version;
  result.files = files;
  result.modes = modes;
  return result;
}

bool MacClientOnDisk(const MacInstalled& installed) {
  if (!installed.present()) return false;
  return PathIsDirectory(
      JoinPath(JoinPath(JoinPath(Utf8ToWide(installed.install_dir), kMacBundleName), L"Contents"), L"MacOS"));
}

void RemoveOtherMacClients(const MacPaths& paths, const MacInstalled& keep, const MacInstalled& keep_too) {
  const std::wstring kept = FileNameOf(Utf8ToWide(keep.install_dir));
  const std::wstring kept_too = keep_too.present() ? FileNameOf(Utf8ToWide(keep_too.install_dir)) : std::wstring();
  WIN32_FIND_DATAW found{};
  HANDLE search = FindFirstFileW(JoinPath(paths.apps, L"*").c_str(), &found);
  if (search == INVALID_HANDLE_VALUE) return;
  std::vector<std::wstring> stale;
  do {
    const std::wstring name = found.cFileName;
    if (name == L"." || name == L"..") continue;
    if ((found.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) == 0) continue;
    if ((found.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT) != 0) continue;
    if (name == kept || (!kept_too.empty() && name == kept_too)) continue;
    if (!StartsWithI(name, L"version-")) continue;
    stale.push_back(JoinPath(paths.apps, name));
  } while (FindNextFileW(search, &found));
  FindClose(search);
  for (const std::wstring& folder : stale) DeleteDirectoryTree(folder);
}

void RemoveOtherMacEngines(const MacPaths& paths, std::string_view keep) {
  const std::wstring kept = Utf8ToWide(keep);
  WIN32_FIND_DATAW found{};
  HANDLE search = FindFirstFileW(JoinPath(paths.engines, L"*").c_str(), &found);
  if (search == INVALID_HANDLE_VALUE) return;
  std::vector<std::wstring> stale;
  do {
    const std::wstring name = found.cFileName;
    if (name == L"." || name == L".." || name == kept) continue;
    if ((found.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) == 0) continue;
    if ((found.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT) != 0) continue;
    const std::wstring digits = name.size() > 8 && name.compare(name.size() - 8, 8, L".partial") == 0
                                    ? name.substr(0, name.size() - 8)
                                    : name;
    const bool engine_folder = digits.size() == kEngineIdLength &&
                               std::all_of(digits.begin(), digits.end(), [](wchar_t c) {
                                 return (c >= L'0' && c <= L'9') || (c >= L'a' && c <= L'f');
                               });
    if (engine_folder) stale.push_back(JoinPath(paths.engines, name));
  } while (FindNextFileW(search, &found));
  FindClose(search);
  for (const std::wstring& folder : stale) DeleteDirectoryTree(folder);
}

update::MacRemoteArchive InspectMacClientArchive(std::string_view upload, const std::atomic<bool>* cancel) {
  update::MacClientVersion version;
  version.upload = std::string(upload);
  const std::string url =
      update::MacArchiveUrl(version, update::MacProduct::kPlayer, update::MacArchitecture::kIntel);
  if (url.empty()) {
    update::MacRemoteArchive refused;
    refused.why = "that is not the name of a Roblox download";
    return refused;
  }
  const update::MacRangeReader read = [&url, cancel](std::uint64_t offset, std::uint64_t size, bool from_end) {
    update::MacRangeAnswer answer;
    if (size == 0 || size > update::kMacRemoteMostDirectoryBytes || Cancelled(cancel)) return answer;
    mocktail::update::HttpTransferRequest request;
    request.url = url;
    request.allowed_hosts = update::MacArchiveHosts();
    request.headers = {from_end ? "Range: bytes=-" + std::to_string(size)
                                : "Range: bytes=" + std::to_string(offset) + "-" + std::to_string(offset + size - 1)};
    request.maximum_bytes = static_cast<std::size_t>(size);
    request.transfer_timeout_ms = 60000;
    request.maximum_attempts = 2;
    request.cancel = cancel;
    mocktail::update::HttpBytesResult got = mocktail::update::DownloadBytes(request);
    answer.status = got.status_code;
    if (!got || got.status_code != 206) return answer;
    answer.ok = true;
    answer.bytes = std::move(got.bytes);
    return answer;
  };
  return update::InspectRemoteMacArchive(read);
}

MacInstallResult InstallMacClient(const LauncherPaths& paths, const MacInstalled& current,
                                  const MacProgressCallback& progress, const std::atomic<bool>* cancel,
                                  const update::MacClientVersion* wanted) {
  MacInstallResult result;
  constexpr int kSteps = 4;
  const auto report = [&](MacStage stage, int step, std::uint64_t done, std::uint64_t total) {
    if (progress) progress(MacProgress{stage, step, kSteps, done, total});
  };
  const auto fail = [&](std::wstring error) {
    result.error = std::move(error);
    return result;
  };
  const auto stopped = [&] {
    result.cancelled = true;
    result.error = L"Cancelled.";
    return result;
  };
  if (!MacSupportAvailable()) {
    AppendLog(&result.log, "this build names no engine to download");
    return fail(T(L"This version of Elixir can’t install the macOS client."));
  }
  const MacPaths mac = MacPathsOf(paths);
  const std::string engine = MacEngineId();
  std::wstring folder_error;
  for (const std::wstring& folder : {mac.root, mac.engines, mac.system_files, mac.apps, mac.downloads}) {
    if (!EnsureDirectory(folder, &folder_error)) return fail(folder_error);
  }

  report(MacStage::kChecking, 1, 0, 0);
  MacLatest latest;
  if (wanted != nullptr) {
    if (!update::IsMacUploadName(wanted->upload)) {
      AppendLog(&result.log, "refused the chosen version: it has no usable name for the download");
      return fail(T(L"This isn’t Roblox’s macOS client."));
    }
    latest.ok = true;
    latest.version = wanted->version;
    latest.upload = wanted->upload;
    AppendLog(&result.log, "chosen: Roblox's macOS client " + latest.version + " (" + latest.upload + ")");
  } else {
    latest = FetchLatestMacClient(cancel);
    if (Cancelled(cancel)) return stopped();
    if (!latest.ok) return fail(latest.error);
    AppendLog(&result.log, "Roblox's macOS client is " + latest.version + " (" + latest.upload + ")");
  }

  const std::vector<std::string>& github = RobloxAssetHosts();
  if (!MacEngineInstalled(mac, engine)) {
    const MacFile& file = MacEngineFile();
    const std::wstring archive = JoinPath(mac.downloads, Utf8ToWide(file.name));
    const Fetched fetched = FetchPinned(file, archive, github, MacStage::kEngine, 1, kSteps, progress, cancel,
                                        &result.log);
    if (fetched.cancelled) return stopped();
    if (!fetched.ok) return fail(fetched.error);
    const std::wstring partial = MacEngineDirectory(mac, engine) + L".partial";
    if (PathIsDirectory(partial)) DeleteDirectoryTree(partial);
    std::size_t files = 0;
    std::string unpack_error;
    if (!EnsureDirectory(partial, &folder_error)) return fail(folder_error);
    if (!mocktail::update::ExtractZipPrefix(std::filesystem::path(archive), "", std::filesystem::path(partial),
                                            static_cast<std::size_t>(kMostEngineBytes), &files, &unpack_error) ||
        !PathIsFile(JoinPath(partial, kMacEngineFileName))) {
      AppendLog(&result.log, "the engine could not be unpacked: " + unpack_error);
      DeleteDirectoryTree(partial);
      return fail(T(L"The download couldn’t be unpacked. Check that the disk has room and try again."));
    }
    if (!MoveIntoPlace(partial, MacEngineDirectory(mac, engine))) {
      AppendLog(&result.log, "the engine could not be moved into place (Windows error " +
                                 std::to_string(GetLastError()) + ")");
      DeleteDirectoryTree(partial);
      return fail(T(L"The download couldn’t be unpacked. Check that the disk has room and try again."));
    }
    DeleteFileW(archive.c_str());
    AppendLog(&result.log, "engine " + engine + " installed (" + std::to_string(files) + " files)");
  }
  if (Cancelled(cancel)) return stopped();

  if (!MacSystemFilesPresent(mac)) {
    for (const MacFile& file : MacSystemFiles()) {
      const Fetched fetched = FetchPinned(file, MacSystemFilePath(mac, file), github, MacStage::kSystemFiles, 2,
                                          kSteps, progress, cancel, &result.log);
      if (fetched.cancelled) return stopped();
      if (!fetched.ok) return fail(fetched.error);
    }
  }
  if (Cancelled(cancel)) return stopped();

  const std::wstring install_dir = JoinPath(mac.apps, Utf8ToWide(latest.upload));
  const bool client_present =
      PathIsDirectory(JoinPath(JoinPath(JoinPath(install_dir, kMacBundleName), L"Contents"), L"MacOS"));
  if (current.present() && current.upload == latest.upload && current.engine == engine && client_present) {
    result.ok = true;
    result.already_current = true;
    result.installed = current;
    return result;
  }
  std::string version = latest.version;
  if (!client_present) {
    if (wanted != nullptr) {
      const update::MacRemoteArchive remote = InspectMacClientArchive(latest.upload, cancel);
      if (Cancelled(cancel)) return stopped();
      AppendLog(&result.log, "the archive read by ranges (" + std::to_string(remote.bytes_read) + " bytes): " + remote.why);
      if (remote.verdict == update::MacRemoteVerdict::kGone) {
        return fail(TF(L"Roblox {0} is no longer available. Nothing was changed.", Utf8ToWide(latest.version)));
      }
      if (remote.verdict == update::MacRemoteVerdict::kNotIntel) {
        return fail(T(L"This isn’t Roblox’s macOS client."));
      }
    }
    update::MacClientVersion archive_of;
    archive_of.version = latest.version;
    archive_of.upload = latest.upload;
    const std::string url =
        update::MacArchiveUrl(archive_of, update::MacProduct::kPlayer, update::MacArchitecture::kIntel);
    const std::wstring archive = JoinPath(mac.downloads, Utf8ToWide(FileNameOfUrl(url)));
    mocktail::update::HttpTransferRequest request;
    request.url = url;
    request.allowed_hosts = update::MacArchiveHosts();
    request.maximum_bytes = static_cast<std::size_t>(kMacMostClientBytes);
    request.transfer_timeout_ms = 0;
    request.cancel = cancel;
    request.progress = [&](std::uint64_t done, std::uint64_t total) { report(MacStage::kRoblox, 3, done, total); };
    report(MacStage::kRoblox, 3, 0, 0);
    AppendLog(&result.log, "GET " + url);
    const mocktail::update::HttpDownloadResult downloaded =
        mocktail::update::DownloadFile(request, std::filesystem::path(archive));
    if (!downloaded) {
      AppendLog(&result.log, "  failed: " + downloaded.error);
      if (downloaded.cancelled) return stopped();
      return fail(T(L"The download failed. Check your internet connection and try again."));
    }
    AppendLog(&result.log, "  " + std::to_string(downloaded.bytes_written) + " bytes, sha256 " + downloaded.sha256);
    if (Cancelled(cancel)) return stopped();
    report(MacStage::kUnpacking, 4, 0, 0);
    const std::wstring partial = install_dir + L".partial";
    const MacUnpackResult unpacked = UnpackMacClient(archive, partial);
    result.log += unpacked.log;
    if (!unpacked.ok) {
      DeleteFileW(archive.c_str());
      return fail(unpacked.error);
    }
    if (!MoveIntoPlace(partial, install_dir)) {
      AppendLog(&result.log, "the client could not be moved into place (Windows error " +
                                 std::to_string(GetLastError()) + ")");
      DeleteDirectoryTree(partial);
      return fail(T(L"The download couldn’t be unpacked. Check that the disk has room and try again."));
    }
    DeleteFileW(archive.c_str());
    if (!unpacked.version.empty()) version = unpacked.version;
  }
  result.installed.version = version;
  result.installed.upload = latest.upload;
  result.installed.install_dir = WideToUtf8(install_dir);
  result.installed.engine = engine;
  result.installed.installed_at = UtcIsoTimestamp();
  const bool same_client = current.present() && current.upload == result.installed.upload;
  if (same_client) {
    AppendLog(&result.log, "Roblox " + version + " stays as it is; it runs on engine " + engine + " from now on");
  } else {
    RemoveOtherMacClients(mac, result.installed, current);
  }
  RemoveOtherMacEngines(mac, engine);
  result.ok = true;
  return result;
}

}
