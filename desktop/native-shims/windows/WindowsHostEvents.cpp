#include "WindowsHostEvents.hpp"

#include "deskmate/protocol_clipboard.hpp"
#include "deskmate/windows/host_controller.hpp"

#include <algorithm>
#include <future>
#include <stdexcept>
#include <string>

#include <dbt.h>
#include <wtsapi32.h>

namespace deskmate::win_shim {
namespace {

constexpr wchar_t kWindowClass[] = L"DeskMateHostEvents";
constexpr UINT_PTR kResumeTimer = 1;

void read_clipboard(HWND hwnd, windows::HostController& controller) {
  if (!controller.should_capture_local_clipboard() || !OpenClipboard(hwnd)) return;
  std::wstring wide;
  bool too_large = false;
  if (const HANDLE data = GetClipboardData(CF_UNICODETEXT)) {
    if (const auto* chars = static_cast<const wchar_t*>(GlobalLock(data))) {
      const auto limit = std::min(GlobalSize(data) / sizeof(wchar_t),
                                  protocol::kClipboardMaxUtf8Bytes + std::size_t{1});
      const auto* end = std::find(chars, chars + limit, L'\0');
      if (end != chars + limit) wide.assign(chars, end);
      else too_large = limit > protocol::kClipboardMaxUtf8Bytes;
      GlobalUnlock(data);
    }
  }
  CloseClipboard();
  if (too_large) {
    controller.notify_clipboard_too_large();
  } else if (!wide.empty()) {
    const int length = static_cast<int>(wide.size());
    const int bytes = WideCharToMultiByte(CP_UTF8, WC_ERR_INVALID_CHARS, wide.data(),
                                          length, nullptr, 0, nullptr, nullptr);
    if (static_cast<std::size_t>(bytes) > protocol::kClipboardMaxUtf8Bytes) {
      controller.notify_clipboard_too_large();
    } else if (bytes > 0) {
      std::string utf8(static_cast<std::size_t>(bytes), '\0');
      WideCharToMultiByte(CP_UTF8, WC_ERR_INVALID_CHARS, wide.data(), length,
                          utf8.data(), bytes, nullptr, nullptr);
      controller.on_local_clipboard_text(utf8);
    }
  }
}

LRESULT CALLBACK window_proc(HWND hwnd, UINT message, WPARAM wp, LPARAM lp) {
  if (message == WM_NCCREATE) {
    const auto* create = reinterpret_cast<const CREATESTRUCTW*>(lp);
    SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(create->lpCreateParams));
    return TRUE;
  }
  auto* controller = reinterpret_cast<windows::HostController*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
  if (!controller) return DefWindowProcW(hwnd, message, wp, lp);
  switch (message) {
    case WM_CLIPBOARDUPDATE:
      read_clipboard(hwnd, *controller);
      return 0;
    case WM_DEVICECHANGE:
      if (wp == DBT_DEVICEARRIVAL || wp == DBT_DEVICEREMOVECOMPLETE || wp == DBT_DEVNODES_CHANGED) {
        controller->notify_device_change();
      }
      return TRUE;
    case WM_DISPLAYCHANGE:
      controller->refresh_displays();
      return 0;
    case WM_WTSSESSION_CHANGE:
      if (wp == WTS_SESSION_LOCK || wp == WTS_SESSION_UNLOCK) {
        controller->handle_screen_lock_changed(wp == WTS_SESSION_LOCK);
      }
      return 0;
    case WM_POWERBROADCAST:
      if (wp == PBT_APMSUSPEND) {
        KillTimer(hwnd, kResumeTimer);
        controller->handle_host_event(protocol::HostEvent::WillSleep);
      } else if (wp == PBT_APMRESUMEAUTOMATIC || wp == PBT_APMRESUMESUSPEND) {
        SetTimer(hwnd, kResumeTimer, 900, nullptr);
      }
      return TRUE;
    case WM_TIMER:
      if (wp == kResumeTimer) {
        KillTimer(hwnd, kResumeTimer);
        controller->handle_system_resume();
      }
      return 0;
    case WM_QUERYENDSESSION:
      return TRUE;
    case WM_ENDSESSION:
      if (wp) {
        controller->handle_host_system_event(
            windows::HostSystemEvent::SessionEnding);
        PostQuitMessage(0);
      }
      return 0;
    case WM_CLOSE:
      PostQuitMessage(0);
      return 0;
  }
  return DefWindowProcW(hwnd, message, wp, lp);
}

}  // namespace

WindowsHostEvents::WindowsHostEvents(windows::HostController& controller) {
  std::promise<HWND> ready;
  auto result = ready.get_future();
  thread_ = std::thread([&controller, ready = std::move(ready)]() mutable {
    const auto instance = GetModuleHandleW(nullptr);
    WNDCLASSW wc{};
    wc.lpfnWndProc = window_proc;
    wc.hInstance = instance;
    wc.lpszClassName = kWindowClass;
    if (!RegisterClassW(&wc) && GetLastError() != ERROR_CLASS_ALREADY_EXISTS) {
      ready.set_value(nullptr);
      return;
    }
    const HWND hwnd = CreateWindowExW(WS_EX_TOOLWINDOW, kWindowClass, L"", WS_POPUP,
                                      0, 0, 0, 0, nullptr, nullptr, instance, &controller);
    if (!hwnd) {
      ready.set_value(nullptr);
      return;
    }
    const bool clipboard = AddClipboardFormatListener(hwnd) != FALSE;
    const bool session = WTSRegisterSessionNotification(hwnd, NOTIFY_FOR_THIS_SESSION) != FALSE;
    if (session && windows::query_windows_session_locked().value_or(false)) {
      controller.handle_screen_lock_changed(true);
    }
    ready.set_value(hwnd);
    MSG msg{};
    while (GetMessageW(&msg, nullptr, 0, 0) > 0) {
      TranslateMessage(&msg);
      DispatchMessageW(&msg);
    }
    if (session) WTSUnRegisterSessionNotification(hwnd);
    if (clipboard) RemoveClipboardFormatListener(hwnd);
    DestroyWindow(hwnd);
  });
  window_ = result.get();
  if (!window_) {
    thread_.join();
    throw std::runtime_error("cannot create the Windows host notification window");
  }
}

WindowsHostEvents::~WindowsHostEvents() {
  PostMessageW(window_, WM_CLOSE, 0, 0);
  thread_.join();
}

}  // namespace deskmate::win_shim
