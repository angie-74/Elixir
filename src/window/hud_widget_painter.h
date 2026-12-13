#pragma once

#include <windows.h>
#include <d2d1.h>
#include <dwrite.h>

#include "window/hud_settings.h"
#include "window/overlay_frame_history.h"

namespace elixir {

void DrawHudWidget(ID2D1RenderTarget* canvas, IDWriteFactory* writer, HudMetric metric,
                   const HudSettings& style, const OverlayFrameHistory& history, double ping, float alpha);

}
