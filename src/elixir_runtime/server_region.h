#pragma once

#include <condition_variable>
#include <cstdint>
#include <functional>
#include <mutex>
#include <string>
#include <thread>
#include <utility>

namespace elixir::runtime {

class ServerRegion final {
 public:
  using Fetch = std::function<std::string(std::int64_t, const std::string&)>;
  explicit ServerRegion(Fetch fetch = {});
  ~ServerRegion();
  void Joined(std::int64_t place, const std::string& job);
  void Clear();
  std::wstring Current() const;

 private:
  using Server = std::pair<std::int64_t, std::string>;
  void Run();
  const Fetch fetch_;
  mutable std::mutex mutex_;
  std::condition_variable changed_;
  std::thread worker_;
  Server target_;
  std::wstring current_;
  bool pending_ = false;
  bool stopping_ = false;
};

}
