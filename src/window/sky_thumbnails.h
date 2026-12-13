#pragma once

namespace elixir::overlay_art {

inline constexpr unsigned kSkyWidth = 192;
inline constexpr unsigned kSkyHeight = 112;

const unsigned char* SkyPixels(int index);
const unsigned char* LogoPixels();

}
