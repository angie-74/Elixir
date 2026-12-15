// Copyright 2026 Elixir Project Authors
// Licensed under the Apache License, Version 2.0
#include "core/bundle.h"

#include <windows.h>
#include <algorithm>
#include <cstring>
#include <memory>

#include "core/paths.h"

#include "core/notices.h"
#include "core/util.h"
#include "resource.h"

namespace elixir::launcher {

const std::vector<BundledFile>& BundledFiles() {
  static const std::vector<BundledFile> files = {
      {IDR_GUEST_LIBC_EXTENSION, L"guest-runtime\\libelixir-extension.so"},
      {IDR_GUEST_ZLIB, L"guest-runtime\\libz.so"},
      {IDR_CONFIG_SIGNING_CERTIFICATES, L"config\\roblox_signing_certificates.json"},
      {IDR_CONFIG_COMPATIBILITY, L"config\\roblox_compatibility.json"},
      {IDR_CONFIG_DOWNLOAD_SOURCES, L"config\\roblox_download_sources.json"},
  };
  return files;
}

bool HasBundledFiles() {
  std::string bytes;
  return LoadResourceText(IDR_GUEST_LIBC_EXTENSION, &bytes);
}

bool EnsureGameClient(const std::wstring& bundle_dir, std::wstring* error) {
  const auto module = GetModuleHandleW(nullptr);
  const auto resource = FindResourceW(module, MAKEINTRESOURCEW(IDR_GAME_CLIENT), MAKEINTRESOURCEW(10));
  const auto data = resource ? LoadResource(module, resource) : nullptr;
  const auto size = data ? SizeofResource(module, resource) : 0;
  const auto* bytes = data ? static_cast<const char*>(LockResource(data)) : nullptr;
  if (!bytes || !size) {
    if (error) *error = L"Elixir Game Client is missing from the launcher.";
    return false;
  }
  const auto path = JoinPath(bundle_dir, kGameClientPath);
  const auto matches = [&] {
    HANDLE file = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING,
                              FILE_FLAG_OPEN_REPARSE_POINT | FILE_FLAG_SEQUENTIAL_SCAN, nullptr);
    if (file == INVALID_HANDLE_VALUE) return false;
    BY_HANDLE_FILE_INFORMATION info{};
    bool same = GetFileInformationByHandle(file, &info) && !(info.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT) &&
                info.nFileSizeHigh == 0 && info.nFileSizeLow == size;
    char buffer[65536];
    for (DWORD offset = 0; same && offset < size;) {
      const DWORD count = std::min<DWORD>(sizeof(buffer), size - offset);
      DWORD got = 0;
      same = ReadFile(file, buffer, count, &got, nullptr) && got == count &&
             std::memcmp(bytes + offset, buffer, count) == 0;
      offset += count;
    }
    CloseHandle(file);
    return same;
  };
  if (matches()) return true;
  if (AtomicWriteFile(path, std::string_view(bytes, size), AtomicWriteBackup::kNone, error)) return true;
  return matches();
}

bool EnsureBundledFiles(const std::wstring& bundle_dir, std::wstring* error) {
  if (!EnsureDirectory(bundle_dir, error)) return false;
  const auto marker = JoinPath(bundle_dir, L".bundle.lock");
  std::unique_ptr<void, decltype(&CloseHandle)> lock(nullptr, CloseHandle);
  const auto deadline = GetTickCount64() + 15000;
  for (;;) {
    HANDLE file = CreateFileW(marker.c_str(), GENERIC_WRITE | DELETE, 0, nullptr, OPEN_ALWAYS,
                              FILE_FLAG_DELETE_ON_CLOSE | FILE_FLAG_OPEN_REPARSE_POINT, nullptr);
    if (file != INVALID_HANDLE_VALUE) {
      lock.reset(file);
      break;
    }
    const DWORD reason = GetLastError();
    if ((reason != ERROR_SHARING_VIOLATION && reason != ERROR_ACCESS_DENIED) || GetTickCount64() >= deadline) {
      if (error) *error = ErrorCause(reason);
      return false;
    }
    Sleep(12);
  }
  if (!HasBundledFiles()) return EnsureGameClient(bundle_dir, error);
  for (const BundledFile& file : BundledFiles()) {
    std::string wanted;
    if (!LoadResourceText(file.resource, &wanted)) {
      if (error != nullptr) *error = L"Part of Elixir is missing. Reinstall Elixir.";
      return false;
    }
    const std::wstring path = JoinPath(bundle_dir, file.relative);
    std::string present;
    if (PathIsFile(path) && ReadFileBytes(path, &present, nullptr, wanted.size() + 1) && present == wanted) continue;
    if (!EnsureDirectory(ParentDirectory(path), error)) return false;
    if (!AtomicWriteFile(path, wanted, AtomicWriteBackup::kNone, error)) return false;
  }
  return EnsureGameClient(bundle_dir, error);
}

}
