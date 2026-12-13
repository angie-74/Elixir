// Copyright 2026 Elixir Project Authors
// Licensed under the Apache License, Version 2.0

#include "ui/launch_progress.h"

#include <dwmapi.h>
#include <shobjidl.h>
#include <windowsx.h>

#include <algorithm>
#include <cmath>
#include <utility>

#include "core/i18n.h"
#include "resource.h"
#include "ui/theme.h"

namespace elixir::launcher::ui {

namespace {

constexpr wchar_t kWindowClass[] = L"ElixirLaunchProgress";
constexpr wchar_t kCancelId[] = L"progress.cancel";
constexpr UINT_PTR kFrameTimer = 1;
constexpr UINT kFrameIntervalMs = 16;
constexpr DWORD kStyle = WS_OVERLAPPED | WS_CAPTION;
constexpr DWORD kExStyle = WS_EX_APPWINDOW;

HICON AppIcon(int size) {
  return static_cast<HICON>(
      LoadImageW(GetModuleHandleW(nullptr), MAKEINTRESOURCEW(IDI_ELIXIR), IMAGE_ICON, size, size, LR_DEFAULTCOLOR));
}

double NowMs() {
  static const double milliseconds_per_tick = [] {
    LARGE_INTEGER frequency{};
    QueryPerformanceFrequency(&frequency);
    return 1000.0 / static_cast<double>(frequency.QuadPart);
  }();
  LARGE_INTEGER counter{};
  QueryPerformanceCounter(&counter);
  return static_cast<double>(counter.QuadPart) * milliseconds_per_tick;
}

void DrawProgress(Ui& ui, const D2D1_RECT_F& track, float progress, bool motion) {
  if (progress >= 0.0f) {
    ui.Progress(track, progress);
    return;
  }
  constexpr float kCycle = 3.6f;
  constexpr float kTau = 6.2831853f;
  const float phase = std::fmod(ui.state().animation, kCycle) * (kTau / kCycle);
  const float position = motion ? 0.5f - 0.5f * std::cos(phase) : 0.5f;
  const float width = track.right - track.left;
  const float length = width * (0.18f + 0.56f * position * (1.0f - position));
  const float left = track.left + position * (width - length);
  ui.Fill(track, theme::White(0.12f), 2.0f);
  ui.Fill(D2D1::RectF(left, track.top, left + length, track.bottom), theme::White(1.0f), 2.0f);
}

}

LaunchProgress::~LaunchProgress() {
  on_cancel_ = nullptr;
  if (hwnd_ != nullptr) DestroyWindow(hwnd_);
}

bool LaunchProgress::Show(View view, std::function<void()> on_cancel, bool offscreen) {
  view_ = std::move(view);
  on_cancel_ = std::move(on_cancel);
  cancelled_ = false;
  if (hwnd_ != nullptr) {
    ApplyAppearance();
    InvalidateRect(hwnd_, nullptr, FALSE);
    ShowTaskbarProgress();
    return true;
  }
  if (!renderer_ready_) {
    renderer_ok_ = renderer_.Initialize();
    renderer_ready_ = true;
  }
  static bool registered = false;
  if (!registered) {
    WNDCLASSEXW window_class{};
    window_class.cbSize = sizeof(window_class);
    window_class.style = CS_HREDRAW | CS_VREDRAW;
    window_class.lpfnWndProc = &LaunchProgress::WindowProc;
    window_class.hInstance = GetModuleHandleW(nullptr);
    window_class.hIcon = AppIcon(GetSystemMetrics(SM_CXICON));
    window_class.hIconSm = AppIcon(GetSystemMetrics(SM_CXSMICON));
    window_class.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    window_class.lpszClassName = kWindowClass;
    if (!RegisterClassExW(&window_class) && GetLastError() != ERROR_CLASS_ALREADY_EXISTS) return false;
    registered = true;
  }
  POINT cursor{};
  GetCursorPos(&cursor);
  const HMONITOR monitor = MonitorFromPoint(cursor, MONITOR_DEFAULTTOPRIMARY);
  MONITORINFO info{};
  info.cbSize = sizeof(info);
  if (!GetMonitorInfoW(monitor, &info)) SystemParametersInfoW(SPI_GETWORKAREA, 0, &info.rcWork, 0);
  hwnd_ = CreateWindowExW(kExStyle, kWindowClass, L"Elixir", kStyle, info.rcWork.left, info.rcWork.top, 100, 100,
                          nullptr, nullptr, GetModuleHandleW(nullptr), this);
  if (hwnd_ == nullptr) return false;
  dpi_ = GetDpiForWindow(hwnd_);
  if (dpi_ == 0) dpi_ = 96;
  const int width = static_cast<int>(std::lround(kLaunchProgressWidth * static_cast<float>(dpi_) / 96.0f));
  const int height = static_cast<int>(std::lround(kLaunchProgressHeight * static_cast<float>(dpi_) / 96.0f));
  int x = info.rcWork.left + ((info.rcWork.right - info.rcWork.left) - width) / 2;
  int y = info.rcWork.top + ((info.rcWork.bottom - info.rcWork.top) - height) / 2;
  if (offscreen) {
    x = GetSystemMetrics(SM_XVIRTUALSCREEN) + GetSystemMetrics(SM_CXVIRTUALSCREEN) + 64;
    y = GetSystemMetrics(SM_YVIRTUALSCREEN);
  }
  SetWindowPos(hwnd_, nullptr, x, y, width, height, SWP_NOZORDER | SWP_NOACTIVATE | SWP_FRAMECHANGED);
  opened_at_ = NowMs();
  animator_ = Animator{};
  ApplyAppearance();
  ShowWindow(hwnd_, offscreen ? SW_SHOWNOACTIVATE : SW_SHOWNORMAL);
  if (!offscreen) SetForegroundWindow(hwnd_);
  RedrawWindow(hwnd_, nullptr, nullptr, RDW_INVALIDATE | RDW_UPDATENOW);
  ShowTaskbarProgress();
  return true;
}

void LaunchProgress::Update(View view) {
  const bool motion_changed = view.motion != view_.motion;
  view_ = std::move(view);
  if (hwnd_ != nullptr && motion_changed) ApplyAppearance();
  if (hwnd_ == nullptr) return;
  InvalidateRect(hwnd_, nullptr, FALSE);
  ShowTaskbarProgress();
}

void LaunchProgress::Close() {
  on_cancel_ = nullptr;
  if (hwnd_ != nullptr) DestroyWindow(hwnd_);
}

RECT LaunchProgress::cancel_rect() const {
  const float scale = static_cast<float>(dpi_) / 96.0f;
  return RECT{static_cast<LONG>(std::lround(cancel_.left * scale)), static_cast<LONG>(std::lround(cancel_.top * scale)),
              static_cast<LONG>(std::lround(cancel_.right * scale)),
              static_cast<LONG>(std::lround(cancel_.bottom * scale))};
}

LRESULT CALLBACK LaunchProgress::WindowProc(HWND hwnd, UINT message, WPARAM wparam, LPARAM lparam) {
  LaunchProgress* self = nullptr;
  if (message == WM_NCCREATE) {
    self = static_cast<LaunchProgress*>(reinterpret_cast<CREATESTRUCTW*>(lparam)->lpCreateParams);
    self->hwnd_ = hwnd;
    SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(self));
  } else {
    self = reinterpret_cast<LaunchProgress*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
  }
  if (self == nullptr) return DefWindowProcW(hwnd, message, wparam, lparam);
  const LRESULT result = self->OnMessage(message, wparam, lparam);
  if (message == WM_NCDESTROY) {
    SetWindowLongPtrW(hwnd, GWLP_USERDATA, 0);
    self->hwnd_ = nullptr;
    self->renderer_.DiscardTarget();
    self->state_ = UiState{};
    self->tracking_mouse_ = false;
  }
  return result;
}

