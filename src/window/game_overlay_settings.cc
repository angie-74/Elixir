#include "window/game_overlay_settings.h"
#include "graphics/sky_names.h"

#include <nlohmann/json.hpp>

#include <atomic>
#include <fstream>

namespace elixir {
namespace {

using Json = nlohmann::json;
using Path = std::filesystem::path;
thread_local Path pending_path;
thread_local std::string pending_revision;
std::atomic<unsigned> sequence{0};

std::string Revision() {
  FILETIME time{};
  GetSystemTimeAsFileTime(&time);
  return std::to_string(time.dwHighDateTime) + "-" + std::to_string(time.dwLowDateTime) + "-" +
         std::to_string(GetCurrentProcessId()) + "-" + std::to_string(sequence.fetch_add(1));
}

Json Read(const Path& path) {
  std::ifstream in(path, std::ios::binary | std::ios::ate);
  if (!in || in.tellg() <= 0 || in.tellg() > 65536) return {};
  std::string bytes(static_cast<std::size_t>(in.tellg()), '\0');
  in.seekg(0);
  if (!in.read(bytes.data(), static_cast<std::streamsize>(bytes.size()))) return {};
  return Json::parse(bytes, nullptr, false);
}

bool Write(const Path& path, const Json& data) {
  const auto bytes = data.dump();
  const Path temp(path.wstring() + L"." + std::to_wstring(GetCurrentProcessId()) + L"-" +
                  std::to_wstring(sequence.fetch_add(1)) + L".tmp");
  HANDLE file = CreateFileW(temp.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_NEW, FILE_ATTRIBUTE_NORMAL, nullptr);
  if (file == INVALID_HANDLE_VALUE) return false;
  DWORD written = 0;
  const bool done =
      WriteFile(file, bytes.data(), static_cast<DWORD>(bytes.size()), &written, nullptr) && written == bytes.size();
  CloseHandle(file);
  if (done && MoveFileExW(temp.c_str(), path.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) return true;
  DeleteFileW(temp.c_str());
  return false;
}

Json LineValues(const CrosshairLines& l) {
  return {{"enabled", l.enabled}, {"length", l.length},   {"vertical", l.vertical}, {"thickness", l.thickness},
          {"gap", l.gap},         {"opacity", l.opacity}, {"linked", l.linked}};
}

Json CrosshairValues(const CrosshairStyle& s) {
  return {{"enabled", s.enabled},
          {"image", s.use_image},
          {"path", Path(s.image_path).u8string()},
          {"size", s.image_size},
          {"rgb", s.rgb},
          {"opacity", s.opacity},
          {"outline", s.outline},
          {"outlineWidth", s.outline_width},
          {"outlineOpacity", s.outline_opacity},
          {"dot", s.dot},
          {"dotSize", s.dot_size},
          {"dotOpacity", s.dot_opacity},
          {"ring", s.ring},
          {"ringRadius", s.ring_radius},
          {"ringWidth", s.ring_width},
          {"tee", s.tee},
          {"rotation", s.rotation},
          {"x", s.offset_x},
          {"y", s.offset_y},
          {"inner", LineValues(s.inner)},
          {"outer", LineValues(s.outer)}};
}

void ReadLines(const Json& doc, CrosshairLines& l) {
  l.enabled = doc.value("enabled", l.enabled);
  l.length = std::clamp(doc.value("length", l.length), 1, 40);
  l.vertical = std::clamp(doc.value("vertical", l.vertical), 1, 40);
  l.thickness = std::clamp(doc.value("thickness", l.thickness), 1, 12);
  l.gap = std::clamp(doc.value("gap", l.gap), 0, 45);
  l.opacity = std::clamp(doc.value("opacity", l.opacity), 0, 100);
  l.linked = doc.value("linked", l.linked);
}

CrosshairStyle ReadCrosshair(const Json& doc) try {
  CrosshairStyle s;
  s.enabled = doc.value("enabled", false);
  s.use_image = doc.value("image", false);
  const auto path = std::filesystem::u8path(doc.value("path", ""));
  if (path.is_absolute()) s.image_path = path.wstring();
  s.image_size = std::clamp(doc.value("size", s.image_size), 8, 256);
  s.rgb = doc.value("rgb", s.rgb) & 0xffffffu;
  s.opacity = std::clamp(doc.value("opacity", s.opacity), 0, 100);
  s.outline = doc.value("outline", s.outline);
  s.outline_width = std::clamp(doc.value("outlineWidth", s.outline_width), 1, 6);
  s.outline_opacity = std::clamp(doc.value("outlineOpacity", s.outline_opacity), 0, 100);
  s.dot = doc.value("dot", s.dot);
  s.dot_size = std::clamp(doc.value("dotSize", s.dot_size), 1, 30);
  s.dot_opacity = std::clamp(doc.value("dotOpacity", s.dot_opacity), 0, 100);
  s.ring = doc.value("ring", s.ring);
  s.ring_radius = std::clamp(doc.value("ringRadius", s.ring_radius), 2, 48);
  s.ring_width = std::clamp(doc.value("ringWidth", s.ring_width), 1, 10);
  s.tee = doc.value("tee", s.tee);
  s.rotation = std::clamp(doc.value("rotation", s.rotation), -180, 180);
  s.offset_x = std::clamp(doc.value("x", 0), -160, 160);
  s.offset_y = std::clamp(doc.value("y", 0), -160, 160);
  if (doc.contains("inner")) ReadLines(doc["inner"], s.inner);
  if (doc.contains("outer")) ReadLines(doc["outer"], s.outer);
  return s;
} catch (...) {
  return {};
}

Json HudValues(const HudSettings& hud) {
  auto positions = Json::array();
  for (const auto& p : hud.positions) {
    const bool placed = p.x >= 0 && p.x <= kHudUnits && p.y >= 0 && p.y <= kHudUnits;
    positions.push_back({{"x", placed ? p.x : -1}, {"y", placed ? p.y : -1}});
    if (placed && p.dpi > 0) {
      positions.back()["roomX"] = p.room_x;
      positions.back()["roomY"] = p.room_y;
      positions.back()["dpi"] = p.dpi;
    }
  }
  return {{"enabled", hud.enabled},
          {"positions", std::move(positions)},
          {"visible", hud.visible},
          {"graph", hud.graph},
          {"icons", hud.icons},
          {"compact", hud.compact},
          {"snap", hud.snap},
          {"grid", hud.grid == 8 || hud.grid == 32 ? hud.grid : 16},
          {"style", std::clamp(hud.style, 0, 2)},
          {"accent", std::clamp(hud.accent, 0, 4)},
          {"opacity", std::clamp(hud.opacity, 0, 100)},
          {"scale", std::clamp(hud.scale, 75, 150)}};
}

int HudNumber(const Json& doc, const char* name, int minimum, int maximum, int fallback) {
  const auto it = doc.find(name);
  if (it == doc.end() || !it->is_number_integer() || *it < minimum || *it > maximum) return fallback;
  return it->get<int>();
}

HudSettings ReadHud(const Json& doc) {
  HudSettings hud;
  if (!doc.is_object()) return hud;
  const auto enabled = doc.find("enabled");
  if (enabled != doc.end() && enabled->is_array()) {
    for (std::size_t i = 0; i < hud.enabled.size() && i < enabled->size(); ++i) {
      if ((*enabled)[i].is_boolean()) hud.enabled[i] = (*enabled)[i].get<bool>();
    }
  }
  const auto positions = doc.find("positions");
  if (positions != doc.end() && positions->is_array()) {
    for (std::size_t i = 0; i < hud.positions.size() && i < positions->size(); ++i) {
      const auto& p = (*positions)[i];
      const int x = HudNumber(p, "x", 0, kHudUnits, -1);
      const int y = HudNumber(p, "y", 0, kHudUnits, -1);
      if (x >= 0 && y >= 0) {
        hud.positions[i] = {x, y, HudNumber(p, "roomX", 0, 65535, 0), HudNumber(p, "roomY", 0, 65535, 0),
                            HudNumber(p, "dpi", 48, 960, 0)};
      }
    }
  }
  const auto flag = [&](const char* name, bool& field) {
    const auto it = doc.find(name);
    if (it != doc.end() && it->is_boolean()) field = it->get<bool>();
  };
  flag("visible", hud.visible);
  flag("graph", hud.graph);
  flag("icons", hud.icons);
  flag("compact", hud.compact);
  flag("snap", hud.snap);
  const int grid = HudNumber(doc, "grid", 8, 32, 16);
  hud.grid = grid == 8 || grid == 32 ? grid : 16;
  hud.style = HudNumber(doc, "style", 0, 2, 0);
  hud.accent = HudNumber(doc, "accent", 0, 4, 0);
  hud.opacity = HudNumber(doc, "opacity", 0, 100, hud.opacity);
  hud.scale = HudNumber(doc, "scale", 75, 150, hud.scale);
  return hud;
}

bool ValidSky(const std::string& name) {
  return name.empty() || IsKnownSkyName(name);
}

}

bool OverlayRegionEnabled(const Path& config_file) try {
  if (config_file.empty()) return false;
  const auto config = Read(config_file);
  return config.at("integrations").value("overlay_region", false);
} catch (...) {
  return false;
}

bool SaveOverlayShortcut(const Path& config_file, UINT key, UINT modifiers) try {
  if (config_file.empty() || !IsOverlayShortcut(key, modifiers)) return false;
  const auto path = config_file.parent_path() / L"game-overlay.json";
  auto doc = Read(path);
  if (!doc.is_object()) {
    if (std::filesystem::exists(path)) return false;
    doc = Json::object();
  }
  doc["key"] = key;
  doc["modifiers"] = modifiers;
  return Write(path, doc);
} catch (...) {
  return false;
}

bool ReadSavedOverlay(const Path& config_file, GameOverlayState* values) try {
  if (!values || config_file.empty()) return false;
  const auto folder = config_file.parent_path();
  const auto doc = Read(folder / L"game-overlay.json");
  if (!doc.is_object()) return false;
  const std::string revision = doc.at("revision").get<std::string>();
  if (revision.empty() || revision.size() > 100 || Read(folder / L"game-overlay.applied") == revision) return false;
  GameOverlayState parsed;
  parsed.sky = doc.at("sky").get<std::string>();
  if (!ValidSky(parsed.sky)) return false;
  parsed.sky_light = doc.at("skyLight").get<bool>();
  parsed.reflect_everything = doc.at("reflections").get<bool>();
  parsed.enabled = doc.at("enabled").get<bool>();
  parsed.checked = doc.at("checked").get<decltype(parsed.checked)>();
  parsed.strength = doc.at("strength").get<ShaderStrengths>();
  for (const auto strength : parsed.strength)
    if (strength < 1 || strength > kShaderStrengthMax) return false;
  const auto key = doc.at("key").get<UINT>();
  const auto mods = doc.at("modifiers").get<UINT>();
  if (IsOverlayShortcut(key, mods)) {
    parsed.hotkey = key;
    parsed.modifiers = mods;
  }
  if (doc.contains("crosshair")) parsed.crosshair = ReadCrosshair(doc["crosshair"]);
  if (doc.contains("hud")) parsed.hud = ReadHud(doc["hud"]);
  pending_path = folder;
  pending_revision = revision;
  *values = std::move(parsed);
  return true;
} catch (...) {
  return false;
}

void AcknowledgeOverlay(const Path& config_file) {
  if (config_file.empty() || pending_revision.empty() || pending_path != config_file.parent_path()) return;
  if (Write(pending_path / L"game-overlay.applied", pending_revision)) pending_revision.clear();
}

bool SaveOverlaySettings(const Path& config_file, const GameOverlayState& values) try {
  if (config_file.empty() || !IsOverlayShortcut(values.hotkey, values.modifiers) || !ValidSky(values.sky)) return false;
  auto strength = values.strength;
  for (int& value : strength) value = std::clamp(value, 1, kShaderStrengthMax);
  return Write(config_file.parent_path() / L"game-overlay.json", Json{{"revision", Revision()},
                                                                      {"sky", values.sky},
                                                                      {"enabled", values.enabled},
                                                                      {"skyLight", values.sky_light},
                                                                      {"reflections", values.reflect_everything},
                                                                      {"checked", values.checked},
                                                                      {"strength", strength},
                                                                      {"crosshair", CrosshairValues(values.crosshair)},
                                                                      {"hud", HudValues(values.hud)},
                                                                      {"key", values.hotkey},
                                                                      {"modifiers", values.modifiers}});
} catch (...) {
  return false;
}

GameOverlayState LoadOverlaySettings(const Path& config_file, GameOverlayState initial) try {
  if (config_file.empty()) return initial;
  const Path folder = config_file.parent_path();
  const auto config = Read(config_file);
  if (config.is_object() && config.contains("mods") && config.at("mods").is_object()) {
    const auto& mods = config.at("mods");
    initial.reflect_everything = mods.value("reflect", "ground") == "everything";
    initial.sky_light = mods.value("sky_light", initial.sky_light);
    if (mods.contains("shaders") && mods.at("shaders").is_object()) {
      const auto& sliders = mods.at("shaders");
      for (std::size_t i = 0; i < kShaderCount; ++i) {
        const auto it = sliders.find(std::string(kShaderNames[i]));
        if (it != sliders.end() && it->is_object() && !initial.checked[i]) {
          initial.strength[i] = std::clamp(it->value("strength", initial.strength[i]), 1, kShaderStrengthMax);
        }
      }
    }
  }
  GameOverlayState saved;
  if (ReadSavedOverlay(config_file, &saved)) initial = saved;
  const auto prefs = Read(folder / L"home-layout.json");
  if (prefs.is_object()) initial.animations = prefs.value("animations", true);
  const auto doc = Read(folder / L"game-overlay.json");
  if (doc.is_object()) {
    if (doc.contains("crosshair")) initial.crosshair = ReadCrosshair(doc["crosshair"]);
    if (doc.contains("hud")) initial.hud = ReadHud(doc["hud"]);
    const auto key = doc.value("key", static_cast<UINT>(VK_F2));
    const auto mods = doc.value("modifiers", 0u);
    if (IsOverlayShortcut(key, mods)) {
      initial.hotkey = key;
      initial.modifiers = mods;
    }
  }
  return initial;
} catch (...) {
  return initial;
}

}
