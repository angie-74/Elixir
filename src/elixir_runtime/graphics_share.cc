// Copyright 2026 Elixir Project Authors
// Licensed under the Apache License, Version 2.0
#include "elixir_runtime/graphics_share.h"

#include <windows.h>
#include <pdh.h>
#include <pdhmsg.h>
#include <tlhelp32.h>

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdio>
#include <cwctype>
#include <iterator>
#include <map>
#include <mutex>
#include <utility>

namespace elixir::runtime {
namespace {

constexpr wchar_t kCounterPath[] = L"\\GPU Engine(*)\\Utilization Percentage";
constexpr wchar_t kProcessMark[] = L"pid_";
constexpr wchar_t kCardMark[] = L"_luid_";
constexpr wchar_t kCardEnd[] = L"_phys_";
constexpr wchar_t kEngineMark[] = L"_engtype_";
constexpr char kDrawingEngine[] = "3D";

using OpenQueryFn = LONG(WINAPI*)(const wchar_t*, DWORD_PTR, PDH_HQUERY*);
using AddCounterFn = LONG(WINAPI*)(PDH_HQUERY, const wchar_t*, DWORD_PTR, PDH_HCOUNTER*);
using CollectFn = LONG(WINAPI*)(PDH_HQUERY);
using CounterArrayFn = LONG(WINAPI*)(PDH_HCOUNTER, DWORD, DWORD*, DWORD*, PDH_FMT_COUNTERVALUE_ITEM_W*);
using CloseQueryFn = LONG(WINAPI*)(PDH_HQUERY);

template <typename Function>
Function Symbol(HMODULE library, const char* name) {
  return reinterpret_cast<Function>(reinterpret_cast<void*>(GetProcAddress(library, name)));
}

std::string Narrow(const std::wstring& text) {
  std::string out;
  for (const wchar_t unit : text) {
    out.push_back(unit >= 0x20 && unit < 0x7F ? static_cast<char>(unit) : '?');
  }
  return out;
}

int Whole(double percent) { return static_cast<int>(std::lround(std::max(0.0, percent))); }

void KeepTheLargest(std::vector<GraphicsProgramUse>* programs) {
  std::sort(programs->begin(), programs->end(), [](const GraphicsProgramUse& a, const GraphicsProgramUse& b) {
    return a.percent != b.percent ? a.percent > b.percent : a.name < b.name;
  });
  if (programs->size() > kGraphicsShareMostNames) programs->resize(kGraphicsShareMostNames);
}

std::map<std::uint32_t, std::string> RunningPrograms() {
  std::map<std::uint32_t, std::string> names;
  const HANDLE snapshot = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
  if (snapshot == INVALID_HANDLE_VALUE) return names;
  PROCESSENTRY32W entry{};
  entry.dwSize = sizeof(entry);
  if (Process32FirstW(snapshot, &entry)) {
    do {
      names[entry.th32ProcessID] = GraphicsProgramName(entry.szExeFile);
    } while (Process32NextW(snapshot, &entry));
  }
  CloseHandle(snapshot);
  return names;
}

}

bool ParseGraphicsEngineInstance(const std::wstring& instance, GraphicsEngineUse* use) {
  if (use == nullptr || instance.compare(0, std::size(kProcessMark) - 1, kProcessMark) != 0) return false;
  std::size_t at = std::size(kProcessMark) - 1;
  std::uint64_t process = 0;
  std::size_t digits = 0;
  while (at < instance.size() && instance[at] >= L'0' && instance[at] <= L'9' && digits < 10) {
    process = process * 10 + static_cast<std::uint64_t>(instance[at] - L'0');
    ++at;
    ++digits;
  }
  if (digits == 0 || process > 0xFFFFFFFFull) return false;
  if (instance.compare(at, std::size(kCardMark) - 1, kCardMark) != 0) return false;
  const std::size_t card_from = at + std::size(kCardMark) - 1;
  const std::size_t card_to = instance.find(kCardEnd, card_from);
  const std::size_t engine_at = instance.rfind(kEngineMark);
  if (card_to == std::wstring::npos || card_to == card_from || engine_at == std::wstring::npos || engine_at < card_to) {
    return false;
  }
  const std::size_t engine_from = engine_at + std::size(kEngineMark) - 1;
  if (engine_from >= instance.size()) return false;
  use->process_id = static_cast<std::uint32_t>(process);
  use->card = Narrow(instance.substr(card_from, card_to - card_from));
  use->engine = Narrow(instance.substr(engine_from));
  return true;
}

std::string GraphicsProgramName(const std::wstring& file_name) {
  std::wstring name = file_name;
  const std::size_t slash = name.find_last_of(L"\\/");
  if (slash != std::wstring::npos) name.erase(0, slash + 1);
  if (name.size() > 4) {
    std::wstring ending = name.substr(name.size() - 4);
    for (wchar_t& unit : ending) unit = static_cast<wchar_t>(towlower(unit));
    if (ending == L".exe") name.erase(name.size() - 4);
  }
  if (name.size() > kGraphicsShareNameLength) name.erase(kGraphicsShareNameLength);
  return Narrow(name);
}

GraphicsShare SumGraphicsShare(const std::vector<GraphicsEngineUse>& uses, std::uint32_t own_process,
                               const std::function<std::string(std::uint32_t)>& name_of) {
  GraphicsShare share;
  std::map<std::string, double> own_by_card;
  std::map<std::string, double> all_by_card;
  for (const GraphicsEngineUse& use : uses) {
    if (use.engine != kDrawingEngine || !(use.percent > 0.0)) continue;
    all_by_card[use.card] += use.percent;
    if (use.process_id == own_process) own_by_card[use.card] += use.percent;
  }
  if (all_by_card.empty()) return share;
  const std::map<std::string, double>& chosen_from = own_by_card.empty() ? all_by_card : own_by_card;
  std::string card;
  double most = -1.0;
  for (const auto& item : chosen_from) {
    if (item.second > most) {
      most = item.second;
      card = item.first;
    }
  }
  std::map<std::string, double> by_name;
  for (const GraphicsEngineUse& use : uses) {
    if (use.engine != kDrawingEngine || use.card != card || !(use.percent > 0.0)) continue;
    if (use.process_id == own_process) {
      share.own += use.percent;
      continue;
    }
    share.others += use.percent;
    std::string name = name_of ? name_of(use.process_id) : std::string();
    if (name.empty()) name = "a program";
    by_name[name] += use.percent;
  }
  for (const auto& item : by_name) {
    if (item.second >= kGraphicsShareNamedFrom) share.largest.push_back(GraphicsProgramUse{item.first, item.second});
  }
  KeepTheLargest(&share.largest);
  share.known = true;
  return share;
}

GraphicsShare AverageGraphicsShare(const std::vector<GraphicsShare>& shares) {
  GraphicsShare average;
  std::map<std::string, double> by_name;
  double count = 0.0;
  for (const GraphicsShare& share : shares) {
    if (!share.known) continue;
    count += 1.0;
    average.own += share.own;
    average.others += share.others;
    for (const GraphicsProgramUse& program : share.largest) by_name[program.name] += program.percent;
  }
  if (count == 0.0) return average;
  average.own /= count;
  average.others /= count;
  for (const auto& item : by_name) {
    const double percent = item.second / count;
    if (percent >= kGraphicsShareNamedFrom) average.largest.push_back(GraphicsProgramUse{item.first, percent});
  }
  KeepTheLargest(&average.largest);
  average.known = true;
  return average;
}

std::string GraphicsShareReport(const GraphicsShare& share) {
  if (!share.known) return std::string();
  char text[96];
  std::snprintf(text, sizeof(text), "graphics card: %d%% of its time went to this game and %d%% to other programs",
                Whole(share.own), Whole(share.others));
  std::string report = text;
  if (!share.largest.empty()) {
    report += " (";
    for (std::size_t i = 0; i < share.largest.size(); ++i) {
      if (i != 0) report += ", ";
      report += share.largest[i].name + " " + std::to_string(Whole(share.largest[i].percent)) + "%";
    }
    report += ")";
  }
  return report;
}

class GraphicsShareMeter::Impl {
 public:
  ~Impl() { Stop(); }

