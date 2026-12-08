// Copyright 2026 Elixir Project Authors
// Licensed under the Apache License, Version 2.0
#ifndef ELIXIR_RUNTIME_MAC_CLIENT_H_
#define ELIXIR_RUNTIME_MAC_CLIENT_H_

#include <atomic>
#include <filesystem>
#include <functional>
#include <memory>
#include <string>
#include <vector>

#include "bionic/vfs.h"
#include "elixir_runtime/background_window.h"
#include "fflags/fflags.h"
#include "runtime/roblox_experience_presence.h"

namespace elixir::runtime {

inline constexpr char kMacBundleName[] = "RobloxPlayer.app";

struct MacClientRequest {
  std::filesystem::path engine;
  std::filesystem::path app_dir;
  std::filesystem::path guest_runtime;
  std::filesystem::path shared_root;
  std::filesystem::path home;
  std::vector<std::string> client_arguments;
  bool park_windows = false;
  mocktail::runtime::RobloxExperiencePresenceObserver presence;
  std::shared_ptr<std::atomic<long long>> user;
  std::function<void(bool in_game)> in_game_changed;
  std::function<void()> at_end;
  BackgroundOptions background;
  std::string audio_output;
  std::string audio_input;
  bool shader_origins = false;
  std::filesystem::path mods_dir;
  float game_render_scale = 1.0f;
  float game_render_stretch = 1.0f;
  unsigned told_refresh_hz = 0;
};

inline constexpr char kMacResourcesInBundle[] = "Contents/Resources";
std::filesystem::path MacClientResources(const std::filesystem::path& app_dir);
bool MacModsMount(const MacClientRequest& request, bionic::vfs::Mount* mount);

struct MacClientLayout {
  std::filesystem::path prefix;
  std::filesystem::path system_files_cache;
  std::filesystem::path scratch;
  std::filesystem::path web_data;
};

MacClientLayout MacClientLayoutIn(const std::filesystem::path& shared_root, const std::filesystem::path& home);

std::string CheckMacClientRequest(const MacClientRequest& request);

std::string MacJoinLink(const mocktail::runtime::RobloxExperienceLaunchRequest& request);
int OfferMacJoin(const mocktail::runtime::RobloxExperienceLaunchRequest& request);

std::filesystem::path MacClientFlagsFile(const std::filesystem::path& app_dir);
bool WriteMacClientFlags(const std::filesystem::path& app_dir, const fflags::FlagSet& flags, std::string* error);

int RunMacClient(const MacClientRequest& request, std::string* error);

void StopMacClient() noexcept;
void StopMacClientAfter(std::uint64_t milliseconds);

}

#endif
