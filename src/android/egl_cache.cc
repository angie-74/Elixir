#include "android/egl_cache.h"

#include <windows.h>
#include <dxgi.h>
#include <wrl/client.h>

#include <algorithm>
#include <cstdint>
#include <cstring>
#include <map>
#include <memory>
#include <mutex>
#include <string>
#include <vector>

#include "graphics/cache_file.h"

namespace elixir::android {
namespace {

using Bytes = graphics::CacheBytes;
using Size = std::intptr_t;
using SetBlob = void (*)(const void*, Size, const void*, Size);
using GetBlob = Size (*)(const void*, Size, void*, Size);
using SetCallbacks = void(WINAPI*)(void*, SetBlob, GetBlob);
constexpr Size kMaxKey = 4096;
constexpr Size kMaxValue = 4 * 1024 * 1024;
constexpr std::size_t kMaxEntries = 512;
constexpr std::size_t kRecordSize = 2 * sizeof(std::uint32_t);

std::uint64_t CacheVersion(const char* backend, const char* version) {
  if (!backend || !*backend || !version || !*version) return 0;
  std::string fingerprint = std::string(backend) + '\0' + version + '\0';
  Microsoft::WRL::ComPtr<IDXGIFactory1> factory;
  if (FAILED(CreateDXGIFactory1(IID_PPV_ARGS(&factory)))) return 0;
  bool found = false;
  for (UINT index = 0;; ++index) {
    Microsoft::WRL::ComPtr<IDXGIAdapter1> adapter;
    const auto result = factory->EnumAdapters1(index, &adapter);
    if (result == DXGI_ERROR_NOT_FOUND) break;
    if (FAILED(result)) return 0;
    DXGI_ADAPTER_DESC1 desc{};
    if (FAILED(adapter->GetDesc1(&desc))) return 0;
    if (desc.Flags & DXGI_ADAPTER_FLAG_SOFTWARE) continue;
    LARGE_INTEGER driver{};
    if (FAILED(adapter->CheckInterfaceSupport(__uuidof(IDXGIDevice), &driver))) return 0;
    fingerprint.append(reinterpret_cast<const char*>(desc.Description), sizeof(desc.Description));
    const std::uint32_t ids[]{desc.VendorId, desc.DeviceId, desc.SubSysId, desc.Revision};
    fingerprint.append(reinterpret_cast<const char*>(ids), sizeof(ids));
    fingerprint.append(reinterpret_cast<const char*>(&driver.QuadPart), sizeof(driver.QuadPart));
    found = true;
  }
  return found ? graphics::CacheHash(fingerprint.data(), fingerprint.size()) : 0;
}

struct Entry {
  std::shared_ptr<const Bytes> data;
  std::uint64_t last_use = 0;
};

class BlobCache {
 public:
  void Open(const std::filesystem::path& directory, const char* backend, const char* version) {
    const auto identity = CacheVersion(backend, version);
    if (!identity) return;
    if (!Decode(file_.Load(directory / L"programs.bin", identity))) {
      entries_.clear();
      used_ = 0;
    }
    file_.Start([this] { return Encode(); });
  }

  void Store(std::string key, const void* value, std::size_t size) {
    const auto* source = static_cast<const std::uint8_t*>(value);
    auto data = std::make_shared<Bytes>(source, source + size);
    {
      std::lock_guard lock(mutex_);
      auto& item = entries_[key];
      if (item.data) used_ -= item.data->size();
      else used_ += key.size() + kRecordSize;
      item = {std::move(data), ++access_};
      used_ += size;
      while (used_ > graphics::kCacheLimit || entries_.size() > kMaxEntries) {
        auto oldest = std::min_element(entries_.begin(), entries_.end(), [](const auto& lhs, const auto& rhs) {
          return lhs.second.last_use < rhs.second.last_use;
        });
        used_ -= kRecordSize + oldest->first.size() + oldest->second.data->size();
        entries_.erase(oldest);
      }
    }
    file_.Changed();
  }

  Size Read(const std::string& key, void* value, Size capacity) {
    std::shared_ptr<const Bytes> bytes;
    {
      std::lock_guard lock(mutex_);
      const auto item = entries_.find(key);
      if (item == entries_.end()) return 0;
      item->second.last_use = ++access_;
      bytes = item->second.data;
    }
    const auto size = static_cast<Size>(bytes->size());
    if (value && capacity >= size) std::memcpy(value, bytes->data(), bytes->size());
    return size;
  }

