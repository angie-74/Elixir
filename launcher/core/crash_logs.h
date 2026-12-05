// Copyright 2026 Elixir Project Authors
// Licensed under the Apache License, Version 2.0
#ifndef ELIXIR_LAUNCHER_CORE_CRASH_LOGS_H_
#define ELIXIR_LAUNCHER_CORE_CRASH_LOGS_H_

#include <windows.h>

#include <cstdint>
#include <string>
#include <vector>

namespace elixir::launcher {

struct CrashLogEntry {
  std::wstring path;
  std::wstring name;
  std::uint64_t size = 0;
  FILETIME modified{};
  bool is_dump = false;
};

std::vector<CrashLogEntry> ListCrashLogs(const std::wstring& directory);

bool ReadCrashLogText(const std::wstring& path, std::wstring* text, std::wstring* error,
                      std::uint64_t max_bytes = 4u << 20);

std::vector<std::wstring> CrashLogGroup(const std::wstring& path);

bool RecycleFiles(const std::vector<std::wstring>& paths, std::wstring* error);

struct WindowsFaultRecord {
  bool found = false;
  std::string module;
  std::string module_version;
  std::string exception_code;
  std::string offset;
};

bool ParseWindowsFaultRecord(const std::wstring& event_xml, DWORD process_id, WindowsFaultRecord* record);
std::vector<std::wstring> RecentWindowsFaultRecords(const FILETIME& not_before, int most);
WindowsFaultRecord FindWindowsFaultRecord(DWORD process_id, const FILETIME& not_before, unsigned wait_ms);
std::string DescribeWindowsFaultRecord(const WindowsFaultRecord& record);

struct RuntimeEnding {
  enum class Kind { kExitCode, kStoppedWhileStarting, kStillStarting };
  Kind kind = Kind::kExitCode;
  DWORD exit_code = 0;
  unsigned seconds = 0;
  bool window_shown = false;
  WindowsFaultRecord fault;
};

inline constexpr unsigned kStoppedWhileStartingSeconds = 10;

bool RuntimeEndingIsWorthNoting(DWORD exit_code, bool stopped_by_launcher, bool restarting, bool window_shown,
                                unsigned seconds, RuntimeEnding* ending);

std::string RuntimeExitCodeName(DWORD exit_code);
std::string DescribeRuntimeEnding(const RuntimeEnding& ending);

struct SessionLogTail {
  std::wstring path;
  std::wstring name;
  std::string text;
  bool found = false;
};

SessionLogTail NewestSessionLogTail(const std::wstring& sessions_directory, const FILETIME& not_before,
                                    std::size_t lines);

std::string RuntimeEndReportText(const RuntimeEnding& ending, const SessionLogTail& tail);

bool WriteRuntimeEndReport(const std::wstring& crashes_directory, const std::wstring& sessions_directory,
                           const FILETIME& started, const RuntimeEnding& ending, std::wstring* path);

bool AppendRuntimeEndingToSessionLog(const std::wstring& sessions_directory, const FILETIME& started,
                                     const RuntimeEnding& ending);

}

#endif
