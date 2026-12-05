// Copyright 2026 Elixir Project Authors
// Licensed under the Apache License, Version 2.0

#include "core/crash_logs.h"

#include <shellapi.h>
#include <shobjidl.h>
#include <winevt.h>
#include <wrl/client.h>

#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <cwchar>
#include <cwctype>
#include <string_view>
#include <unordered_map>

#include "core/util.h"
#include "core/i18n.h"

#ifndef ELIXIR_VERSION
#define ELIXIR_VERSION "0.0.0"
#endif

namespace elixir::launcher {

std::vector<CrashLogEntry> ListCrashLogs(const std::wstring& directory) {
  std::vector<CrashLogEntry> entries;
  for (const wchar_t* pattern : {L"*.txt", L"*.dmp"}) {
    WIN32_FIND_DATAW data{};
    HANDLE find = FindFirstFileW(JoinPath(directory, pattern).c_str(), &data);
    if (find == INVALID_HANDLE_VALUE) continue;
    do {
      if (data.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) continue;
      CrashLogEntry entry;
      entry.name = data.cFileName;
      const std::wstring extension = ExtensionOf(entry.name);
      if (extension != L".txt" && extension != L".dmp") continue;
      entry.path = JoinPath(directory, entry.name);
      entry.size = (static_cast<std::uint64_t>(data.nFileSizeHigh) << 32) | data.nFileSizeLow;
      entry.modified = data.ftLastWriteTime;
      entry.is_dump = extension == L".dmp";
      entries.push_back(std::move(entry));
    } while (FindNextFileW(find, &data));
    FindClose(find);
  }
  const auto stem_of = [](const CrashLogEntry& entry) {
    std::wstring stem = entry.name.substr(0, entry.name.size() - 4);
    for (wchar_t& c : stem) c = static_cast<wchar_t>(towlower(c));
    return stem;
  };
  const auto ticks = [](const FILETIME& time) {
    return (static_cast<std::uint64_t>(time.dwHighDateTime) << 32) | time.dwLowDateTime;
  };
  std::unordered_map<std::wstring, std::uint64_t> newest;
  for (const CrashLogEntry& entry : entries) {
    std::uint64_t& time = newest[stem_of(entry)];
    time = std::max(time, ticks(entry.modified));
  }
  std::sort(entries.begin(), entries.end(), [&](const CrashLogEntry& a, const CrashLogEntry& b) {
    const std::wstring stem_a = stem_of(a);
    const std::wstring stem_b = stem_of(b);
    const std::uint64_t time_a = newest[stem_a];
    const std::uint64_t time_b = newest[stem_b];
    if (time_a != time_b) return time_a > time_b;
    if (stem_a != stem_b) return stem_a > stem_b;
    return !a.is_dump && b.is_dump;
  });
  return entries;
}

bool ReadCrashLogText(const std::wstring& path, std::wstring* text, std::wstring* error, std::uint64_t max_bytes) {
  std::string bytes;
  const auto report = [error](DWORD code) {
    if (error == nullptr) return;
    *error = ErrorCause(code);
    if (error->empty()) *error = T(L"Windows couldn’t read the file.");
  };
  HANDLE file = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                            nullptr, OPEN_EXISTING, 0, nullptr);
  if (file == INVALID_HANDLE_VALUE) {
    report(GetLastError());
    return false;
  }
  LARGE_INTEGER size{};
  GetFileSizeEx(file, &size);
  const std::uint64_t total = static_cast<std::uint64_t>(size.QuadPart);
  bytes.resize(static_cast<std::size_t>(total < max_bytes ? total : max_bytes));
  DWORD read = 0;
  const BOOL ok = bytes.empty() || ReadFile(file, bytes.data(), static_cast<DWORD>(bytes.size()), &read, nullptr);
  const DWORD read_error = GetLastError();
  CloseHandle(file);
  if (!ok) {
    report(read_error);
    return false;
  }
  bytes.resize(read);
  std::wstring wide = Utf8ToWide(bytes);
  text->clear();
  text->reserve(wide.size() + wide.size() / 16);
  for (std::size_t i = 0; i < wide.size(); ++i) {
    if (wide[i] == L'\n' && (i == 0 || wide[i - 1] != L'\r')) text->push_back(L'\r');
    if (wide[i] == L'\0') {
      text->push_back(L' ');
      continue;
    }
    text->push_back(wide[i]);
  }
  if (total > max_bytes) {
    *text += L"\r\n\r\n" + TF(L"[Showing the first {0} of {1}. Open the folder to see the whole file.]",
                                FormatByteSize(max_bytes), FormatByteSize(total));
  }
  return true;
}