LRESULT LaunchProgress::OnMessage(UINT message, WPARAM wparam, LPARAM lparam) {
  switch (message) {
    case WM_NCCALCSIZE:
      if (wparam != 0) return 0;
      break;
    case WM_NCHITTEST: {
      POINT point{GET_X_LPARAM(lparam), GET_Y_LPARAM(lparam)};
      ScreenToClient(hwnd_, &point);
      return OverCancel(point) ? HTCLIENT : HTCAPTION;
    }
    case WM_ERASEBKGND:
      return 1;
    case WM_PAINT:
      Paint();
      return 0;
    case WM_TIMER:
      if (wparam == kFrameTimer && !IsIconic(hwnd_)) InvalidateRect(hwnd_, nullptr, FALSE);
      return 0;
    case WM_SETTINGCHANGE:
      ApplyAppearance();
      InvalidateRect(hwnd_, nullptr, FALSE);
      break;
    case WM_SIZE:
      renderer_.Resize(LOWORD(lparam), HIWORD(lparam));
      return 0;
    case WM_DPICHANGED: {
      dpi_ = HIWORD(wparam) != 0 ? HIWORD(wparam) : 96;
      renderer_.SetDpi(dpi_);
      const auto* suggested = reinterpret_cast<const RECT*>(lparam);
      const int width = static_cast<int>(std::lround(kLaunchProgressWidth * static_cast<float>(dpi_) / 96.0f));
      const int height = static_cast<int>(std::lround(kLaunchProgressHeight * static_cast<float>(dpi_) / 96.0f));
      SetWindowPos(hwnd_, nullptr, suggested->left, suggested->top, width, height, SWP_NOZORDER | SWP_NOACTIVATE);
      ApplyAppearance();
      return 0;
    }
    case WM_MOUSEMOVE: {
      const POINT point{GET_X_LPARAM(lparam), GET_Y_LPARAM(lparam)};
      const std::wstring hovered = OverCancel(point) ? std::wstring(kCancelId) : std::wstring();
      if (hovered != state_.hovered) {
        state_.hovered = hovered;
        InvalidateRect(hwnd_, nullptr, FALSE);
      }
      if (!tracking_mouse_) {
        TRACKMOUSEEVENT track{sizeof(track), TME_LEAVE, hwnd_, 0};
        tracking_mouse_ = TrackMouseEvent(&track) != FALSE;
      }
      return 0;
    }
    case WM_NCMOUSEMOVE:
    case WM_MOUSELEAVE:
      if (message == WM_MOUSELEAVE) tracking_mouse_ = false;
      if (!state_.hovered.empty() && GetCapture() != hwnd_) {
        state_.hovered.clear();
        InvalidateRect(hwnd_, nullptr, FALSE);
      }
      break;
    case WM_LBUTTONDOWN:
      if (view_.cancel_enabled && OverCancel(POINT{GET_X_LPARAM(lparam), GET_Y_LPARAM(lparam)})) {
        state_.pressed = kCancelId;
        state_.hovered = kCancelId;
        SetCapture(hwnd_);
        InvalidateRect(hwnd_, nullptr, FALSE);
      }
      return 0;
    case WM_LBUTTONUP: {
      const bool was_pressed = !state_.pressed.empty();
      state_.pressed.clear();
      if (GetCapture() == hwnd_) ReleaseCapture();
      InvalidateRect(hwnd_, nullptr, FALSE);
      if (was_pressed && view_.cancel_enabled && OverCancel(POINT{GET_X_LPARAM(lparam), GET_Y_LPARAM(lparam)})) {
        Cancel();
      }
      return 0;
    }
    case WM_CAPTURECHANGED:
      state_.pressed.clear();
      return 0;
    case WM_KEYDOWN:
      if (wparam == VK_ESCAPE && view_.cancel_enabled) {
        Cancel();
        return 0;
      }
      break;
    case WM_CLOSE:
      if (view_.cancel_enabled) Cancel();
      return 0;
    case WM_DESTROY:
      KillTimer(hwnd_, kFrameTimer);
      break;
    default:
      break;
  }
  return DefWindowProcW(hwnd_, message, wparam, lparam);
}

