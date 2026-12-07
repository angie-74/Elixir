// Copyright 2026 Elixir Project Authors
// Licensed under the Apache License, Version 2.0
#include "platform/windows/unix_mode.h"

#include <cstring>

namespace elixir::platform {
namespace {

constexpr char kModeAttribute[] = "$LXMOD";
constexpr std::uint32_t kRegularFile = 0100000u;
constexpr std::uint32_t kDirectory = 0040000u;

struct IoStatus {
  void* status;
  ULONG_PTR information;
};
using NtSetEaFileFn = LONG(NTAPI*)(HANDLE, IoStatus*, void*, ULONG);
using RtlNtStatusToDosErrorFn = ULONG(NTAPI*)(LONG);
using NtQueryInformationFileFn = LONG(NTAPI*)(HANDLE, IoStatus*, void*, ULONG, int);

struct StatLxInformation {
  LARGE_INTEGER FileId;
  LARGE_INTEGER CreationTime;
  LARGE_INTEGER LastAccessTime;
  LARGE_INTEGER LastWriteTime;
  LARGE_INTEGER ChangeTime;
  LARGE_INTEGER AllocationSize;
  LARGE_INTEGER EndOfFile;
  ULONG FileAttributes;
  ULONG ReparseTag;
  ULONG NumberOfLinks;
  ULONG EffectiveAccess;
  ULONG LxFlags;
  ULONG LxUid;
  ULONG LxGid;
  ULONG LxMode;
  ULONG LxDeviceIdMajor;
  ULONG LxDeviceIdMinor;
};
constexpr ULONG kLxHasMode = 0x4;
constexpr int kFileStatLxInformation = 70;

template <typename Fn>
Fn SystemFunction(const char* name) noexcept {
  HMODULE module = GetModuleHandleW(L"ntdll.dll");
  if (module == nullptr) return nullptr;
  return reinterpret_cast<Fn>(reinterpret_cast<void*>(GetProcAddress(module, name)));
}

}

bool WriteUnixMode(HANDLE handle, std::uint32_t permissions, UnixFileKind kind) noexcept {
  static const auto set_ea = SystemFunction<NtSetEaFileFn>("NtSetEaFile");
  static const auto to_win32 = SystemFunction<RtlNtStatusToDosErrorFn>("RtlNtStatusToDosError");
  if (set_ea == nullptr) return true;
  const std::uint32_t value = (kind == UnixFileKind::kDirectory ? kDirectory : kRegularFile) | (permissions & 07777);
  struct {
    ULONG next;
    UCHAR flags;
    UCHAR name_length;
    USHORT value_length;
    char text[sizeof(kModeAttribute) + sizeof(value)];
  } entry{};
  entry.name_length = sizeof(kModeAttribute) - 1;
  entry.value_length = sizeof(value);
  std::memcpy(entry.text, kModeAttribute, sizeof(kModeAttribute));
  std::memcpy(entry.text + sizeof(kModeAttribute), &value, sizeof(value));
  IoStatus status{};
  const LONG result = set_ea(handle, &status, &entry, 8 + sizeof(kModeAttribute) + sizeof(value));
  if (result >= 0) return true;
  const ULONG error = to_win32 != nullptr ? to_win32(result) : ERROR_ACCESS_DENIED;
  if (error == ERROR_EAS_NOT_SUPPORTED || error == ERROR_NOT_SUPPORTED || error == ERROR_INVALID_FUNCTION) return true;
  SetLastError(error);
  return false;
}

bool ReadUnixModeByName(const std::wstring& path, std::uint32_t* permissions) noexcept {
  static const auto query = SystemFunction<NtQueryInformationFileFn>("NtQueryInformationFile");
  if (query == nullptr) return false;
  HANDLE handle = CreateFileW(path.c_str(), FILE_READ_EA | FILE_READ_ATTRIBUTES,
                              FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr, OPEN_EXISTING,
                              FILE_FLAG_BACKUP_SEMANTICS, nullptr);
  if (handle == INVALID_HANDLE_VALUE) return false;
  StatLxInformation lx{};
  IoStatus status{};
  const bool read = query(handle, &status, &lx, sizeof(lx), kFileStatLxInformation) >= 0 &&
                    (lx.LxFlags & kLxHasMode) != 0;
  CloseHandle(handle);
  if (read) *permissions = lx.LxMode & 07777;
  return read;
}

bool WriteUnixModeByName(const std::wstring& path, std::uint32_t permissions, UnixFileKind kind) noexcept {
  HANDLE handle = CreateFileW(path.c_str(), FILE_WRITE_EA | FILE_READ_ATTRIBUTES,
                              FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr, OPEN_EXISTING,
                              FILE_FLAG_BACKUP_SEMANTICS, nullptr);
  if (handle == INVALID_HANDLE_VALUE) return false;
  const bool written = WriteUnixMode(handle, permissions, kind);
  const DWORD error = GetLastError();
  CloseHandle(handle);
  if (!written) SetLastError(error);
  return written;
}

}