  void Start(unsigned interval_ms) {
    if (thread_ != nullptr) return;
    interval_ms_ = interval_ms < 100 ? 100 : interval_ms;
    stop_ = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    if (stop_ == nullptr) return;
    thread_ = CreateThread(nullptr, 256 * 1024, &Impl::ThreadEntry, this, STACK_SIZE_PARAM_IS_A_RESERVATION, nullptr);
    if (thread_ == nullptr) {
      CloseHandle(stop_);
      stop_ = nullptr;
      return;
    }
    SetThreadPriority(thread_, THREAD_PRIORITY_LOWEST);
  }

  void Stop() {
    if (thread_ == nullptr) return;
    SetEvent(stop_);
    WaitForSingleObject(thread_, INFINITE);
    CloseHandle(thread_);
    CloseHandle(stop_);
    thread_ = nullptr;
    stop_ = nullptr;
  }

  std::string Take() {
    std::lock_guard<std::mutex> lock(mutex_);
    std::string taken;
    taken.swap(report_);
    return taken;
  }

  std::vector<GraphicsShare> TakeShares() {
    std::lock_guard<std::mutex> lock(mutex_);
    std::vector<GraphicsShare> taken;
    taken.swap(shares_);
    return taken;
  }

  std::uint64_t reports() const { return reports_.load(); }