void LaunchProgress::ApplyAppearance() {
  if (view_.motion) SetTimer(hwnd_, kFrameTimer, kFrameIntervalMs, nullptr);
  else KillTimer(hwnd_, kFrameTimer);
  BOOL dark = TRUE;
  if (FAILED(DwmSetWindowAttribute(hwnd_, 20 , &dark, sizeof(dark)))) {
    DwmSetWindowAttribute(hwnd_, 19 , &dark, sizeof(dark));
  }
  const COLORREF caption = RGB(24, 24, 24);
  DwmSetWindowAttribute(hwnd_, 35, &caption, sizeof(caption));
  const int corners = 2;
  if (FAILED(DwmSetWindowAttribute(hwnd_, 33, &corners, sizeof(corners)))) {
    RECT client{};
    if (!GetClientRect(hwnd_, &client)) return;
    const int diameter = MulDiv(16, dpi_, 96);
    const auto region = CreateRoundRectRgn(0, 0, client.right + 1, client.bottom + 1, diameter, diameter);
    if (region && !SetWindowRgn(hwnd_, region, TRUE)) DeleteObject(region);
  }
}

void LaunchProgress::Paint() {
  PAINTSTRUCT paint{};
  BeginPaint(hwnd_, &paint);
  if (renderer_ok_ && renderer_.EnsureTarget(hwnd_, dpi_)) {
    RECT client{};
    GetClientRect(hwnd_, &client);
    const float scale = static_cast<float>(dpi_) / 96.0f;
    const double now = NowMs();
    state_.animation = static_cast<float>((now - opened_at_) / 1000.0);
    animator_.BeginFrame(now, view_.motion);
    state_.animator = &animator_;
    ID2D1RenderTarget* target = renderer_.target();
    target->BeginDraw();
    target->SetTransform(D2D1::Matrix3x2F::Identity());
    target->Clear(theme::Rgb(0x181818));
    records_.clear();
    Ui ui(&renderer_, &state_, &records_, nullptr);
    Build(ui, static_cast<float>(client.right) / scale, static_cast<float>(client.bottom) / scale);
    ui.Flush();
    if (target->EndDraw() == D2DERR_RECREATE_TARGET) {
      renderer_.DiscardTarget();
      InvalidateRect(hwnd_, nullptr, FALSE);
    }
    state_.animator = nullptr;
    animator_.EndFrame();
  }
  EndPaint(hwnd_, &paint);
}

