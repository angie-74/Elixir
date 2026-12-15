#include "graphics/dxil_provider.h"

#include <windows.h>
#include <bcrypt.h>
#include <winhttp.h>
#include <zlib.h>

#include <algorithm>
#include <array>
#include <cstring>
#include <memory>
#include <vector>

namespace elixir::graphics {
namespace {

namespace fs = std::filesystem;
using Bytes = std::vector<unsigned char>;
using Http = std::unique_ptr<void, decltype(&WinHttpCloseHandle)>;
using File = std::unique_ptr<void, decltype(&CloseHandle)>;

constexpr wchar_t kRelease[] = L"/microsoft/DirectXShaderCompiler/releases/download/v1.9.2609/dxc_2026_09_29.zip";
constexpr DWORD kArchiveSize = 32287592;
constexpr char kArchiveHash[] = "AD31B1FC8443175D204F77A611FDB3EF2EC42759BDC2F1167368DE24A4A7E7F1";

struct DeflatedFile {
  const wchar_t* name;
  DWORD offset;
  DWORD compressed;
  DWORD size;
  const char* hash;
};

constexpr DeflatedFile kFiles[] = {
    {L"LICENSE-MS.txt", 32280095, 5325, 13163, "734F72F239FE7B07B4C7203F294C1A7CE27095687278BAB7E56D630D7C672963"},
    {L"LICENSE-LLVM.txt", 32279125, 926, 1979, "729615317E28DD03907E46F0FC3B5E88F7853CEE61D1A1471D2749335516B46F"},
    {L"LICENCE-MIT.txt", 32278441, 638, 1093, "903DF5512F7D02609FED0C780A9B704F5A3EEB6E4D84EBE42A29845C81899A3C"},
    {L"dxil.dll", 21082466, 898128, 1995584, "64BE2368211D257A038A7D4EA6BB3E24C878EB8D588C7B8414FCCF759B69C2AC"},
};

using Payload = std::array<Bytes, std::size(kFiles)>;

class Sha256 {
 public:
  Sha256() {
    if (!BCRYPT_SUCCESS(BCryptCreateHash(BCRYPT_SHA256_ALG_HANDLE, &hash_, nullptr, 0, nullptr, 0, 0))) hash_ = nullptr;
  }

  ~Sha256() {
    if (hash_) BCryptDestroyHash(hash_);
  }

  Sha256(const Sha256&) = delete;
  Sha256& operator=(const Sha256&) = delete;

  bool Add(unsigned char* data, DWORD size) {
    return hash_ && BCRYPT_SUCCESS(BCryptHashData(hash_, data, size, 0));
  }

  bool Matches(const char* expected) {
    unsigned char digest[32];
    if (!hash_ || !BCRYPT_SUCCESS(BCryptFinishHash(hash_, digest, sizeof(digest), 0))) return false;
    constexpr char hex[] = "0123456789ABCDEF";
    for (auto byte : digest) {
      if (*expected++ != hex[byte >> 4] || *expected++ != hex[byte & 15]) return false;
    }
    return true;
  }

