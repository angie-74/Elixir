// Copyright 2026 Elixir Project Authors
// Licensed under the Apache License, Version 2.0

#include "core/asset_rules.h"

#include <windows.h>

#include <algorithm>
#include <cstdio>
#include <memory>
#include <optional>
#include <set>
#include <unordered_map>
#include <utility>

#include "core/asset_images.h"
#include "core/asset_packs.h"
#include "core/etc2_writer.h"
#include "core/i18n.h"
#include "core/json.h"
#include "core/util.h"

namespace elixir::launcher {

namespace {

constexpr wchar_t kAppliedFile[] = L"applied.json";
constexpr wchar_t kOriginalsFolder[] = L"originals";
constexpr wchar_t kFilesFolder[] = L"files";
constexpr int kMaxGroupDepth = 8;

bool IsDigits(std::string_view text) {
  if (text.empty()) return false;
  for (const char c : text) {
    if (c < '0' || c > '9') return false;
  }
  return true;
}

std::string Hex8(std::uint32_t value) {
  char text[16];
  std::snprintf(text, sizeof(text), "%08x", value);
  return text;
}

bool SafeRelative(std::string_view path) {
  if (path.empty() || path.size() > 240 || path.front() == '/' || path.front() == '\\') return false;
  std::size_t begin = 0;
  while (begin <= path.size()) {
    std::size_t end = path.find_first_of("/\\", begin);
    if (end == std::string_view::npos) end = path.size();
    const std::string_view part = path.substr(begin, end - begin);
    if (part.empty() || part == "." || part == "..") return false;
    for (const char c : part) {
      if (c == ':' || c == '\0' || c == '*' || c == '?' || c == '"' || c == '<' || c == '>' || c == '|') return false;
    }
    begin = end + 1;
  }
  return true;
}

void TakeRules(const Json& items, const std::wstring& folder, bool enabled, int depth, AssetRuleFile* out) {
  if (!items.is_array() || depth > kMaxGroupDepth) return;
  for (const Json& item : items.items()) {
    if (!item.is_object()) continue;
    const bool on = enabled && item.GetBool("enabled", true);
    if (item.GetString("type") == "group") {
      if (const Json* children = item.Find("children")) TakeRules(*children, folder, on, depth + 1, out);
      continue;
    }
    AssetRule rule;
    rule.name = item.GetString("name");
    rule.enabled = on;
    const Json* ids = item.Find("replace_ids");
    if (ids != nullptr && ids->is_array()) {
      for (const Json& id : ids->items()) {
        std::string text;
        if (id.is_string()) {
          text = ToLowerAscii(TrimAscii(id.string_ref()));
        } else if (id.is_integer() && id.AsInt(0) > 0) {
          text = std::to_string(id.AsInt(0));
        }
        if (text.empty() || text.size() > 64) continue;
        if (IsDigits(text)) {
          if (text.size() <= 18) rule.numbers.push_back(std::stoull(text));
        } else {
          rule.targets.push_back(std::move(text));
        }
      }
    }
    const std::string mode = ToLowerAscii(item.GetString("mode", "local"));
    const std::string local = item.GetString("local_path");
    if (mode != "local" || !SafeRelative(local) || (rule.targets.empty() && rule.numbers.empty())) {
      ++out->unusable;
      continue;
    }
    std::wstring relative = Utf8ToWide(local);
    std::replace(relative.begin(), relative.end(), L'/', L'\\');
    rule.file = JoinPath(folder, relative);
    out->rules.push_back(std::move(rule));
  }
}

bool KindNamed(std::string_view name, AssetKind kind) {
  if (name == "image" || name == "decal" || name == "texture" || name == "picture") {
    return kind == AssetKind::kPicture || kind == AssetKind::kTexture;
  }
  if (name == "audio" || name == "sound") return kind == AssetKind::kSound;
  if (name == "font" || name == "fontface") return kind == AssetKind::kFont;
  return false;
}

bool FileStamp(const std::wstring& path, std::uint64_t* size, std::uint64_t* time) {
  WIN32_FILE_ATTRIBUTE_DATA data{};
  if (!GetFileAttributesExW(path.c_str(), GetFileExInfoStandard, &data)) return false;
  if ((data.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) != 0) return false;
  *size = (static_cast<std::uint64_t>(data.nFileSizeHigh) << 32) | data.nFileSizeLow;
  *time = (static_cast<std::uint64_t>(data.ftLastWriteTime.dwHighDateTime) << 32) | data.ftLastWriteTime.dwLowDateTime;
  return true;
}

std::string SourceSignature(const std::wstring& path) {
  std::uint64_t size = 0;
  std::uint64_t time = 0;
  if (!FileStamp(path, &size, &time)) return {};
  char text[80];
  std::snprintf(text, sizeof(text), "%08x-%llu-%llu", Xxh32(ToLowerAscii(WideToUtf8(path)), 0),
                static_cast<unsigned long long>(size), static_cast<unsigned long long>(time));
  return text;
}

std::string RulesSignature(const std::vector<AssetRule>& rules) {
  std::string all;
  for (const AssetRule& rule : rules) {
    if (!rule.enabled) continue;
    for (const std::string& target : rule.targets) {
      all += target;
      all.push_back('\n');
    }
    all += SourceSignature(rule.file);
    all.push_back('\f');
  }
  return Hex8(Xxh32(all, 0)) + "-" + std::to_string(all.size());
}

class Source {
 public:
  explicit Source(std::wstring path) : path_(std::move(path)) {}

