// Copyright 2026 Elixir Project Authors
// Licensed under the Apache License, Version 2.0

#include "core/asset_packs.h"

#include <windows.h>

#include <algorithm>
#include <cwchar>
#include <cwctype>
#include <optional>
#include <set>
#include <utility>

#include "core/activity.h"
#include "core/asset_entry.h"
#include "core/i18n.h"
#include "core/json.h"
#include "core/util.h"

namespace elixir::launcher {

namespace {

constexpr wchar_t kPackRules[] = L"pack.json";
constexpr wchar_t kPackInfo[] = L"info.json";
constexpr wchar_t kEnabledFile[] = L"packs.json";
constexpr wchar_t kLookupsFile[] = L"ids.json";
constexpr wchar_t kFilesFolder[] = L"files";
constexpr int kMaxGroupDepth = 8;
constexpr DWORD kLookupPauseMs = 60;
constexpr std::size_t kLongestLookupDetail = 120;

struct RawRule {
  std::string name;
  std::vector<std::string> targets;
  std::vector<std::uint64_t> numbers;
  std::string mode;
  std::string local_path;
  std::string address;
  std::uint64_t with_id = 0;
  bool enabled = true;
};

std::uint64_t NumberOf(const Json& value) {
  if (value.is_integer()) return value.AsInt(0) > 0 ? static_cast<std::uint64_t>(value.AsInt(0)) : 0;
  if (!value.is_string()) return 0;
  const std::string text = TrimAscii(value.string_ref());
  if (text.empty() || text.size() > 18) return 0;
  std::uint64_t number = 0;
  for (const char c : text) {
    if (c < '0' || c > '9') return 0;
    number = number * 10 + static_cast<std::uint64_t>(c - '0');
  }
  return number;
}

void TakeRaw(const Json& items, bool enabled, int depth, std::vector<RawRule>* out) {
  if (!items.is_array() || depth > kMaxGroupDepth) return;
  for (const Json& item : items.items()) {
    if (!item.is_object() || out->size() >= kMaxPackRules) continue;
    const bool on = enabled && item.GetBool("enabled", true);
    if (item.GetString("type") == "group") {
      if (const Json* children = item.Find("children")) TakeRaw(*children, on, depth + 1, out);
      continue;
    }
    RawRule rule;
    rule.name = item.GetString("name");
    rule.enabled = on;
    rule.mode = ToLowerAscii(item.GetString("mode", "local"));
    rule.local_path = item.GetString("local_path");
    rule.address = TrimAscii(item.GetString("cdn_url"));
    if (const Json* with = item.Find("with_id")) rule.with_id = NumberOf(*with);
    const Json* ids = item.Find("replace_ids");
    if (ids != nullptr && ids->is_array()) {
      for (const Json& id : ids->items()) {
        if (const std::uint64_t number = NumberOf(id)) {
          rule.numbers.push_back(number);
        } else if (id.is_string()) {
          std::string text = ToLowerAscii(TrimAscii(id.string_ref()));
          if (!text.empty() && text.size() <= 64) rule.targets.push_back(std::move(text));
        }
      }
    }
    out->push_back(std::move(rule));
  }
}

bool IsGitHubAddress(std::string_view address) {
  if (address.size() > 2000) return false;
  for (const char c : address) {
    if (static_cast<unsigned char>(c) <= 0x20 || static_cast<unsigned char>(c) >= 0x7F) return false;
  }
  for (const std::string_view start : {std::string_view("https://raw.githubusercontent.com/"),
                                       std::string_view("https://github.com/")}) {
    if (address.size() > start.size() && address.substr(0, start.size()) == start) return true;
  }
  return false;
}

bool ValidPackId(std::string_view id) {
  if (id.empty() || id.size() > 64) return false;
  for (const char c : id) {
    if (!((c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '-' || c == '_')) return false;
  }
  return true;
}

bool SafePackPath(std::string_view path) {
  if (path.empty() || path.size() > 200 || path.front() == '/') return false;
  if (path.find("..") != std::string_view::npos || path.find("//") != std::string_view::npos) return false;
  for (const char c : path) {
    if (!((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '-' || c == '_' ||
          c == '.' || c == '/')) {
      return false;
    }
  }
  return true;
}

std::wstring PackFolder(const LauncherPaths& paths, const std::string& id) {
  return JoinPath(AssetPacksDirectory(paths), Utf8ToWide(id));
}

std::optional<Json> ReadJson(const std::wstring& path, std::uint64_t limit) {
  std::string text;
  std::wstring error;
  if (!ReadFileBytes(path, &text, &error, limit)) return std::nullopt;
  std::string_view view = text;
  if (view.size() >= 3 && view.substr(0, 3) == "\xEF\xBB\xBF") view.remove_prefix(3);
  std::string parse_error;
  return Json::Parse(view, &parse_error);
}

std::set<std::string> EnabledIds(const LauncherPaths& paths) {
  std::set<std::string> ids;
  const std::optional<Json> json = ReadJson(JoinPath(AssetsDirectory(paths), kEnabledFile), 1u << 20);
  const Json* list = json ? json->Find("enabled") : nullptr;
  if (list == nullptr || !list->is_array()) return ids;
  for (const Json& item : list->items()) {
    if (item.is_string() && ValidPackId(item.string_ref())) ids.insert(item.string_ref());
  }
  return ids;
}

bool SaveEnabledIds(const LauncherPaths& paths, const std::set<std::string>& ids, std::wstring* error) {
  Json list = Json::MakeArray();
  for (const std::string& id : ids) list.Push(Json(id));
  Json root = Json::MakeObject();
  root.Set("enabled", std::move(list));
  if (!EnsureDirectory(AssetsDirectory(paths), error)) return false;
  return AtomicWriteFile(JoinPath(AssetsDirectory(paths), kEnabledFile), root.Dump(2) + "\n", AtomicWriteBackup::kNone,
                         error);
}

std::vector<std::uint64_t> NumbersIn(const std::vector<AssetRule>& rules) {
  std::set<std::uint64_t> unique;
  for (const AssetRule& rule : rules) unique.insert(rule.numbers.begin(), rule.numbers.end());
  return std::vector<std::uint64_t>(unique.begin(), unique.end());
}

void AddTarget(AssetLookup* lookup, std::string target) {
  if (target.empty()) return;
  if (std::find(lookup->targets.begin(), lookup->targets.end(), target) == lookup->targets.end()) {
    lookup->targets.push_back(std::move(target));
  }
}

std::string TextureHashOf(std::string_view body) {
  TexturePack pack;
  if (SniffAsset(body).kind != AssetKind::kTexture || !ParseTexturePack(body, &pack)) return {};
  return pack.content_hash.size() <= 64 ? pack.content_hash : std::string();
}

std::string PlainDetail(std::string_view text) {
  std::string out;
  for (const char c : text.substr(0, kLongestLookupDetail)) {
    const bool plain = (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == ' ' ||
                       c == '.' || c == '-';
    out.push_back(plain ? c : '_');
  }
  return out;
}

std::wstring Lower(std::wstring text) {
  for (wchar_t& c : text) c = static_cast<wchar_t>(std::towlower(c));
  return text;
}

}

std::wstring AssetPacksDirectory(const LauncherPaths& paths) { return JoinPath(AssetsDirectory(paths), L"packs"); }

std::string AssetPackIdFor(std::string_view name) {
  std::string id;
  for (const char raw : name) {
    const char c = raw >= 'A' && raw <= 'Z' ? static_cast<char>(raw - 'A' + 'a') : raw;
    if ((c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '_') {
      id.push_back(c);
    } else if (!id.empty() && id.back() != '-') {
      id.push_back('-');
    }
    if (id.size() >= 48) break;
  }
  while (!id.empty() && id.back() == '-') id.pop_back();
  return id.empty() ? std::string("pack") : id;
}

bool ParseAssetPackList(std::string_view json, std::vector<AssetPack>* packs, PublishedAssets* published) {
  packs->clear();
  if (published != nullptr) published->clear();
  if (json.size() >= 3 && json.substr(0, 3) == "\xEF\xBB\xBF") json.remove_prefix(3);
  std::string parse_error;
  const std::optional<Json> root = Json::Parse(json, &parse_error);
  const Json* list = root && root->is_object() ? root->Find("packs") : nullptr;
  if (list == nullptr || !list->is_array()) return false;
  std::set<std::string> seen;
  for (const Json& item : list->items()) {
    if (!item.is_object() || packs->size() >= 200) continue;
    AssetPack pack;
    pack.id = ToLowerAscii(item.GetString("id"));
    pack.config = item.GetString("config");
    if (!ValidPackId(pack.id) || !SafePackPath(pack.config) || !seen.insert(pack.id).second) continue;
    pack.name = Utf8ToWide(item.GetString("name").substr(0, 120));
    pack.game = Utf8ToWide(item.GetString("game").substr(0, 120));
    pack.description = Utf8ToWide(item.GetString("description").substr(0, 400));
    if (pack.name.empty()) pack.name = Utf8ToWide(pack.id);
    packs->push_back(std::move(pack));
  }
  const Json* prints = root->Find("fingerprints");
  if (published != nullptr && prints != nullptr && prints->is_object()) {
    for (const Json::Member& member : prints->members()) {
      const std::uint64_t number = NumberOf(Json(member.first));
      if (number == 0 || !member.second.is_array()) continue;
      for (const Json& print : member.second.items()) {
        if (!print.is_object()) continue;
        const std::string texture = ToLowerAscii(print.GetString("texture"));
        AssetId id;
        if (ParseAssetId(texture, &id)) (*published)[number].push_back(texture);
      }
    }
  }
  return true;
}

std::vector<AssetPack> ListAssetPacks(const LauncherPaths& paths, const std::vector<AssetPack>& listed) {
  std::vector<AssetPack> packs = listed;
  const std::set<std::string> enabled = EnabledIds(paths);
  const AssetLookups lookups = LoadAssetLookups(paths);
  const std::wstring root = AssetPacksDirectory(paths);
  WIN32_FIND_DATAW entry{};
  const HANDLE find = FindFirstFileExW(JoinPath(root, L"*").c_str(), FindExInfoBasic, &entry, FindExSearchNameMatch,
                                       nullptr, 0);
  if (find != INVALID_HANDLE_VALUE) {
    do {
      if ((entry.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) == 0 ||
          (entry.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT) != 0) {
        continue;
      }
      const std::string id = WideToUtf8(entry.cFileName);
      if (!ValidPackId(id)) continue;
      const std::wstring folder = JoinPath(root, entry.cFileName);
      const std::optional<Json> info = ReadJson(JoinPath(folder, kPackInfo), 1u << 20);
      if (!info || !info->is_object() || !PathIsFile(JoinPath(folder, kPackRules))) continue;
      auto known = std::find_if(packs.begin(), packs.end(), [&id](const AssetPack& pack) { return pack.id == id; });
      if (known == packs.end()) {
        AssetPack pack;
        pack.id = id;
        pack.name = Utf8ToWide(info->GetString("name").substr(0, 120));
        pack.game = Utf8ToWide(info->GetString("game").substr(0, 120));
        pack.description = Utf8ToWide(info->GetString("description").substr(0, 400));
        if (pack.name.empty()) pack.name = Utf8ToWide(id);
        packs.push_back(std::move(pack));
        known = packs.end() - 1;
      }
      known->installed = true;
      known->rules = static_cast<int>(info->GetInt("rules", 0));
      known->skipped = static_cast<int>(info->GetInt("skipped", 0));
      const std::vector<std::uint64_t> numbers = NumbersIn(ReadAssetRules(JoinPath(folder, kPackRules)).rules);
      known->numbers = static_cast<int>(numbers.size());
      for (const std::uint64_t number : numbers) {
        const auto lookup = lookups.find(number);
        if (lookup != lookups.end() && !lookup->second.targets.empty()) ++known->known;
      }
    } while (FindNextFileW(find, &entry));
    FindClose(find);
  }
  for (AssetPack& pack : packs) pack.enabled = pack.installed && enabled.count(pack.id) != 0;
  return packs;
}

AssetPackSetup InstallAssetPack(const LauncherPaths& paths, const AssetPack& pack, std::string_view rules_json,
                                const std::wstring& local_folder, const HttpGetFunction& get,
                                const AssetFetchFunction& fetch, std::uint64_t place, const AssetProgress& progress) {
  AssetPackSetup setup;
  if (!ValidPackId(pack.id)) {
    setup.error = T(L"That file isn’t a list of replacements.");
    return setup;
  }
  if (rules_json.size() >= 3 && rules_json.substr(0, 3) == "\xEF\xBB\xBF") rules_json.remove_prefix(3);
  std::string parse_error;
  const std::optional<Json> root = Json::Parse(rules_json, &parse_error);
  const Json* list = nullptr;
  if (root) list = root->is_array() ? &*root : root->Find("replacement_rules");
  if (list == nullptr || !list->is_array()) {
    setup.error = T(L"That file isn’t a list of replacements.");
    return setup;
  }
  std::vector<RawRule> raw;
  TakeRaw(*list, true, 0, &raw);
  const std::wstring folder = PackFolder(paths, pack.id);
  const std::wstring staging = folder + L".new";
  DeleteDirectoryTree(staging);
  const std::wstring files = JoinPath(staging, kFilesFolder);
  if (!EnsureDirectory(files, &setup.error)) return setup;
  std::vector<AssetRule> rules;
  std::size_t done = 0;
  for (const RawRule& item : raw) {
    if (progress) progress(done, raw.size());
    ++done;
    if (item.targets.empty() && item.numbers.empty()) {
      ++setup.skipped;
      continue;
    }
    std::string body;
    if (item.mode == "cdn") {
      if (!get || !IsGitHubAddress(item.address)) {
        ++setup.skipped;
        continue;
      }
      HttpResult answer = get(Utf8ToWide(item.address), kMaxReplacementBytes);
      if (answer.ok) body = std::move(answer.body);
    } else if (item.mode == "id") {
      if (!fetch || item.with_id == 0) {
        ++setup.skipped;
        continue;
      }
      AssetFetchResult answer = fetch(item.with_id, place, false);
      if (!answer.signed_in) setup.signed_in = false;
      if (answer.signed_in && answer.status == 200) body = std::move(answer.body);
    } else if (item.mode == "local" && !local_folder.empty()) {
      std::wstring relative = Utf8ToWide(item.local_path);
      std::replace(relative.begin(), relative.end(), L'/', L'\\');
      const bool safe = !relative.empty() && relative.find(L"..") == std::wstring::npos &&
                        relative.find(L':') == std::wstring::npos && relative.front() != L'\\';
      std::wstring error;
      if (safe) ReadFileBytes(JoinPath(local_folder, relative), &body, &error, kMaxReplacementBytes);
    }
    const AssetType type = SniffAsset(body);
    if (body.empty() || !(type.kind == AssetKind::kPicture || type.kind == AssetKind::kSound ||
                          type.kind == AssetKind::kFont)) {
      ++setup.skipped;
      continue;
    }
    wchar_t name[32];
    std::swprintf(name, 32, L"%04u.", static_cast<unsigned>(rules.size() + 1));
    const std::wstring file = JoinPath(files, name + Utf8ToWide(type.extension));
    std::wstring error;
    if (!AtomicWriteFile(file, body, AtomicWriteBackup::kNone, &error)) {
      ++setup.skipped;
      continue;
    }
    AssetRule rule;
    rule.name = item.name.substr(0, 120);
    rule.targets = item.targets;
    rule.numbers = item.numbers;
    rule.file = file;
    rule.enabled = item.enabled;
    rules.push_back(std::move(rule));
  }
  if (progress) progress(raw.size(), raw.size());
  setup.rules = static_cast<int>(rules.size());
  Json info = Json::MakeObject();
  info.Set("name", Json(WideToUtf8(pack.name)));
  info.Set("game", Json(WideToUtf8(pack.game)));
  info.Set("description", Json(WideToUtf8(pack.description)));
  info.Set("config", Json(pack.config));
  info.Set("rules", Json(setup.rules));
  info.Set("skipped", Json(setup.skipped));
  if (!WriteAssetRules(JoinPath(staging, kPackRules), rules, &setup.error) ||
      !AtomicWriteFile(JoinPath(staging, kPackInfo), info.Dump(2) + "\n", AtomicWriteBackup::kNone, &setup.error)) {
    DeleteDirectoryTree(staging);
    return setup;
  }
  DeleteDirectoryTree(folder);
  if (!MoveFileExW(staging.c_str(), folder.c_str(), 0)) {
    setup.error = T(L"A file couldn’t be copied.");
    DeleteDirectoryTree(staging);
    return setup;
  }
  setup.ok = true;
  return setup;
}

bool SetAssetPackEnabled(const LauncherPaths& paths, const std::string& id, bool enabled, std::wstring* error) {
  if (!ValidPackId(id)) return false;
  std::set<std::string> ids = EnabledIds(paths);
  if (enabled) {
    if (!PathIsFile(JoinPath(PackFolder(paths, id), kPackRules))) return false;
    ids.insert(id);
  } else {
    ids.erase(id);
  }
  return SaveEnabledIds(paths, ids, error);
}

bool RemoveAssetPack(const LauncherPaths& paths, const std::string& id) {
  if (!ValidPackId(id)) return false;
  std::wstring error;
  SetAssetPackEnabled(paths, id, false, &error);
  const std::wstring folder = PackFolder(paths, id);
  if (!IsRealDirectoryBelow(AssetPacksDirectory(paths), folder)) return false;
  DeleteDirectoryTree(folder);
  return !PathIsDirectory(folder);
}

std::vector<AssetRule> LoadEnabledPackRules(const LauncherPaths& paths) {
  std::vector<AssetRule> rules;
  const std::set<std::string> enabled = EnabledIds(paths);
  if (enabled.empty()) return rules;
  const AssetLookups lookups = LoadAssetLookups(paths);
  for (const std::string& id : enabled) {
    AssetRuleFile file = ReadAssetRules(JoinPath(PackFolder(paths, id), kPackRules));
    for (AssetRule& rule : file.rules) {
      if (!rule.enabled) continue;
      for (const std::uint64_t number : rule.numbers) {
        const auto lookup = lookups.find(number);
        if (lookup == lookups.end()) continue;
        for (const std::string& target : lookup->second.targets) {
          if (std::find(rule.targets.begin(), rule.targets.end(), target) == rule.targets.end()) {
            rule.targets.push_back(target);
          }
        }
      }
      if (!rule.targets.empty()) rules.push_back(std::move(rule));
    }
  }
  return rules;
}

AssetLookups LoadAssetLookups(const LauncherPaths& paths) {
  AssetLookups lookups;
  const std::optional<Json> json = ReadJson(JoinPath(AssetsDirectory(paths), kLookupsFile), 32ull << 20);
  const Json* assets = json && json->is_object() ? json->Find("assets") : nullptr;
  if (assets == nullptr || !assets->is_object()) return lookups;
  for (const Json::Member& member : assets->members()) {
    const std::uint64_t number = NumberOf(Json(member.first));
    if (number == 0 || !member.second.is_object()) continue;
    AssetLookup lookup;
    lookup.status = static_cast<long>(member.second.GetInt("status", 0));
    lookup.detail = PlainDetail(member.second.GetString("detail"));
    const Json* targets = member.second.Find("targets");
    if (targets != nullptr && targets->is_array()) {
      for (const Json& target : targets->items()) {
        if (target.is_string() && !target.string_ref().empty() && target.string_ref().size() <= 64) {
          lookup.targets.push_back(target.string_ref());
        }
      }
    }
    lookups[number] = std::move(lookup);
  }
  return lookups;
}

bool SaveAssetLookups(const LauncherPaths& paths, const AssetLookups& lookups) {
  Json assets = Json::MakeObject();
  for (const auto& [number, lookup] : lookups) {
    Json targets = Json::MakeArray();
    for (const std::string& target : lookup.targets) targets.Push(Json(target));
    Json item = Json::MakeObject();
    item.Set("status", Json(static_cast<std::int64_t>(lookup.status)));
    item.Set("targets", std::move(targets));
    if (!lookup.detail.empty()) item.Set("detail", Json(PlainDetail(lookup.detail)));
    assets.Set(std::to_string(number), std::move(item));
  }
  Json root = Json::MakeObject();
  root.Set("assets", std::move(assets));
  std::wstring error;
  return EnsureDirectory(AssetsDirectory(paths), &error) &&
         AtomicWriteFile(JoinPath(AssetsDirectory(paths), kLookupsFile), root.Dump(1) + "\n", AtomicWriteBackup::kNone,
                         &error);
}

void AddPublishedAssets(const LauncherPaths& paths, const PublishedAssets& published) {
  if (published.empty()) return;
  AssetLookups lookups = LoadAssetLookups(paths);
  bool changed = false;
  for (const auto& [number, targets] : published) {
    AssetLookup& lookup = lookups[number];
    const std::size_t before = lookup.targets.size();
    for (const std::string& target : targets) AddTarget(&lookup, target);
    changed = changed || lookup.targets.size() != before;
  }
  if (changed) SaveAssetLookups(paths, lookups);
}

std::vector<std::uint64_t> AssetNumbersOfPack(const LauncherPaths& paths, const std::string& id) {
  if (!ValidPackId(id)) return {};
  return NumbersIn(ReadAssetRules(JoinPath(PackFolder(paths, id), kPackRules)).rules);
}

AssetLookupSummary LookUpAssetNumbers(const LauncherPaths& paths, const std::vector<std::uint64_t>& numbers,
                                      const AssetFetchFunction& fetch, std::uint64_t place,
                                      const AssetProgress& progress) {
  AssetLookupSummary summary;
  if (!fetch) return summary;
  AssetLookups lookups = LoadAssetLookups(paths);
  std::vector<std::uint64_t> todo;
  for (const std::uint64_t number : std::set<std::uint64_t>(numbers.begin(), numbers.end())) {
    const auto known = lookups.find(number);
    if (known == lookups.end() || (known->second.status != 200 && known->second.status != 404)) todo.push_back(number);
  }
  summary.asked = static_cast<int>(todo.size());
  for (std::size_t i = 0; i < todo.size(); ++i) {
    if (progress) progress(i, todo.size());
    AssetFetchResult plain = fetch(todo[i], place, false);
    if (!plain.signed_in) {
      summary.signed_in = false;
      break;
    }
    AssetLookup& lookup = lookups[todo[i]];
    lookup.status = plain.status == 200 && plain.body.empty() ? 0 : plain.status;
    lookup.detail = lookup.status == 0 ? PlainDetail(plain.detail.empty() ? "no answer" : plain.detail) : std::string();
    if (plain.status == 200 && !plain.body.empty()) {
      AddTarget(&lookup, AssetFingerprint(AssetChecksum(plain.body), static_cast<std::uint32_t>(plain.body.size())));
      const AssetKind kind = SniffAsset(plain.body).kind;
      if (kind == AssetKind::kTexture) {
        AddTarget(&lookup, TextureHashOf(plain.body));
      } else if (kind == AssetKind::kPicture) {
        const AssetFetchResult packed = fetch(todo[i], place, true);
        if (packed.signed_in && packed.status == 200) AddTarget(&lookup, TextureHashOf(packed.body));
      }
      ++summary.found;
    } else if (plain.status == 401 || plain.status == 403) {
      ++summary.refused;
    } else {
      ++summary.failed;
    }
    if (plain.status == 429) break;
    if (i + 1 < todo.size()) Sleep(kLookupPauseMs);
  }
  if (summary.asked != 0) SaveAssetLookups(paths, lookups);
  if (progress) progress(todo.size(), todo.size());
  return summary;
}

std::uint64_t PlaceForGame(const std::vector<ActivityGame>& games, const std::wstring& game) {
  if (games.empty()) return 0;
  const std::wstring wanted = Lower(TrimWide(game));
  if (!wanted.empty()) {
    for (const ActivityGame& played : games) {
      if (Lower(played.name).find(wanted) != std::wstring::npos) return played.place_id;
    }
  }
  return games.front().place_id;
}

}
