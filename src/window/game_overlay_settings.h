#pragma once

#include <filesystem>

#include "window/game_overlay_state.h"

namespace elixir {

bool OverlayRegionEnabled(const std::filesystem::path& config_file);
bool SaveOverlayShortcut(const std::filesystem::path& config_file, UINT key, UINT modifiers);
GameOverlayState LoadOverlaySettings(const std::filesystem::path& config_file, GameOverlayState initial);
bool SaveOverlaySettings(const std::filesystem::path& config_file, const GameOverlayState& values);
bool ReadSavedOverlay(const std::filesystem::path& config_file, GameOverlayState* values);
void AcknowledgeOverlay(const std::filesystem::path& config_file);

}
