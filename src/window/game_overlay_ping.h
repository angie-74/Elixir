#pragma once

#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <functional>
#include <mutex>
#include <thread>

namespace elixir {

class GameOverlayPing {
 public:
  explicit GameOverlayPing(std::function<double()> measure = {});
  ~GameOverlayPing();
  GameOverlayPing(const GameOverlayPing&) = delete;
  GameOverlayPing& operator=(const GameOverlayPing&) = delete;

  void SetOpen(bool open);
  double Milliseconds() const;

 private:
  void Poll();

  std::function<double()> measure_;
  mutable std::mutex mutex_;
  std::condition_variable changed_;
  std::thread worker_;
  std::chrono::steady_clock::time_point sampled_{};
  std::uint64_t generation_ = 0;
  double milliseconds_ = -1;
  bool open_ = false;
  bool stopping_ = false;
};

}