 private:
  BCRYPT_HASH_HANDLE hash_ = nullptr;
};

bool Cached(const fs::path& path, const DeflatedFile& file) {
  HANDLE handle = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_DELETE, nullptr,
                              OPEN_EXISTING, FILE_FLAG_OPEN_REPARSE_POINT | FILE_FLAG_SEQUENTIAL_SCAN, nullptr);
  if (handle == INVALID_HANDLE_VALUE) return false;
  File input(handle, CloseHandle);
  BY_HANDLE_FILE_INFORMATION info{};
  if (!GetFileInformationByHandle(handle, &info) ||
      (info.dwFileAttributes & (FILE_ATTRIBUTE_REPARSE_POINT | FILE_ATTRIBUTE_DIRECTORY)) ||
      info.nFileSizeHigh || info.nFileSizeLow != file.size) return false;
  Bytes buffer(std::min<DWORD>(file.size, 65536));
  Sha256 hash;
  DWORD remaining = file.size;
  while (remaining) {
    DWORD read = 0;
    if (!ReadFile(handle, buffer.data(), std::min<DWORD>(remaining, 65536), &read, nullptr) || !read ||
        !hash.Add(buffer.data(), read)) return false;
    remaining -= read;
  }
  return hash.Matches(file.hash);
}

bool Download(Payload& files, ULONGLONG deadline) {
  Http session(WinHttpOpen(L"Elixir", WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY, WINHTTP_NO_PROXY_NAME,
                           WINHTTP_NO_PROXY_BYPASS, 0), WinHttpCloseHandle);
  if (!session || !WinHttpSetTimeouts(session.get(), 4000, 6000, 6000, 8000)) return false;
  Http connection(WinHttpConnect(session.get(), L"github.com", INTERNET_DEFAULT_HTTPS_PORT, 0), WinHttpCloseHandle);
  if (!connection) return false;
  Http request(WinHttpOpenRequest(connection.get(), L"GET", kRelease, nullptr, WINHTTP_NO_REFERER,
                                  WINHTTP_DEFAULT_ACCEPT_TYPES, WINHTTP_FLAG_SECURE), WinHttpCloseHandle);
  DWORD redirects = 4;
  if (!request ||
      !WinHttpSetOption(request.get(), WINHTTP_OPTION_MAX_HTTP_AUTOMATIC_REDIRECTS, &redirects, sizeof(redirects)) ||
      !WinHttpSendRequest(request.get(), WINHTTP_NO_ADDITIONAL_HEADERS, 0, WINHTTP_NO_REQUEST_DATA, 0, 0, 0) ||
      !WinHttpReceiveResponse(request.get(), nullptr)) return false;
  DWORD status = 0;
  DWORD length = sizeof(status);
  if (!WinHttpQueryHeaders(request.get(), WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER,
                           WINHTTP_HEADER_NAME_BY_INDEX, &status, &length, WINHTTP_NO_HEADER_INDEX) ||
      status != HTTP_STATUS_OK) return false;

  Sha256 hash;
  Bytes buffer(65536);
  DWORD offset = 0;
  for (;;) {
    DWORD bytes = 0;
    if (GetTickCount64() >= deadline ||
        !WinHttpReadData(request.get(), buffer.data(), 65536, &bytes) || bytes > kArchiveSize - offset) return false;
    if (!bytes) break;
    if (!hash.Add(buffer.data(), bytes)) return false;
    for (size_t i = 0; i < files.size(); ++i) {
      const auto& file = kFiles[i];
      const auto begin = std::max(offset, file.offset);
      const auto end = std::min(offset + bytes, file.offset + file.compressed);
      if (begin < end) {
        if (files[i].empty()) files[i].resize(file.compressed);
        std::memcpy(files[i].data() + (begin - file.offset), buffer.data() + (begin - offset), end - begin);
      }
    }
    offset += bytes;
  }
  return offset == kArchiveSize && hash.Matches(kArchiveHash);
}

bool Expand(const DeflatedFile& file, Bytes& data) {
  if (data.size() != file.compressed) return false;
  Bytes output(file.size);
  z_stream stream{};
  stream.next_in = data.data();
  stream.avail_in = file.compressed;
  stream.next_out = output.data();
  stream.avail_out = file.size;
  if (inflateInit2(&stream, -MAX_WBITS) != Z_OK) return false;
  const auto result = inflate(&stream, Z_FINISH);
  inflateEnd(&stream);
  if (result != Z_STREAM_END || stream.total_in != file.compressed || stream.total_out != file.size) return false;
  Sha256 hash;
  if (!hash.Add(output.data(), file.size) || !hash.Matches(file.hash)) return false;
  data.swap(output);
  return true;
}

bool Publish(const fs::path& path, const Bytes& contents) {
  auto temporary = path;
  temporary += L".tmp-" + std::to_wstring(GetCurrentProcessId()) + L"-" + std::to_wstring(GetTickCount64());
  HANDLE handle = CreateFileW(temporary.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_NEW, FILE_ATTRIBUTE_NORMAL, nullptr);
  if (handle == INVALID_HANDLE_VALUE) return false;
  DWORD written = 0;
  const bool complete = WriteFile(handle, contents.data(), static_cast<DWORD>(contents.size()), &written, nullptr) &&
                        written == contents.size() && FlushFileBuffers(handle);
  CloseHandle(handle);
  if (complete && MoveFileExW(temporary.c_str(), path.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) {
    return true;
  }
  DeleteFileW(temporary.c_str());
  return false;
}

bool Fail(std::string* error, const char* message) {
  if (error) *error = message;
  return false;
}

}

bool PrepareDxil(const fs::path& directory, std::string* error) noexcept {
  try {
    if (error) error->clear();
    const DWORD attributes = GetFileAttributesW(directory.c_str());
    if (!directory.is_absolute() || attributes == INVALID_FILE_ATTRIBUTES ||
        !(attributes & FILE_ATTRIBUTE_DIRECTORY) || (attributes & FILE_ATTRIBUTE_REPARSE_POINT)) {
      return Fail(error, "The DirectX renderer folder is unavailable.");
    }
    const auto valid = [&] {
      return std::all_of(std::begin(kFiles), std::end(kFiles), [&](const auto& file) {
        return Cached(directory / file.name, file);
      });
    };
    if (valid()) return true;

    const auto lock_path = directory / L"dxil.lock";
    const auto deadline = GetTickCount64() + 90000;
    File lock(nullptr, CloseHandle);
    for (;;) {
      HANDLE handle = CreateFileW(lock_path.c_str(), GENERIC_WRITE | DELETE, 0, nullptr, OPEN_ALWAYS,
                                  FILE_FLAG_DELETE_ON_CLOSE | FILE_FLAG_OPEN_REPARSE_POINT, nullptr);
      if (handle != INVALID_HANDLE_VALUE) {
        lock.reset(handle);
        break;
      }
      if (GetLastError() != ERROR_SHARING_VIOLATION || GetTickCount64() >= deadline) {
        return Fail(error, "Could not lock the DirectX renderer folder.");
      }
      Sleep(100);
    }
    if (valid()) return true;
    for (const auto& file : kFiles) {
      const auto flags = GetFileAttributesW((directory / file.name).c_str());
      if (flags != INVALID_FILE_ATTRIBUTES && (flags & (FILE_ATTRIBUTE_REPARSE_POINT | FILE_ATTRIBUTE_DIRECTORY))) {
        return Fail(error, "A DirectX renderer file has an invalid path.");
      }
    }
    Payload files;
    if (!Download(files, deadline)) return Fail(error, "Could not download and verify Microsoft's DirectX shader tools.");
    for (size_t i = 0; i < files.size(); ++i) {
      if (!Expand(kFiles[i], files[i])) return Fail(error, "Microsoft's DirectX shader files failed verification.");
    }
    for (size_t i = 0; i < files.size(); ++i) {
      const auto path = directory / kFiles[i].name;
      if (!Cached(path, kFiles[i]) && !Publish(path, files[i])) return Fail(error, "Could not save the DirectX shader files.");
    }
    return valid() || Fail(error, "Could not verify the DirectX renderer cache.");
  } catch (...) {
    if (error) error->clear();
    return false;
  }
}

}
