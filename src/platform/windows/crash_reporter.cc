// Copyright 2026 Elixir Project Authors
// Licensed under the Apache License, Version 2.0
#include "platform/windows/crash_reporter.h"
#include "platform/windows/guest_unwind_barrier.h"

#include <windows.h>
#include <dbghelp.h>
#include <tlhelp32.h>

#include <algorithm>
#include <atomic>
#include <csignal>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <exception>
#include <mutex>
#include <string>
#include <vector>

namespace elixir::platform {
namespace {

std::mutex g_lock;
CrashReporterOptions g_options;
bool g_installed = false;
std::atomic<bool> g_reports_wanted{false};
LPTOP_LEVEL_EXCEPTION_FILTER g_previous_filter = nullptr;

std::string ThreadLabel(HANDLE thread) {
  using GetThreadDescriptionFn = HRESULT(WINAPI*)(HANDLE, PWSTR*);
  static const auto get_description = reinterpret_cast<GetThreadDescriptionFn>(
      reinterpret_cast<void*>(GetProcAddress(GetModuleHandleW(L"kernelbase.dll"), "GetThreadDescription")));
  if (get_description == nullptr) return {};
  PWSTR wide = nullptr;
  if (FAILED(get_description(thread, &wide)) || wide == nullptr) return {};
  char narrow[192] = {};
  if (wide[0] != L'\0') WideCharToMultiByte(CP_UTF8, 0, wide, -1, narrow, sizeof(narrow) - 1, nullptr, nullptr);
  LocalFree(wide);
  return narrow[0] != '\0' ? std::string(" \"") + narrow + "\"" : std::string();
}

std::string ThreadLabelOf(DWORD thread_id) {
  const HANDLE thread = OpenThread(THREAD_QUERY_LIMITED_INFORMATION, FALSE, thread_id);
  if (thread == nullptr) return {};
  std::string label = ThreadLabel(thread);
  CloseHandle(thread);
  return label;
}

std::string FormatReport(const EXCEPTION_POINTERS* pointers, DWORD thread_id);

const char* ExceptionName(DWORD code) {
  switch (code) {
    case EXCEPTION_ACCESS_VIOLATION: return "EXCEPTION_ACCESS_VIOLATION";
    case EXCEPTION_IN_PAGE_ERROR: return "EXCEPTION_IN_PAGE_ERROR";
    case EXCEPTION_ILLEGAL_INSTRUCTION: return "EXCEPTION_ILLEGAL_INSTRUCTION";
    case EXCEPTION_PRIV_INSTRUCTION: return "EXCEPTION_PRIV_INSTRUCTION";
    case EXCEPTION_INT_DIVIDE_BY_ZERO: return "EXCEPTION_INT_DIVIDE_BY_ZERO";
    case EXCEPTION_INT_OVERFLOW: return "EXCEPTION_INT_OVERFLOW";
    case EXCEPTION_STACK_OVERFLOW: return "EXCEPTION_STACK_OVERFLOW";
    case EXCEPTION_BREAKPOINT: return "EXCEPTION_BREAKPOINT";
    case EXCEPTION_SINGLE_STEP: return "EXCEPTION_SINGLE_STEP";
    case EXCEPTION_DATATYPE_MISALIGNMENT: return "EXCEPTION_DATATYPE_MISALIGNMENT";
    case EXCEPTION_FLT_DIVIDE_BY_ZERO: return "EXCEPTION_FLT_DIVIDE_BY_ZERO";
    case EXCEPTION_FLT_INVALID_OPERATION: return "EXCEPTION_FLT_INVALID_OPERATION";
    case 0xC0000602: return "STATUS_FAIL_FAST_EXCEPTION";
    case 0xC0000409: return "STATUS_STACK_BUFFER_OVERRUN";
    case 0xE06D7363: return "C++ exception";
    default: return "unknown exception";
  }
}

void Append(std::string& out, const char* format, ...) {
  char buffer[512];
  va_list args;
  va_start(args, format);
  const int written = std::vsnprintf(buffer, sizeof(buffer), format, args);
  va_end(args);
  if (written > 0) out.append(buffer, static_cast<std::size_t>(written < 511 ? written : 511));
}

bool IsExecutable(std::uintptr_t address) {
  MEMORY_BASIC_INFORMATION info{};
  if (address < 0x10000 || VirtualQuery(reinterpret_cast<void*>(address), &info, sizeof(info)) == 0) return false;
  if (info.State != MEM_COMMIT) return false;
  const DWORD protect = info.Protect & 0xff;
  return protect == PAGE_EXECUTE || protect == PAGE_EXECUTE_READ || protect == PAGE_EXECUTE_READWRITE ||
         protect == PAGE_EXECUTE_WRITECOPY;
}

std::string Describe(std::uintptr_t address, const Symbolizer& guest) {
  SymbolInfo info;
  if (guest && guest(address, &info)) {
    std::string out = info.module + "+0x";
    char hex[32];
    std::snprintf(hex, sizeof(hex), "%llx", static_cast<unsigned long long>(info.module_offset));
    out += hex;
    if (!info.symbol.empty()) {
      std::snprintf(hex, sizeof(hex), "%llx", static_cast<unsigned long long>(info.symbol_offset));
      out += " (" + info.symbol + "+0x" + hex + ")";
    }
    return out + " [guest]";
  }
  HMODULE module = nullptr;
  if (GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                         reinterpret_cast<LPCWSTR>(address), &module)) {
    wchar_t path[MAX_PATH];
    const DWORD length = GetModuleFileNameW(module, path, MAX_PATH);
    std::wstring wide(path, length);
    const std::size_t slash = wide.find_last_of(L"\\/");
    if (slash != std::wstring::npos) wide = wide.substr(slash + 1);
    char narrow[MAX_PATH * 3];
    WideCharToMultiByte(CP_UTF8, 0, wide.c_str(), -1, narrow, sizeof(narrow), nullptr, nullptr);
    char hex[32];
    std::snprintf(hex, sizeof(hex), "+0x%llx",
                  static_cast<unsigned long long>(address - reinterpret_cast<std::uintptr_t>(module)));
    return std::string(narrow) + hex + " [host]";
  }
  return IsExecutable(address) ? "<anonymous executable memory>" : "<unknown>";
}

std::wstring Timestamp() {
  SYSTEMTIME now;
  GetSystemTime(&now);
  wchar_t buffer[64];
  std::swprintf(buffer, 64, L"%04u%02u%02u-%02u%02u%02u-%03u", now.wYear, now.wMonth, now.wDay, now.wHour,
                now.wMinute, now.wSecond, now.wMilliseconds);
  return buffer;
}

bool EnsureDirectory(const std::wstring& directory) {
  if (directory.empty()) return false;
  std::wstring partial;
  for (std::size_t i = 0; i < directory.size(); ++i) {
    partial.push_back(directory[i]);
    if ((directory[i] == L'\\' || directory[i] == L'/') && partial.size() > 3) CreateDirectoryW(partial.c_str(), nullptr);
  }
  CreateDirectoryW(directory.c_str(), nullptr);
  return GetFileAttributesW(directory.c_str()) != INVALID_FILE_ATTRIBUTES;
}

std::atomic<DWORD> g_report_writer{0};
std::atomic<bool> g_fatal_reported{false};
constexpr int kReportTurnWaitMs = 10000;

struct ReportTurn {
  bool fatal;
  ~ReportTurn() {
    if (fatal) g_fatal_reported.store(true, std::memory_order_release);
    g_report_writer.store(0, std::memory_order_release);
  }
};

void WriteReport(EXCEPTION_POINTERS* pointers, const std::string& reason, bool fatal, DWORD raised_on = 0) {
  const DWORD self = GetCurrentThreadId();
  if (raised_on == 0) raised_on = self;
  DWORD writer = 0;
  for (int waited_ms = 0; !g_report_writer.compare_exchange_strong(writer, self); waited_ms += 10) {
    if (writer == self || waited_ms >= kReportTurnWaitMs) return;
    Sleep(10);
    writer = 0;
  }
  if (g_fatal_reported.load(std::memory_order_acquire)) {
    g_report_writer.store(0, std::memory_order_release);
    return;
  }
  const ReportTurn turn{fatal};
  CrashReporterOptions options;
  {
    std::lock_guard<std::mutex> guard(g_lock);
    options = g_options;
  }
  if (options.directory.empty()) options.directory = DefaultCrashDirectory();
  if (!EnsureDirectory(options.directory)) {
    std::string report = FormatReport(pointers, raised_on);
    if (!reason.empty()) report = "reason: " + reason + "\n" + report;
    std::fputs(report.c_str(), stderr);
    std::fflush(stderr);
    if (options.flush_log != nullptr) options.flush_log();
    return;
  }
  const std::wstring base = options.directory + L"\\crash-" + Timestamp();
  std::string report = FormatReport(pointers, raised_on);
  if (!reason.empty()) {
    const std::size_t first_line = report.find('\n');
    report.insert(first_line == std::string::npos ? report.size() : first_line + 1, "reason: " + reason + "\n");
  }
  HANDLE text = CreateFileW((base + L".txt").c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS,
                            FILE_ATTRIBUTE_NORMAL, nullptr);
  if (text != INVALID_HANDLE_VALUE) {
    DWORD written = 0;
    WriteFile(text, report.data(), static_cast<DWORD>(report.size()), &written, nullptr);
    CloseHandle(text);
  }
  if (options.write_minidump) {
    HANDLE dump = CreateFileW((base + L".dmp").c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS,
                              FILE_ATTRIBUTE_NORMAL, nullptr);
    if (dump != INVALID_HANDLE_VALUE) {
      MINIDUMP_EXCEPTION_INFORMATION exception{raised_on, pointers, FALSE};
      const auto type = static_cast<MINIDUMP_TYPE>(MiniDumpWithThreadInfo | MiniDumpWithIndirectlyReferencedMemory |
                                                   MiniDumpWithUnloadedModules | MiniDumpWithProcessThreadData);
      MiniDumpWriteDump(GetCurrentProcess(), GetCurrentProcessId(), dump, type, &exception, nullptr, nullptr);
      CloseHandle(dump);
    }
  }
  std::fputs(report.c_str(), stderr);
  std::fflush(stderr);
  if (options.flush_log != nullptr) options.flush_log();
}

LONG WINAPI UnhandledFilter(EXCEPTION_POINTERS* pointers) {
  WriteReport(pointers, {}, true);
  if (g_previous_filter != nullptr) return g_previous_filter(pointers);
  return EXCEPTION_EXECUTE_HANDLER;
}

constexpr DWORD kElixirSoftwareFailure = 0xE0E11A01;

[[noreturn]] void ReportAndExit(std::string reason) {
  static std::atomic<bool> reporting{false};
  if (!reporting.exchange(true)) {
    CONTEXT context{};
    RtlCaptureContext(&context);
    EXCEPTION_RECORD record{};
    record.ExceptionCode = kElixirSoftwareFailure;
    record.ExceptionAddress = reinterpret_cast<void*>(context.Rip);
    EXCEPTION_POINTERS pointers{&record, &context};
    WriteReport(&pointers, reason, true);
  }
  TerminateProcess(GetCurrentProcess(), 3);
  for (;;) Sleep(INFINITE);
}

void OnTerminate() {
  std::string reason = "std::terminate";
  if (std::exception_ptr current = std::current_exception()) {
    try {
      std::rethrow_exception(current);
    } catch (const std::exception& error) {
      reason += " with uncaught exception: ";
      reason += error.what();
    } catch (...) {
      reason += " with an uncaught non-std exception";
    }
  } else {
    reason += " (no active exception: noexcept violation or explicit call)";
  }
  ReportAndExit(std::move(reason));
}

void OnAbortSignal(int) { ReportAndExit("abort()"); }

void OnInvalidParameter(const wchar_t*, const wchar_t*, const wchar_t*, unsigned int, uintptr_t) {
  ReportAndExit("CRT invalid parameter");
}

struct ReportRequest {
  EXCEPTION_POINTERS* pointers;
  const char* reason;
  DWORD raised_on;
};
constexpr DWORD kWriterThreadWaitMs = 20000;

DWORD WINAPI WriteRequestedReport(void* raw) {
  const auto* request = static_cast<const ReportRequest*>(raw);
  try {
    WriteReport(request->pointers, request->reason != nullptr ? request->reason : "", false, request->raised_on);
  } catch (...) {
  }
  return 0;
}

}

