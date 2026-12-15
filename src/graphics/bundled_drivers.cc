#include "graphics/bundled_drivers.h"
#include "graphics/dxil_provider.h"

#include <bcrypt.h>
#include <shlobj.h>
#include <zlib.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <memory>
#include <system_error>
#include <vector>

namespace elixir::graphics {
namespace {
using Path = std::filesystem::path;

struct File {
  unsigned id;
  const wchar_t* name;
};
constexpr File kFiles[] = {
    {150, L"libEGL.dll"}, {151, L"libGLESv2.dll"}, {152, L"vulkan-1.dll"},
    {153, L"LICENSE"}, {154, L"LICENSES.chromium.html"}, {155, L"vulkan_dzn.dll"},
    {156, L"dzn_icd.x86_64.json"}, {157, L"NOTICE.txt"}};

constexpr DWORD kHeader = 36;
constexpr DWORD kLimit = 32u << 20;
constexpr DWORD kLoadFlags = LOAD_LIBRARY_SEARCH_DLL_LOAD_DIR | LOAD_LIBRARY_SEARCH_SYSTEM32;

struct Resource {
  const BYTE* bytes = nullptr;
  DWORD size = 0;
  DWORD length = 0;

  bool Read(unsigned id) {
    const auto module = GetModuleHandleW(nullptr);
    const auto entry = FindResourceW(module, MAKEINTRESOURCEW(id), MAKEINTRESOURCEW(10));
    if (!entry) return false;
    size = SizeofResource(module, entry);
    if (size <= kHeader || size > kLimit) return false;
    const auto data = LoadResource(module, entry);
    bytes = data ? static_cast<const BYTE*>(LockResource(data)) : nullptr;
    if (!bytes) return false;
    std::memcpy(&length, bytes, sizeof(length));
    return length && length <= kLimit;
  }

  bool Matches(BYTE* contents) const {
    UCHAR digest[32]{};
    return BCryptHash(BCRYPT_SHA256_ALG_HANDLE, nullptr, 0, contents, length, digest, sizeof(digest)) == 0 &&
           std::memcmp(digest, bytes + 4, sizeof(digest)) == 0;
  }

  bool Verified(const Path& path) const {
    HANDLE handle = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING,
                                FILE_FLAG_OPEN_REPARSE_POINT, nullptr);
    if (handle == INVALID_HANDLE_VALUE) return false;
    BY_HANDLE_FILE_INFORMATION info{};
    bool valid = false;
    if (GetFileInformationByHandle(handle, &info) && !(info.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT) &&
        info.nFileSizeHigh == 0 && info.nFileSizeLow == length) {
      if (auto mapping = CreateFileMappingW(handle, nullptr, PAGE_READONLY, 0, 0, nullptr)) {
        if (auto view = MapViewOfFile(mapping, FILE_MAP_READ, 0, 0, length)) {
          valid = Matches(static_cast<BYTE*>(view));
          UnmapViewOfFile(view);
        }
        CloseHandle(mapping);
      }
    }
    CloseHandle(handle);
    return valid;
  }

