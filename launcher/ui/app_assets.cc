// Copyright 2026 Elixir Project Authors
// Licensed under the Apache License, Version 2.0
#include <windows.h>
#include <shobjidl.h>
#include <wrl/client.h>

#include <algorithm>
#include <string>
#include <utility>
#include <vector>

#include "core/asset_browser.h"
#include "core/i18n.h"
#include "core/util.h"
#include "ui/app.h"

namespace elixir::launcher::ui {

using Microsoft::WRL::ComPtr;

namespace {

constexpr std::size_t kThumbnailBatch = 24;

struct DrawnThumbnail {
  std::wstring file;
  bool ok = false;
};

std::wstring ChosenFile(IFileDialog* dialog, HWND owner) {
  if (FAILED(dialog->Show(owner))) return {};
  ComPtr<IShellItem> item;
  PWSTR path = nullptr;
  if (FAILED(dialog->GetResult(&item)) || FAILED(item->GetDisplayName(SIGDN_FILESYSPATH, &path))) return {};
  const std::wstring chosen = path;
  CoTaskMemFree(path);
  return chosen;
}

}

const AssetItem* App::SelectedAsset() const {
  for (const AssetItem& item : assets_.items) {
    if (item.key == assets_.selected) return &item;
  }
  return nullptr;
}

void App::RefreshAssets(bool force) {
  if (assets_.loading) return;
  if (!force && assets_.loaded && assets_.snapshot != nullptr && !assets_.snapshot->SourceChanged()) return;
  assets_.loading = true;
  assets_.error.clear();
  assets_.progress = 0.0f;
  const LauncherPaths paths = paths_;
  RunInBackground([this, paths]() -> std::function<void()> {
    const AssetCachePaths cache = AssetCachePathsFor(paths);
    const bool missing = !AssetCacheExists(cache);
    std::wstring error;
    std::shared_ptr<AssetSnapshot> snapshot = missing ? nullptr : AssetSnapshot::Take(cache, &error);
    std::vector<AssetRecord> records;
    const bool ok = snapshot != nullptr &&
                    snapshot->Scan(
                        &records,
                        [this](std::size_t done, std::size_t total) {
                          const float progress = total == 0 ? 0.0f : static_cast<float>(done) / static_cast<float>(total);
                          Post([this, progress] {
                            assets_.progress = progress;
                            Invalidate();
                          });
                        },
                        &error);
    return [this, missing, ok, error, snapshot, records = std::move(records)]() mutable {
      assets_.loading = false;
      assets_.loaded = ok;
      assets_.missing = missing;
      assets_.error = ok || missing ? std::wstring() : error;
      assets_.snapshot = ok ? snapshot : nullptr;
      assets_.records = std::move(records);
      RebuildAssetItems();
      Invalidate();
    };
  });
  Invalidate();
}

void App::RebuildAssetItems() {
  const AssetCachePaths cache = AssetCachePathsFor(paths_);
  assets_.items = BuildAssetItems(assets_.records, LoadAppliedAssets(cache), LoadActiveAssetRules(paths_));
  assets_.thumbnail_files.assign(assets_.items.size(), std::wstring());
  for (std::size_t i = 0; i < assets_.items.size(); ++i) {
    const AssetItem& item = assets_.items[i];
    if (item.kind == AssetKind::kPicture || item.kind == AssetKind::kTexture) {
      assets_.thumbnail_files[i] = AssetThumbnailFile(cache, item);
    }
  }
}

void App::QueueAssetThumbnails(const std::vector<std::size_t>& wanted) {
  if (assets_.drawing || wanted.empty()) return;
  std::vector<std::pair<AssetItem, std::wstring>> batch;
  for (const std::size_t index : wanted) {
    if (batch.size() >= kThumbnailBatch) break;
    if (index >= assets_.items.size() || index >= assets_.thumbnail_files.size()) continue;
    const std::wstring& file = assets_.thumbnail_files[index];
    if (file.empty() || assets_.thumbnails.find(file) != assets_.thumbnails.end()) continue;
    assets_.thumbnails[file] = 0;
    batch.emplace_back(assets_.items[index], file);
  }
  if (batch.empty()) return;
  assets_.drawing = true;
  const std::shared_ptr<AssetSnapshot> snapshot = assets_.snapshot;
  RunInBackground([this, snapshot, batch = std::move(batch)]() -> std::function<void()> {
    std::vector<DrawnThumbnail> drawn;
    drawn.reserve(batch.size());
    for (const auto& [item, file] : batch) {
      drawn.push_back({file, PathIsFile(file) || WriteAssetThumbnail(snapshot.get(), item, file)});
    }
    return [this, drawn = std::move(drawn)] {
      for (const DrawnThumbnail& thumbnail : drawn) assets_.thumbnails[thumbnail.file] = thumbnail.ok ? 1 : 2;
      assets_.drawing = false;
      Invalidate();
    };
  });
}

void App::ChooseAssetReplacement() {
  const AssetItem* item = SelectedAsset();
  if (options_.test_mode || assets_.working || item == nullptr) return;
  ComPtr<IFileOpenDialog> dialog;
  if (FAILED(CoCreateInstance(CLSID_FileOpenDialog, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&dialog)))) return;
  const std::wstring all = T(L"All files (*.*)");
  std::wstring name;
  std::wstring pattern;
  if (item->kind == AssetKind::kSound) {
    name = T(L"Sounds (*.ogg, *.mp3, *.wav)");
    pattern = L"*.ogg;*.mp3;*.wav;*.flac";
    dialog->SetTitle(T(L"Choose a sound").c_str());
  } else if (item->kind == AssetKind::kFont) {
    name = T(L"Fonts (*.ttf, *.otf, *.ttc)");
    pattern = L"*.ttf;*.otf";
    dialog->SetTitle(T(L"Choose a font").c_str());
  } else {
    name = T(L"Pictures (*.png, *.jpg, *.bmp, *.gif, *.webp)");
    pattern = L"*.png;*.jpg;*.jpeg;*.bmp;*.gif;*.webp";
    dialog->SetTitle(T(L"Choose a picture").c_str());
  }
  const COMDLG_FILTERSPEC filters[] = {{name.c_str(), pattern.c_str()}, {all.c_str(), L"*.*"}};
  dialog->SetFileTypes(2, filters);
  FILEOPENDIALOGOPTIONS flags = 0;
  dialog->GetOptions(&flags);
  dialog->SetOptions(flags | FOS_FORCEFILESYSTEM | FOS_FILEMUSTEXIST | FOS_PATHMUSTEXIST);
  const std::string key = assets_.selected;
  const std::wstring chosen = ChosenFile(dialog.Get(), hwnd_);
  if (!chosen.empty()) ReplaceAssetWith(key, chosen);
}

