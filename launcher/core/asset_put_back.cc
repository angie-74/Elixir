// Copyright 2026 Elixir Project Authors
// Licensed under the Apache License, Version 2.0
//
// The entry layout follows rbxcache (MIT), Copyright (c) 2026 pirxcy.

#include "core/asset_put_back.h"

#include <windows.h>

#include <algorithm>
#include <cstdint>
#include <cstring>
#include <initializer_list>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "core/instances.h"
#include "core/json.h"
#include "core/sqlite.h"
#include "core/util.h"

namespace elixir::launcher {

namespace {

constexpr wchar_t kStateFolder[] = L"AssetState";
constexpr wchar_t kSharedFolder[] = L"Assets";
constexpr wchar_t kAppliedFile[] = L"applied.json";
constexpr wchar_t kOriginalsFolder[] = L"originals";
constexpr std::size_t kInlineLimit = 7000;
constexpr std::size_t kHeadBytes = 65536;
constexpr std::size_t kWrapperBytes = 37;
constexpr std::uint64_t kMaxEntryBytes = 512ull << 20;
constexpr DWORD kShareAll = FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE;

enum class Outcome { kRestored, kLeft, kLost, kFailed };

struct Replaced {
  std::string id;
  std::string key;
  std::uint32_t sum = 0;
  std::uint32_t size = 0;
};

std::uint32_t Le32(const char* data) {
  std::uint32_t value = 0;
  std::memcpy(&value, data, 4);
  return value;
}

int HexValue(char c) {
  if (c >= '0' && c <= '9') return c - '0';
  if (c >= 'a' && c <= 'f') return c - 'a' + 10;
  return -1;
}

bool KeyOf(std::string_view hex, std::string* key) {
  if (hex.size() != 32) return false;
  key->assign(16, '\0');
  for (std::size_t i = 0; i < 16; ++i) {
    const int high = HexValue(hex[i * 2]);
    const int low = HexValue(hex[i * 2 + 1]);
    if (high < 0 || low < 0) return false;
    (*key)[i] = static_cast<char>((high << 4) | low);
  }
  return true;
}

bool BodyFacts(std::string_view entry, std::uint32_t* sum, std::uint32_t* size) {
  if (entry.size() < kWrapperBytes || entry.substr(0, 4) != "RBXH") return false;
  const std::size_t address = Le32(entry.data() + 8);
  if (address > entry.size() - kWrapperBytes) return false;
  const std::size_t at = 12 + address;
  *size = Le32(entry.data() + at + 13);
  *sum = Le32(entry.data() + at + 17);
  return true;
}

bool ReadHead(const std::wstring& path, std::string* out) {
  out->clear();
  const HANDLE file =
      CreateFileW(path.c_str(), GENERIC_READ, kShareAll, nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
  if (file == INVALID_HANDLE_VALUE) return false;
  out->resize(kHeadBytes);
  std::size_t done = 0;
  bool ok = true;
  while (done < out->size()) {
    DWORD read = 0;
    if (!ReadFile(file, out->data() + done, static_cast<DWORD>(out->size() - done), &read, nullptr)) {
      ok = false;
      break;
    }
    if (read == 0) break;
    done += read;
  }
  CloseHandle(file);
  out->resize(ok ? done : 0);
  return ok;
}

std::wstring EntryFile(const std::wstring& files, const std::string& id) {
  const std::wstring name = Utf8ToWide(id);
  return JoinPath(JoinPath(files, name.substr(0, 2)), name);
}

std::vector<Replaced> LoadReplaced(const std::wstring& state) {
  std::vector<Replaced> out;
  std::string text;
  std::wstring error;
  if (!ReadFileBytes(JoinPath(state, kAppliedFile), &text, &error, 32ull << 20)) return out;
  std::string parse_error;
  const std::optional<Json> json = Json::Parse(text, &parse_error);
  if (!json || !json->is_object()) return out;
  const Json* entries = json->Find("entries");
  if (entries == nullptr || !entries->is_array()) return out;
  for (const Json& item : entries->items()) {
    if (!item.is_object()) continue;
    Replaced replaced;
    replaced.id = ToLowerAscii(item.GetString("id"));
    if (!KeyOf(replaced.id, &replaced.key)) continue;
    replaced.sum = static_cast<std::uint32_t>(item.GetInt("written_sum", 0));
    replaced.size = static_cast<std::uint32_t>(item.GetInt("written_size", 0));
    out.push_back(std::move(replaced));
  }
  return out;
}

Outcome PutBackOne(SqliteDb* db, const std::wstring& files, const std::wstring& state, const Replaced& item) {
  const std::wstring file = EntryFile(files, item.id);
  std::string head;
  {
    SqliteStatement find = db->Prepare("SELECT content FROM files WHERE id = ?1");
    if (!find.valid()) return Outcome::kFailed;
    find.BindBlob(1, item.key);
    if (!find.Step()) return find.failed() ? Outcome::kFailed : Outcome::kLeft;
    if (!find.IsNull(0)) {
      head.assign(find.Blob(0));
    } else if (!ReadHead(file, &head)) {
      return Outcome::kLeft;
    }
  }
  std::uint32_t sum = 0;
  std::uint32_t size = 0;
  if (!BodyFacts(head, &sum, &size) || sum != item.sum || size != item.size) return Outcome::kLeft;
  std::string original;
  std::wstring error;
  const std::wstring kept = JoinPath(JoinPath(state, kOriginalsFolder), Utf8ToWide(item.id));
  if (!ReadFileBytes(kept, &original, &error, kMaxEntryBytes) || !BodyFacts(original, &sum, &size)) {
    return Outcome::kLost;
  }
  if (original.size() > kInlineLimit) {
    if (!EnsureDirectory(ParentDirectory(file), &error) ||
        !AtomicWriteFile(file, original, AtomicWriteBackup::kNone, &error)) {
      return Outcome::kFailed;
    }
    SqliteStatement update = db->Prepare("UPDATE files SET content = NULL, size = ?2 WHERE id = ?1");
    if (!update.valid()) return Outcome::kFailed;
    update.BindBlob(1, item.key);
    update.BindInt(2, static_cast<std::int64_t>(original.size()));
    return update.Run() ? Outcome::kRestored : Outcome::kFailed;
  }
  SqliteStatement update = db->Prepare("UPDATE files SET content = ?2, size = ?3 WHERE id = ?1");
  if (!update.valid()) return Outcome::kFailed;
  update.BindBlob(1, item.key);
  update.BindBlob(2, original);
  update.BindInt(3, static_cast<std::int64_t>(original.size()));
  if (!update.Run()) return Outcome::kFailed;
  DeleteFileW(file.c_str());
  return Outcome::kRestored;
}

void RemoveState(const std::wstring& state) {
  DeleteFileW(JoinPath(state, kAppliedFile).c_str());
  DeleteFileW(JoinPath(state, L"seen.tsv").c_str());
  WIN32_FIND_DATAW view{};
  const HANDLE find = FindFirstFileW(JoinPath(state, L"view-*").c_str(), &view);
  if (find != INVALID_HANDLE_VALUE) {
    do {
      if ((view.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) == 0) DeleteFileW(JoinPath(state, view.cFileName).c_str());
    } while (FindNextFileW(find, &view));
    FindClose(find);
  }
  DeleteDirectoryTree(JoinPath(state, kOriginalsFolder));
  DeleteDirectoryTree(JoinPath(state, L"thumbs"));
  RemoveDirectoryW(state.c_str());
}

}

bool AssetLeftoversWait(const LauncherPaths& shared, const LauncherPaths& window) {
  return PathIsDirectory(JoinPath(window.data_root, kStateFolder)) ||
         PathIsDirectory(JoinPath(shared.data_root, kSharedFolder));
}

AssetPutBack PutBackReplacedAssets(const LauncherPaths& window) {
  AssetPutBack result;
  const std::wstring state = JoinPath(window.data_root, kStateFolder);
  if (!PathIsDirectory(state)) return result;
  const std::vector<Replaced> replaced = LoadReplaced(state);
  const std::wstring app = AndroidAppDataDirectory(window, kRobloxPackage);
  const std::wstring database = JoinPath(JoinPath(JoinPath(app, L"files"), L"appData"), L"rbx-storage.db");
  if (!replaced.empty() && PathIsFile(database)) {
    const HANDLE reservation = TryReserveDataFolder(window.data_root);
    if (reservation == nullptr) {
      result.in_use = true;
      return result;
    }
    {
      SqliteDb db;
      std::wstring error;
      if (!db.Open(database, true, false, &error)) {
        result.failed = static_cast<int>(replaced.size());
      } else {
        const std::wstring files = JoinPath(app, L"rbx-storage");
        for (const Replaced& item : replaced) {
          switch (PutBackOne(&db, files, state, item)) {
            case Outcome::kRestored: ++result.restored; break;
            case Outcome::kLeft: ++result.left; break;
            case Outcome::kLost: ++result.lost; break;
            case Outcome::kFailed: ++result.failed; break;
          }
        }
      }
    }
    CloseHandle(reservation);
  }
  if (result.failed == 0) RemoveState(state);
  return result;
}

void RemoveAssetLeftovers(const LauncherPaths& shared) {
  const std::wstring folder = JoinPath(shared.data_root, kSharedFolder);
  if (!PathIsDirectory(folder)) return;
  for (const wchar_t* name : {L"rules.json", L"packs.json", L"ids.json"}) DeleteFileW(JoinPath(folder, name).c_str());
  DeleteDirectoryTree(JoinPath(folder, L"files"));
  DeleteDirectoryTree(JoinPath(folder, L"packs"));
  RemoveDirectoryW(folder.c_str());
}

}