std::vector<std::wstring> CrashLogGroup(const std::wstring& path) {
  std::vector<std::wstring> group{path};
  const std::wstring extension = ExtensionOf(path);
  const std::wstring stem = path.substr(0, path.size() - extension.size());
  const std::wstring other = stem + (extension == L".txt" ? L".dmp" : L".txt");
  if (PathIsFile(other)) group.push_back(other);
  return group;
}

bool RecycleFiles(const std::vector<std::wstring>& paths, std::wstring* error) {
  if (paths.empty()) return true;
  std::wstring list;
  for (const std::wstring& path : paths) {
    list += path;
    list.push_back(L'\0');
  }
  list.push_back(L'\0');
  SHFILEOPSTRUCTW operation{};
  operation.wFunc = FO_DELETE;
  operation.pFrom = list.c_str();
  operation.fFlags = FOF_ALLOWUNDO | FOF_NOCONFIRMATION | FOF_SILENT | FOF_NOERRORUI | FOF_WANTNUKEWARNING;
  const int result = SHFileOperationW(&operation);
  if (result != 0 || operation.fAnyOperationsAborted) {
    if (error) {
      *error = operation.fAnyOperationsAborted ? L"Cancelled." : T(L"The files couldn’t be moved to the Recycle Bin.");
    }
    return false;
  }
  return true;
}