bool ReportExceptionFromAWriterThread(const void* exception_pointers, const char* reason) noexcept {
  if (!g_reports_wanted.load(std::memory_order_acquire)) return false;
  ReportRequest request{static_cast<EXCEPTION_POINTERS*>(const_cast<void*>(exception_pointers)), reason,
                        GetCurrentThreadId()};
  const HANDLE writer = CreateThread(nullptr, 0, &WriteRequestedReport, &request, 0, nullptr);
  if (writer == nullptr) return false;
  WaitForSingleObject(writer, kWriterThreadWaitMs);
  CloseHandle(writer);
  return true;
}

void ReportFatalException(const void* exception_pointers, const char* reason) noexcept {
  try {
    WriteReport(static_cast<EXCEPTION_POINTERS*>(const_cast<void*>(exception_pointers)), reason != nullptr ? reason : "",
                true);
  } catch (...) {
  }
}

void ReportHandledException(const void* exception_pointers, const char* reason) noexcept {
  try {
    WriteReport(static_cast<EXCEPTION_POINTERS*>(const_cast<void*>(exception_pointers)), reason != nullptr ? reason : "",
                false);
  } catch (...) {
  }
}

std::wstring DefaultCrashDirectory() {
  wchar_t buffer[MAX_PATH];
  const DWORD length = GetEnvironmentVariableW(L"LOCALAPPDATA", buffer, MAX_PATH);
  if (length == 0 || length >= MAX_PATH) return L".\\crashes";
  return std::wstring(buffer, length) + L"\\Elixir\\crashes";
}

