#pragma once

#include <windows.h>
#include <filesystem>
#include <string>

namespace elixir::graphics {
enum class Provider { Angle, Dozen };

bool HasProvider(Provider provider) noexcept;
bool UnpackProvider(Provider provider, const std::filesystem::path& directory) noexcept;
const std::filesystem::path& AngleDirectory();
HMODULE LoadVulkanLoader();

class DozenSession {
 public:
  DozenSession() = default;
  DozenSession(const DozenSession&) = delete;
  DozenSession& operator=(const DozenSession&) = delete;
  ~DozenSession();
  bool Start(std::string* error);
  void Stop();
  bool active() const { return active_; }

 private:
  std::wstring files_;
  std::wstring legacy_;
  bool active_ = false;
};
}
