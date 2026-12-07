// Copyright 2026 Elixir Project Authors
// Licensed under the Apache License, Version 2.0
#include "elixir_runtime/mac_sign_in.h"

#include <windows.h>

#include <algorithm>
#include <charconv>
#include <iterator>
#include <system_error>
#include <utility>

#include "elixir_runtime/roblox_session_store.h"

namespace elixir::runtime {
namespace {

constexpr std::string_view kSessionName = ".ROBLOSECURITY";
constexpr std::string_view kSessionPrefix = ".ROBLOSECURITY=";
constexpr std::string_view kSessionDomain = "roblox.com";
constexpr std::size_t kLargestJarBytes = 4u * 1024 * 1024;
constexpr DWORD kShareAll = FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE;

void Wipe(std::string* value) {
  if (!value->empty()) SecureZeroMemory(value->data(), value->size());
  value->clear();
}

void Assign(std::string* target, std::string_view value) {
  Wipe(target);
  target->assign(value.data(), value.size());
}

struct Fields {
  std::string_view name;
  std::string_view value;
  std::string_view domain;
  std::string_view path;
  std::string_view secure;
  std::string_view expires;
  int count = 0;
};

Fields Split(std::string_view line) {
  Fields fields;
  std::string_view* const parts[] = {&fields.name, &fields.value,  &fields.domain,
                                     &fields.path, &fields.secure, &fields.expires};
  std::size_t start = 0;
  for (std::string_view* part : parts) {
    if (start > line.size()) break;
    std::size_t end = line.find('\t', start);
    if (end == std::string_view::npos) end = line.size();
    *part = line.substr(start, end - start);
    ++fields.count;
    start = end + 1;
  }
  return fields;
}

char Lower(char c) { return c >= 'A' && c <= 'Z' ? static_cast<char>(c - 'A' + 'a') : c; }

bool EqualsLower(std::string_view text, std::string_view lower) {
  return text.size() == lower.size() &&
         std::equal(text.begin(), text.end(), lower.begin(), [](char a, char b) { return Lower(a) == b; });
}

int DomainRank(std::string_view domain) {
  while (!domain.empty() && domain.front() == '.') domain.remove_prefix(1);
  if (EqualsLower(domain, kSessionDomain)) return 2;
  if (domain.size() <= kSessionDomain.size() + 1) return 0;
  const std::size_t tail = domain.size() - kSessionDomain.size();
  return domain[tail - 1] == '.' && EqualsLower(domain.substr(tail), kSessionDomain) ? 1 : 0;
}

bool IsSessionLine(std::string_view line) {
  const Fields fields = Split(line);
  if (fields.name != kSessionName) return false;
  return fields.count < 3 || DomainRank(fields.domain) > 0;
}

template <typename Each>
void ForEachLine(std::string_view jar, Each&& each) {
  std::size_t start = 0;
  while (start < jar.size()) {
    std::size_t end = jar.find('\n', start);
    if (end == std::string_view::npos) end = jar.size();
    std::string_view line = jar.substr(start, end - start);
    if (!line.empty() && line.back() == '\r') line.remove_suffix(1);
    if (!line.empty()) each(line);
    start = end + 1;
  }
}

enum class JarRead {
  kRead,
  kMissing,
  kUnavailable,
};

JarRead ReadJar(const std::filesystem::path& file, std::string* text) {
  Wipe(text);
  const HANDLE handle =
      CreateFileW(file.c_str(), GENERIC_READ, kShareAll, nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
  if (handle == INVALID_HANDLE_VALUE) {
    const DWORD error = GetLastError();
    return error == ERROR_FILE_NOT_FOUND || error == ERROR_PATH_NOT_FOUND ? JarRead::kMissing : JarRead::kUnavailable;
  }
  LARGE_INTEGER size{};
  bool ok = GetFileSizeEx(handle, &size) != 0 && size.QuadPart >= 0 &&
            static_cast<unsigned long long>(size.QuadPart) <= kLargestJarBytes;
  std::size_t done = 0;
  if (ok) {
    text->resize(static_cast<std::size_t>(size.QuadPart));
    while (done < text->size()) {
      DWORD got = 0;
      if (!ReadFile(handle, text->data() + done, static_cast<DWORD>(text->size() - done), &got, nullptr)) {
        ok = false;
        break;
      }
      if (got == 0) break;
      done += got;
    }
  }
  CloseHandle(handle);
  if (!ok) {
    Wipe(text);
    return JarRead::kUnavailable;
  }
  text->resize(done);
  return JarRead::kRead;
}

bool WriteJar(const std::filesystem::path& file, std::string_view text) {
  std::error_code error;
  std::filesystem::create_directories(file.parent_path(), error);
  std::filesystem::path partial = file;
  partial += L".elixir";
  const HANDLE handle =
      CreateFileW(partial.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
  if (handle == INVALID_HANDLE_VALUE) return false;
  DWORD written = 0;
  const bool complete = text.empty() || (WriteFile(handle, text.data(), static_cast<DWORD>(text.size()), &written,
                                                   nullptr) != 0 &&
                                         written == text.size());
  CloseHandle(handle);
  if (!complete ||
      !MoveFileExW(partial.c_str(), file.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) {
    DeleteFileW(partial.c_str());
    return false;
  }
  return true;
}

bool FileExists(const std::filesystem::path& file) {
  if (file.empty()) return false;
  const DWORD attributes = GetFileAttributesW(file.c_str());
  return attributes != INVALID_FILE_ATTRIBUTES && (attributes & FILE_ATTRIBUTE_DIRECTORY) == 0;
}

}

std::filesystem::path MacCookieFile(const std::filesystem::path& prefix) {
  return prefix / L"root" / L"Users" / kMacGuestUser / L"Library" / L"Cookies" / kMacCookieFileName;
}

bool MacSessionInJar(std::string_view jar, long long now_seconds, std::string* credential) {
  std::string_view best;
  int best_rank = 0;
  ForEachLine(jar, [&](std::string_view line) {
    const Fields fields = Split(line);
    if (fields.count < 6 || fields.name != kSessionName || fields.value.empty()) return;
    const int rank = DomainRank(fields.domain);
    if (rank <= best_rank) return;
    long long expires = 0;
    const char* const end = fields.expires.data() + fields.expires.size();
    const auto parsed = std::from_chars(fields.expires.data(), end, expires);
    if (parsed.ec != std::errc() || parsed.ptr != end || expires <= now_seconds) return;
    best = fields.value;
    best_rank = rank;
  });
  if (best_rank == 0) return false;
  std::string found;
  found.reserve(kSessionPrefix.size() + best.size());
  found.append(kSessionPrefix);
  found.append(best);
  const bool canonical = RobloxSessionStore::IsCanonical(found);
  if (canonical && credential != nullptr) Assign(credential, found);
  Wipe(&found);
  return canonical;
}

std::string MacJarWithSession(std::string_view jar, std::string_view credential, long long expires_seconds) {
  std::string out;
  out.reserve(jar.size() + credential.size() + 64);
  ForEachLine(jar, [&](std::string_view line) {
    if (IsSessionLine(line)) return;
    out.append(line);
    out.push_back('\n');
  });
  if (RobloxSessionStore::IsCanonical(credential)) {
    out.append(kSessionName);
    out.push_back('\t');
    out.append(credential.substr(kSessionPrefix.size()));
    out.push_back('\t');
    out.append(kSessionDomain);
    out.append("\t/\t1\t");
    out.append(std::to_string(expires_seconds));
    out.push_back('\n');
  }
  return out;
}

std::string MacJarWithoutSession(std::string_view jar) { return MacJarWithSession(jar, {}, 0); }

std::unique_ptr<MacSignIn> MacSignIn::Start(Options options) {
  if (options.store == nullptr || options.cookie_file.empty()) return nullptr;
  std::unique_ptr<MacSignIn> sign_in(new MacSignIn());
  sign_in->cookie_file_ = std::move(options.cookie_file);
  sign_in->marker_file_ = std::move(options.marker_file);
  sign_in->store_ = options.store;
  sign_in->log_ = options.identity.log;
  sign_in->now_seconds_ = options.identity.now_seconds;
  sign_in->poll_ = options.poll;
  sign_in->quiet_polls_before_signed_out_ = std::max(1, options.quiet_polls_before_signed_out);
  options.identity.store = std::move(options.store);
  sign_in->identity_ = SignInIdentity::Start(std::move(options.identity));
  if (sign_in->identity_ == nullptr) {
    sign_in->Note("sign-in: the account lookup is unavailable (its thread could not be started)");
  }
  sign_in->Prepare();
  if (sign_in->identity_ != nullptr) {
    try {
      sign_in->watcher_ = std::thread([self = sign_in.get()] { self->Watch(); });
    } catch (const std::system_error&) {
      sign_in->Note("sign-in: a sign-in made in this window is only saved when Roblox closes");
    }
  }
  return sign_in;
}

MacSignIn::~MacSignIn() { Finish(); }

void MacSignIn::Note(const std::string& line) const {
  if (!log_) return;
  try {
    log_(line);
  } catch (...) {
  }
}

long long MacSignIn::Now() const {
  if (now_seconds_) return now_seconds_();
  return static_cast<long long>(
      std::chrono::duration_cast<std::chrono::seconds>(std::chrono::system_clock::now().time_since_epoch()).count());
}

void MacSignIn::Prepare() {
  std::string jar;
  const JarRead read = ReadJar(cookie_file_, &jar);
  const bool signed_out_on_purpose = FileExists(marker_file_);
  std::string saved;
  const RobloxSessionStore::LoadResult loaded = store_->Load(&saved);
  if (read == JarRead::kUnavailable) {
    Note("sign-in: the Mac client's cookie file could not be read, so its sign-in is left as it is");
  } else if (loaded == RobloxSessionStore::LoadResult::kFound) {
    std::string next = MacJarWithSession(jar, saved, Now() + kMacRestoredSessionSeconds);
    if (WriteJar(cookie_file_, next)) {
      Assign(&last_, saved);
      if (identity_ != nullptr) {
        identity_->AcceptRestored(saved);
        static_cast<void>(identity_->Report(saved));
      }
      Note("sign-in: a saved Roblox session was restored");
    } else {
      Note("sign-in: the saved Roblox session could not be restored");
    }
    Wipe(&next);
  } else {
    const bool unreadable = loaded == RobloxSessionStore::LoadResult::kUnreadable;
    std::string own;
    if (!unreadable && !signed_out_on_purpose && identity_ != nullptr && MacSessionInJar(jar, Now(), &own)) {
      Assign(&last_, own);
      static_cast<void>(identity_->Report(own));
      Note("sign-in: the sign-in the Mac client already had is kept");
    } else {
      std::string next = MacJarWithoutSession(jar);
      const bool removed = next == jar || WriteJar(cookie_file_, next);
      Note(unreadable ? "sign-in: the saved Roblox session could not be read (another Windows account or PC); sign in "
                        "again"
                      : "sign-in: no saved Roblox session");
      if (!removed) Note("sign-in: an older sign-in could not be taken out of the Mac client's cookie file");
      Wipe(&next);
    }
    Wipe(&own);
  }
  if (signed_out_on_purpose) DeleteFileW(marker_file_.c_str());
  Wipe(&jar);
  Wipe(&saved);
}

MacSignIn::Seen MacSignIn::Look(std::string* credential) const {
  std::string jar;
  const JarRead read = ReadJar(cookie_file_, &jar);
  Seen seen = Seen::kNothing;
  if (read == JarRead::kUnavailable) {
    seen = Seen::kUnavailable;
  } else if (read == JarRead::kRead && MacSessionInJar(jar, Now(), credential)) {
    seen = Seen::kSession;
  }
  Wipe(&jar);
  return seen;
}

void MacSignIn::Take(Seen seen, const std::string& credential) {
  if (seen == Seen::kUnavailable || identity_ == nullptr) return;
  if (seen == Seen::kSession) {
    quiet_polls_ = 0;
    if (credential == last_) return;
    Assign(&last_, credential);
    static_cast<void>(identity_->Report(credential));
    return;
  }
  if (last_.empty()) {
    quiet_polls_ = 0;
    return;
  }
  if (++quiet_polls_ < quiet_polls_before_signed_out_) return;
  quiet_polls_ = 0;
  Wipe(&last_);
  identity_->ReportSignedOut();
}

void MacSignIn::Watch() {
  std::string credential;
  std::unique_lock<std::mutex> lock(mutex_);
  while (!stopping_) {
    wake_.wait_for(lock, poll_, [&] { return stopping_; });
    if (stopping_) break;
    lock.unlock();
    const Seen seen = Look(&credential);
    lock.lock();
    if (!stopping_) Take(seen, credential);
    Wipe(&credential);
  }
}

void MacSignIn::Finish() {
  {
    std::lock_guard<std::mutex> lock(mutex_);
    if (finished_) return;
    finished_ = true;
    stopping_ = true;
  }
  wake_.notify_all();
  if (watcher_.joinable()) watcher_.join();
  std::string jar;
  std::string credential;
  const bool read = ReadJar(cookie_file_, &jar) == JarRead::kRead;
  const bool session = read && MacSessionInJar(jar, Now(), &credential);
  if (session && identity_ != nullptr && credential != last_) static_cast<void>(identity_->Report(credential));
  const bool refused = session && identity_ != nullptr && identity_->Rejected(credential);
  if (identity_ != nullptr) identity_->Shutdown();
  if (session) {
    std::string sealed;
    const bool kept_sealed = store_->Load(&sealed) == RobloxSessionStore::LoadResult::kFound && sealed == credential;
    Wipe(&sealed);
    if (kept_sealed || refused) {
      std::string next = MacJarWithoutSession(jar);
      if (!WriteJar(cookie_file_, next)) {
        Note("sign-in: the sign-in stays in the Mac client's cookie file until the next start");
      }
      Wipe(&next);
    }
  }
  Wipe(&jar);
  Wipe(&credential);
  Wipe(&last_);
}

bool MacSignIn::WaitUntilIdle(std::chrono::milliseconds timeout) {
  return identity_ == nullptr || identity_->WaitUntilIdle(timeout);
}

}
