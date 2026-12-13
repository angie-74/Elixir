#include "ui/app.h"

namespace elixir::launcher::ui {

std::string App::DesktopShortcuts(const Json& request) {
  const auto fail = [](std::string_view text) {
    Json result = Json::MakeObject();
    result.Set("error", text);
    return result.Dump(-1);
  };
  const auto busy = [this] { return shortcuts_.loading || shortcuts_.working || shortcuts_.updating; };
  const auto action = request.GetString("action");
  if (action == "shortcuts-read") {
    if (!shortcuts_.working && !shortcuts_.loading) {
      shortcuts_.message.clear();
      RefreshShortcuts();
    }
  } else if (action != "shortcuts-poll") {
    if (busy() || !shortcuts_.loaded) return fail("Wait for the shortcuts to finish loading.");
    if (action == "shortcuts-app") {
      const auto location = request.GetString("location");
      const Json* enabled = request.Find("enabled");
      if ((location != "desktop" && location != "startMenu") || !enabled || !enabled->is_bool())
        return fail("Choose a shortcut location and whether to enable it.");
      const bool desktop = location == "desktop";
      const bool create = enabled->AsBool(false);
      if (!create && !request.GetBool("confirmed", false)) return fail("Confirm shortcut removal first.");
      const auto folder = ShortcutFolder(desktop);
      if (folder.empty()) return fail("Windows could not locate the shortcut folder.");
      const auto path = JoinPath(folder, kElixirShortcutName);
      const DWORD attributes = GetFileAttributesW(path.c_str());
      if (attributes != INVALID_FILE_ATTRIBUTES) {
        ShortcutInfo existing;
        if ((attributes & (FILE_ATTRIBUTE_REPARSE_POINT | FILE_ATTRIBUTE_DIRECTORY)) ||
            !ReadShortcut(path, &existing) || !PathsEqual(existing.target, ExecutablePath()) ||
            !existing.arguments.empty())
          return fail("A different shortcut already uses that name. Elixir left it alone.");
      }
      SetElixirShortcut(desktop, create);
    } else if (action == "shortcuts-add") {
      const auto link = Utf8ToWide(request.GetString("link"));
      if (!ParsePlaceId(link, nullptr)) return fail("Enter a Roblox game link or a numeric place ID.");
      shortcuts_.game_link = link;
      CreateGameShortcut();
    } else if (action == "shortcuts-rename" || action == "shortcuts-remove") {
      const auto name = Utf8ToWide(request.GetString("name"));
      const auto place = request.GetString("place");
      const auto found = std::find_if(shortcuts_.games.begin(), shortcuts_.games.end(), [&](const auto& game) {
        return game.name == name && std::to_string(game.place_id) == place;
      });
      if (found == shortcuts_.games.end()) return fail("This shortcut changed. Refresh the list and try again.");
      const std::wstring path = found->path;
      ShortcutInfo existing;
      if ((GetFileAttributesW(path.c_str()) & FILE_ATTRIBUTE_REPARSE_POINT) ||
          !ReadShortcut(path, &existing) || !PathsEqual(existing.target, ExecutablePath()) ||
          PlaceOfGameShortcut(existing.arguments) != found->place_id)
        return fail("This shortcut no longer launches that game. Refresh the list and try again.");
      if (action == "shortcuts-remove") {
        if (!request.GetBool("confirmed", false)) return fail("Confirm shortcut removal first.");
        RemoveGameShortcut(path);
      } else {
        const auto* text = request.Find("newName");
        if (!text || !text->is_string() || text->string_ref().size() > 1024)
          return fail("Enter a shorter shortcut name.");
        RenameGameShortcutTo(path, Utf8ToWide(text->string_ref()));
      }
    } else {
      return fail("Unknown shortcut action.");
    }
  }

  Json result = Json::MakeObject();
  result.Set("busy", busy());
  if (!busy()) {
    result.Set("desktop", shortcuts_.desktop);
    result.Set("startMenu", shortcuts_.start_menu);
    result.Set("message", WideToUtf8(shortcuts_.message));
    Json games = Json::MakeArray();
    for (const auto& game : shortcuts_.games) {
      Json item = Json::MakeObject();
      item.Set("place", std::to_string(game.place_id));
      item.Set("name", WideToUtf8(game.name));
      item.Set("automatic", game.automatic_name);
      games.Push(std::move(item));
    }
    result.Set("games", std::move(games));
  }
  auto response = result.Dump(-1);
  return response.size() <= (1u << 20) ? response : fail("There are too many desktop shortcuts to display.");
}

}