std::string FormatCrashReport(const void* exception_pointers) {
  return FormatReport(static_cast<const EXCEPTION_POINTERS*>(exception_pointers), GetCurrentThreadId());
}

namespace {

std::string FormatReport(const EXCEPTION_POINTERS* pointers, DWORD thread_id) {
  const EXCEPTION_RECORD* record = pointers->ExceptionRecord;
  const CONTEXT* context = pointers->ContextRecord;
  Symbolizer symbolizer;
  std::string version;
  {
    std::lock_guard<std::mutex> guard(g_lock);
    symbolizer = g_options.guest_symbolizer;
    version = g_options.product_version;
  }
  std::string out;
  Append(out, "Elixir crash report\n");
  if (!version.empty()) Append(out, "version: %s\n", version.c_str());
  Append(out, "process: %lu thread: %lu%s\n", GetCurrentProcessId(), thread_id, ThreadLabelOf(thread_id).c_str());
  Append(out, "exception: 0x%08lx %s at %p\n", record->ExceptionCode, ExceptionName(record->ExceptionCode),
         record->ExceptionAddress);
  if (record->ExceptionCode == EXCEPTION_ACCESS_VIOLATION && record->NumberParameters >= 2) {
    const ULONG_PTR kind = record->ExceptionInformation[0];
    Append(out, "fault: %s of address 0x%llx\n", kind == 0 ? "read" : kind == 1 ? "write" : "execute",
           static_cast<unsigned long long>(record->ExceptionInformation[1]));
  }
  Append(out, "rip: %s\n", Describe(static_cast<std::uintptr_t>(context->Rip), symbolizer).c_str());
  Append(out, "\nregisters:\n");
  Append(out, "  rax=%016llx rbx=%016llx rcx=%016llx rdx=%016llx\n", context->Rax, context->Rbx, context->Rcx,
         context->Rdx);
  Append(out, "  rsi=%016llx rdi=%016llx rbp=%016llx rsp=%016llx\n", context->Rsi, context->Rdi, context->Rbp,
         context->Rsp);
  Append(out, "  r8 =%016llx r9 =%016llx r10=%016llx r11=%016llx\n", context->R8, context->R9, context->R10,
         context->R11);
  Append(out, "  r12=%016llx r13=%016llx r14=%016llx r15=%016llx\n", context->R12, context->R13, context->R14,
         context->R15);
  Append(out, "  rip=%016llx eflags=%08lx mxcsr=%08lx\n", context->Rip, context->EFlags, context->MxCsr);

  Append(out, "\nhost call chain (unwound):\n");
  {
    CONTEXT walk = *context;
    for (int depth = 0; depth < 64; ++depth) {
      const auto rip = static_cast<std::uintptr_t>(walk.Rip);
      if (rip == 0) break;
      Append(out, "  #%02d %016llx  %s\n", depth, static_cast<unsigned long long>(rip), Describe(rip, symbolizer).c_str());
      if (IsBehindGuestUnwindBarrier(rip)) {
        Append(out, "  (guest frame: continue with the stack scan)\n");
        break;
      }
      DWORD64 image_base = 0;
      RUNTIME_FUNCTION* function = RtlLookupFunctionEntry(walk.Rip, &image_base, nullptr);
      if (function == nullptr) {
        if (depth != 0) {
          Append(out, "  (frame without unwind data: guest code or JIT; see the stack scan)\n");
          break;
        }
        walk.Rip = *reinterpret_cast<const DWORD64*>(walk.Rsp);
        walk.Rsp += 8;
        continue;
      }
      void* handler_data = nullptr;
      DWORD64 establisher = 0;
      RtlVirtualUnwind(UNW_FLAG_NHANDLER, image_base, walk.Rip, function, &walk, &handler_data, &establisher, nullptr);
    }
  }

  Append(out, "\nprobable return addresses (stack scan from rsp):\n");
  ULONG_PTR low = 0, high = 0;
  GetCurrentThreadStackLimits(&low, &high);
  std::uintptr_t cursor = static_cast<std::uintptr_t>(context->Rsp);
  std::uintptr_t limit = cursor + 64 * 1024;
  if (cursor < low || cursor >= high) {
    MEMORY_BASIC_INFORMATION info{};
    if (VirtualQuery(reinterpret_cast<void*>(cursor), &info, sizeof(info)) != 0) {
      high = reinterpret_cast<ULONG_PTR>(info.BaseAddress) + info.RegionSize;
    }
  }
  if (limit > high) limit = high;
  int found = 0;
  for (; cursor + 8 <= limit && found < 48; cursor += 8) {
    const std::uintptr_t value = *reinterpret_cast<const std::uintptr_t*>(cursor);
    if (!IsExecutable(value)) continue;
    Append(out, "  [rsp+0x%05llx] %016llx  %s\n", static_cast<unsigned long long>(cursor - context->Rsp),
           static_cast<unsigned long long>(value), Describe(value, symbolizer).c_str());
    ++found;
  }
  if (found == 0) Append(out, "  (none found)\n");
  return out;
}

}

