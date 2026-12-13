#include "ui/app.h"

#include <atomic>
#include <cstddef>
#include <filesystem>
#include <string>
#include <thread>
#include <vector>

#include "core/process.h"
#include "core/util.h"

namespace {

using elixir::launcher::ui::App;
constexpr std::size_t kMessageLimit = 1u << 20;

struct Handle {
  HANDLE value = nullptr;
  Handle(const Handle&) = delete;
  Handle& operator=(const Handle&) = delete;
  explicit Handle(HANDLE handle = nullptr) : value(handle) {}
  ~Handle() { Close(); }
  void Close() {
    if (value) CloseHandle(value);
    value = nullptr;
  }
};

struct Transport {
  Handle input;
  Handle output;
  Handle request{CreateEventW(nullptr, FALSE, FALSE, nullptr)};
  Handle reply{CreateEventW(nullptr, FALSE, FALSE, nullptr)};
  std::string line;
  std::atomic<bool> stopping{false};
  bool failed = false;
  std::thread worker;

  ~Transport() { Stop(); }

  void Stop() {
    if (!worker.joinable()) return;
    stopping = true;
    SetEvent(reply.value);
    while (WaitForSingleObject(worker.native_handle(), 0) == WAIT_TIMEOUT) {
      CancelSynchronousIo(worker.native_handle());
      if (WaitForSingleObject(worker.native_handle(), 10) != WAIT_TIMEOUT) break;
    }
    worker.join();
    input.Close();
    output.Close();
  }

  bool Exchange() {
    if (!line.empty() && line.back() == '\r') line.pop_back();
    if (!SetEvent(request.value) || WaitForSingleObject(reply.value, INFINITE) != WAIT_OBJECT_0 ||
        stopping) return false;
    line += '\n';
    DWORD offset = 0;
    while (offset < line.size()) {
      DWORD sent = 0;
      if (stopping || !WriteFile(output.value, line.data() + offset,
                                  static_cast<DWORD>(line.size() - offset), &sent, nullptr) ||
          !sent) return false;
      offset += sent;
    }
    line.clear();
    return true;
  }

  bool Read() {
    char bytes[8192];
    while (!stopping) {
      DWORD n = 0;
      if (!ReadFile(input.value, bytes, sizeof(bytes), &n, nullptr))
        return GetLastError() == ERROR_BROKEN_PIPE && line.empty();
      if (!n) return line.empty();
      for (DWORD i = 0; i < n; ++i) {
        if (bytes[i] == '\n') {
          if (!Exchange()) return false;
        } else {
          if (line.size() == kMessageLimit) return false;
          line += bytes[i];
        }
      }
    }
    return true;
  }

  int Pump(App& app, HANDLE child, bool* quit) {
    worker = std::thread([this] {
      try {
        failed = !Read() && !stopping;
      } catch (...) {
        failed = true;
      }
    });
    const HANDLE handles[]{child, worker.native_handle(), request.value};
    for (;;) {
      MSG message{};
      while (PeekMessageW(&message, nullptr, 0, 0, PM_REMOVE)) {
        if (message.message == WM_QUIT) {
          *quit = true;
          return static_cast<int>(message.wParam);
        }
        if (app.TranslateLaunchMenu(&message)) continue;
        TranslateMessage(&message);
        DispatchMessageW(&message);
      }
      const auto result = MsgWaitForMultipleObjectsEx(3, handles, INFINITE, QS_ALLINPUT, MWMO_INPUTAVAILABLE);
      if (result == WAIT_OBJECT_0 || result == WAIT_OBJECT_0 + 1) return 0;
      if (result == WAIT_OBJECT_0 + 3) continue;
      if (result != WAIT_OBJECT_0 + 2) return 1;
      line = app.HomeAction(line);
      if (line.size() > kMessageLimit || line.find_first_of("\r\n") != std::string::npos ||
          !SetEvent(reply.value)) return 1;
    }
  }
};

BOOL CALLBACK CloseDesktop(HWND hwnd, LPARAM process) {
  DWORD owner = 0;
  GetWindowThreadProcessId(hwnd, &owner);
  if (owner == static_cast<DWORD>(process)) PostMessageW(hwnd, WM_CLOSE, 0, 0);
  return TRUE;
}

}

