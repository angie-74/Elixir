// Copyright 2026 Elixir Project Authors
// Licensed under the Apache License, Version 2.0
#ifndef ELIXIR_UPDATE_MAC_DEPLOYMENT_H_
#define ELIXIR_UPDATE_MAC_DEPLOYMENT_H_

#include <cstdint>
#include <filesystem>
#include <functional>
#include <string>
#include <string_view>
#include <vector>

#include "update/macho_image.h"

namespace elixir::update {

enum class MacProduct { kPlayer, kStudio };
enum class MacArchitecture { kIntel, kAppleSilicon };

const char* MacArchitectureName(MacArchitecture architecture);
MachCpu MacArchitectureCpu(MacArchitecture architecture);

struct MacClientVersion {
  std::string version;
  std::string upload;
};

const std::vector<std::string>& MacVersionHosts();
const std::vector<std::string>& MacArchiveHosts();

std::string MacClientVersionUrl(MacProduct product);
bool IsMacUploadName(std::string_view name);
bool ParseMacClientVersion(std::string_view json, MacClientVersion* version, std::string* why);
std::string MacArchiveName(const MacClientVersion& version, MacProduct product);
std::string MacArchiveUrl(const MacClientVersion& version, MacProduct product, MacArchitecture architecture);

inline constexpr std::size_t kMacMostArchiveEntries = 60000;
inline constexpr std::uint64_t kMacMostUnpackedBytes = 4ull * 1024 * 1024 * 1024;
inline constexpr std::size_t kMacMostPropertyListBytes = 256 * 1024;

struct MacBundle {
  std::string app;
  std::string executable;
  std::string identifier;
  std::string version;
  MachImage image;
  std::uint64_t files = 0;
  std::uint64_t unpacked_bytes = 0;
  bool sealed = false;

  bool RunsOn(MacArchitecture architecture) const { return image.Has(MacArchitectureCpu(architecture)); }
};

bool ReadPropertyListString(std::string_view property_list, std::string_view key, std::string* value);

bool InspectMacArchive(const std::filesystem::path& archive, MacBundle* bundle, std::string* why);

std::string DescribeMacBundle(const MacBundle& bundle);

enum class MacRemoteVerdict { kIntel, kNotIntel, kGone, kUnknown };

struct MacRangeAnswer {
  bool ok = false;
  long status = 0;
  std::string bytes;
};

using MacRangeReader = std::function<MacRangeAnswer(std::uint64_t offset, std::uint64_t size, bool from_end)>;

inline constexpr std::size_t kMacRemoteTailBytes = 64 * 1024;
inline constexpr std::size_t kMacRemoteMostDirectoryBytes = 16 * 1024 * 1024;
inline constexpr std::size_t kMacRemoteProgramBytes = 64 * 1024;

struct MacRemoteArchive {
  MacRemoteVerdict verdict = MacRemoteVerdict::kUnknown;
  std::string app;
  std::string executable;
  std::string identifier;
  MachImage image;
  std::uint64_t entries = 0;
  std::uint64_t bytes_read = 0;
  std::string why;
};

MacRemoteArchive InspectRemoteMacArchive(const MacRangeReader& read);

}

#endif