std::string DescribeAddress(std::uintptr_t address) {
  Symbolizer symbolizer;
  {
    std::lock_guard<std::mutex> guard(g_lock);
    symbolizer = g_options.guest_symbolizer;
  }
  return Describe(address, symbolizer);
}

std::string FormatThreadSnapshot(void* thread_handle, int most_entries) {
  const HANDLE thread = static_cast<HANDLE>(thread_handle);
  constexpr std::size_t kWords = 6 * 1024;
  std::vector<std::uintptr_t> stack(kWords);
  Symbolizer symbolizer;
  {
    std::lock_guard<std::mutex> guard(g_lock);
    symbolizer = g_options.guest_symbolizer;
  }
  CONTEXT context{};
  context.ContextFlags = CONTEXT_CONTROL | CONTEXT_INTEGER;
  std::size_t words = 0;
  if (SuspendThread(thread) == static_cast<DWORD>(-1)) return "    (this thread could not be looked at)\n";
  const bool have_context = GetThreadContext(thread, &context) != FALSE;
  if (have_context) {
    const std::uintptr_t from = static_cast<std::uintptr_t>(context.Rsp) & ~static_cast<std::uintptr_t>(7);
    MEMORY_BASIC_INFORMATION info{};
    if (VirtualQuery(reinterpret_cast<void*>(from), &info, sizeof(info)) != 0 && info.State == MEM_COMMIT &&
        (info.Protect & (PAGE_GUARD | PAGE_NOACCESS)) == 0) {
      const std::uintptr_t end = reinterpret_cast<std::uintptr_t>(info.BaseAddress) + info.RegionSize;
      words = std::min<std::size_t>(kWords, (end - from) / sizeof(std::uintptr_t));
      std::memcpy(stack.data(), reinterpret_cast<const void*>(from), words * sizeof(std::uintptr_t));
    }
  }
  ResumeThread(thread);
  if (!have_context) return "    (this thread's state could not be read)\n";
  std::string out;
  Append(out, "    at %s\n", Describe(static_cast<std::uintptr_t>(context.Rip), symbolizer).c_str());
  int found = 0;
  for (std::size_t i = 0; i < words && found < most_entries; ++i) {
    if (!IsExecutable(stack[i])) continue;
    Append(out, "    [rsp+0x%05llx] %s\n", static_cast<unsigned long long>(i * sizeof(std::uintptr_t)),
           Describe(stack[i], symbolizer).c_str());
    ++found;
  }
  return out;
}