int RunDesktop(elixir::launcher::ui::App& app, const std::wstring& path, const std::wstring& root,
               const std::wstring& page) try {
  using namespace elixir::launcher;
  if (!std::filesystem::path(path).is_absolute()) return 1;
  const auto directory = ParentDirectory(path);
  auto command = BuildCommandLine(path, {L"--root", root, L"--page", page, L"--version", L"" ELIXIR_VERSION});
  Handle job(CreateJobObjectW(nullptr, nullptr));
  JOBOBJECT_EXTENDED_LIMIT_INFORMATION limits{};
  limits.BasicLimitInformation.LimitFlags = JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE | JOB_OBJECT_LIMIT_SILENT_BREAKAWAY_OK;
  if (!job.value || !SetInformationJobObject(job.value, JobObjectExtendedLimitInformation, &limits, sizeof(limits)))
    return 1;

  Transport pipe;
  Handle child_input, child_output;
  SECURITY_ATTRIBUTES inherit{sizeof(inherit), nullptr, TRUE};
  if (!pipe.request.value || !pipe.reply.value ||
      !CreatePipe(&pipe.input.value, &child_output.value, &inherit, 0) ||
      !CreatePipe(&child_input.value, &pipe.output.value, &inherit, 0) ||
      !SetHandleInformation(pipe.input.value, HANDLE_FLAG_INHERIT, 0) ||
      !SetHandleInformation(pipe.output.value, HANDLE_FLAG_INHERIT, 0)) return 1;

  SIZE_T size = 0;
  InitializeProcThreadAttributeList(nullptr, 2, 0, &size);
  std::vector<std::byte> storage(size);
  STARTUPINFOEXW info{};
  info.StartupInfo.cb = sizeof(info);
  info.StartupInfo.dwFlags = STARTF_USESTDHANDLES;
  info.StartupInfo.hStdInput = child_input.value;
  info.StartupInfo.hStdOutput = child_output.value;
  info.lpAttributeList = reinterpret_cast<LPPROC_THREAD_ATTRIBUTE_LIST>(storage.data());
  if (!InitializeProcThreadAttributeList(info.lpAttributeList, 2, 0, &size)) return 1;
  HANDLE endpoints[]{child_input.value, child_output.value};
  PROCESS_INFORMATION process{};
  const bool started =
      UpdateProcThreadAttribute(info.lpAttributeList, 0, PROC_THREAD_ATTRIBUTE_HANDLE_LIST,
                                endpoints, sizeof(endpoints), nullptr, nullptr) &&
      UpdateProcThreadAttribute(info.lpAttributeList, 0, PROC_THREAD_ATTRIBUTE_JOB_LIST,
                                &job.value, sizeof(job.value), nullptr, nullptr) &&
      CreateProcessW(path.c_str(), command.data(), nullptr, nullptr, TRUE,
                     EXTENDED_STARTUPINFO_PRESENT | CREATE_NO_WINDOW, nullptr, directory.c_str(),
                     &info.StartupInfo, &process);
  DeleteProcThreadAttributeList(info.lpAttributeList);
  if (!started) return 1;
  Handle child(process.hProcess);
  CloseHandle(process.hThread);
  child_input.Close();
  child_output.Close();
  AllowSetForegroundWindow(process.dwProcessId);
  bool quit = false;
  app.SetDesktopProcess(process.dwProcessId);
  const int result = pipe.Pump(app, child.value, &quit);
  app.SetDesktopProcess(0);
  pipe.Stop();
  if (WaitForSingleObject(child.value, 0) == WAIT_TIMEOUT) {
    EnumWindows(CloseDesktop, process.dwProcessId);
    if (WaitForSingleObject(child.value, 1500) != WAIT_OBJECT_0) return quit ? result : 1;
  }
  if (quit || result != 0) return result;
  DWORD code = 0;
  return !pipe.failed && GetExitCodeProcess(child.value, &code) ? static_cast<int>(code) : 1;
} catch (...) {
  return 1;
}
