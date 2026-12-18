// Modified by Elixir.
#ifndef MOCKTAIL_UPDATE_COMPATIBILITY_CATALOG_H_
#define MOCKTAIL_UPDATE_COMPATIBILITY_CATALOG_H_

#include <cstdint>
#include <filesystem>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "compat/guest_abi.h"

namespace mocktail::update {

struct SupportedPayloadProfile {
  std::string version_name;
  std::uint64_t version_code = 0;
  std::string elf_build_id;
  std::string abi{compat::kGuestAbi};
};

struct CompatibilityCatalogResult {
  std::vector<SupportedPayloadProfile> profiles;
  std::string error;

  explicit operator bool() const { return error.empty(); }
};

CompatibilityCatalogResult LoadCompatibilityCatalog(
    const std::filesystem::path& path, std::string_view abi = compat::kGuestAbi);

std::optional<SupportedPayloadProfile> PreferredSupportedProfile(
    const std::vector<SupportedPayloadProfile>& profiles);

std::optional<SupportedPayloadProfile> FindSupportedProfile(
    const std::vector<SupportedPayloadProfile>& profiles,
    std::string_view version_name, std::uint64_t version_code = 0);

}

#endif
