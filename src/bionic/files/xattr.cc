// Copyright 2026 Elixir Project Authors
// Licensed under the Apache License, Version 2.0
#include "bionic/files/files_internal.h"

#include <windows.h>

#include <cstring>
#include <string>
#include <vector>

namespace elixir::bionic::files {
namespace {

using abi::g_size;
using abi::g_ssize;

constexpr char kUserNamespace[] = "user.";
constexpr char kEaPrefix[] = "ELX.U.";
constexpr std::size_t kMaxEaName = 254;
constexpr std::size_t kMaxValue = 60000;
constexpr int kXattrCreate = 1;
constexpr int kXattrReplace = 2;
constexpr unsigned char kValueMark = 1;
constexpr DWORD kShareAll = FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE;

constexpr LONG kStatusBufferOverflow = static_cast<LONG>(0x80000005);
constexpr LONG kStatusNoMoreEas = static_cast<LONG>(0x80000012);
constexpr LONG kStatusBufferTooSmall = static_cast<LONG>(0xC0000023);
constexpr LONG kStatusEasNotSupported = static_cast<LONG>(0xC000004F);
constexpr LONG kStatusEaTooLarge = static_cast<LONG>(0xC0000050);
constexpr LONG kStatusNonexistentEaEntry = static_cast<LONG>(0xC0000051);
constexpr LONG kStatusNoEasOnFile = static_cast<LONG>(0xC0000052);
constexpr LONG kStatusAccessDenied = static_cast<LONG>(0xC0000022);

struct IoStatus {
  void* status;
  ULONG_PTR information;
};
using NtQueryEaFileFn = LONG(NTAPI*)(HANDLE, IoStatus*, void*, ULONG, BOOLEAN, void*, ULONG, ULONG*, BOOLEAN);
using NtSetEaFileFn = LONG(NTAPI*)(HANDLE, IoStatus*, void*, ULONG);

template <typename Fn>
Fn Ntdll(const char* name) noexcept {
  HMODULE handle = GetModuleHandleW(L"ntdll.dll");
  if (handle == nullptr) return nullptr;
  return reinterpret_cast<Fn>(reinterpret_cast<void*>(GetProcAddress(handle, name)));
}

NtQueryEaFileFn QueryEa() noexcept {
  static const NtQueryEaFileFn fn = Ntdll<NtQueryEaFileFn>("NtQueryEaFile");
  return fn;
}

NtSetEaFileFn SetEa() noexcept {
  static const NtSetEaFileFn fn = Ntdll<NtSetEaFileFn>("NtSetEaFile");
  return fn;
}

int ErrnoFromStatus(LONG status) noexcept {
  if (status == kStatusEasNotSupported) return guest::kENOTSUP;
  if (status == kStatusEaTooLarge) return guest::kENOSPC;
  if (status == kStatusAccessDenied) return guest::kEACCES;
  if (status == kStatusNoEasOnFile || status == kStatusNonexistentEaEntry) return guest::kENODATA;
  return guest::kEIO;
}

bool Hex(char c, unsigned* out) noexcept {
  if (c >= '0' && c <= '9') return *out = static_cast<unsigned>(c - '0'), true;
  if (c >= 'A' && c <= 'F') return *out = static_cast<unsigned>(c - 'A' + 10), true;
  return false;
}

int EaNameOf(const char* name, std::string* ea) {
  if (name == nullptr) return guest::kEFAULT;
  const std::size_t length = std::strlen(name);
  if (length == 0) return guest::kERANGE;
  if (length > 255) return guest::kERANGE;
  if (std::strncmp(name, kUserNamespace, sizeof(kUserNamespace) - 1) != 0) return guest::kENOTSUP;
  const char* rest = name + sizeof(kUserNamespace) - 1;
  if (*rest == '\0') return guest::kEINVAL;
  std::string out = kEaPrefix;
  static const char kDigits[] = "0123456789ABCDEF";
  for (const char* p = rest; *p != '\0'; ++p) {
    const auto c = static_cast<unsigned char>(*p);
    if (c >= 'a' && c <= 'z') {
      out.push_back(static_cast<char>(c - 'a' + 'A'));
    } else if ((c >= '0' && c <= '9') || c == '.' || c == '-' || c == '_') {
      out.push_back(static_cast<char>(c));
    } else {
      out.push_back('%');
      out.push_back(kDigits[c >> 4]);
      out.push_back(kDigits[c & 15]);
    }
  }
  if (out.size() > kMaxEaName) return guest::kERANGE;
  *ea = std::move(out);
  return 0;
}

bool GuestNameOf(const char* ea, std::size_t length, std::string* name) {
  const std::size_t prefix = sizeof(kEaPrefix) - 1;
  if (length <= prefix || _strnicmp(ea, kEaPrefix, prefix) != 0) return false;
  std::string out = kUserNamespace;
  for (std::size_t i = prefix; i < length; ++i) {
    const char c = ea[i];
    unsigned high = 0;
    unsigned low = 0;
    if (c == '%') {
      if (i + 2 >= length || !Hex(ea[i + 1], &high) || !Hex(ea[i + 2], &low)) return false;
      out.push_back(static_cast<char>((high << 4) | low));
      i += 2;
    } else if (c >= 'A' && c <= 'Z') {
      out.push_back(static_cast<char>(c - 'A' + 'a'));
    } else {
      out.push_back(c);
    }
  }
  *name = std::move(out);
  return true;
}

struct FullEa {
  ULONG next;
  UCHAR flags;
  UCHAR name_length;
  USHORT value_length;
};

int ReadValue(HANDLE handle, const std::string& ea, std::vector<unsigned char>* value) {
  if (QueryEa() == nullptr) return guest::kENOTSUP;
  std::vector<unsigned char> request(5 + ea.size() + 1 + 3);
  request[4] = static_cast<unsigned char>(ea.size());
  std::memcpy(request.data() + 5, ea.data(), ea.size());
  std::vector<unsigned char> buffer(sizeof(FullEa) + ea.size() + 1 + 65536);
  IoStatus io{};
  const LONG status = QueryEa()(handle, &io, buffer.data(), static_cast<ULONG>(buffer.size()), TRUE, request.data(),
                                static_cast<ULONG>(5 + ea.size() + 1), nullptr, TRUE);
  if (status < 0) return ErrnoFromStatus(status);
  FullEa header;
  std::memcpy(&header, buffer.data(), sizeof(header));
  if (header.value_length == 0) return guest::kENODATA;
  const unsigned char* data = buffer.data() + sizeof(FullEa) + header.name_length + 1;
  if (data[0] != kValueMark) return guest::kENODATA;
  value->assign(data + 1, data + header.value_length);
  return 0;
}

int WriteValue(HANDLE handle, const std::string& ea, const unsigned char* value, std::size_t size, bool remove) {
  if (SetEa() == nullptr) return guest::kENOTSUP;
  const std::size_t value_length = remove ? 0 : size + 1;
  std::vector<unsigned char> buffer(sizeof(FullEa) + ea.size() + 1 + value_length + 3);
  FullEa header{};
  header.name_length = static_cast<UCHAR>(ea.size());
  header.value_length = static_cast<USHORT>(value_length);
  std::memcpy(buffer.data(), &header, sizeof(header));
  std::memcpy(buffer.data() + sizeof(FullEa), ea.data(), ea.size());
  if (!remove) {
    unsigned char* data = buffer.data() + sizeof(FullEa) + ea.size() + 1;
    data[0] = kValueMark;
    if (size != 0) std::memcpy(data + 1, value, size);
  }
  IoStatus io{};
  const LONG status = SetEa()(handle, &io, buffer.data(),
                              static_cast<ULONG>(sizeof(FullEa) + ea.size() + 1 + value_length));
  return status < 0 ? ErrnoFromStatus(status) : 0;
}

int ListNames(HANDLE handle, std::vector<std::string>* names) {
  if (QueryEa() == nullptr) return guest::kENOTSUP;
  std::vector<unsigned char> buffer(65536 + 4096);
  bool restart = true;
  for (;;) {
    IoStatus io{};
    const LONG status = QueryEa()(handle, &io, buffer.data(), static_cast<ULONG>(buffer.size()), FALSE, nullptr, 0,
                                  nullptr, restart ? TRUE : FALSE);
    restart = false;
    if (status == kStatusNoEasOnFile || status == kStatusNoMoreEas) return 0;
    if (status == kStatusBufferTooSmall) return guest::kERANGE;
    if (status < 0 && status != kStatusBufferOverflow) return ErrnoFromStatus(status);
    std::size_t at = 0;
    for (;;) {
      FullEa header;
      if (at + sizeof(header) > buffer.size()) break;
      std::memcpy(&header, buffer.data() + at, sizeof(header));
      const char* ea = reinterpret_cast<const char*>(buffer.data() + at + sizeof(FullEa));
      std::string name;
      if (header.value_length != 0 && GuestNameOf(ea, header.name_length, &name)) names->push_back(std::move(name));
      if (header.next == 0) break;
      at += header.next;
    }
    if (status != kStatusBufferOverflow) return 0;
  }
}

struct Opened {
  HANDLE handle = INVALID_HANDLE_VALUE;
  bool close = false;
  int error = 0;
  ~Opened() {
    if (close && handle != INVALID_HANDLE_VALUE) CloseHandle(handle);
  }
};

void OpenPath(const char* path, bool follow, DWORD access, Opened* out) {
  if (path == nullptr) {
    out->error = guest::kEFAULT;
    return;
  }
  if (path[0] == '\0') {
    out->error = guest::kENOENT;
    return;
  }
  Resolved r;
  int err = 0;
  if (!Resolve(path, &r, &err)) {
    out->error = err;
    return;
  }
  if (follow && r.kind == NodeKind::kHost && MarkerLinksEnabled() && !FollowFinalMarkerLink(&r, &err)) {
    out->error = err;
    return;
  }
  if (r.kind != NodeKind::kHost) {
    out->error = guest::kENOTSUP;
    return;
  }
  if (r.read_only && (access & FILE_WRITE_EA) != 0) {
    out->error = guest::kEROFS;
    return;
  }
  const HANDLE handle = CreateFileW(r.host.c_str(), access | FILE_READ_ATTRIBUTES, kShareAll, nullptr, OPEN_EXISTING,
                                    FILE_FLAG_BACKUP_SEMANTICS | (follow ? 0 : FILE_FLAG_OPEN_REPARSE_POINT), nullptr);
  if (handle == INVALID_HANDLE_VALUE) {
    out->error = PathErrnoFromWin32(GetLastError(), r.host);
    return;
  }
  if (!follow) {
    FILE_ATTRIBUTE_TAG_INFO tag{};
    if (GetFileInformationByHandleEx(handle, FileAttributeTagInfo, &tag, sizeof(tag)) &&
        (tag.FileAttributes & FILE_ATTRIBUTE_REPARSE_POINT) != 0 && IsSymlinkTag(tag.ReparseTag)) {
      CloseHandle(handle);
      out->error = (access & FILE_WRITE_EA) != 0 ? guest::kEPERM : guest::kENODATA;
      return;
    }
  }
  out->handle = handle;
  out->close = true;
}

void OpenFd(int fd, DWORD access, Opened* out) {
  DescriptionPtr d = GetDescription(fd);
  if (d == nullptr) {
    out->error = GuestErrno();
    return;
  }
  if (d->provider != Provider::kHandle || (d->kind != vfs::FdKind::kFile && d->kind != vfs::FdKind::kDirectory)) {
    out->error = guest::kENOTSUP;
    return;
  }
  HANDLE handle = ReOpenFile(d->handle, access | FILE_READ_ATTRIBUTES, kShareAll, FILE_FLAG_BACKUP_SEMANTICS);
  if (handle == INVALID_HANDLE_VALUE && !d->host_path.empty()) {
    handle = CreateFileW(d->host_path.c_str(), access | FILE_READ_ATTRIBUTES, kShareAll, nullptr, OPEN_EXISTING,
                         FILE_FLAG_BACKUP_SEMANTICS, nullptr);
  }
  if (handle == INVALID_HANDLE_VALUE) {
    out->error = ErrnoFromWin32(GetLastError());
    return;
  }
  out->handle = handle;
  out->close = true;
}

g_ssize Get(const Opened& file, const char* name, void* value, g_size size) {
  if (file.error != 0) return FailWith(file.error, static_cast<g_ssize>(-1));
  std::string ea;
  const int named = EaNameOf(name, &ea);
  if (named != 0) return FailWith(named == guest::kENOTSUP ? guest::kENODATA : named, static_cast<g_ssize>(-1));
  std::vector<unsigned char> stored;
  const int read = ReadValue(file.handle, ea, &stored);
  if (read != 0) return FailWith(read, static_cast<g_ssize>(-1));
  if (size == 0) return static_cast<g_ssize>(stored.size());
  if (stored.size() > size) return FailWith(guest::kERANGE, static_cast<g_ssize>(-1));
  if (value == nullptr && !stored.empty()) return FailWith(guest::kEFAULT, static_cast<g_ssize>(-1));
  if (!stored.empty()) std::memcpy(value, stored.data(), stored.size());
  return static_cast<g_ssize>(stored.size());
}

int Set(const Opened& file, const char* name, const void* value, g_size size, int flags) {
  if (file.error != 0) return FailWith(file.error, -1);
  if ((flags & ~(kXattrCreate | kXattrReplace)) != 0) return FailWith(guest::kEINVAL, -1);
  std::string ea;
  const int named = EaNameOf(name, &ea);
  if (named != 0) return FailWith(named, -1);
  if (size > kMaxValue) return FailWith(guest::kE2BIG, -1);
  if (value == nullptr && size != 0) return FailWith(guest::kEFAULT, -1);
  if ((flags & (kXattrCreate | kXattrReplace)) != 0) {
    std::vector<unsigned char> stored;
    const int read = ReadValue(file.handle, ea, &stored);
    if (read != 0 && read != guest::kENODATA) return FailWith(read, -1);
    if (read == 0 && (flags & kXattrCreate) != 0) return FailWith(guest::kEEXIST, -1);
    if (read != 0 && (flags & kXattrReplace) != 0) return FailWith(guest::kENODATA, -1);
  }
  const int written = WriteValue(file.handle, ea, static_cast<const unsigned char*>(value), size, false);
  return written == 0 ? 0 : FailWith(written, -1);
}

int Remove(const Opened& file, const char* name) {
  if (file.error != 0) return FailWith(file.error, -1);
  std::string ea;
  const int named = EaNameOf(name, &ea);
  if (named != 0) return FailWith(named == guest::kENOTSUP ? guest::kENODATA : named, -1);
  std::vector<unsigned char> stored;
  const int read = ReadValue(file.handle, ea, &stored);
  if (read != 0) return FailWith(read, -1);
  const int written = WriteValue(file.handle, ea, nullptr, 0, true);
  return written == 0 ? 0 : FailWith(written, -1);
}

g_ssize List(const Opened& file, char* list, g_size size) {
  if (file.error != 0) return FailWith(file.error, static_cast<g_ssize>(-1));
  std::vector<std::string> names;
  const int listed = ListNames(file.handle, &names);
  if (listed != 0) return FailWith(listed, static_cast<g_ssize>(-1));
  std::size_t total = 0;
  for (const std::string& name : names) total += name.size() + 1;
  if (size == 0) return static_cast<g_ssize>(total);
  if (total > size) return FailWith(guest::kERANGE, static_cast<g_ssize>(-1));
  if (list == nullptr && total != 0) return FailWith(guest::kEFAULT, static_cast<g_ssize>(-1));
  char* at = list;
  for (const std::string& name : names) {
    std::memcpy(at, name.c_str(), name.size() + 1);
    at += name.size() + 1;
  }
  return static_cast<g_ssize>(total);
}

}

g_ssize XattrGetPath(const char* path, bool follow, const char* name, void* value, g_size size) {
  Opened file;
  OpenPath(path, follow, FILE_READ_EA, &file);
  return Get(file, name, value, size);
}

g_ssize XattrGetFd(int fd, const char* name, void* value, g_size size) {
  Opened file;
  OpenFd(fd, FILE_READ_EA, &file);
  return Get(file, name, value, size);
}

int XattrSetPath(const char* path, bool follow, const char* name, const void* value, g_size size, int flags) {
  Opened file;
  OpenPath(path, follow, FILE_READ_EA | FILE_WRITE_EA, &file);
  return Set(file, name, value, size, flags);
}

int XattrSetFd(int fd, const char* name, const void* value, g_size size, int flags) {
  Opened file;
  OpenFd(fd, FILE_READ_EA | FILE_WRITE_EA, &file);
  return Set(file, name, value, size, flags);
}

g_ssize XattrListPath(const char* path, bool follow, char* list, g_size size) {
  Opened file;
  OpenPath(path, follow, FILE_READ_EA, &file);
  return List(file, list, size);
}

g_ssize XattrListFd(int fd, char* list, g_size size) {
  Opened file;
  OpenFd(fd, FILE_READ_EA, &file);
  return List(file, list, size);
}

int XattrRemovePath(const char* path, bool follow, const char* name) {
  Opened file;
  OpenPath(path, follow, FILE_READ_EA | FILE_WRITE_EA, &file);
  return Remove(file, name);
}

int XattrRemoveFd(int fd, const char* name) {
  Opened file;
  OpenFd(fd, FILE_READ_EA | FILE_WRITE_EA, &file);
  return Remove(file, name);
}

}