  bool Load() {
    if (loaded_) return ok_;
    loaded_ = true;
    std::wstring error;
    ok_ = ReadFileBytes(path_, &bytes_, &error, kMaxReplacementBytes) && !bytes_.empty();
    if (ok_) type_ = SniffAsset(bytes_);
    return ok_;
  }

  AssetKind kind() const { return type_.kind; }
  const std::string& bytes() const { return bytes_; }

  const Picture* picture() {
    if (!decoded_) {
      decoded_ = true;
      has_picture_ = Load() && DecodePicture(bytes_, &picture_);
    }
    return has_picture_ ? &picture_ : nullptr;
  }

  const std::string& PictureBytes() {
    if (picture_bytes_.empty()) {
      if (const Picture* decoded = picture()) picture_bytes_ = EncodePng(*decoded);
    }
    return picture_bytes_;
  }

 private:
  std::wstring path_;
  bool loaded_ = false;
  bool ok_ = false;
  bool decoded_ = false;
  bool has_picture_ = false;
  std::string bytes_;
  AssetType type_;
  Picture picture_;
  std::string picture_bytes_;
};

bool BuildReplacement(AssetKind kind, std::string_view original, Source* source, std::string* out) {
  AssetWrapper wrapper;
  if (!ParseAssetWrapper(original, &wrapper)) return false;
  if (original.size() < wrapper.body_offset || original.size() - wrapper.body_offset < wrapper.body_size) return false;
  const std::string_view body = original.substr(wrapper.body_offset, wrapper.body_size);
  std::string replaced;
  switch (kind) {
    case AssetKind::kPicture:
      replaced = source->PictureBytes();
      break;
    case AssetKind::kTexture: {
      TexturePack pack;
      if (!ParseTexturePack(body, &pack) || !TextureIsWritable(pack)) return false;
      const Picture* picture = source->picture();
      if (picture == nullptr) return false;
      const Etc2Layout layout = TextureHasAlpha(pack) ? Etc2Layout::kRgba8 : Etc2Layout::kRgb8;
      std::vector<std::string> levels;
      Picture level;
      for (std::size_t i = 0; i < pack.levels.size(); ++i) {
        std::uint32_t width = 0;
        std::uint32_t height = 0;
        TextureLevelSize(pack, i, &width, &height);
        level = ResizePicture(i == 0 ? *picture : level, width, height);
        if (level.empty()) return false;
        levels.push_back(EncodeEtc2(layout, level.rgba.data(), width, height));
      }
      replaced = RebuildTexturePack(body, pack, levels);
      break;
    }
    case AssetKind::kSound:
    case AssetKind::kFont:
      if (!source->Load() || source->kind() != kind) return false;
      replaced = source->bytes();
      break;
    default:
      return false;
  }
  if (replaced.empty()) return false;
  *out = ReplaceAssetBody(original, wrapper, replaced);
  return !out->empty();
}

Json TargetJson(const std::string& id, const AppliedAsset& applied) {
  Json item = Json::MakeObject();
  item.Set("id", Json(id));
  item.Set("kind", Json(AssetKindName(applied.original.kind)));
  item.Set("texture", Json(applied.original.texture));
  item.Set("sum", Json(static_cast<std::int64_t>(applied.original.sum)));
  item.Set("size", Json(static_cast<std::int64_t>(applied.original.size)));
  item.Set("written_sum", Json(static_cast<std::int64_t>(applied.written_sum)));
  item.Set("written_size", Json(static_cast<std::int64_t>(applied.written_size)));
  item.Set("signature", Json(applied.signature));
  return item;
}

bool SaveApplied(const AssetCachePaths& cache, const AppliedAssets& state) {
  Json entries = Json::MakeArray();
  for (const auto& [id, applied] : state.entries) entries.Push(TargetJson(id, applied));
  Json root = Json::MakeObject();
  root.Set("rules", Json(state.rules));
  root.Set("last_row", Json(state.last_row));
  root.Set("entries", std::move(entries));
  std::wstring error;
  return EnsureDirectory(cache.state, &error) &&
         AtomicWriteFile(JoinPath(cache.state, kAppliedFile), root.Dump(1) + "\n", AtomicWriteBackup::kNone, &error);
}

std::wstring OwnFilesFolder(const LauncherPaths& paths) { return JoinPath(AssetsDirectory(paths), kFilesFolder); }

void DropOwnFile(const LauncherPaths& paths, const std::wstring& file, const std::vector<AssetRule>& still_used) {
  for (const AssetRule& rule : still_used) {
    if (PathsEqual(rule.file, file)) return;
  }
  if (PathsEqual(ParentDirectory(file), OwnFilesFolder(paths))) DeleteFileW(file.c_str());
}

}

AssetRuleFile ReadAssetRules(const std::wstring& path) {
  AssetRuleFile out;
  std::string text;
  if (!ReadFileBytes(path, &text, &out.error, 8ull << 20)) return out;
  std::string_view view = text;
  if (view.size() >= 3 && view.substr(0, 3) == "\xEF\xBB\xBF") view.remove_prefix(3);
  std::string parse_error;
  const std::optional<Json> json = Json::Parse(view, &parse_error);
  const Json* list = nullptr;
  if (json) list = json->is_array() ? &*json : json->Find("replacement_rules");
  if (list == nullptr || !list->is_array()) {
    out.error = T(L"That file isn’t a list of replacements.");
    return out;
  }
  TakeRules(*list, ParentDirectory(path), true, 0, &out);
  out.ok = true;
  return out;
}

bool WriteAssetRules(const std::wstring& path, const std::vector<AssetRule>& rules, std::wstring* error) {
  const std::wstring folder = ParentDirectory(path);
  Json list = Json::MakeArray();
  for (const AssetRule& rule : rules) {
    if (rule.file.size() <= folder.size() + 1 || !StartsWithI(rule.file, folder) || rule.file[folder.size()] != L'\\') {
      continue;
    }
    std::wstring relative = rule.file.substr(folder.size() + 1);
    std::replace(relative.begin(), relative.end(), L'\\', L'/');
    Json ids = Json::MakeArray();
    for (const std::string& target : rule.targets) ids.Push(Json(target));
    for (const std::uint64_t number : rule.numbers) ids.Push(Json(std::to_string(number)));
    Json item = Json::MakeObject();
    item.Set("name", Json(rule.name));
    item.Set("replace_ids", std::move(ids));
    item.Set("mode", Json("local"));
    item.Set("local_path", Json(WideToUtf8(relative)));
    item.Set("enabled", Json(rule.enabled));
    list.Push(std::move(item));
  }
  Json root = Json::MakeObject();
  root.Set("replacement_rules", std::move(list));
  if (!EnsureDirectory(folder, error)) return false;
  return AtomicWriteFile(path, root.Dump(2) + "\n", AtomicWriteBackup::kNone, error);
}

std::wstring AssetsDirectory(const LauncherPaths& paths) { return JoinPath(paths.data_root, L"Assets"); }

std::wstring AssetRulesFile(const LauncherPaths& paths) { return JoinPath(AssetsDirectory(paths), L"rules.json"); }

AssetTarget AssetTargetOf(const AssetRecord& record) {
  AssetTarget target;
  target.kind = record.kind;
  target.id = AssetIdHex(record.id);
  target.texture = record.texture;
  target.sum = record.body_sum;
  target.size = record.body_size;
  return target;
}

std::string AssetFingerprint(std::uint32_t sum, std::uint32_t size) { return "#" + Hex8(sum) + "." + std::to_string(size); }

std::vector<std::string> AssetTargetNames(const AssetTarget& target) {
  if (target.kind == AssetKind::kTexture && !target.texture.empty()) return {target.texture};
  return {target.id, AssetFingerprint(target.sum, target.size)};
}

bool AssetRuleMatches(const AssetRule& rule, const AssetTarget& target) {
  if (rule.targets.empty()) return false;
  const std::string fingerprint = AssetFingerprint(target.sum, target.size);
  for (const std::string& name : rule.targets) {
    if (name == target.id || name == fingerprint) return true;
    if (!target.texture.empty() && name == target.texture) return true;
    if (KindNamed(name, target.kind)) return true;
  }
  return false;
}

const AssetRule* FindAssetRule(const std::vector<AssetRule>& rules, const AssetTarget& target) {
  for (auto rule = rules.rbegin(); rule != rules.rend(); ++rule) {
    if (rule->enabled && AssetRuleMatches(*rule, target)) return &*rule;
  }
  return nullptr;
}

bool AssetFileSuits(AssetKind kind, const std::wstring& file) {
  std::uint64_t size = 0;
  std::uint64_t time = 0;
  if (!FileStamp(file, &size, &time) || size == 0 || size > kMaxReplacementBytes) return false;
  std::string bytes;
  std::wstring error;
  if (!ReadFileBytes(file, &bytes, &error, kMaxReplacementBytes)) return false;
  const AssetType type = SniffAsset(bytes);
  switch (kind) {
    case AssetKind::kPicture:
    case AssetKind::kTexture: {
      Picture picture;
      return DecodePicture(bytes, &picture);
    }
    case AssetKind::kSound:
      return type.kind == AssetKind::kSound;
    case AssetKind::kFont: {
      const std::string_view extension = type.extension;
      return type.kind == AssetKind::kFont && (extension == "ttf" || extension == "otf");
    }
    default:
      return false;
  }
}

std::vector<AssetRule> LoadActiveAssetRules(const LauncherPaths& paths) {
  std::vector<AssetRule> rules = LoadEnabledPackRules(paths);
  AssetRuleFile own = ReadAssetRules(AssetRulesFile(paths));
  for (AssetRule& rule : own.rules) {
    if (rule.enabled) rules.push_back(std::move(rule));
  }
  return rules;
}

bool SetAssetReplacement(const LauncherPaths& paths, const AssetTarget& target, const std::wstring& source,
                         std::wstring* error) {
  if (!IsReplaceableKind(target.kind) || !AssetFileSuits(target.kind, source)) {
    if (error != nullptr) *error = T(L"That file can’t replace this one.");
    return false;
  }
  const std::wstring folder = OwnFilesFolder(paths);
  if (!EnsureDirectory(folder, error)) return false;
  const std::vector<std::string> names = AssetTargetNames(target);
  std::wstring extension = ExtensionOf(source);
  if (extension.size() > 8) extension.clear();
  for (const wchar_t c : extension) {
    if (!((c >= L'a' && c <= L'z') || (c >= L'A' && c <= L'Z') || (c >= L'0' && c <= L'9') || c == L'.')) {
      extension.clear();
      break;
    }
  }
  const std::wstring copy =
      JoinPath(folder, Utf8ToWide(Hex8(Xxh32(names.front(), 0))) + L"-" + UtcFileStamp() + extension);
  if (!CopyFileW(source.c_str(), copy.c_str(), FALSE)) {
    if (error != nullptr) *error = T(L"A file couldn’t be copied.");
    return false;
  }
  SetFileAttributesW(copy.c_str(), FILE_ATTRIBUTE_NORMAL);
  AssetRuleFile own = ReadAssetRules(AssetRulesFile(paths));
  std::vector<AssetRule> kept;
  std::vector<std::wstring> dropped;
  for (AssetRule& rule : own.rules) {
    if (AssetRuleMatches(rule, target) && rule.targets.size() <= names.size()) {
      dropped.push_back(rule.file);
    } else {
      kept.push_back(std::move(rule));
    }
  }
  AssetRule rule;
  rule.name = names.front();
  rule.targets = names;
  rule.file = copy;
  kept.push_back(std::move(rule));
  if (!WriteAssetRules(AssetRulesFile(paths), kept, error)) {
    DeleteFileW(copy.c_str());
    return false;
  }
  for (const std::wstring& file : dropped) DropOwnFile(paths, file, kept);
  return true;
}

bool ClearAssetReplacement(const LauncherPaths& paths, const AssetTarget& target, std::wstring* error) {
  AssetRuleFile own = ReadAssetRules(AssetRulesFile(paths));
  if (!own.ok) return true;
  const std::vector<std::string> names = AssetTargetNames(target);
  std::vector<AssetRule> kept;
  std::vector<std::wstring> dropped;
  for (AssetRule& rule : own.rules) {
    if (AssetRuleMatches(rule, target) && rule.targets.size() <= names.size()) {
      dropped.push_back(rule.file);
    } else {
      kept.push_back(std::move(rule));
    }
  }
  if (dropped.empty()) return true;
  if (!WriteAssetRules(AssetRulesFile(paths), kept, error)) return false;
  for (const std::wstring& file : dropped) DropOwnFile(paths, file, kept);
  return true;
}

std::wstring AssetOriginalFile(const AssetCachePaths& cache, const std::string& id) {
  return JoinPath(JoinPath(cache.state, kOriginalsFolder), Utf8ToWide(id));
}

AppliedAssets LoadAppliedAssets(const AssetCachePaths& cache) {
  AppliedAssets state;
  std::string text;
  std::wstring error;
  if (!ReadFileBytes(JoinPath(cache.state, kAppliedFile), &text, &error, 32ull << 20)) return state;
  std::string parse_error;
  const std::optional<Json> json = Json::Parse(text, &parse_error);
  if (!json || !json->is_object()) return state;
  state.rules = json->GetString("rules");
  state.last_row = json->GetInt("last_row", 0);
  const Json* entries = json->Find("entries");
  if (entries == nullptr || !entries->is_array()) return state;
  for (const Json& item : entries->items()) {
    if (!item.is_object()) continue;
    AssetId id;
    const std::string hex = item.GetString("id");
    if (!ParseAssetId(hex, &id)) continue;
    AppliedAsset applied;
    applied.original.id = AssetIdHex(id);
    applied.original.kind = AssetKindFromName(item.GetString("kind"));
    applied.original.texture = item.GetString("texture");
    applied.original.sum = static_cast<std::uint32_t>(item.GetInt("sum", 0));
    applied.original.size = static_cast<std::uint32_t>(item.GetInt("size", 0));
    applied.written_sum = static_cast<std::uint32_t>(item.GetInt("written_sum", 0));
    applied.written_size = static_cast<std::uint32_t>(item.GetInt("written_size", 0));
    applied.signature = item.GetString("signature");
    state.entries[applied.original.id] = std::move(applied);
  }
  return state;
}

bool AssetRulesNeedApplying(const LauncherPaths& shared, const LauncherPaths& window) {
  if (PathIsFile(AssetRulesFile(shared)) || PathIsFile(JoinPath(AssetsDirectory(shared), L"packs.json"))) return true;
  return PathIsFile(JoinPath(AssetCachePathsFor(window).state, kAppliedFile));
}

AssetApplyResult ApplyAssetRules(const LauncherPaths& shared, const LauncherPaths& window) {
  AssetApplyResult result;
  const AssetCachePaths cache = AssetCachePathsFor(window);
  const std::vector<AssetRule> rules = LoadActiveAssetRules(shared);
  AppliedAssets state = LoadAppliedAssets(cache);
  if (rules.empty() && state.entries.empty()) return result;
  if (!AssetCacheExists(cache)) return result;
  bool in_use = false;
  const std::unique_ptr<AssetStore> store = AssetStore::Open(cache, &in_use, &result.error);
  if (store == nullptr) {
    result.in_use = in_use;
    return result;
  }
  const std::string signature = RulesSignature(rules);
  AssetScanRange range;
  range.everything = state.rules != signature;
  range.after_row = state.last_row;
  for (const auto& [id, applied] : state.entries) {
    AssetId parsed;
    if (ParseAssetId(id, &parsed)) range.also.push_back(parsed);
  }
  std::vector<AssetRecord> records;
  std::int64_t last_row = 0;
  if (!ScanAssetIndex(store->db(), cache, range, &records, &last_row, nullptr, &result.error)) return result;
  std::unordered_map<std::wstring, std::unique_ptr<Source>> sources;
  std::set<std::string> present;
  std::wstring error;
  const auto forget = [&cache, &state](const std::string& id) {
    DeleteFileW(AssetOriginalFile(cache, id).c_str());
    state.entries.erase(id);
  };
  for (const AssetRecord& record : records) {
    const std::string id = AssetIdHex(record.id);
    present.insert(id);
    auto applied = state.entries.find(id);
    const bool ours = applied != state.entries.end() && record.body_sum == applied->second.written_sum &&
                      record.body_size == applied->second.written_size;
    if (applied != state.entries.end() && !ours) {
      forget(id);
      applied = state.entries.end();
    }
    const AssetTarget target = ours ? applied->second.original : AssetTargetOf(record);
    if (!IsReplaceableKind(target.kind)) continue;
    if (!ours && target.kind == AssetKind::kTexture && !record.writable) continue;
    const AssetRule* rule = FindAssetRule(rules, target);
    const std::wstring original_file = AssetOriginalFile(cache, id);
    if (rule == nullptr) {
      if (!ours) continue;
      std::string original;
      if (ReadFileBytes(original_file, &original, &error, kMaxAssetEntryBytes) && !original.empty() &&
          store->WriteEntry(record.id, original, &error)) {
        ++result.restored;
        forget(id);
      } else {
        ++result.failed;
      }
      continue;
    }
    const std::string sign = SourceSignature(rule->file);
    if (sign.empty()) {
      ++result.failed;
      continue;
    }
    if (ours && applied->second.signature == sign) continue;
    std::string original;
    const bool have_original = ours ? ReadFileBytes(original_file, &original, &error, kMaxAssetEntryBytes)
                                    : store->ReadEntry(record.id, &original);
    std::unique_ptr<Source>& source = sources[rule->file];
    if (source == nullptr) source = std::make_unique<Source>(rule->file);
    std::string replacement;
    if (!have_original || !BuildReplacement(target.kind, original, source.get(), &replacement)) {
      ++result.failed;
      continue;
    }
    if (!ours && (!EnsureDirectory(ParentDirectory(original_file), &error) ||
                  !AtomicWriteFile(original_file, original, AtomicWriteBackup::kNone, &error))) {
      ++result.failed;
      continue;
    }
    AssetWrapper written;
    if (!ParseAssetWrapper(replacement, &written) || !store->WriteEntry(record.id, replacement, &error)) {
      if (!ours) DeleteFileW(original_file.c_str());
      ++result.failed;
      continue;
    }
    AppliedAsset now;
    now.original = target;
    now.signature = sign;
    now.written_sum = written.body_sum;
    now.written_size = static_cast<std::uint32_t>(written.body_size);
    state.entries[id] = std::move(now);
    ++result.replaced;
  }
  std::vector<std::string> gone;
  for (const auto& [id, applied] : state.entries) {
    if (present.find(id) == present.end()) gone.push_back(id);
  }
  for (const std::string& id : gone) forget(id);
  state.rules = signature;
  state.last_row = last_row;
  SaveApplied(cache, state);
  return result;
}

}