std::string FormatProcessSnapshot(void* first_thread_handle) {
  std::string out;
  const DWORD self = GetCurrentThreadId();
  const HANDLE first_handle = static_cast<HANDLE>(first_thread_handle);
  const DWORD first = first_handle != nullptr ? GetThreadId(first_handle) : 0;
  if (first != 0 && first != self) {
    Append(out, "  thread %lu%s:\n", first, ThreadLabel(first_handle).c_str());
    out += FormatThreadSnapshot(first_handle, 32);
  }
  const HANDLE snapshot = CreateToolhelp32Snapshot(TH32CS_SNAPTHREAD, 0);
  if (snapshot == INVALID_HANDLE_VALUE) return out;
  THREADENTRY32 entry{};
  entry.dwSize = sizeof(entry);
  const DWORD process = GetCurrentProcessId();
  int listed = 0;
  for (BOOL more = Thread32First(snapshot, &entry); more; more = Thread32Next(snapshot, &entry)) {
    if (entry.th32OwnerProcessID != process || entry.th32ThreadID == self || entry.th32ThreadID == first) continue;
    if (listed >= 64) {
      out += "  (more threads are not listed)\n";
      break;
    }
    const HANDLE thread = OpenThread(THREAD_SUSPEND_RESUME | THREAD_GET_CONTEXT | THREAD_QUERY_LIMITED_INFORMATION,
                                     FALSE, entry.th32ThreadID);
    if (thread == nullptr) continue;
    Append(out, "  thread %lu%s:\n", entry.th32ThreadID, ThreadLabel(thread).c_str());
    out += FormatThreadSnapshot(thread, 10);
    CloseHandle(thread);
    ++listed;
  }
  CloseHandle(snapshot);
  return out;
}