namespace {

std::uint64_t Ticks(const FILETIME& time) {
  return (static_cast<std::uint64_t>(time.dwHighDateTime) << 32) | time.dwLowDateTime;
}

constexpr std::uint64_t kSessionLogSlack = 3ull * 10'000'000ull;
constexpr std::uint64_t kTailBytes = 64 * 1024;

void ReplaceIgnoringCase(std::string* text, const std::string& needle, const std::string& with) {
  if (needle.size() < 4) return;
  const auto lower = [](char c) { return c >= 'A' && c <= 'Z' ? static_cast<char>(c + 32) : c; };
  std::string folded = *text;
  std::string wanted = needle;
  for (char& c : folded) c = lower(c);
  for (char& c : wanted) c = lower(c);
  std::string out;
  std::size_t from = 0;
  for (;;) {
    const std::size_t at = folded.find(wanted, from);
    if (at == std::string::npos) break;
    out.append(*text, from, at - from);
    out += with;
    from = at + wanted.size();
  }
  if (from == 0) return;
  out.append(*text, from, std::string::npos);
  *text = std::move(out);
}

void HideProfileFolder(std::string* text) {
  wchar_t profile[MAX_PATH];
  const DWORD length = GetEnvironmentVariableW(L"USERPROFILE", profile, MAX_PATH);
  if (length == 0 || length >= MAX_PATH) return;
  std::string folder = WideToUtf8(std::wstring_view(profile, length));
  ReplaceIgnoringCase(text, folder, "%USERPROFILE%");
  std::replace(folder.begin(), folder.end(), '\\', '/');
  ReplaceIgnoringCase(text, folder, "%USERPROFILE%");
}

std::wstring NewestSessionLog(const std::wstring& sessions_directory, const FILETIME& not_before) {
  WIN32_FIND_DATAW data{};
  HANDLE find = FindFirstFileW(JoinPath(sessions_directory, L"*.log").c_str(), &data);
  if (find == INVALID_HANDLE_VALUE) return {};
  const std::uint64_t earliest = Ticks(not_before) > kSessionLogSlack ? Ticks(not_before) - kSessionLogSlack : 0;
  std::wstring newest;
  std::uint64_t newest_time = 0;
  do {
    if (data.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) continue;
    const std::uint64_t created = Ticks(data.ftCreationTime);
    if (created < earliest || created < newest_time) continue;
    newest_time = created;
    newest = data.cFileName;
  } while (FindNextFileW(find, &data));
  FindClose(find);
  return newest;
}

struct EventDatum {
  std::wstring name;
  std::wstring value;
};

std::wstring XmlText(std::wstring_view raw) {
  std::wstring out;
  out.reserve(raw.size());
  for (std::size_t i = 0; i < raw.size(); ++i) {
    if (raw[i] != L'&') {
      out.push_back(raw[i]);
      continue;
    }
    const std::size_t end = raw.find(L';', i);
    wchar_t decoded = 0;
    if (end != std::wstring_view::npos && end - i <= 6) {
      const std::wstring_view entity = raw.substr(i + 1, end - i - 1);
      if (entity == L"amp") decoded = L'&';
      if (entity == L"lt") decoded = L'<';
      if (entity == L"gt") decoded = L'>';
      if (entity == L"apos") decoded = L'\'';
      if (entity == L"quot") decoded = L'"';
    }
    if (decoded == 0) {
      out.push_back(L'&');
      continue;
    }
    out.push_back(decoded);
    i = end;
  }
  return out;
}

std::vector<EventDatum> EventData(const std::wstring& xml) {
  std::vector<EventDatum> data;
  const std::size_t begin = xml.find(L"<EventData");
  const std::size_t end = xml.find(L"</EventData>");
  if (begin == std::wstring::npos || end == std::wstring::npos || end < begin) return data;
  std::size_t at = begin;
  while (data.size() < 32) {
    at = xml.find(L"<Data", at);
    if (at == std::wstring::npos || at >= end) break;
    const std::size_t close = xml.find(L'>', at);
    if (close == std::wstring::npos || close >= end) break;
    EventDatum datum;
    const std::wstring_view tag(xml.data() + at, close - at);
    const std::size_t name_at = tag.find(L"Name=");
    if (name_at != std::wstring_view::npos && name_at + 6 <= tag.size()) {
      const wchar_t quote = tag[name_at + 5];
      const std::size_t name_end = tag.find(quote, name_at + 6);
      if ((quote == L'\'' || quote == L'"') && name_end != std::wstring_view::npos) {
        datum.name = XmlText(tag.substr(name_at + 6, name_end - name_at - 6));
      }
    }
    if (xml[close - 1] == L'/') {
      at = close + 1;
    } else {
      const std::size_t value_end = xml.find(L"</Data>", close);
      if (value_end == std::wstring::npos || value_end > end) break;
      datum.value = XmlText(std::wstring_view(xml.data() + close + 1, value_end - close - 1));
      at = value_end + 7;
    }
    data.push_back(std::move(datum));
  }
  return data;
}

const std::wstring* PickDatum(const std::vector<EventDatum>& data, const wchar_t* name, std::size_t position) {
  bool named = false;
  for (const EventDatum& datum : data) {
    if (datum.name == name) return &datum.value;
    if (!datum.name.empty()) named = true;
  }
  if (!named && position < data.size()) return &data[position].value;
  return nullptr;
}

std::string PlainDatum(const std::wstring* value) {
  if (value == nullptr) return {};
  std::wstring kept = value->substr(0, 96);
  for (wchar_t& c : kept) {
    if (c < 0x20 || c == 0x7f) c = L'?';
  }
  return WideToUtf8(kept);
}

bool ParseHex(const std::wstring& text, std::uint64_t* value) {
  std::size_t at = 0;
  while (at < text.size() && text[at] == L' ') ++at;
  if (at + 1 < text.size() && text[at] == L'0' && (text[at + 1] == L'x' || text[at + 1] == L'X')) at += 2;
  if (at >= text.size()) return false;
  std::uint64_t parsed = 0;
  int digits = 0;
  for (; at < text.size(); ++at, ++digits) {
    const wchar_t c = text[at];
    int digit = -1;
    if (c >= L'0' && c <= L'9') digit = c - L'0';
    if (c >= L'a' && c <= L'f') digit = c - L'a' + 10;
    if (c >= L'A' && c <= L'F') digit = c - L'A' + 10;
    if (digit < 0 || digits >= 16) return false;
    parsed = (parsed << 4) | static_cast<std::uint64_t>(digit);
  }
  *value = parsed;
  return true;
}

std::string WithoutLeadingZeros(const std::string& hex) {
  const std::size_t first = hex.find_first_not_of('0');
  return first == std::string::npos ? std::string("0") : hex.substr(first);
}

}

bool ParseWindowsFaultRecord(const std::wstring& event_xml, DWORD process_id, WindowsFaultRecord* record) {
  const std::vector<EventDatum> data = EventData(event_xml);
  const std::wstring* id = PickDatum(data, L"ProcessId", 8);
  std::uint64_t parsed = 0;
  if (id == nullptr || !ParseHex(*id, &parsed) || parsed != process_id) return false;
  WindowsFaultRecord found;
  found.found = true;
  found.module = PlainDatum(PickDatum(data, L"ModuleName", 3));
  found.module_version = PlainDatum(PickDatum(data, L"ModuleVersion", 4));
  found.exception_code = PlainDatum(PickDatum(data, L"ExceptionCode", 6));
  found.offset = PlainDatum(PickDatum(data, L"FaultingOffset", 7));
  if (record != nullptr) *record = std::move(found);
  return true;
}