  bool Extract(const Path& path) const {
    if (Verified(path)) return true;
    std::vector<BYTE> payload(length);
    uLongf actual = length;
    if (uncompress(payload.data(), &actual, bytes + kHeader, size - kHeader) != Z_OK ||
        actual != length || !Matches(payload.data())) return false;

    static std::atomic<unsigned> sequence{0};
    const Path temp = path.wstring() + L"." + std::to_wstring(GetCurrentProcessId()) + L"." +
                      std::to_wstring(GetTickCount64()) + L"." + std::to_wstring(++sequence) + L".part";
    HANDLE file = CreateFileW(temp.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_NEW, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (file == INVALID_HANDLE_VALUE) return Verified(path);
    DWORD written = 0;
    const bool complete = WriteFile(file, payload.data(), length, &written, nullptr) && written == length;
    CloseHandle(file);
    if (!complete || !MoveFileExW(temp.c_str(), path.c_str(), MOVEFILE_REPLACE_EXISTING)) DeleteFileW(temp.c_str());
    return Verified(path);
  }
};

Path ProviderPath(Provider provider) {
  PWSTR local = nullptr;
  if (FAILED(SHGetKnownFolderPath(FOLDERID_LocalAppData, 0, nullptr, &local))) return {};
  std::unique_ptr<wchar_t, decltype(&CoTaskMemFree)> owner(local, CoTaskMemFree);
  return Path(local) / L"Elixir" / L"Renderers" /
         (provider == Provider::Angle ? L"angle-43.9.2-x64" : L"dozen-26.3.1-x64");
}

bool Extract(unsigned id, const Path& dir) {
  Resource item;
  return item.Read(id) && item.Extract(dir / kFiles[id - 150].name);
}

std::wstring Previous(const wchar_t* variable) {
  const auto* current = _wgetenv(variable);
  return current ? current : L"";
}
}

bool HasProvider(Provider provider) noexcept {
  Resource item;
  return item.Read(provider == Provider::Angle ? 150 : 155);
}

bool UnpackProvider(Provider provider, const Path& directory) noexcept try {
  if (!directory.is_absolute() || !HasProvider(provider)) return false;
  std::error_code ec;
  std::filesystem::create_directories(directory, ec);
  if (ec) return false;
  const auto marker = directory / L".unpack.lock";
  std::unique_ptr<void, decltype(&CloseHandle)> lock(nullptr, CloseHandle);
  const auto deadline = GetTickCount64() + 10000;
  for (;;) {
    const HANDLE handle = CreateFileW(marker.c_str(), GENERIC_WRITE | DELETE, 0, nullptr, OPEN_ALWAYS,
                                      FILE_FLAG_OPEN_REPARSE_POINT | FILE_FLAG_DELETE_ON_CLOSE, nullptr);
    if (handle != INVALID_HANDLE_VALUE) {
      lock.reset(handle);
      break;
    }
    const DWORD reason = GetLastError();
    if ((reason != ERROR_SHARING_VIOLATION && reason != ERROR_ACCESS_DENIED) || GetTickCount64() >= deadline) return false;
    Sleep(8);
  }
  for (const auto& file : kFiles) {
    if ((file.id >= 155) != (provider == Provider::Dozen)) continue;
    if (!Extract(file.id, directory)) return false;
  }
  return true;
} catch (...) {
  return false;
}

const Path& AngleDirectory() {
  static const Path path = [] {
    if (!HasProvider(Provider::Angle)) return Path{};
    const auto dir = ProviderPath(Provider::Angle);
    return UnpackProvider(Provider::Angle, dir) ? dir : Path{};
  }();
  return path;
}

HMODULE LoadVulkanLoader() {
  if (const auto system = LoadLibraryExW(L"vulkan-1.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32)) return system;
  const auto& dir = AngleDirectory();
  if (dir.empty()) return nullptr;
  return LoadLibraryExW((dir / L"vulkan-1.dll").c_str(), nullptr, kLoadFlags);
}

DozenSession::~DozenSession() { Stop(); }

bool DozenSession::Start(std::string* error) {
  if (active_) return true;
  const auto dir = ProviderPath(Provider::Dozen);
  if (!UnpackProvider(Provider::Dozen, dir)) {
    *error = "Could not prepare the Direct3D 12 renderer.";
    return false;
  }
  if (!PrepareDxil(dir, error)) return false;
  if (!LoadLibraryExW((dir / L"dxil.dll").c_str(), nullptr, kLoadFlags)) {
    *error = "The Microsoft shader validator could not start.";
    return false;
  }
  files_ = Previous(L"VK_DRIVER_FILES");
  legacy_ = Previous(L"VK_ICD_FILENAMES");
  const auto manifest = dir / L"dzn_icd.x86_64.json";
  active_ = true;
  if (_wputenv_s(L"VK_DRIVER_FILES", manifest.c_str()) || _wputenv_s(L"VK_ICD_FILENAMES", manifest.c_str())) {
    Stop();
    *error = "Could not select Direct3D 12 for this game.";
    return false;
  }
  return true;
}

void DozenSession::Stop() {
  if (!active_) return;
  _wputenv_s(L"VK_DRIVER_FILES", files_.c_str());
  _wputenv_s(L"VK_ICD_FILENAMES", legacy_.c_str());
  active_ = false;
}
}
