// Copyright 2026 Elixir Project Authors
// Licensed under the Apache License, Version 2.0
#include <algorithm>
#include <cmath>
#include <string>
#include <vector>

#include "core/asset_browser.h"
#include "core/i18n.h"
#include "core/util.h"
#include "ui/app.h"
#include "ui/theme.h"

namespace elixir::launcher::ui {

namespace {

constexpr float kTile = 92.0f;
constexpr float kTileGap = 8.0f;
constexpr int kAssetPage = 120;
constexpr float kPreview = 96.0f;

bool InFilter(const AssetItem& item, int filter) {
  switch (filter) {
    case 0: return item.kind == AssetKind::kTexture;
    case 1: return item.kind == AssetKind::kPicture;
    case 2: return item.kind == AssetKind::kSound;
    case 3: return item.kind == AssetKind::kFont;
    default: return !item.replacement.empty();
  }
}

int FilterOf(AssetKind kind) {
  switch (kind) {
    case AssetKind::kTexture: return 0;
    case AssetKind::kPicture: return 1;
    case AssetKind::kSound: return 2;
    default: return 3;
  }
}

std::wstring Facts(const AssetItem& item) {
  std::wstring text;
  if (item.width != 0 && item.height != 0) {
    text = std::to_wstring(item.width) + L" × " + std::to_wstring(item.height) + L" · ";
  }
  return text + FormatByteSize(item.bytes);
}

}

void App::DrawAssetPicture(Ui& ui, const D2D1_RECT_F& rect, std::size_t index, float radius) {
  if (!ui.painting() || index >= assets_.items.size()) return;
  const AssetItem& item = assets_.items[index];
  ui.Fill(rect, theme::White(0.06f), radius);
  const float middle_x = (rect.left + rect.right) / 2.0f;
  const float middle_y = (rect.top + rect.bottom) / 2.0f;
  if (item.kind == AssetKind::kSound) {
    ui.Glyph(middle_x, middle_y, glyph::kPlay, TextStyle::kIcon, theme::kTextSecondary);
    return;
  }
  if (item.kind == AssetKind::kFont) {
    ui.TextLine(D2D1::RectF(rect.left, middle_y - 14.0f, rect.right, middle_y + 14.0f), L"Aa", TextStyle::kCardTitle,
                theme::kTextSecondary, Align::kCenter);
    return;
  }
  if (index >= assets_.thumbnail_files.size()) return;
  const std::wstring& file = assets_.thumbnail_files[index];
  const auto state = assets_.thumbnails.find(file);
  if (state != assets_.thumbnails.end() && state->second == 1) ui.Image(rect, file, true);
}

float App::BuildAssets(Ui& ui, float x, float y, float width) {
  const float cx = x + theme::kCardPadding;
  const float cw = width - 2.0f * theme::kCardPadding;
  const std::wstring& notice = T(L"Changing how a game looks can be against that game’s rules.");
  const float notice_height = ui.Text(x, y, width, notice, TextStyle::kCaption, theme::kTextTertiary);
  ui.Label(D2D1::RectF(x, y, x + width, y + notice_height), notice);
  y += notice_height + 14.0f;

  const std::vector<std::wstring> filters = {T(L"Textures"), T(L"Pictures"), T(L"Sounds"), T(L"Fonts"), T(L"Replaced")};
  assets_.filter = std::clamp(assets_.filter, 0, 4);
  if (ui.Segmented(L"assets.filter", x, y, filters, &assets_.filter, T(L"Game assets"))) {
    Defer([this] {
      assets_.limit = kAssetPage;
      Invalidate();
    });
  }
  y += 32.0f + 16.0f;

  if (!assets_.loaded) {
    if (assets_.missing) {
      const int card = ui.BeginCard(x, y, width);
      const std::wstring& text = T(L"Roblox hasn’t downloaded anything yet.");
      const float top = y + 20.0f;
      const float height = ui.Text(cx, top, cw, text, TextStyle::kBody, theme::kTextSecondary);
      ui.Label(D2D1::RectF(cx, top, cx + cw, top + height), text);
      return ui.EndCard(card, top + height);
    }
    if (!assets_.error.empty()) return Banner(ui, x, y, width, 2, assets_.error, L"");
    ui.Progress(D2D1::RectF(x, y, x + width, y + 4.0f), assets_.progress);
    y += 14.0f;
    const std::wstring& loading = T(L"Loading…");
    const float height = ui.Text(x, y, width, loading, TextStyle::kCaption, theme::kTextSecondary);
    ui.Label(D2D1::RectF(x, y, x + width, y + height), loading);
    return y + height;
  }
  if (assets_.pending) y = Banner(ui, x, y, width, 4, T(L"Changes show the next time Roblox starts."), L"") + 12.0f;
  if (!assets_.message.empty()) y = Banner(ui, x, y, width, 2, assets_.message, L"") + 12.0f;

  std::size_t selected_index = assets_.items.size();
  std::vector<std::size_t> shown;
  for (std::size_t i = 0; i < assets_.items.size(); ++i) {
    const AssetItem& item = assets_.items[i];
    if (item.key == assets_.selected) selected_index = i;
    if (InFilter(item, assets_.filter)) shown.push_back(i);
  }
  std::vector<std::size_t> wanted;
  const auto want = [this, &wanted](std::size_t index) {
    if (index >= assets_.thumbnail_files.size()) return;
    const std::wstring& file = assets_.thumbnail_files[index];
    if (!file.empty() && assets_.thumbnails.find(file) == assets_.thumbnails.end()) wanted.push_back(index);
  };

  if (selected_index < assets_.items.size()) {
    const AssetItem& item = assets_.items[selected_index];
    const int card = ui.BeginCard(x, y, width);
    const float top = y + 16.0f;
    const D2D1_RECT_F picture = D2D1::RectF(cx, top, cx + kPreview, top + kPreview);
    DrawAssetPicture(ui, picture, selected_index, 8.0f);
    want(selected_index);
    const float tx = picture.right + 18.0f;
    const float tw = std::max(120.0f, cx + cw - tx);
    const std::wstring& kind = filters[static_cast<std::size_t>(FilterOf(item.kind))];
    const std::wstring facts = Facts(item);
    float ty = top + 4.0f;
    ty += ui.Text(tx, ty, tw, item.replacement.empty() ? kind : kind + L" · " + T(L"Replaced"),
                  TextStyle::kCardTitle, theme::kText);
    ty += 4.0f + ui.Text(tx, ty + 4.0f, tw, facts, TextStyle::kCaption, theme::kTextTertiary);
    ui.Label(D2D1::RectF(tx, top, tx + tw, ty), kind + L", " + facts);

    struct Action {
      const wchar_t* id;
      const std::wstring* label;
      bool enabled;
      void (App::*run)();
    };
    const bool idle = !assets_.working;
    const Action actions[] = {
        {L"assets.replace", &T(L"Replace…"), idle, &App::ChooseAssetReplacement},
        {L"assets.restore", &T(L"Put back"), idle && !item.replacement.empty(), &App::PutBackSelectedAsset},
        {L"assets.open", &T(L"Open"), true, &App::OpenSelectedAsset},
        {L"assets.save", &T(L"Save as…"), true, &App::SaveSelectedAsset},
    };
    float bx = cx;
    float by = top + kPreview + 14.0f;
    for (const Action& action : actions) {
      const float button_width = ui.ButtonWidth(*action.label);
      if (bx > cx && bx + button_width > cx + cw) {
        bx = cx;
        by += theme::kButtonHeight + 8.0f;
      }
      if (ui.Button(action.id, D2D1::RectF(bx, by, bx + button_width, by + theme::kButtonHeight), *action.label,
                    ButtonStyle::kStandard, action.enabled)) {
        const auto run = action.run;
        Defer([this, run] { (this->*run)(); });
      }
      bx += button_width + 8.0f;
    }
    y = ui.EndCard(card, by + theme::kButtonHeight) + 16.0f;
  }

  if (shown.empty()) {
    const std::wstring& text = T(L"Nothing here yet.");
    const float height = ui.Text(x, y, width, text, TextStyle::kBody, theme::kTextSecondary);
    ui.Label(D2D1::RectF(x, y, x + width, y + height), text);
    y += height;
  } else {
    const int columns = std::max(1, static_cast<int>((width + kTileGap) / (kTile + kTileGap)));
    const float tile = (width - kTileGap * static_cast<float>(columns - 1)) / static_cast<float>(columns);
    const std::size_t count = std::min<std::size_t>(shown.size(), static_cast<std::size_t>(std::max(assets_.limit, 1)));
    const std::wstring& kind_name = filters[static_cast<std::size_t>(assets_.filter)];
    const D2D1_COLOR_F accent = theme::Rgb(ui.state().control_accent_rgb);
    for (std::size_t n = 0; n < count; ++n) {
      const std::size_t index = shown[n];
      const AssetItem& item = assets_.items[index];
      const float left = x + static_cast<float>(n % static_cast<std::size_t>(columns)) * (tile + kTileGap);
      const float top = y + static_cast<float>(n / static_cast<std::size_t>(columns)) * (tile + kTileGap);
      const D2D1_RECT_F rect = D2D1::RectF(left, top, left + tile, top + tile);
      const std::wstring id = L"assets.item#" + Utf8ToWide(item.key);
      if (ui.MenuRow(id, rect, kind_name + L", " + Facts(item))) {
        const std::string key = item.key;
        Defer([this, key] {
          assets_.selected = key;
          assets_.message.clear();
          Invalidate();
        });
      }
      if (!ui.painting() || ui.Culled(rect)) continue;
      const D2D1_RECT_F inner = D2D1::RectF(rect.left + 4.0f, rect.top + 4.0f, rect.right - 4.0f, rect.bottom - 4.0f);
      DrawAssetPicture(ui, inner, index, 6.0f);
      want(index);
      if (item.kind == AssetKind::kSound || item.kind == AssetKind::kFont) {
        ui.TextLine(D2D1::RectF(inner.left + 4.0f, inner.bottom - 22.0f, inner.right - 4.0f, inner.bottom - 4.0f),
                    FormatByteSize(item.bytes), TextStyle::kMicro, theme::kTextTertiary, Align::kCenter);
      }
      if (!item.replacement.empty()) {
        ui.Fill(D2D1::RectF(inner.right - 14.0f, inner.top + 6.0f, inner.right - 6.0f, inner.top + 14.0f), accent, 4.0f);
      }
      if (index == selected_index) ui.Stroke(inner, accent, 6.0f, 2.0f);
    }
    const std::size_t rows = (count + static_cast<std::size_t>(columns) - 1) / static_cast<std::size_t>(columns);
    y += static_cast<float>(rows) * (tile + kTileGap) - kTileGap;
    if (count < shown.size()) {
      y += 16.0f;
      const float more_width = ui.ButtonWidth(T(L"Show more"));
      const float more_left = x + (width - more_width) / 2.0f;
      if (ui.Button(L"assets.more", D2D1::RectF(more_left, y, more_left + more_width, y + theme::kButtonHeight),
                    T(L"Show more"))) {
        Defer([this] {
          assets_.limit += kAssetPage;
          Invalidate();
        });
      }
      y += theme::kButtonHeight;
    }
  }
  if (ui.painting() && !wanted.empty()) QueueAssetThumbnails(wanted);
  return y;
}

float App::BuildPacks(Ui& ui, float x, float y, float width) {
  const float cx = x + theme::kCardPadding;
  const float cw = width - 2.0f * theme::kCardPadding;
  const std::wstring& notice = T(L"Packs are made by other people. Turn on only the ones you trust.");
  const float notice_height = ui.Text(x, y, width, notice, TextStyle::kCaption, theme::kTextTertiary);
  ui.Label(D2D1::RectF(x, y, x + width, y + notice_height), notice);
  y += notice_height + 14.0f;

  if (assets_.packs_loaded && !assets_.signed_in) {
    y = Banner(ui, x, y, width, 4, T(L"Sign in to Roblox in Elixir to use packs."), L"") + 12.0f;
  }
  if (assets_.pending) y = Banner(ui, x, y, width, 4, T(L"Changes show the next time Roblox starts."), L"") + 12.0f;
  if (!assets_.message.empty()) y = Banner(ui, x, y, width, 2, assets_.message, L"") + 12.0f;

  if (!assets_.packs_loaded) {
    const std::wstring& loading = T(L"Loading…");
    const float height = ui.Text(x, y, width, loading, TextStyle::kCaption, theme::kTextSecondary);
    ui.Label(D2D1::RectF(x, y, x + width, y + height), loading);
    return y + height;
  }

  const bool idle = !assets_.working && !assets_.packs_loading;
  if (assets_.packs.empty()) {
    const std::wstring& text = assets_.packs_list_failed ? T(L"The pack list couldn’t be loaded.") : T(L"Nothing here yet.");
    const float height = ui.Text(x, y, width, text, TextStyle::kBody, theme::kTextSecondary);
    ui.Label(D2D1::RectF(x, y, x + width, y + height), text);
    y += height + 16.0f;
  } else {
    D2D1_RECT_F control{};
    BeginOptions();
    float cy = y;
    bool first = true;
    constexpr float kRemove = 28.0f;
    for (const AssetPack& pack : assets_.packs) {
      const std::wstring id = Utf8ToWide(pack.id);
      std::wstring about = pack.game;
      if (!pack.description.empty()) about += (about.empty() ? L"" : L" · ") + pack.description;
      if (assets_.pack_working == pack.id) {
        const int percent = static_cast<int>(assets_.pack_progress * 100.0f + 0.5f);
        about = TF(L"{0} {1}%", T(L"Loading…"), std::clamp(percent, 0, 100));
      } else if (pack.installed && pack.numbers > 0) {
        about += (about.empty() ? L"" : L"\n") + TF(L"{0} of {1} found", pack.known, pack.numbers);
      }
      const float remove_room = pack.installed ? kRemove + 10.0f : 0.0f;
      const float row_top = cy;
      cy = SettingRow(ui, cx, cy, cw, pack.name, about, ui.ToggleWidth() + remove_room, 32.0f, &control, first);
      ui.Label(D2D1::RectF(cx, row_top, control.left, cy), about.empty() ? pack.name : pack.name + L". " + about);
      first = false;
      if (pack.installed) {
        const float top = (control.top + control.bottom - kRemove) / 2.0f;
        if (ui.IconButton(L"packs.remove#" + id, D2D1::RectF(control.left, top, control.left + kRemove, top + kRemove),
                          glyph::kCancel, TF(L"Remove {0}", pack.name)) &&
            idle) {
          const std::string key = pack.id;
          Defer([this, key] { RemovePack(key); });
        }
      }
      bool on = pack.enabled;
      const D2D1_RECT_F toggle = D2D1::RectF(control.right - ui.ToggleWidth(), control.top, control.right, control.bottom);
      if (ui.Toggle(L"packs.use#" + id, toggle, &on, pack.name, idle)) {
        const std::string key = pack.id;
        Defer([this, key] { TogglePack(key); });
      }
    }
    y = EndOptions(cy) + 16.0f;
  }
  if (assets_.packs_list_failed && !assets_.packs.empty()) {
    const std::wstring& text = T(L"The pack list couldn’t be loaded.");
    const float height = ui.Text(x, y, width, text, TextStyle::kCaption, theme::kTextTertiary);
    ui.Label(D2D1::RectF(x, y, x + width, y + height), text);
    y += height + 12.0f;
  }
  const float add_width = ui.ButtonWidth(T(L"Add pack…"));
  if (ui.Button(L"packs.add", D2D1::RectF(x, y, x + add_width, y + theme::kButtonHeight), T(L"Add pack…"),
                ButtonStyle::kStandard, idle)) {
    Defer([this] { ChoosePackFile(); });
  }
  return y + theme::kButtonHeight;
}

}