 private:
  static DWORD WINAPI ThreadEntry(void* self) {
    static_cast<Impl*>(self)->Run();
    return 0;
  }

  void Run() {
    const HMODULE library = LoadLibraryExW(L"pdh.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
    if (library == nullptr) return;
    const auto open = Symbol<OpenQueryFn>(library, "PdhOpenQueryW");
    const auto add = Symbol<AddCounterFn>(library, "PdhAddEnglishCounterW");
    const auto collect = Symbol<CollectFn>(library, "PdhCollectQueryData");
    const auto read = Symbol<CounterArrayFn>(library, "PdhGetFormattedCounterArrayW");
    const auto close = Symbol<CloseQueryFn>(library, "PdhCloseQuery");
    PDH_HQUERY query = nullptr;
    PDH_HCOUNTER counter = nullptr;
    if (open == nullptr || add == nullptr || collect == nullptr || read == nullptr || close == nullptr ||
        open(nullptr, 0, &query) != ERROR_SUCCESS) {
      FreeLibrary(library);
      return;
    }
    if (add(query, kCounterPath, 0, &counter) == ERROR_SUCCESS) {
      collect(query);
      std::vector<unsigned char> buffer;
      while (WaitForSingleObject(stop_, interval_ms_) == WAIT_TIMEOUT) {
        if (collect(query) != ERROR_SUCCESS) continue;
        DWORD bytes = 0;
        DWORD count = 0;
        if (read(counter, PDH_FMT_DOUBLE, &bytes, &count, nullptr) != static_cast<LONG>(PDH_MORE_DATA) || bytes == 0) {
          continue;
        }
        buffer.resize(bytes);
        auto* items = reinterpret_cast<PDH_FMT_COUNTERVALUE_ITEM_W*>(buffer.data());
        if (read(counter, PDH_FMT_DOUBLE, &bytes, &count, items) != ERROR_SUCCESS) continue;
        std::vector<GraphicsEngineUse> uses;
        for (DWORD i = 0; i < count; ++i) {
          const DWORD state = items[i].FmtValue.CStatus;
          if (state != PDH_CSTATUS_VALID_DATA && state != PDH_CSTATUS_NEW_DATA) continue;
          GraphicsEngineUse use;
          if (items[i].szName == nullptr || !ParseGraphicsEngineInstance(items[i].szName, &use)) continue;
          use.percent = items[i].FmtValue.doubleValue;
          if (use.percent > 0.0) uses.push_back(std::move(use));
        }
        const std::map<std::uint32_t, std::string> names = RunningPrograms();
        const GraphicsShare share = SumGraphicsShare(uses, GetCurrentProcessId(), [&names](std::uint32_t process) {
          const auto found = names.find(process);
          return found == names.end() ? std::string() : found->second;
        });
        std::string report = GraphicsShareReport(share);
        if (report.empty()) continue;
        std::lock_guard<std::mutex> lock(mutex_);
        report_ = std::move(report);
        if (shares_.size() >= kGraphicsSharesKept) shares_.erase(shares_.begin());
        shares_.push_back(share);
        reports_.fetch_add(1);
      }
    }
    close(query);
    FreeLibrary(library);
  }

  HANDLE thread_ = nullptr;
  HANDLE stop_ = nullptr;
  unsigned interval_ms_ = 10000;
  std::mutex mutex_;
  std::string report_;
  std::vector<GraphicsShare> shares_;
  std::atomic<std::uint64_t> reports_{0};
};

GraphicsShareMeter::GraphicsShareMeter() : impl_(std::make_unique<Impl>()) {}
GraphicsShareMeter::~GraphicsShareMeter() = default;

void GraphicsShareMeter::Start(unsigned interval_ms) { impl_->Start(interval_ms); }
void GraphicsShareMeter::Stop() { impl_->Stop(); }
std::string GraphicsShareMeter::TakeReport() { return impl_->Take(); }
std::vector<GraphicsShare> GraphicsShareMeter::TakeShares() { return impl_->TakeShares(); }
std::uint64_t GraphicsShareMeter::reports() const { return impl_->reports(); }

}