void LaunchProgress::Build(Ui& ui, float width, float height) {
  ui.Stroke(D2D1::RectF(0, 0, width, height), theme::White(0.11f), 8.0f);
  const float left = 50.0f;
  const float right = width - left;
  const float center = width / 2.0f;
  const float button_height = 32.0f;
  const float button_top = height - 16.0f - button_height;
  const float message_height = ui.TextHeight(view_.message, TextStyle::kSection, right - left);
  const float version_height = view_.version.empty() ? 0.0f : 26.0f;
  const float block_height = message_height + version_height + 28.0f;
  const float message_top = std::max(16.0f, std::round((button_top - block_height) / 2.0f));
  ui.Text(left, message_top, right - left, view_.message, TextStyle::kSection, theme::kText, Align::kCenter);
  ui.Label(D2D1::RectF(left, message_top, right, message_top + message_height), view_.message);
  const float message_bottom = message_top + message_height;
  if (!view_.version.empty()) {
    const auto version = D2D1::RectF(left, message_bottom + 6.0f, right, message_bottom + version_height);
    ui.TextLine(version, view_.version, TextStyle::kSecondary, theme::kTextSecondary, Align::kCenter);
    ui.Label(version, view_.version);
  }
  const float bar_top = std::min(button_top - 20.0f, std::round(message_bottom + version_height + 24.0f));
  DrawProgress(ui, D2D1::RectF(left, bar_top, right, bar_top + 4.0f), view_.progress, view_.motion);
  cancel_ = D2D1::RectF(center - 60.0f, button_top, center + 60.0f, button_top + button_height);
  ui.Button(kCancelId, cancel_, T(L"Cancel"), ButtonStyle::kStandard, view_.cancel_enabled);
}

bool LaunchProgress::OverCancel(POINT client) const {
  const RECT button = cancel_rect();
  return PtInRect(&button, client) != FALSE;
}

void LaunchProgress::Cancel() {
  if (cancelled_) return;
  cancelled_ = true;
  const std::function<void()> on_cancel = std::move(on_cancel_);
  on_cancel_ = nullptr;
  if (on_cancel) on_cancel();
}

void LaunchProgress::ShowTaskbarProgress() {
  if (hwnd_ == nullptr) return;
  ITaskbarList3* taskbar = nullptr;
  if (FAILED(CoCreateInstance(CLSID_TaskbarList, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&taskbar))) ||
      taskbar == nullptr) {
    return;
  }
  if (SUCCEEDED(taskbar->HrInit())) {
    if (view_.progress < 0.0f) {
      taskbar->SetProgressState(hwnd_, TBPF_INDETERMINATE);
    } else {
      taskbar->SetProgressState(hwnd_, TBPF_NORMAL);
      taskbar->SetProgressValue(hwnd_, static_cast<ULONGLONG>(std::clamp(view_.progress, 0.0f, 1.0f) * 1000.0f), 1000);
    }
  }
  taskbar->Release();
}

}
