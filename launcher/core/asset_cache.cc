// Copyright 2026 Elixir Project Authors
// Licensed under the Apache License, Version 2.0

#include "core/asset_cache.h"

#include <atomic>
#include <cstdio>
#include <unordered_map>
#include <utility>

#include "core/i18n.h"
#include "core/instances.h"
#include "core/util.h"

namespace elixir::launcher {

namespace {

constexpr wchar_t kSeenFile[] = L"seen.tsv";
constexpr char kSeenVersion[] = "elixir-assets-1";
constexpr std::size_t kScanHeadBytes = 8192;
constexpr DWORD kShareAll = FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE;
constexpr int kCopyAttempts = 3;

struct FileStamp {
  std::uint64_t size = 0;
  std::uint64_t time = 0;
};

struct Seen {
  FileStamp stamp;
  AssetRecord facts;
};

using SeenMap = std::unordered_map<std::string, Seen>;

std::string KeyOf(const AssetId& id) { return std::string(reinterpret_cast<const char*>(id.data()), id.size()); }

FileStamp StampOf(const std::wstring& path) {
  FileStamp stamp;
  WIN32_FILE_ATTRIBUTE_DATA data{};
  if (!GetFileAttributesExW(path.c_str(), GetFileExInfoStandard, &data)) return stamp;
  stamp.size = (static_cast<std::uint64_t>(data.nFileSizeHigh) << 32) | data.nFileSizeLow;
  stamp.time = (static_cast<std::uint64_t>(data.ftLastWriteTime.dwHighDateTime) << 32) | data.ftLastWriteTime.dwLowDateTime;
  return stamp;
}

bool ReadShared(const std::wstring& path, std::uint64_t limit, std::string* out) {
  out->clear();
  const HANDLE file =
      CreateFileW(path.c_str(), GENERIC_READ, kShareAll, nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
  if (file == INVALID_HANDLE_VALUE) return false;
  LARGE_INTEGER size{};
  bool ok = GetFileSizeEx(file, &size) != 0;
  if (ok) {
    const std::uint64_t wanted = std::min<std::uint64_t>(static_cast<std::uint64_t>(size.QuadPart), limit);
    out->resize(static_cast<std::size_t>(wanted));
    std::size_t done = 0;
    while (ok && done < out->size()) {
      DWORD read = 0;
      const DWORD chunk = static_cast<DWORD>(std::min<std::size_t>(out->size() - done, 1u << 20));
      ok = ReadFile(file, out->data() + done, chunk, &read, nullptr) != 0 && read != 0;
      done += read;
    }
    if (!ok) out->clear();
  }
  CloseHandle(file);
  return ok;
}

bool CopyShared(const std::wstring& from, const std::wstring& to) {
  const HANDLE in =
      CreateFileW(from.c_str(), GENERIC_READ, kShareAll, nullptr, OPEN_EXISTING, FILE_FLAG_SEQUENTIAL_SCAN, nullptr);
  if (in == INVALID_HANDLE_VALUE) return false;
  const HANDLE out = CreateFileW(to.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
  if (out == INVALID_HANDLE_VALUE) {
    CloseHandle(in);
    return false;
  }
  std::string buffer(1u << 20, '\0');
  bool ok = true;
  for (;;) {
    DWORD read = 0;
    if (!ReadFile(in, buffer.data(), static_cast<DWORD>(buffer.size()), &read, nullptr)) {
      ok = false;
      break;
    }
    if (read == 0) break;
    DWORD written = 0;
    if (!WriteFile(out, buffer.data(), read, &written, nullptr) || written != read) {
      ok = false;
      break;
    }
  }
  CloseHandle(in);
  CloseHandle(out);
  if (!ok) DeleteFileW(to.c_str());
  return ok;
}

bool IsHexName(const wchar_t* name, std::size_t length) {
  for (std::size_t i = 0; i < length; ++i) {
    const wchar_t c = name[i];
    if (!((c >= L'0' && c <= L'9') || (c >= L'a' && c <= L'f') || (c >= L'A' && c <= L'F'))) return false;
  }
  return name[length] == L'\0';
}

void EnumerateFiles(const std::wstring& root, std::unordered_map<std::string, FileStamp>* out) {
  WIN32_FIND_DATAW folder{};
  const HANDLE folders = FindFirstFileExW(JoinPath(root, L"*").c_str(), FindExInfoBasic, &folder, FindExSearchNameMatch,
                                          nullptr, 0);
  if (folders == INVALID_HANDLE_VALUE) return;
  do {
    if ((folder.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) == 0 || !IsHexName(folder.cFileName, 2)) continue;
    WIN32_FIND_DATAW entry{};
    const HANDLE entries = FindFirstFileExW(JoinPath(JoinPath(root, folder.cFileName), L"*").c_str(), FindExInfoBasic,
                                            &entry, FindExSearchNameMatch, nullptr, FIND_FIRST_EX_LARGE_FETCH);
    if (entries == INVALID_HANDLE_VALUE) continue;
    do {
      if ((entry.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) != 0 || !IsHexName(entry.cFileName, 32)) continue;
      AssetId id;
      if (!ParseAssetId(WideToUtf8(entry.cFileName), &id)) continue;
      FileStamp stamp;
      stamp.size = (static_cast<std::uint64_t>(entry.nFileSizeHigh) << 32) | entry.nFileSizeLow;
      stamp.time = (static_cast<std::uint64_t>(entry.ftLastWriteTime.dwHighDateTime) << 32) | entry.ftLastWriteTime.dwLowDateTime;
      (*out)[KeyOf(id)] = stamp;
    } while (FindNextFileW(entries, &entry));
    FindClose(entries);
  } while (FindNextFileW(folders, &folder));
  FindClose(folders);
}

bool ParseNumber(std::string_view text, std::uint64_t* value) {
  if (text.empty() || text.size() > 20) return false;
  std::uint64_t result = 0;
  for (const char c : text) {
    if (c < '0' || c > '9') return false;
    result = result * 10 + static_cast<std::uint64_t>(c - '0');
  }
  *value = result;
  return true;
}

SeenMap LoadSeen(const std::wstring& path) {
  SeenMap seen;
  std::string text;
  std::wstring error;
  if (!ReadFileBytes(path, &text, &error, 64ull << 20)) return seen;
  std::size_t line_start = 0;
  bool first = true;
  while (line_start < text.size()) {
    std::size_t line_end = text.find('\n', line_start);
    if (line_end == std::string::npos) line_end = text.size();
    const std::string_view line(text.data() + line_start, line_end - line_start);
    line_start = line_end + 1;
    if (first) {
      first = false;
      if (line != kSeenVersion) return seen;
      continue;
    }
    std::string_view fields[17];
    std::size_t count = 0;
    std::size_t at = 0;
    while (count < 17) {
      const std::size_t tab = line.find('\t', at);
      if (tab == std::string_view::npos) {
        fields[count++] = line.substr(at);
        break;
      }
      fields[count++] = line.substr(at, tab - at);
      at = tab + 1;
    }
    if (count != 17) continue;
    Seen item;
    std::uint64_t numbers[13] = {};
    const int numeric[13] = {1, 2, 5, 6, 8, 9, 10, 11, 12, 13, 14, 15, 16};
    bool ok = ParseAssetId(fields[0], &item.facts.id);
    for (int i = 0; ok && i < 13; ++i) ok = ParseNumber(fields[numeric[i]], &numbers[i]);
    if (!ok) continue;
    item.stamp.size = numbers[0];
    item.stamp.time = numbers[1];
    item.facts.kind = AssetKindFromName(fields[3]);
    item.facts.extension = std::string(fields[4] == "-" ? std::string_view() : fields[4]);
    item.facts.body_sum = static_cast<std::uint32_t>(numbers[2]);
    item.facts.body_size = static_cast<std::uint32_t>(numbers[3]);
    item.facts.texture = std::string(fields[7] == "-" ? std::string_view() : fields[7]);
    item.facts.pack_index = static_cast<int>(numbers[4]) - 1;
    item.facts.first_level = static_cast<int>(numbers[5]) - 1;
    item.facts.levels = static_cast<std::uint32_t>(numbers[6]);
    item.facts.width = static_cast<std::uint32_t>(numbers[7]);
    item.facts.height = static_cast<std::uint32_t>(numbers[8]);
    item.facts.full_width = static_cast<std::uint32_t>(numbers[9]);
    item.facts.full_height = static_cast<std::uint32_t>(numbers[10]);
    item.facts.vk_format = static_cast<std::uint32_t>(numbers[11]);
    item.facts.writable = numbers[12] != 0;
    seen[KeyOf(item.facts.id)] = std::move(item);
  }
  return seen;
}

void SaveSeen(const std::wstring& path, const SeenMap& seen) {
  std::string text = kSeenVersion;
  text.push_back('\n');
  text.reserve(seen.size() * 140 + 32);
  char line[512];
  for (const auto& [key, item] : seen) {
    const AssetRecord& facts = item.facts;
    const int length = std::snprintf(
        line, sizeof(line), "%s\t%llu\t%llu\t%s\t%s\t%u\t%u\t%s\t%d\t%d\t%u\t%u\t%u\t%u\t%u\t%u\t%d\n",
        AssetIdHex(facts.id).c_str(), static_cast<unsigned long long>(item.stamp.size),
        static_cast<unsigned long long>(item.stamp.time), AssetKindName(facts.kind),
        facts.extension.empty() ? "-" : facts.extension.c_str(), facts.body_sum, facts.body_size,
        facts.texture.empty() ? "-" : facts.texture.c_str(), facts.pack_index + 1, facts.first_level + 1, facts.levels,
        facts.width, facts.height, facts.full_width, facts.full_height, facts.vk_format, facts.writable ? 1 : 0);
    if (length > 0 && static_cast<std::size_t>(length) < sizeof(line)) text.append(line, static_cast<std::size_t>(length));
  }
  std::wstring error;
  AtomicWriteFile(path, text, AtomicWriteBackup::kNone, &error);
}

bool SafeField(const std::string& text) {
  for (const char c : text) {
    if (c == '\t' || c == '\n' || c == '\r') return false;
  }
  return text.size() <= 64;
}

}

std::string AssetIdHex(const AssetId& id) {
  static constexpr char kDigits[] = "0123456789abcdef";
  std::string out(32, '0');
  for (std::size_t i = 0; i < id.size(); ++i) {
    out[i * 2] = kDigits[id[i] >> 4];
    out[i * 2 + 1] = kDigits[id[i] & 15];
  }
  return out;
}

bool ParseAssetId(std::string_view hex, AssetId* id) {
  if (hex.size() != 32) return false;
  for (std::size_t i = 0; i < 32; ++i) {
    const char c = hex[i];
    int value = 0;
    if (c >= '0' && c <= '9') {
      value = c - '0';
    } else if (c >= 'a' && c <= 'f') {
      value = c - 'a' + 10;
    } else if (c >= 'A' && c <= 'F') {
      value = c - 'A' + 10;
    } else {
      return false;
    }
    if ((i & 1) == 0) {
      (*id)[i / 2] = static_cast<std::uint8_t>(value << 4);
    } else {
      (*id)[i / 2] = static_cast<std::uint8_t>((*id)[i / 2] | value);
    }
  }
  return true;
}

AssetCachePaths AssetCachePathsFor(const LauncherPaths& paths) {
  AssetCachePaths out;
  const std::wstring app = AndroidAppDataDirectory(paths, kRobloxPackage);
  out.data_root = paths.data_root;
  out.database = JoinPath(JoinPath(JoinPath(app, L"files"), L"appData"), L"rbx-storage.db");
  out.files = JoinPath(app, L"rbx-storage");
  out.state = JoinPath(paths.data_root, L"AssetState");
  return out;
}

std::wstring AssetEntryFile(const AssetCachePaths& paths, const AssetId& id) {
  const std::wstring name = Utf8ToWide(AssetIdHex(id));
  return JoinPath(JoinPath(paths.files, name.substr(0, 2)), name);
}

bool AssetCacheExists(const AssetCachePaths& paths) { return PathIsFile(paths.database); }

bool DescribeAssetEntry(std::string_view head, AssetRecord* record) {
  AssetWrapper wrapper;
  if (!ParseAssetWrapper(head, &wrapper)) return false;
  record->body_sum = wrapper.body_sum;
  record->body_size = static_cast<std::uint32_t>(wrapper.body_size);
  std::string_view body;
  if (head.size() > wrapper.body_offset) body = head.substr(wrapper.body_offset, wrapper.body_size);
  const AssetType type = SniffAsset(body);
  record->kind = type.kind;
  record->extension = type.extension;
  record->texture.clear();
  record->writable = false;
  if (type.kind != AssetKind::kTexture) return true;
  TexturePack pack;
  if (!ParseTexturePack(body, &pack)) {
    record->kind = AssetKind::kOther;
    return true;
  }
  record->texture = SafeField(pack.content_hash) ? pack.content_hash : std::string();
  record->pack_index = pack.pack_index;
  record->first_level = pack.first_level;
  record->levels = static_cast<std::uint32_t>(pack.levels.size());
  record->width = pack.width;
  record->height = pack.height;
  record->full_width = pack.full_width;
  record->full_height = pack.full_height;
  record->vk_format = pack.vk_format;
  record->writable = !record->texture.empty() && TextureIsWritable(pack);
  return true;
}

bool ScanAssetIndex(SqliteDb* db, const AssetCachePaths& paths, const AssetScanRange& range,
                    std::vector<AssetRecord>* records, std::int64_t* last_row, const AssetScanProgress& progress,
                    std::wstring* error) {
  records->clear();
  {
    SqliteStatement top = db->Prepare("SELECT max(rowid) FROM files", error);
    if (!top.valid()) return false;
    const std::int64_t value = top.Step() ? top.Int(0) : 0;
    if (top.failed()) {
      if (error != nullptr) *error = db->LastError();
      return false;
    }
    if (last_row != nullptr) *last_row = value;
  }
  std::vector<AssetRecord> waiting;
  const auto take = [records, &waiting](SqliteStatement& statement) {
    const std::string_view id = statement.Blob(1);
    if (id.size() != 16) return;
    AssetRecord record;
    std::copy(id.begin(), id.end(), reinterpret_cast<char*>(record.id.data()));
    record.row = statement.Int(0);
    record.stored = static_cast<std::uint64_t>(statement.Int(2));
    record.used_ms = statement.Int(3);
    if (statement.IsNull(4)) {
      waiting.push_back(std::move(record));
      return;
    }
    record.in_database = true;
    if (DescribeAssetEntry(statement.Blob(4), &record)) records->push_back(std::move(record));
  };
  if (range.everything) {
    SqliteStatement all = db->Prepare("SELECT rowid, id, size, atime, content FROM files WHERE category = 10", error);
    if (!all.valid()) return false;
    while (all.Step()) take(all);
    if (all.failed()) {
      if (error != nullptr) *error = db->LastError();
      return false;
    }
  } else {
    SqliteStatement fresh =
        db->Prepare("SELECT rowid, id, size, atime, content FROM files WHERE category = 10 AND rowid > ?1", error);
    if (!fresh.valid()) return false;
    fresh.BindInt(1, range.after_row);
    while (fresh.Step()) take(fresh);
    if (fresh.failed()) {
      if (error != nullptr) *error = db->LastError();
      return false;
    }
    SqliteStatement one =
        db->Prepare("SELECT rowid, id, size, atime, content FROM files WHERE category = 10 AND id = ?1", error);
    if (!one.valid()) return false;
    for (const AssetId& id : range.also) {
      one.BindBlob(1, KeyOf(id));
      if (one.Step() && one.Int(0) <= range.after_row) take(one);
      one.Reset();
    }
  }
  std::unordered_map<std::string, FileStamp> on_disk;
  SeenMap seen;
  bool seen_changed = false;
  const std::wstring seen_path = JoinPath(paths.state, kSeenFile);
  if (range.everything) {
    EnumerateFiles(paths.files, &on_disk);
    seen = LoadSeen(seen_path);
  }
  std::size_t done = 0;
  const std::size_t total = waiting.size();
  std::string head;
  for (AssetRecord& record : waiting) {
    ++done;
    const std::string key = KeyOf(record.id);
    FileStamp stamp;
    if (range.everything) {
      const auto disk = on_disk.find(key);
      if (disk == on_disk.end()) continue;
      stamp = disk->second;
      const auto known = seen.find(key);
      if (known != seen.end() && known->second.stamp.size == stamp.size && known->second.stamp.time == stamp.time) {
        AssetRecord facts = known->second.facts;
        facts.row = record.row;
        facts.stored = record.stored;
        facts.used_ms = record.used_ms;
        facts.in_database = false;
        records->push_back(std::move(facts));
        continue;
      }
    }
    if (ReadShared(AssetEntryFile(paths, record.id), kScanHeadBytes, &head) && DescribeAssetEntry(head, &record)) {
      if (range.everything) {
        seen[key] = Seen{stamp, record};
        seen_changed = true;
      }
      records->push_back(std::move(record));
    }
    if (progress && (done % 64 == 0 || done == total)) progress(done, total);
  }
  if (range.everything) {
    for (auto it = seen.begin(); it != seen.end();) {
      if (on_disk.find(it->first) == on_disk.end()) {
        it = seen.erase(it);
        seen_changed = true;
      } else {
        ++it;
      }
    }
    if (seen_changed && EnsureDirectory(paths.state, nullptr)) SaveSeen(seen_path, seen);
  }
  return true;
}

bool ReadAssetEntry(SqliteDb* db, const AssetCachePaths& paths, const AssetId& id, std::string* entry) {
  entry->clear();
  SqliteStatement statement = db->Prepare("SELECT content FROM files WHERE id = ?1");
  if (!statement.valid()) return false;
  statement.BindBlob(1, KeyOf(id));
  if (!statement.Step()) return false;
  if (!statement.IsNull(0)) {
    entry->assign(statement.Blob(0));
    return true;
  }
  return ReadShared(AssetEntryFile(paths, id), kMaxAssetEntryBytes, entry);
}

std::shared_ptr<AssetSnapshot> AssetSnapshot::Take(const AssetCachePaths& paths, std::wstring* error) {
  if (!AssetCacheExists(paths)) return nullptr;
  if (!EnsureDirectory(paths.state, error)) return nullptr;
  WIN32_FIND_DATAW stale{};
  const HANDLE find = FindFirstFileW(JoinPath(paths.state, L"view-*").c_str(), &stale);
  if (find != INVALID_HANDLE_VALUE) {
    do {
      DeleteFileW(JoinPath(paths.state, stale.cFileName).c_str());
    } while (FindNextFileW(find, &stale));
    FindClose(find);
  }
  static std::atomic<unsigned> counter{0};
  wchar_t name[64];
  std::swprintf(name, 64, L"view-%lu-%u.db", static_cast<unsigned long>(GetCurrentProcessId()), counter.fetch_add(1));
  std::shared_ptr<AssetSnapshot> snapshot(new AssetSnapshot());
  snapshot->paths_ = paths;
  snapshot->copy_ = JoinPath(paths.state, name);
  const std::wstring wal = paths.database + L"-wal";
  const auto stamps = [&paths, &wal](std::uint64_t out[4]) {
    const FileStamp db = StampOf(paths.database);
    const FileStamp log = StampOf(wal);
    out[0] = db.size;
    out[1] = db.time;
    out[2] = log.size;
    out[3] = log.time;
  };
  bool copied = false;
  for (int attempt = 0; attempt < kCopyAttempts; ++attempt) {
    std::uint64_t before[4];
    stamps(before);
    DeleteFileW((snapshot->copy_ + L"-wal").c_str());
    DeleteFileW((snapshot->copy_ + L"-shm").c_str());
    if (before[2] != 0) CopyShared(wal, snapshot->copy_ + L"-wal");
    copied = CopyShared(paths.database, snapshot->copy_);
    if (!copied) break;
    stamps(snapshot->source_stamp_);
    if (std::equal(before, before + 4, snapshot->source_stamp_)) break;
  }
  if (!copied) {
    if (error != nullptr) *error = T(L"That file can’t be read.");
    return nullptr;
  }
  if (!snapshot->db_.Open(snapshot->copy_, true, false, error)) return nullptr;
  return snapshot;
}

AssetSnapshot::~AssetSnapshot() {
  db_.Close();
  DeleteFileW(copy_.c_str());
  DeleteFileW((copy_ + L"-wal").c_str());
  DeleteFileW((copy_ + L"-shm").c_str());
}

bool AssetSnapshot::Scan(std::vector<AssetRecord>* records, const AssetScanProgress& progress, std::wstring* error) {
  std::lock_guard<std::mutex> lock(mutex_);
  return ScanAssetIndex(&db_, paths_, AssetScanRange{}, records, nullptr, progress, error);
}

bool AssetSnapshot::ReadEntry(const AssetId& id, std::string* entry) {
  std::lock_guard<std::mutex> lock(mutex_);
  return ReadAssetEntry(&db_, paths_, id, entry);
}

bool AssetSnapshot::SourceChanged() const {
  const FileStamp db = StampOf(paths_.database);
  const FileStamp log = StampOf(paths_.database + L"-wal");
  return db.size != source_stamp_[0] || db.time != source_stamp_[1] || log.size != source_stamp_[2] ||
         log.time != source_stamp_[3];
}

std::unique_ptr<AssetStore> AssetStore::Open(const AssetCachePaths& paths, bool* in_use, std::wstring* error) {
  if (in_use != nullptr) *in_use = false;
  std::unique_ptr<AssetStore> store(new AssetStore());
  store->paths_ = paths;
  store->reservation_ = TryReserveDataFolder(paths.data_root);
  if (store->reservation_ == nullptr) {
    if (in_use != nullptr) *in_use = true;
    return nullptr;
  }
  if (!AssetCacheExists(paths)) return nullptr;
  if (!store->db_.Open(paths.database, true, false, error)) return nullptr;
  return store;
}

AssetStore::~AssetStore() {
  db_.Close();
  if (reservation_ != nullptr) CloseHandle(reservation_);
}

bool AssetStore::ReadEntry(const AssetId& id, std::string* entry) { return ReadAssetEntry(&db_, paths_, id, entry); }

bool AssetStore::WriteEntry(const AssetId& id, std::string_view entry, std::wstring* error) {
  const std::wstring file = AssetEntryFile(paths_, id);
  const std::string key = KeyOf(id);
  if (entry.size() > kAssetInlineLimit) {
    if (!EnsureDirectory(ParentDirectory(file), error)) return false;
    if (!AtomicWriteFile(file, entry, AtomicWriteBackup::kNone, error)) return false;
    SqliteStatement update = db_.Prepare("UPDATE files SET content = NULL, size = ?2 WHERE id = ?1", error);
    if (!update.valid()) return false;
    update.BindBlob(1, key);
    update.BindInt(2, static_cast<std::int64_t>(entry.size()));
    if (!update.Run()) {
      if (error != nullptr) *error = db_.LastError();
      return false;
    }
    return true;
  }
  SqliteStatement update = db_.Prepare("UPDATE files SET content = ?2, size = ?3 WHERE id = ?1", error);
  if (!update.valid()) return false;
  update.BindBlob(1, key);
  update.BindBlob(2, entry);
  update.BindInt(3, static_cast<std::int64_t>(entry.size()));
  if (!update.Run()) {
    if (error != nullptr) *error = db_.LastError();
    return false;
  }
  DeleteFileW(file.c_str());
  return true;
}

}
