#include "elixir_runtime/server_region.h"

#include <windows.h>
#include <winhttp.h>

#include <algorithm>
#include <array>
#include <chrono>
#include <deque>
#include <memory>
#include <system_error>

#include <nlohmann/json.hpp>

#include "elixir_runtime/activity_journal.h"

namespace elixir::runtime {
namespace {

using Clock = std::chrono::steady_clock;
using Http = std::unique_ptr<void, decltype(&WinHttpCloseHandle)>;
constexpr std::size_t kMaxReply = 64 * 1024;

std::string FetchDetails(std::int64_t place, const std::string& job) {
  const auto path = L"/v1/servers/details?place_id=" + std::to_wstring(place) + L"&server_ids=" +
                    std::wstring(job.begin(), job.end());
  Http session(WinHttpOpen(L"Elixir/" ELIXIR_VERSION, WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY, WINHTTP_NO_PROXY_NAME,
                           WINHTTP_NO_PROXY_BYPASS, 0), WinHttpCloseHandle);
  if (!session || !WinHttpSetTimeouts(session.get(), 1500, 1500, 1500, 1500)) return {};
  Http server(WinHttpConnect(session.get(), L"apis.rovalra.com", INTERNET_DEFAULT_HTTPS_PORT, 0), WinHttpCloseHandle);
  if (!server) return {};
  Http request(WinHttpOpenRequest(server.get(), L"GET", path.c_str(), nullptr, WINHTTP_NO_REFERER,
                                  WINHTTP_DEFAULT_ACCEPT_TYPES, WINHTTP_FLAG_SECURE), WinHttpCloseHandle);
  DWORD disabled = WINHTTP_DISABLE_COOKIES | WINHTTP_DISABLE_AUTHENTICATION | WINHTTP_DISABLE_REDIRECTS;
  const auto deadline = Clock::now() + std::chrono::seconds(6);
  if (!request || !WinHttpSetOption(request.get(), WINHTTP_OPTION_DISABLE_FEATURE, &disabled, sizeof(disabled)) ||
      !WinHttpSendRequest(request.get(), WINHTTP_NO_ADDITIONAL_HEADERS, 0, WINHTTP_NO_REQUEST_DATA, 0, 0, 0) ||
      !WinHttpReceiveResponse(request.get(), nullptr)) return {};
  DWORD status = 0;
  DWORD size = sizeof(status);
  if (!WinHttpQueryHeaders(request.get(), WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER,
                           WINHTTP_HEADER_NAME_BY_INDEX, &status, &size, WINHTTP_NO_HEADER_INDEX) ||
      status != HTTP_STATUS_OK) return {};
  std::array<char, 4096> buffer;
  std::string body;
  while (Clock::now() < deadline) {
    DWORD bytes = 0;
    if (!WinHttpReadData(request.get(), buffer.data(), static_cast<DWORD>(buffer.size()), &bytes) ||
        body.size() + bytes > kMaxReply) return {};
    if (bytes == 0) return body;
    body.append(buffer.data(), bytes);
  }
  return {};
}

std::wstring Location(const std::string& body, const std::string& job) {
  using Json = nlohmann::json;
  if (body.empty() || body.size() > kMaxReply) return {};
  const auto reply = Json::parse(body, nullptr, false);
  if (!reply.is_object() || !reply.contains("status") || reply["status"] != "success" ||
      !reply.contains("servers") || !reply["servers"].is_array()) return {};
  for (const auto& server : reply["servers"]) {
    if (!server.is_object() || !server.contains("server_id") || server["server_id"] != job) continue;
    std::array<std::wstring, 3> fields;
    std::wstring result;
    std::size_t count = 0;
    for (const auto key : {"city", "region", "country"}) {
      const auto it = server.find(key);
      if (it == server.end() || !it->is_string()) continue;
      const auto& text = it->get_ref<const std::string&>();
      if (text.empty() || text.size() > 128 || text == "Unknown" ||
          std::any_of(text.begin(), text.end(), [](unsigned char c) { return c < 32 || c == 127 || c == ':'; }) ||
          text.find_first_not_of(" 0123456789.") == std::string::npos) continue;
      std::wstring field(text.size(), L'\0');
      const int length = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, text.data(), static_cast<int>(text.size()),
                                             field.data(), static_cast<int>(field.size()));
      if (length <= 0) continue;
      field.resize(length);
      if (std::find(fields.begin(), fields.end(), field) != fields.end()) continue;
      fields[count++] = field;
      if (!result.empty()) result += L", ";
      result += field;
    }
    return result;
  }
  return {};
}

}

ServerRegion::ServerRegion(Fetch fetch) : fetch_(fetch ? std::move(fetch) : FetchDetails) {}

ServerRegion::~ServerRegion() {
  {
    std::lock_guard<std::mutex> lock(mutex_);
    stopping_ = true;
  }
  changed_.notify_one();
  if (worker_.joinable()) worker_.join();
}

void ServerRegion::Joined(std::int64_t place, const std::string& job) {
  if (place <= 0 || !IsServerId(job) || job == "00000000-0000-0000-0000-000000000000") {
    Clear();
    return;
  }
  std::lock_guard<std::mutex> lock(mutex_);
  if (target_.first == place && target_.second == job) return;
  if (!worker_.joinable()) {
    try {
      worker_ = std::thread(&ServerRegion::Run, this);
    } catch (const std::system_error&) {
      return;
    }
  }
  target_ = {place, job};
  current_.clear();
  pending_ = true;
  changed_.notify_one();
}

void ServerRegion::Clear() {
  std::lock_guard<std::mutex> lock(mutex_);
  target_ = {};
  current_.clear();
  pending_ = false;
}

std::wstring ServerRegion::Current() const {
  std::lock_guard<std::mutex> lock(mutex_);
  return current_;
}

void ServerRegion::Run() {
  struct Entry {
    Server server;
    std::wstring location;
    Clock::time_point saved;
  };
  std::deque<Entry> cache;
  std::unique_lock<std::mutex> lock(mutex_);
  while (!stopping_) {
    changed_.wait(lock, [this] { return stopping_ || pending_; });
    if (stopping_) break;
    const auto now = Clock::now();
    while (!cache.empty() && now - cache.front().saved >= std::chrono::minutes(1)) cache.pop_front();
    const auto known = std::find_if(cache.begin(), cache.end(), [this](const Entry& entry) {
      return entry.server == target_;
    });
    if (known != cache.end()) {
      current_ = known->location;
      pending_ = false;
      continue;
    }
    if (!cache.empty() && now < cache.back().saved + std::chrono::seconds(1)) {
      changed_.wait_until(lock, cache.back().saved + std::chrono::seconds(1));
      continue;
    }
    auto target = target_;
    pending_ = false;
    lock.unlock();
    std::wstring location;
    try {
      location = Location(fetch_(target.first, target.second), target.second);
    } catch (...) {
    }
    lock.lock();
    if (target == target_) current_ = location;
    cache.push_back({std::move(target), std::move(location), Clock::now()});
  }
}

}
