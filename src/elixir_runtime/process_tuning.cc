// Copyright 2026 Elixir Project Authors
// Licensed under the Apache License, Version 2.0
#include "elixir_runtime/process_tuning.h"

#include <windows.h>
#include <avrt.h>
#include <timeapi.h>

#include <atomic>
#include <mutex>
#include <utility>

namespace elixir::runtime {
namespace {

std::atomic<int> g_timer_requests{0};
std::atomic<bool> g_mmcss_enabled{true};
std::atomic<bool> g_window_in_front{false};
std::atomic<std::uint64_t> g_games_joins{0};
std::mutex g_games_note_mutex;
std::string g_games_note;
bool g_games_joined_said = false;
bool g_games_refused_said = false;

constexpr ULONG kIgnoreTimerResolution = 0x4;
constexpr unsigned long kOneMillisecond = 10000;

using SetTimerResolutionFn = LONG(NTAPI*)(ULONG, BOOLEAN, PULONG);
using QueryTimerResolutionFn = LONG(NTAPI*)(PULONG, PULONG, PULONG);

template <typename Function>
Function NtdllFunction(const char* name) {
  const HMODULE ntdll = GetModuleHandleW(L"ntdll.dll");
  if (ntdll == nullptr) return nullptr;
  return reinterpret_cast<Function>(reinterpret_cast<void*>(GetProcAddress(ntdll, name)));
}

std::string WindowsError(DWORD code) { return "Windows error " + std::to_string(code); }

}

TuningOutcome ApplyPriorityClass(PriorityRequest request) {
  TuningOutcome outcome;
  DWORD priority = 0;
  const char* name = nullptr;
  switch (request) {
    case PriorityRequest::kUnchanged:
      outcome.detail = "priority class left as started (" + CurrentPriorityClassName() + ")";
      return outcome;
    case PriorityRequest::kNormal:
      priority = NORMAL_PRIORITY_CLASS;
      name = "normal";
      break;
    case PriorityRequest::kAboveNormal:
      priority = ABOVE_NORMAL_PRIORITY_CLASS;
      name = "above-normal";
      break;
    case PriorityRequest::kHigh:
      priority = HIGH_PRIORITY_CLASS;
      name = "high";
      break;
  }
  if (!SetPriorityClass(GetCurrentProcess(), priority)) {
    outcome.detail = std::string("SetPriorityClass(") + name + ") failed: " + WindowsError(GetLastError());
    return outcome;
  }
  outcome.applied = GetPriorityClass(GetCurrentProcess()) == priority;
  outcome.detail = std::string("priority class ") + name + (outcome.applied ? "" : " not confirmed");
  return outcome;
}

std::string CurrentPriorityClassName() {
  switch (GetPriorityClass(GetCurrentProcess())) {
    case IDLE_PRIORITY_CLASS: return "idle";
    case BELOW_NORMAL_PRIORITY_CLASS: return "below-normal";
    case NORMAL_PRIORITY_CLASS: return "normal";
    case ABOVE_NORMAL_PRIORITY_CLASS: return "above-normal";
    case HIGH_PRIORITY_CLASS: return "high";
    case REALTIME_PRIORITY_CLASS: return "realtime";
    default: return "unknown";
  }
}

TuningOutcome SetPowerThrottlingOptOut(bool opt_out) {
  TuningOutcome outcome;
  PROCESS_POWER_THROTTLING_STATE state{};
  state.Version = PROCESS_POWER_THROTTLING_CURRENT_VERSION;
  if (opt_out) {
    state.ControlMask = PROCESS_POWER_THROTTLING_EXECUTION_SPEED | kIgnoreTimerResolution;
    state.StateMask = 0;
    if (SetProcessInformation(GetCurrentProcess(), ProcessPowerThrottling, &state, sizeof(state))) {
      outcome.applied = true;
      outcome.detail = "opted out of power throttling (execution speed and timer resolution)";
      return outcome;
    }
    const DWORD first_error = GetLastError();
    state.ControlMask = PROCESS_POWER_THROTTLING_EXECUTION_SPEED;
    if (SetProcessInformation(GetCurrentProcess(), ProcessPowerThrottling, &state, sizeof(state))) {
      outcome.applied = true;
      outcome.detail = "opted out of power throttling (execution speed; timer-resolution control unavailable)";
      return outcome;
    }
    outcome.detail = "SetProcessInformation(ProcessPowerThrottling) failed: " + WindowsError(first_error);
    return outcome;
  }
  state.ControlMask = 0;
  state.StateMask = 0;
  outcome.applied = SetProcessInformation(GetCurrentProcess(), ProcessPowerThrottling, &state, sizeof(state));
  outcome.detail = outcome.applied ? "power throttling left to Windows"
                                   : "SetProcessInformation(ProcessPowerThrottling) failed: " +
                                         WindowsError(GetLastError());
  return outcome;
}

std::string CurrentPowerThrottlingState() {
  PROCESS_POWER_THROTTLING_STATE state{};
  state.Version = PROCESS_POWER_THROTTLING_CURRENT_VERSION;
  if (!GetProcessInformation(GetCurrentProcess(), ProcessPowerThrottling, &state, sizeof(state))) {
    return "unknown";
  }
  if ((state.ControlMask & PROCESS_POWER_THROTTLING_EXECUTION_SPEED) == 0) return "system";
  return (state.StateMask & PROCESS_POWER_THROTTLING_EXECUTION_SPEED) != 0 ? "on" : "off";
}

TimerResolutionScope::TimerResolutionScope(bool enable) {
  if (!enable || timeBeginPeriod(1) != TIMERR_NOERROR) return;
  active_ = true;
  resolution_ = kOneMillisecond;
  g_timer_requests.fetch_add(1);
  const auto query = NtdllFunction<QueryTimerResolutionFn>("NtQueryTimerResolution");
  const auto set = NtdllFunction<SetTimerResolutionFn>("NtSetTimerResolution");
  ULONG coarsest = 0, finest = 0, current = 0;
  if (query == nullptr || set == nullptr || query(&coarsest, &finest, &current) < 0) return;
  if (finest == 0 || finest >= kOneMillisecond) return;
  ULONG actual = 0;
  if (set(finest, TRUE, &actual) < 0) return;
  finest_ = finest;
  resolution_ = finest;
}

TimerResolutionScope::~TimerResolutionScope() { Release(); }

void TimerResolutionScope::Release() {
  if (!active_) return;
  if (finest_ != 0) {
    if (const auto set = NtdllFunction<SetTimerResolutionFn>("NtSetTimerResolution")) {
      ULONG actual = 0;
      set(finest_, FALSE, &actual);
    }
    finest_ = 0;
  }
  timeEndPeriod(1);
  active_ = false;
  resolution_ = 0;
  g_timer_requests.fetch_sub(1);
}

int ActiveTimerResolutionRequests() { return g_timer_requests.load(); }

std::string TimerResolutionText(unsigned long resolution_100ns) {
  std::string text = std::to_string(resolution_100ns / kOneMillisecond);
  const unsigned long fraction = resolution_100ns % kOneMillisecond;
  if (fraction != 0) {
    std::string digits = std::to_string(fraction);
    digits.insert(0, 4 - digits.size(), '0');
    while (digits.back() == '0') digits.pop_back();
    text += "." + digits;
  }
  return text + " ms";
}

const wchar_t* MmcssTaskName(MmcssTask task) { return task == MmcssTask::kGames ? L"Games" : L"Pro Audio"; }

void SetMmcssEnabled(bool enabled) { g_mmcss_enabled.store(enabled); }
bool MmcssEnabled() { return g_mmcss_enabled.load(); }

MmcssThreadRegistration::MmcssThreadRegistration(MmcssThreadRegistration&& other) noexcept {
  *this = std::move(other);
}

MmcssThreadRegistration& MmcssThreadRegistration::operator=(MmcssThreadRegistration&& other) noexcept {
  if (this != &other) {
    Revert();
    handle_ = other.handle_;
    task_index_ = other.task_index_;
    thread_id_ = other.thread_id_;
    detail_ = std::move(other.detail_);
    other.handle_ = nullptr;
    other.task_index_ = 0;
  }
  return *this;
}

MmcssThreadRegistration::~MmcssThreadRegistration() { Revert(); }

void MmcssThreadRegistration::Revert() {
  if (handle_ == nullptr) return;
  if (thread_id_ == GetCurrentThreadId()) AvRevertMmThreadCharacteristics(static_cast<HANDLE>(handle_));
  handle_ = nullptr;
  task_index_ = 0;
}

MmcssThreadRegistration RegisterCurrentThreadWithMmcss(MmcssTask task) {
  MmcssThreadRegistration registration;
  if (!MmcssEnabled()) {
    registration.detail_ = "MMCSS disabled (--mmcss off)";
    return registration;
  }
  DWORD index = 0;
  const HANDLE handle = AvSetMmThreadCharacteristicsW(MmcssTaskName(task), &index);
  if (handle == nullptr) {
    registration.detail_ = "AvSetMmThreadCharacteristicsW failed: " + WindowsError(GetLastError());
    return registration;
  }
  registration.handle_ = handle;
  registration.task_index_ = index;
  registration.thread_id_ = GetCurrentThreadId();
  registration.detail_ = task == MmcssTask::kGames ? "MMCSS Games" : "MMCSS Pro Audio";
  return registration;
}

void SetWindowInFront(bool in_front) { g_window_in_front.store(in_front, std::memory_order_relaxed); }
bool WindowInFront() { return g_window_in_front.load(std::memory_order_relaxed); }

void FollowWindowInGamesClass() {
  thread_local HANDLE joined = nullptr;
  thread_local bool refused = false;
  const bool wanted = g_window_in_front.load(std::memory_order_relaxed) && MmcssEnabled();
  if (wanted == (joined != nullptr) || (wanted && refused)) return;
  if (!wanted) {
    AvRevertMmThreadCharacteristics(joined);
    joined = nullptr;
    return;
  }
  DWORD index = 0;
  joined = AvSetMmThreadCharacteristicsW(MmcssTaskName(MmcssTask::kGames), &index);
  const DWORD error = joined == nullptr ? GetLastError() : 0;
  if (joined != nullptr) {
    g_games_joins.fetch_add(1, std::memory_order_relaxed);
  } else {
    refused = true;
  }
  std::lock_guard<std::mutex> lock(g_games_note_mutex);
  bool& said = joined != nullptr ? g_games_joined_said : g_games_refused_said;
  if (said) return;
  said = true;
  g_games_note = joined != nullptr
                     ? "render thread: in Windows' scheduling class for games while this window is in front; the rest "
                       "of this program and other programs keep their priority"
                     : "render thread: Windows did not take it into its scheduling class for games (" +
                           WindowsError(error) + "); it runs as before";
}

std::uint64_t GamesClassJoins() { return g_games_joins.load(std::memory_order_relaxed); }

std::string TakeGamesClassNote() {
  std::lock_guard<std::mutex> lock(g_games_note_mutex);
  std::string note;
  note.swap(g_games_note);
  return note;
}

std::string DescribeMmcssUse() {
  return MmcssEnabled() ? "Windows' multimedia scheduling: the sound thread always, the render thread while this "
                          "window is in front"
                        : "Windows' multimedia scheduling: off (--mmcss off)";
}

TuningOutcome EnsureThreadStackGuarantee(unsigned long bytes, unsigned long* effective) {
  TuningOutcome outcome;
  ULONG size = bytes;
  if (!SetThreadStackGuarantee(&size)) {
    outcome.detail = "SetThreadStackGuarantee failed: " + WindowsError(GetLastError());
    return outcome;
  }
  ULONG current = 0;
  SetThreadStackGuarantee(&current);
  if (effective != nullptr) *effective = current;
  outcome.applied = current >= bytes;
  outcome.detail = "stack guarantee " + std::to_string(current) + " bytes";
  return outcome;
}

TuningOutcome ApplyMemoryLimit(int megabytes) {
  TuningOutcome outcome;
  const HANDLE process = GetCurrentProcess();
  SIZE_T least = 0, most = 0;
  DWORD flags = 0;
  if (!GetProcessWorkingSetSizeEx(process, &least, &most, &flags)) {
    outcome.detail = "memory limit: GetProcessWorkingSetSizeEx failed: " + WindowsError(GetLastError());
    return outcome;
  }
  if (megabytes <= 0) {
    if ((flags & QUOTA_LIMITS_HARDWS_MAX_ENABLE) == 0) {
      outcome.detail = "memory limit: none";
      return outcome;
    }
    const DWORD free_again = QUOTA_LIMITS_HARDWS_MAX_DISABLE |
                             ((flags & QUOTA_LIMITS_HARDWS_MIN_ENABLE) != 0 ? QUOTA_LIMITS_HARDWS_MIN_ENABLE
                                                                           : QUOTA_LIMITS_HARDWS_MIN_DISABLE);
    if (!SetProcessWorkingSetSizeEx(process, least, most, free_again)) {
      outcome.detail = "memory limit: could not be taken off: " + WindowsError(GetLastError());
      return outcome;
    }
    outcome.applied = true;
    outcome.detail = "memory limit: taken off";
    return outcome;
  }
  const int bounded = megabytes < kMemoryLimitLeastMb ? kMemoryLimitLeastMb
                                                      : (megabytes > kMemoryLimitMostMb ? kMemoryLimitMostMb : megabytes);
  const SIZE_T limit = static_cast<SIZE_T>(bounded) * 1024 * 1024;
  const SIZE_T floor = least < limit / 2 ? least : limit / 2;
  if (!SetProcessWorkingSetSizeEx(process, floor, limit, QUOTA_LIMITS_HARDWS_MIN_DISABLE | QUOTA_LIMITS_HARDWS_MAX_ENABLE)) {
    outcome.detail = "memory limit: Windows did not take " + std::to_string(bounded) + " MB: " +
                     WindowsError(GetLastError());
    return outcome;
  }
  outcome.applied = CurrentMemoryLimitBytes() == limit;
  outcome.detail = "memory limit: Windows keeps this window's RAM under " + std::to_string(bounded) +
                   " MB and moves the rest to disk" + (outcome.applied ? "" : " (not confirmed)");
  return outcome;
}

std::uint64_t CurrentMemoryLimitBytes() {
  SIZE_T least = 0, most = 0;
  DWORD flags = 0;
  if (!GetProcessWorkingSetSizeEx(GetCurrentProcess(), &least, &most, &flags)) return 0;
  return (flags & QUOTA_LIMITS_HARDWS_MAX_ENABLE) != 0 ? static_cast<std::uint64_t>(most) : 0;
}

}