 private:
  bool Decode(const Bytes& bytes) {
    while (used_ < bytes.size()) {
      if (entries_.size() >= kMaxEntries || bytes.size() - used_ < kRecordSize) return false;
      std::uint32_t lengths[2];
      std::memcpy(lengths, bytes.data() + used_, sizeof(lengths));
      used_ += kRecordSize;
      const auto [key, size] = lengths;
      if (key <= 1 || key > kMaxKey + 1 || !size || size > kMaxValue || key + size > bytes.size() - used_) return false;
      const auto* data = bytes.data() + used_;
      std::string name(reinterpret_cast<const char*>(data), key);
      Entry entry{std::make_shared<Bytes>(data + key, data + key + size), ++access_};
      if (!entries_.emplace(std::move(name), std::move(entry)).second) return false;
      used_ += key + size;
    }
    return true;
  }

  Bytes Encode() {
    std::vector<std::pair<std::string, Entry>> snapshot;
    std::size_t size;
    {
      std::lock_guard lock(mutex_);
      snapshot.assign(entries_.begin(), entries_.end());
      size = used_;
    }
    std::sort(snapshot.begin(), snapshot.end(), [](const auto& lhs, const auto& rhs) {
      return lhs.second.last_use < rhs.second.last_use;
    });
    Bytes bytes(size);
    auto* out = bytes.data();
    for (const auto& [key, item] : snapshot) {
      const std::uint32_t lengths[]{static_cast<std::uint32_t>(key.size()), static_cast<std::uint32_t>(item.data->size())};
      std::memcpy(out, lengths, sizeof(lengths));
      out += sizeof(lengths);
      std::memcpy(out, key.data(), key.size());
      out += key.size();
      std::memcpy(out, item.data->data(), item.data->size());
      out += item.data->size();
    }
    return bytes;
  }

  std::mutex mutex_;
  std::map<std::string, Entry> entries_;
  std::size_t used_ = 0;
  std::uint64_t access_ = 0;
  graphics::CacheFile file_;
};

struct Registry {
  std::mutex mutex;
  std::filesystem::path directory;
  void* display = nullptr;
  bool blob_cache = false;
  std::shared_ptr<BlobCache> cache;
};

Registry& State() {
  static auto* state = new Registry;
  return *state;
}

std::shared_ptr<BlobCache> Current() {
  auto& state = State();
  std::lock_guard lock(state.mutex);
  return state.cache;
}

template <char Kind>
void Store(const void* key, Size key_size, const void* value, Size size) try {
  if (!key || !value || key_size <= 0 || key_size > kMaxKey || size <= 0 || size > kMaxValue) return;
  if (auto cache = Current()) {
    cache->Store(Kind + std::string(static_cast<const char*>(key), key_size), value, static_cast<std::size_t>(size));
  }
} catch (...) {
}

template <char Kind>
Size Read(const void* key, Size key_size, void* value, Size capacity) try {
  if (!key || key_size <= 0 || key_size > kMaxKey || capacity < 0) return 0;
  if (auto cache = Current()) {
    return cache->Read(Kind + std::string(static_cast<const char*>(key), key_size), value, capacity);
  }
  return 0;
} catch (...) {
  return 0;
}

}

void ConfigureEglCache(const std::filesystem::path& directory) {
  auto& state = State();
  std::lock_guard lock(state.mutex);
  state.directory = directory;
}

void InstallEglCache(void* display, const char* backend, const char* egl_version, void* set_blob_funcs) try {
  if (!display) return;
  auto& state = State();
  {
    std::lock_guard lock(state.mutex);
    if (state.directory.empty() || state.display) return;
    auto cache = std::make_shared<BlobCache>();
    cache->Open(state.directory, backend, egl_version);
    state.display = display;
    state.blob_cache = set_blob_funcs != nullptr;
    state.cache = std::move(cache);
  }
  if (set_blob_funcs) reinterpret_cast<SetCallbacks>(set_blob_funcs)(display, &Store<'E'>, &Read<'E'>);
} catch (...) {
}

void ReleaseEglCache(void* display) {
  auto& state = State();
  std::shared_ptr<BlobCache> previous;
  {
    std::lock_guard lock(state.mutex);
    if (display != state.display) return;
    state.display = nullptr;
    previous = std::move(state.cache);
  }
}

bool ProgramCacheAvailable() {
  auto& state = State();
  std::lock_guard lock(state.mutex);
  return state.cache && !state.blob_cache;
}

void StoreProgram(const void* key, int key_size, const void* value, int size) {
  Store<'P'>(key, key_size, value, size);
}

int ReadProgram(const void* key, int key_size, void* value, int capacity) {
  return static_cast<int>(Read<'P'>(key, key_size, value, capacity));
}

}
