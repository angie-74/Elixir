#include "window/game_overlay_ping.h"

#include <winsock2.h>
#include <windows.h>
#include <iphlpapi.h>
#include <icmpapi.h>

#include <system_error>
#include <utility>

namespace elixir {
namespace {

using Clock = std::chrono::steady_clock;
constexpr auto kInterval = std::chrono::seconds(2);
constexpr auto kExpiry = std::chrono::seconds(4);
constexpr DWORD kTimeoutMs = 1000;

double InternetPing() {
  const HANDLE handle = IcmpCreateFile();
  if (handle == INVALID_HANDLE_VALUE) return -1;

  IN_ADDR target{};
  target.S_un.S_un_b = {1, 1, 1, 1};
  unsigned char payload[16]{};
  struct {
    ICMP_ECHO_REPLY echo;
    unsigned char data[sizeof(payload) + 8];
  } reply{};
  const DWORD count = IcmpSendEcho(handle, target.S_un.S_addr, payload, sizeof(payload), nullptr,
                                   &reply, sizeof(reply), kTimeoutMs);
  IcmpCloseHandle(handle);
  if (!count || reply.echo.Status != IP_SUCCESS || reply.echo.Address != target.S_un.S_addr) return -1;
  return static_cast<double>(reply.echo.RoundTripTime);
}

}

GameOverlayPing::GameOverlayPing(std::function<double()> measure)
    : measure_(measure ? std::move(measure) : InternetPing) {}

GameOverlayPing::~GameOverlayPing() {
  {
    std::lock_guard<std::mutex> lock(mutex_);
    stopping_ = true;
  }
  changed_.notify_one();
  if (worker_.joinable()) worker_.join();
}

void GameOverlayPing::SetOpen(bool open) {
  std::lock_guard<std::mutex> lock(mutex_);
  if (open_ == open) return;
  milliseconds_ = -1;
  ++generation_;
  open_ = open;
  if (open && !worker_.joinable()) {
    try {
      worker_ = std::thread(&GameOverlayPing::Poll, this);
    } catch (const std::system_error&) {
      return;
    }
  }
  changed_.notify_one();
}

double GameOverlayPing::Milliseconds() const {
  std::lock_guard<std::mutex> lock(mutex_);
  if (!open_ || Clock::now() - sampled_ > kExpiry) return -1;
  return milliseconds_;
}

void GameOverlayPing::Poll() {
  std::unique_lock<std::mutex> lock(mutex_);
  while (!stopping_) {
    changed_.wait(lock, [this] { return stopping_ || open_; });
    if (stopping_) break;
    const auto generation = generation_;
    const auto next = Clock::now() + kInterval;
    lock.unlock();
    const double value = measure_();
    lock.lock();
    if (generation != generation_ || stopping_) continue;
    sampled_ = Clock::now();
    milliseconds_ = value;
    changed_.wait_until(lock, next, [this, generation] { return stopping_ || generation != generation_; });
  }
}

}
