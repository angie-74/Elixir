#pragma once

#include <windows.h>
#include <atomic>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <filesystem>
#include <new>
#include <string>

namespace elixir::trace {
namespace detail {
using Clock = std::chrono::steady_clock;

struct Event {
  std::atomic<bool> ready{};
  DWORD thread;
  std::uint64_t start;
  std::uint64_t duration;
  std::uint64_t cycles;
  std::uint64_t value;
  char name[96];
};

struct Session {
  static constexpr unsigned capacity = 65536;
  Clock::time_point origin;
  std::atomic<unsigned> count{};
  std::filesystem::path file;
  Event events[capacity];
};

inline std::atomic<Session*> active{};

inline std::uint64_t Micros(Clock::time_point origin) {
  return std::chrono::duration_cast<std::chrono::microseconds>(Clock::now() - origin).count();
}

inline std::uint64_t Cycles() {
  ULONG64 cycles = 0;
  QueryThreadCycleTime(GetCurrentThread(), &cycles);
  return cycles;
}

inline void Record(Session* session, const char* name, std::uint64_t at, std::uint64_t elapsed, std::uint64_t cycles, std::uint64_t value = 0) {
  const auto slot = session->count.fetch_add(1, std::memory_order_relaxed);
  if (slot >= Session::capacity) return;
  auto& entry = session->events[slot];
  entry.thread = GetCurrentThreadId();
  entry.start = at;
  entry.duration = elapsed;
  entry.cycles = cycles;
  entry.value = value;
  unsigned n = 0;
  for (; n + 1 < sizeof(entry.name) && name[n]; ++n) {
    const char c = name[n];
    entry.name[n] = c == ',' || c == '\r' || c == '\n' ? '_' : c;
  }
  entry.name[n] = 0;
  entry.ready.store(true, std::memory_order_release);
}
}

inline bool Enabled() { return detail::active.load(std::memory_order_relaxed) != nullptr; }

inline void Mark(const char* name) {
  if (auto* s = detail::active.load(std::memory_order_acquire))
    detail::Record(s, name, detail::Micros(s->origin), 0, 0);
}

inline void Counter(const char* name, std::uint64_t value) {
  if (auto* s = detail::active.load(std::memory_order_acquire))
    detail::Record(s, name, detail::Micros(s->origin), 0, 0, value);
}

inline void ProcessSample() {
  if (!Enabled()) return;
  FILETIME created{}, ended{}, kernel{}, user{};
  IO_COUNTERS io{};
  const auto micros = [](FILETIME t) { return ((std::uint64_t(t.dwHighDateTime) << 32) | t.dwLowDateTime) / 10; };
  if (GetProcessTimes(GetCurrentProcess(), &created, &ended, &kernel, &user)) {
    Counter("process.user_us", micros(user));
    Counter("process.kernel_us", micros(kernel));
  }
  if (GetProcessIoCounters(GetCurrentProcess(), &io)) {
    Counter("process.read_bytes", io.ReadTransferCount);
    Counter("process.write_bytes", io.WriteTransferCount);
  }
}

inline void Start(const std::filesystem::path& root, detail::Clock::time_point origin) {
  wchar_t setting[2]{};
  if (GetEnvironmentVariableW(L"ELIXIR_STARTUP_TRACE", setting, 2) != 1 || setting[0] != L'1') return;
  auto* session = new (std::nothrow) detail::Session;
  if (!session) return;
  session->origin = origin;
  session->file = root / ("startup-" + std::to_string(GetCurrentProcessId()) + ".csv");
  detail::active.store(session, std::memory_order_release);
  Mark("runtime.settings_ready");
  ProcessSample();
}

class Scope {
 public:
  explicit Scope(const char* name, std::uint64_t threshold_us = 0)
      : session_(detail::active.load(std::memory_order_acquire)), name_(name), threshold_(threshold_us) {
    if (session_) {
      start_ = detail::Micros(session_->origin);
      if (!threshold_) cycles_ = detail::Cycles();
    }
  }
  Scope(const Scope&) = delete;
  Scope& operator=(const Scope&) = delete;
  ~Scope() { End(); }
  void End() {
    if (!session_) return;
    const auto duration = detail::Micros(session_->origin) - start_;
    if (duration >= threshold_)
      detail::Record(session_, name_, start_, duration, threshold_ ? 0 : detail::Cycles() - cycles_);
    session_ = nullptr;
  }
 private:
  detail::Session* session_;
  const char* name_;
  std::uint64_t threshold_;
  std::uint64_t start_ = 0;
  std::uint64_t cycles_ = 0;
};

inline void Finish(const char* reason) {
  ProcessSample();
  auto* s = detail::active.exchange(nullptr, std::memory_order_acq_rel);
  if (!s) return;
  detail::Record(s, reason, detail::Micros(s->origin), 0, 0);
  FILE* file = nullptr;
  if (_wfopen_s(&file, s->file.c_str(), L"wb") || !file) return;
  std::fputs("start_us,duration_us,thread,cycles,value,event\n", file);
  const auto count = s->count.load(std::memory_order_relaxed);
  for (unsigned i = 0; i < count && i < detail::Session::capacity; ++i) {
    const auto& e = s->events[i];
    if (e.ready.load(std::memory_order_acquire))
      std::fprintf(file, "%llu,%llu,%lu,%llu,%llu,%s\n", e.start, e.duration, e.thread, e.cycles, e.value, e.name);
  }
  if (count > detail::Session::capacity)
    std::fprintf(file, "%llu,0,0,0,0,trace.overflow\n", detail::Micros(s->origin));
  std::fclose(file);
}
}