namespace {

HANDLE g_trace_file = INVALID_HANDLE_VALUE;

void TraceException(const char* kind, EXCEPTION_POINTERS* pointers) {
  const EXCEPTION_RECORD* record = pointers->ExceptionRecord;
  const CONTEXT* context = pointers->ContextRecord;
  const auto* block = reinterpret_cast<const NT_TIB*>(NtCurrentTeb());
  const auto limit = reinterpret_cast<std::uintptr_t>(block->StackLimit);
  const auto base = reinterpret_cast<std::uintptr_t>(block->StackBase);
  std::uintptr_t reserve = 0;
  std::memcpy(&reserve, reinterpret_cast<const char*>(NtCurrentTeb()) + 0x1478, sizeof(reserve));
  const bool inside = context->Rsp >= limit && context->Rsp <= base;
  char line[640];
  const int length = std::snprintf(
      line, sizeof(line), "%s thread %lu code 0x%08lx at %s rsp=%llx stack=%llx..%llx reserved from %llx%s\n", kind,
      GetCurrentThreadId(), record->ExceptionCode, DescribeAddress(static_cast<std::uintptr_t>(context->Rip)).c_str(),
      static_cast<unsigned long long>(context->Rsp), static_cast<unsigned long long>(limit),
      static_cast<unsigned long long>(base), static_cast<unsigned long long>(reserve),
      inside ? "" : " RSP IS OUTSIDE THE STACK WINDOWS KNOWS");
  DWORD written = 0;
  if (length > 0) WriteFile(g_trace_file, line, static_cast<DWORD>(length), &written, nullptr);
}

LONG WINAPI TraceFirstChance(EXCEPTION_POINTERS* pointers) {
  TraceException("exception", pointers);
  return EXCEPTION_CONTINUE_SEARCH;
}

LONG WINAPI TraceContinue(EXCEPTION_POINTERS* pointers) {
  TraceException("continued", pointers);
  return EXCEPTION_CONTINUE_SEARCH;
}

}

bool InstallExceptionTrace(const std::wstring& path) {
  if (g_trace_file != INVALID_HANDLE_VALUE) return true;
  g_trace_file = CreateFileW(path.c_str(), FILE_APPEND_DATA, FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_ALWAYS,
                             FILE_ATTRIBUTE_NORMAL, nullptr);
  if (g_trace_file == INVALID_HANDLE_VALUE) return false;
  AddVectoredExceptionHandler(1, TraceFirstChance);
  AddVectoredContinueHandler(1, TraceContinue);
  return true;
}

bool InstallCrashReporter(const CrashReporterOptions& options) {
  std::lock_guard<std::mutex> guard(g_lock);
  g_options = options;
  if (g_options.directory.empty()) g_options.directory = DefaultCrashDirectory();
  if (!g_installed) {
    g_previous_filter = SetUnhandledExceptionFilter(UnhandledFilter);
    std::set_terminate(&OnTerminate);
    std::signal(SIGABRT, &OnAbortSignal);
    _set_invalid_parameter_handler(&OnInvalidParameter);
    g_installed = true;
  }
  g_reports_wanted.store(true, std::memory_order_release);
  return true;
}

}