std::vector<std::wstring> RecentWindowsFaultRecords(const FILETIME& not_before, int most) {
  std::vector<std::wstring> records;
  const HMODULE library = LoadLibraryExW(L"wevtapi.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
  if (library == nullptr) return records;
  using QueryFn = EVT_HANDLE(WINAPI*)(EVT_HANDLE, LPCWSTR, LPCWSTR, DWORD);
  using NextFn = BOOL(WINAPI*)(EVT_HANDLE, DWORD, PEVT_HANDLE, DWORD, DWORD, PDWORD);
  using RenderFn = BOOL(WINAPI*)(EVT_HANDLE, EVT_HANDLE, DWORD, DWORD, PVOID, PDWORD, PDWORD);
  using CloseFn = BOOL(WINAPI*)(EVT_HANDLE);
  const auto query = reinterpret_cast<QueryFn>(reinterpret_cast<void*>(GetProcAddress(library, "EvtQuery")));
  const auto next = reinterpret_cast<NextFn>(reinterpret_cast<void*>(GetProcAddress(library, "EvtNext")));
  const auto render = reinterpret_cast<RenderFn>(reinterpret_cast<void*>(GetProcAddress(library, "EvtRender")));
  const auto close = reinterpret_cast<CloseFn>(reinterpret_cast<void*>(GetProcAddress(library, "EvtClose")));
  if (query != nullptr && next != nullptr && render != nullptr && close != nullptr) {
    std::wstring filter = L"*[System[Provider[@Name='Application Error'] and (EventID=1000)";
    const std::uint64_t from = Ticks(not_before);
    if (from != 0) {
      const std::uint64_t earliest = from > kSessionLogSlack ? from - kSessionLogSlack : 0;
      FILETIME time{static_cast<DWORD>(earliest), static_cast<DWORD>(earliest >> 32)};
      SYSTEMTIME utc{};
      if (FileTimeToSystemTime(&time, &utc)) {
        wchar_t since[96];
        std::swprintf(since, 96, L" and TimeCreated[@SystemTime>='%04u-%02u-%02uT%02u:%02u:%02u.000Z']", utc.wYear,
                      utc.wMonth, utc.wDay, utc.wHour, utc.wMinute, utc.wSecond);
        filter += since;
      }
    }
    filter += L"]]";
    const EVT_HANDLE results = query(nullptr, L"Application", filter.c_str(),
                                     EvtQueryChannelPath | EvtQueryReverseDirection);
    if (results != nullptr) {
      while (static_cast<int>(records.size()) < most) {
        EVT_HANDLE event = nullptr;
        DWORD returned = 0;
        if (!next(results, 1, &event, 500, 0, &returned) || returned == 0) break;
        DWORD used = 0;
        DWORD count = 0;
        if (!render(nullptr, event, EvtRenderEventXml, 0, nullptr, &used, &count) &&
            GetLastError() == ERROR_INSUFFICIENT_BUFFER && used >= sizeof(wchar_t) && used <= (1u << 20)) {
          std::wstring xml(used / sizeof(wchar_t) + 1, L'\0');
          if (render(nullptr, event, EvtRenderEventXml, static_cast<DWORD>(xml.size() * sizeof(wchar_t)), xml.data(),
                     &used, &count)) {
            xml.resize(std::wcslen(xml.c_str()));
            records.push_back(std::move(xml));
          }
        }
        close(event);
      }
      close(results);
    }
  }
  FreeLibrary(library);
  return records;
}

WindowsFaultRecord FindWindowsFaultRecord(DWORD process_id, const FILETIME& not_before, unsigned wait_ms) {
  WindowsFaultRecord record;
  if (process_id == 0) return record;
  const ULONGLONG deadline = GetTickCount64() + wait_ms;
  for (;;) {
    for (const std::wstring& xml : RecentWindowsFaultRecords(not_before, 16)) {
      if (ParseWindowsFaultRecord(xml, process_id, &record)) return record;
    }
    if (GetTickCount64() >= deadline) return record;
    Sleep(150);
  }
}

std::string DescribeWindowsFaultRecord(const WindowsFaultRecord& record) {
  if (!record.found) return {};
  std::string out = "Windows recorded the fault ";
  const bool outside = record.module.empty() || record.module == "unknown";
  if (outside) {
    out += "outside every loaded module";
    if (!record.offset.empty()) out += ", at address 0x" + WithoutLeadingZeros(record.offset);
  } else {
    out += "in " + record.module;
    if (!record.module_version.empty() && record.module_version != "0.0.0.0") {
      out += " (version " + record.module_version + ")";
    }
    if (!record.offset.empty()) out += " at offset 0x" + WithoutLeadingZeros(record.offset);
  }
  if (!record.exception_code.empty()) out += ", exception code 0x" + record.exception_code;
  return out;
}

bool RuntimeEndingIsWorthNoting(DWORD exit_code, bool stopped_by_launcher, bool restarting, bool window_shown,
                                unsigned seconds, RuntimeEnding* ending) {
  RuntimeEnding noted;
  noted.exit_code = exit_code;
  noted.seconds = seconds;
  noted.window_shown = window_shown;
  bool worth = false;
  if (restarting) {
    worth = false;
  } else if (stopped_by_launcher) {
    noted.kind = RuntimeEnding::Kind::kStoppedWhileStarting;
    worth = !window_shown && seconds >= kStoppedWhileStartingSeconds;
  } else {
    noted.kind = RuntimeEnding::Kind::kExitCode;
    worth = exit_code != 0 || !window_shown;
  }
  if (worth && ending != nullptr) *ending = noted;
  return worth;
}

std::string RuntimeExitCodeName(DWORD exit_code) {
  switch (exit_code) {
    case 0: return "no error";
    case 1: return "a plain failure code; Task Manager and security software also end a process this way";
    case 137: return "over the memory limit set in Elixir";
    case 0x40010004u: return "ended by a debugger";
    case 0xC0000005u: return "access violation";
    case 0xC000001Du: return "illegal instruction";
    case 0xC0000094u: return "integer division by zero";
    case 0xC00000FDu: return "stack overflow";
    case 0xC0000135u: return "a DLL was not found";
    case 0xC0000142u: return "a DLL failed to start";
    case 0xC0000374u: return "heap corruption";
    case 0xC0000409u: return "the process stopped itself at once (fail fast)";
    case 0xC0000602u: return "the process stopped itself at once (fail fast)";
    default: break;
  }
  if (exit_code > 128 && exit_code <= 128 + 64) return "ended on signal " + std::to_string(exit_code - 128);
  if (exit_code >= 0xC0000000u) return "a Windows error status";
  return {};
}

std::string DescribeRuntimeEnding(const RuntimeEnding& ending) {
  char text[512];
  switch (ending.kind) {
    case RuntimeEnding::Kind::kStoppedWhileStarting:
      std::snprintf(text, sizeof(text),
                    "Roblox was stopped from Elixir %u s after Play, before it had shown its window", ending.seconds);
      return text;
    case RuntimeEnding::Kind::kStillStarting:
      std::snprintf(text, sizeof(text),
                    "Roblox has not shown its window %u s after Play; its process is still running", ending.seconds);
      return text;
    case RuntimeEnding::Kind::kExitCode: break;
  }
  const std::string name = RuntimeExitCodeName(ending.exit_code);
  std::snprintf(text, sizeof(text), "Roblox's process ended %u s after Play with exit code 0x%08lX (%lu%s%s); %s",
                ending.seconds, static_cast<unsigned long>(ending.exit_code),
                static_cast<unsigned long>(ending.exit_code), name.empty() ? "" : ": ", name.c_str(),
                ending.window_shown ? "it had shown its window" : "it had not shown its window");
  return text;
}

SessionLogTail NewestSessionLogTail(const std::wstring& sessions_directory, const FILETIME& not_before,
                                    std::size_t lines) {
  SessionLogTail tail;
  tail.name = NewestSessionLog(sessions_directory, not_before);
  if (tail.name.empty()) return tail;
  tail.path = JoinPath(sessions_directory, tail.name);
  HANDLE file = CreateFileW(tail.path.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                            nullptr, OPEN_EXISTING, 0, nullptr);
  if (file == INVALID_HANDLE_VALUE) return tail;
  LARGE_INTEGER size{};
  GetFileSizeEx(file, &size);
  const std::uint64_t total = static_cast<std::uint64_t>(size.QuadPart);
  const std::uint64_t take = std::min<std::uint64_t>(total, kTailBytes);
  LARGE_INTEGER from{};
  from.QuadPart = static_cast<LONGLONG>(total - take);
  std::string bytes(static_cast<std::size_t>(take), '\0');
  DWORD read = 0;
  const bool ok = SetFilePointerEx(file, from, nullptr, FILE_BEGIN) &&
                  (bytes.empty() || ReadFile(file, bytes.data(), static_cast<DWORD>(bytes.size()), &read, nullptr));
  CloseHandle(file);
  if (!ok) return tail;
  bytes.resize(read);
  tail.found = true;
  std::size_t start = 0;
  std::size_t seen = 0;
  bool cut = false;
  for (std::size_t i = bytes.size(); i > 0 && !cut; --i) {
    if (bytes[i - 1] != '\n' || i == bytes.size()) continue;
    if (++seen == lines) {
      start = i;
      cut = true;
    }
  }
  if (!cut && total > take) {
    const std::size_t first = bytes.find('\n');
    start = first == std::string::npos ? 0 : first + 1;
  }
  tail.text = bytes.substr(start);
  for (char& c : tail.text) {
    if (c == '\0') c = ' ';
  }
  HideProfileFolder(&tail.text);
  return tail;
}

std::string RuntimeEndReportText(const RuntimeEnding& ending, const SessionLogTail& tail) {
  std::string out = "Elixir session report\n";
  out += "written by: the launcher, because Roblox's process left no crash report of its own\n";
  out += "version: " ELIXIR_VERSION "\n";
  out += "what happened: " + DescribeRuntimeEnding(ending) + "\n";
  if (ending.fault.found) out += "Windows' own record: " + DescribeWindowsFaultRecord(ending.fault) + "\n";
  if (!tail.found) {
    out += "session log: none of this run was found\n";
    return out;
  }
  out += "session log: " + WideToUtf8(tail.name) + "\n\nthe last lines of that log:\n" + tail.text;
  if (!out.empty() && out.back() != '\n') out.push_back('\n');
  return out;
}

bool WriteRuntimeEndReport(const std::wstring& crashes_directory, const std::wstring& sessions_directory,
                           const FILETIME& started, const RuntimeEnding& ending, std::wstring* path) {
  std::wstring ignored;
  if (!EnsureDirectory(crashes_directory, &ignored)) return false;
  const std::string text = RuntimeEndReportText(ending, NewestSessionLogTail(sessions_directory, started, 80));
  SYSTEMTIME now;
  GetSystemTime(&now);
  wchar_t name[64];
  std::swprintf(name, 64, L"ended-%04u%02u%02u-%02u%02u%02u-%03u.txt", now.wYear, now.wMonth, now.wDay, now.wHour,
                now.wMinute, now.wSecond, now.wMilliseconds);
  const std::wstring target = JoinPath(crashes_directory, name);
  HANDLE file = CreateFileW(target.c_str(), GENERIC_WRITE, FILE_SHARE_READ, nullptr, CREATE_NEW, FILE_ATTRIBUTE_NORMAL,
                            nullptr);
  if (file == INVALID_HANDLE_VALUE) return false;
  DWORD written = 0;
  const bool ok = WriteFile(file, text.data(), static_cast<DWORD>(text.size()), &written, nullptr) &&
                  written == text.size();
  CloseHandle(file);
  if (!ok) {
    DeleteFileW(target.c_str());
    return false;
  }
  if (path != nullptr) *path = target;
  return true;
}

bool AppendRuntimeEndingToSessionLog(const std::wstring& sessions_directory, const FILETIME& started,
                                     const RuntimeEnding& ending) {
  const std::wstring name = NewestSessionLog(sessions_directory, started);
  if (name.empty()) return false;
  HANDLE file = CreateFileW(JoinPath(sessions_directory, name).c_str(), FILE_APPEND_DATA,
                            FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr, OPEN_EXISTING, 0, nullptr);
  if (file == INVALID_HANDLE_VALUE) return false;
  std::string line = "[launcher] " + DescribeRuntimeEnding(ending) + "\n";
  if (ending.fault.found) line += "[launcher] " + DescribeWindowsFaultRecord(ending.fault) + "\n";
  DWORD written = 0;
  const bool ok = WriteFile(file, line.data(), static_cast<DWORD>(line.size()), &written, nullptr) &&
                  written == line.size();
  CloseHandle(file);
  return ok;
}

}