void App::ReplaceAssetWith(const std::string& key, const std::wstring& file) {
  if (assets_.working) return;
  const AssetItem* item = nullptr;
  for (const AssetItem& candidate : assets_.items) {
    if (candidate.key == key) item = &candidate;
  }
  if (item == nullptr) return;
  assets_.working = true;
  assets_.message.clear();
  const LauncherPaths paths = paths_;
  const AssetTarget target = item->target;
  RunInBackground([this, paths, target, file]() -> std::function<void()> {
    std::wstring error;
    AssetApplyResult result;
    if (SetAssetReplacement(paths, target, file, &error)) result = ApplyAssetRules(paths, paths);
    return [this, result, error] { FinishAssetWork(result, error); };
  });
  Invalidate();
}

void App::PutBackSelectedAsset() {
  const AssetItem* item = SelectedAsset();
  if (assets_.working || item == nullptr) return;
  assets_.working = true;
  assets_.message.clear();
  const LauncherPaths paths = paths_;
  const AssetTarget target = item->target;
  RunInBackground([this, paths, target]() -> std::function<void()> {
    std::wstring error;
    AssetApplyResult result;
    if (ClearAssetReplacement(paths, target, &error)) result = ApplyAssetRules(paths, paths);
    return [this, result, error] { FinishAssetWork(result, error); };
  });
  Invalidate();
}

void App::ApplyAssetsNow() {
  if (assets_.working) return;
  assets_.working = true;
  const LauncherPaths paths = paths_;
  RunInBackground([this, paths]() -> std::function<void()> {
    const AssetApplyResult result = ApplyAssetRules(paths, paths);
    return [this, result] { FinishAssetWork(result, std::wstring()); };
  });
}

void App::FinishAssetWork(const AssetApplyResult& result, const std::wstring& error) {
  assets_.working = false;
  assets_.pending = result.in_use;
  assets_.message = error;
  if (assets_.loaded && !result.in_use && result.replaced + result.restored > 0) {
    RefreshAssets(true);
  } else if (assets_.loaded) {
    RebuildAssetItems();
  }
  if (assets_.launch_after) {
    assets_.launch_after = false;
    assets_.applied_for_launch = true;
    LaunchRuntimeNow();
  }
  Invalidate();
}

void App::OpenSelectedAsset() {
  const AssetItem* item = SelectedAsset();
  if (options_.test_mode || item == nullptr) return;
  wchar_t temp[MAX_PATH] = {};
  if (GetTempPathW(MAX_PATH, temp) == 0) return;
  const std::wstring folder = JoinPath(temp, L"Elixir assets");
  const std::wstring file = JoinPath(folder, Utf8ToWide(item->key.substr(0, 16)) + AssetCopyExtension(*item));
  const std::shared_ptr<AssetSnapshot> snapshot = assets_.snapshot;
  const AssetItem copy = *item;
  RunInBackground([this, snapshot, copy, folder, file]() -> std::function<void()> {
    std::wstring error;
    const bool ok = EnsureDirectory(folder, &error) && SaveAssetCopy(snapshot.get(), copy, file, &error);
    return [this, ok, file, error] {
      if (ok) {
        OpenPath(file);
      } else {
        assets_.message = error;
        Invalidate();
      }
    };
  });
}

