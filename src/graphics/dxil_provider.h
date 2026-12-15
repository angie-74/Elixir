#ifndef ELIXIR_GRAPHICS_DXIL_PROVIDER_H_
#define ELIXIR_GRAPHICS_DXIL_PROVIDER_H_

#include <filesystem>
#include <string>

namespace elixir::graphics {

bool PrepareDxil(const std::filesystem::path& directory, std::string* error) noexcept;

}

#endif
