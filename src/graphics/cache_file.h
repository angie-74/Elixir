#pragma once

#include <windows.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <functional>
#include <mutex>
#include <string>
#include <thread>
#include <utility>
#include <vector>

namespace elixir::graphics {

using CacheBytes = std::vector<std::uint8_t>;
inline constexpr std::size_t kCacheLimit = 16 * 1024 * 1024;

inline std::uint64_t CacheHash(const void* data, std::size_t size) {
  auto* bytes = static_cast<const std::uint8_t*>(data);
  std::uint64_t value = 14695981039346656037ull;
  for (std::size_t i = 0; i < size; ++i) value = (value ^ bytes[i]) * 1099511628211ull;
  return value;
}

class CacheFile {
 public:
  ~CacheFile() { Close(); }

  CacheBytes Load(std::filesystem::path path, std::uint64_t version) {
    path_ = std::move(path);
    version_ = version;
    previous_ = {};
    std::ifstream input(path_, std::ios::binary | std::ios::ate);
    if (!input) return {};
    const auto size = input.tellg();
    if (size < 0 || size > static_cast<std::streamoff>(sizeof(Header) + kCacheLimit)) return {};
    input.seekg(0);
    Header header{};
    if (!input.read(reinterpret_cast<char*>(&header), sizeof(header)) || header.signature != kSignature ||
        header.version != version_ || header.length > kCacheLimit || !header.length ||
        header.length + sizeof(header) != static_cast<std::uint64_t>(size)) return {};
    CacheBytes bytes(static_cast<std::size_t>(header.length));
    if (!input.read(reinterpret_cast<char*>(bytes.data()), bytes.size()) ||
        CacheHash(bytes.data(), bytes.size()) != header.checksum) return {};
    previous_ = header;
    return bytes;
  }

  void Start(std::function<CacheBytes()> snapshot) {
    worker_ = std::thread([this, snapshot = std::move(snapshot)] {
      std::unique_lock lock(mutex_);
      auto next = Clock::time_point{};
      while (!stop_ || dirty_) {
        wake_.wait(lock, [this] { return stop_ || dirty_; });
        if (!dirty_) return;
        const auto idle = last_ + std::chrono::seconds(2);
        const auto due = std::max(next, std::min(idle, first_ + std::chrono::seconds(30)));
        if (!stop_ && Clock::now() < due) {
          wake_.wait_until(lock, due);
          continue;
        }
        dirty_ = false;
        lock.unlock();
        try {
          Store(snapshot());
        } catch (...) {
        }
        next = Clock::now() + std::chrono::seconds(30);
        lock.lock();
      }
    });
  }

  void Changed() {
    std::lock_guard lock(mutex_);
    if (stop_) return;
    last_ = Clock::now();
    if (!dirty_) {
      first_ = last_;
      dirty_ = true;
      wake_.notify_one();
    }
  }

  void Close() {
    if (!worker_.joinable()) return;
    {
      std::lock_guard lock(mutex_);
      stop_ = true;
    }
    wake_.notify_one();
    worker_.join();
  }

 private:
  struct Header {
    std::uint64_t signature;
    std::uint64_t version;
    std::uint64_t length;
    std::uint64_t checksum;
  };
  static constexpr std::uint64_t kSignature = 0x0134364347584c45ull;
  using Clock = std::chrono::steady_clock;

  void Store(const CacheBytes& bytes) {
    if (bytes.empty() || bytes.size() > kCacheLimit) return;
    static std::atomic<unsigned> sequence{};
    const Header header{kSignature, version_, bytes.size(), CacheHash(bytes.data(), bytes.size())};
    std::error_code error;
    if (previous_.length == header.length && previous_.checksum == header.checksum) {
      const auto size = std::filesystem::file_size(path_, error);
      if (!error && size > sizeof(Header) && size <= kCacheLimit + sizeof(Header)) {
        std::ifstream input(path_, std::ios::binary);
        Header current{};
        if (input.read(reinterpret_cast<char*>(&current), sizeof(current)) && current.signature == kSignature &&
            current.length == size - sizeof(Header)) return;
      }
    }
    std::filesystem::create_directories(path_.parent_path(), error);
    if (error) return;
    const auto tmp = path_.wstring() + L"." + std::to_wstring(GetCurrentProcessId()) + L"." +
                     std::to_wstring(sequence.fetch_add(1)) + L".tmp";
    HANDLE file = CreateFileW(tmp.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_NEW, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (file == INVALID_HANDLE_VALUE) return;
    DWORD written = 0;
    const bool complete = WriteFile(file, &header, sizeof(header), &written, nullptr) && written == sizeof(header) &&
        WriteFile(file, bytes.data(), static_cast<DWORD>(bytes.size()), &written, nullptr) && written == bytes.size();
    CloseHandle(file);
    if (complete && MoveFileExW(tmp.c_str(), path_.c_str(), MOVEFILE_REPLACE_EXISTING)) previous_ = header;
    else DeleteFileW(tmp.c_str());
  }

  std::filesystem::path path_;
  std::uint64_t version_ = 0;
  Header previous_{};
  std::mutex mutex_;
  std::condition_variable wake_;
  std::thread worker_;
  Clock::time_point first_{}, last_{};
  bool dirty_ = false;
  bool stop_ = false;
};

}