void App::SaveSelectedAsset() {
  const AssetItem* item = SelectedAsset();
  if (options_.test_mode || item == nullptr) return;
  ComPtr<IFileSaveDialog> dialog;
  if (FAILED(CoCreateInstance(CLSID_FileSaveDialog, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&dialog)))) return;
  const std::wstring extension = AssetCopyExtension(*item);
  const std::wstring all = T(L"All files (*.*)");
  const COMDLG_FILTERSPEC filters[] = {{all.c_str(), L"*.*"}};
  dialog->SetFileTypes(1, filters);
  dialog->SetTitle(T(L"Save as…").c_str());
  dialog->SetFileName((Utf8ToWide(item->key.substr(0, 16)) + extension).c_str());
  if (extension.size() > 1) dialog->SetDefaultExtension(extension.c_str() + 1);
  FILEOPENDIALOGOPTIONS flags = 0;
  dialog->GetOptions(&flags);
  dialog->SetOptions(flags | FOS_FORCEFILESYSTEM | FOS_OVERWRITEPROMPT | FOS_PATHMUSTEXIST);
  const AssetItem copy = *item;
  const std::wstring chosen = ChosenFile(dialog.Get(), hwnd_);
  if (chosen.empty()) return;
  const std::shared_ptr<AssetSnapshot> snapshot = assets_.snapshot;
  RunInBackground([this, snapshot, copy, chosen]() -> std::function<void()> {
    std::wstring error;
    const bool ok = SaveAssetCopy(snapshot.get(), copy, chosen, &error);
    return [this, ok, error] {
      assets_.message = ok ? std::wstring() : error;
      Invalidate();
    };
  });
}

void App::RefreshPacks(bool force) {
  if (assets_.packs_loading || (!force && assets_.packs_loaded)) return;
  assets_.packs_loading = true;
  const LauncherPaths paths = paths_;
  const HttpGetFunction get = WebGet();
  const std::vector<AssetPack> known = assets_.listed_packs;
  RunInBackground([this, paths, get, known]() -> std::function<void()> {
    std::vector<AssetPack> listed = known;
    bool failed = false;
    if (get) {
      const HttpResult answer = get(std::wstring(kAssetPackRepository) + kAssetPackListName, 4ull << 20);
      PublishedAssets published;
      std::vector<AssetPack> fresh;
      if (answer.ok && ParseAssetPackList(answer.body, &fresh, &published)) {
        listed = std::move(fresh);
        AddPublishedAssets(paths, published);
      } else {
        failed = true;
      }
    }
    std::vector<AssetPack> packs = ListAssetPacks(paths, listed);
    const bool signed_in = HasSavedSignIn(paths.data_root);
    return [this, failed, signed_in, listed = std::move(listed), packs = std::move(packs)]() mutable {
      assets_.packs_loading = false;
      assets_.packs_loaded = true;
      assets_.packs_list_failed = failed;
      assets_.signed_in = signed_in;
      assets_.listed_packs = std::move(listed);
      assets_.packs = std::move(packs);
      Invalidate();
    };
  });
  Invalidate();
}

void App::TogglePack(const std::string& id) {
  if (assets_.working) return;
  const auto found = std::find_if(assets_.packs.begin(), assets_.packs.end(),
                                  [&id](const AssetPack& pack) { return pack.id == id; });
  if (found == assets_.packs.end()) return;
  if (!found->enabled) {
    SetUpPack(*found, std::wstring());
    return;
  }
  assets_.working = true;
  assets_.message.clear();
  const LauncherPaths paths = paths_;
  const std::vector<AssetPack> listed = assets_.listed_packs;
  RunInBackground([this, paths, id, listed]() -> std::function<void()> {
    std::wstring error;
    AssetApplyResult result;
    if (SetAssetPackEnabled(paths, id, false, &error)) result = ApplyAssetRules(paths, paths);
    std::vector<AssetPack> packs = ListAssetPacks(paths, listed);
    return [this, result, error, packs = std::move(packs)]() mutable {
      assets_.packs = std::move(packs);
      FinishAssetWork(result, error);
    };
  });
  Invalidate();
}

void App::SetUpPack(AssetPack pack, std::wstring rules_file) {
  if (assets_.working) return;
  assets_.working = true;
  assets_.message.clear();
  assets_.pack_working = pack.id;
  assets_.pack_progress = 0.0f;
  const LauncherPaths paths = paths_;
  const HttpGetFunction get = WebGet();
  const AssetFetchFunction fetch = options_.asset_fetch;
  const std::uint64_t place = PlaceForGame(activity_.games, pack.game);
  const std::vector<AssetPack> listed = assets_.listed_packs;
  const std::shared_ptr<PackGate> gate = std::make_shared<PackGate>();
  assets_.pack_gate = gate;
  RunInBackground([this, paths, get, fetch, place, listed, gate, pack = std::move(pack),
                   rules_file = std::move(rules_file)]() -> std::function<void()> {
    std::wstring error;
    AssetApplyResult result;
    const auto progress = [this](float from, float share) {
      return [this, from, share](std::size_t done, std::size_t total) {
        const float part = total == 0 ? 1.0f : static_cast<float>(done) / static_cast<float>(total);
        Post([this, value = from + share * part] {
          assets_.pack_progress = value;
          Invalidate();
        });
      };
    };
    bool ready = pack.installed;
    if (!ready) {
      std::string rules;
      std::wstring folder;
      if (!rules_file.empty()) {
        ReadFileBytes(rules_file, &rules, &error, 8ull << 20);
        folder = ParentDirectory(rules_file);
      } else if (get && !pack.config.empty()) {
        HttpResult answer = get(std::wstring(kAssetPackRepository) + Utf8ToWide(pack.config), 8ull << 20);
        if (answer.ok) rules = std::move(answer.body);
      }
      if (rules.empty()) {
        if (error.empty()) error = T(L"The pack list couldn’t be loaded.");
      } else {
        const AssetPackSetup setup = InstallAssetPack(paths, pack, rules, folder, get, fetch, place, progress(0.0f, 0.5f));
        ready = setup.ok;
        if (!setup.ok) error = setup.error;
      }
    }
    if (ready) {
      LookUpAssetNumbers(paths, AssetNumbersOfPack(paths, pack.id), fetch, place, progress(0.5f, 0.5f));
      if (SetAssetPackEnabled(paths, pack.id, true, &error)) {
        bool apply = false;
        {
          std::lock_guard<std::mutex> lock(gate->mutex);
          apply = !gate->skip;
          gate->applying = apply;
        }
        if (apply) {
          result = ApplyAssetRules(paths, paths);
        } else {
          result.in_use = true;
        }
      }
    }
    std::vector<AssetPack> packs = ListAssetPacks(paths, listed);
    const bool signed_in = HasSavedSignIn(paths.data_root);
    return [this, result, error, signed_in, packs = std::move(packs)]() mutable {
      assets_.packs = std::move(packs);
      assets_.signed_in = signed_in;
      assets_.pack_working.clear();
      assets_.pack_gate.reset();
      FinishAssetWork(result, error);
    };
  });
  Invalidate();
}

void App::ChoosePackFile() {
  if (options_.test_mode || assets_.working) return;
  ComPtr<IFileOpenDialog> dialog;
  if (FAILED(CoCreateInstance(CLSID_FileOpenDialog, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&dialog)))) return;
  const std::wstring name = T(L"Pack files (*.json)");
  const std::wstring all = T(L"All files (*.*)");
  const COMDLG_FILTERSPEC filters[] = {{name.c_str(), L"*.json"}, {all.c_str(), L"*.*"}};
  dialog->SetFileTypes(2, filters);
  dialog->SetTitle(T(L"Choose a pack").c_str());
  FILEOPENDIALOGOPTIONS flags = 0;
  dialog->GetOptions(&flags);
  dialog->SetOptions(flags | FOS_FORCEFILESYSTEM | FOS_FILEMUSTEXIST | FOS_PATHMUSTEXIST);
  const std::wstring chosen = ChosenFile(dialog.Get(), hwnd_);
  if (chosen.empty()) return;
  AssetPack pack;
  std::wstring stem = FileNameOf(chosen);
  const std::size_t dot = stem.find_last_of(L'.');
  if (dot != std::wstring::npos && dot != 0) stem.resize(dot);
  pack.id = "my-" + AssetPackIdFor(WideToUtf8(stem));
  pack.name = stem;
  SetUpPack(std::move(pack), chosen);
}

void App::RemovePack(const std::string& id) {
  if (assets_.working) return;
  assets_.working = true;
  assets_.message.clear();
  const LauncherPaths paths = paths_;
  const std::vector<AssetPack> listed = assets_.listed_packs;
  RunInBackground([this, paths, id, listed]() -> std::function<void()> {
    RemoveAssetPack(paths, id);
    const AssetApplyResult result = ApplyAssetRules(paths, paths);
    std::vector<AssetPack> packs = ListAssetPacks(paths, listed);
    return [this, result, packs = std::move(packs)]() mutable {
      assets_.packs = std::move(packs);
      FinishAssetWork(result, std::wstring());
    };
  });
  Invalidate();
}

}
