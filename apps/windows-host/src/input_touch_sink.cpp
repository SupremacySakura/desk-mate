#include "deskmate/windows/input_injector.hpp"

#include "deskmate/windows/uipi_guard.hpp"

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <cstddef>
#include <map>
#include <mutex>
#include <string>
#include <string_view>
#include <vector>

#ifdef _WIN32
#include <windows.h>
#endif

namespace deskmate::windows {
namespace {

#ifdef _WIN32

// Dynamically resolved Win32 touch injection types so both MSVC and older
// MinGW SDK headers compile cleanly without version-gated errors.
#ifndef POINTER_FLAG_NONE
#define POINTER_FLAG_NONE 0x00000000
#define POINTER_FLAG_NEW 0x00000001
#define POINTER_FLAG_INRANGE 0x00000002
#define POINTER_FLAG_INCONTACT 0x00000004
#define POINTER_FLAG_FIRSTBUTTON 0x00000010
#define POINTER_FLAG_PRIMARY 0x00002000
#define POINTER_FLAG_DOWN 0x00010000
#define POINTER_FLAG_UPDATE 0x00020000
#define POINTER_FLAG_UP 0x00040000
#endif

#ifndef POINTER_FLAG_SECONDBUTTON
#define POINTER_FLAG_SECONDBUTTON 0x00000020
#endif

#ifndef POINTER_FLAG_CANCELED
#define POINTER_FLAG_CANCELED 0x00008000
#endif

#ifndef TOUCH_FEEDBACK_DEFAULT
#define TOUCH_FEEDBACK_DEFAULT 0x1
#define TOUCH_FEEDBACK_INDIRECT 0x2
#define TOUCH_FEEDBACK_NONE 0x3
#endif

#ifndef POINTER_FEEDBACK_DEFAULT
#define POINTER_FEEDBACK_DEFAULT 0x1
#endif

#ifndef POINTER_FEEDBACK_INDIRECT
#define POINTER_FEEDBACK_INDIRECT 0x2
#endif

#ifndef PT_TOUCH
#define PT_TOUCH 0x00000002
#endif

#ifndef PT_PEN
#define PT_PEN 0x00000003
#endif

#ifndef PEN_FLAG_NONE
#define PEN_FLAG_NONE 0x00000000
#define PEN_FLAG_BARREL 0x00000001
#define PEN_FLAG_INVERTED 0x00000002
#define PEN_FLAG_ERASER 0x00000004
#endif

#ifndef PEN_MASK_PRESSURE
#define PEN_MASK_PRESSURE 0x00000001
#define PEN_MASK_ROTATION 0x00000002
#define PEN_MASK_TILT_X 0x00000004
#define PEN_MASK_TILT_Y 0x00000008
#endif

// Must match Win32 POINTER_INFO as a nested struct so x64 8-byte tail padding
// (sizeof(POINTER_INFO) == 96) aligns trailing touch/pen fields identically.
struct DmPointerInfo {
  DWORD pointerType;
  UINT32 pointerId;
  UINT32 frameId;
  UINT32 pointerFlags;
  HANDLE sourceDevice;
  HWND hwndTarget;
  POINT ptPixelLocation;
  POINT ptHimetricLocation;
  POINT ptPixelLocationRaw;
  POINT ptHimetricLocationRaw;
  DWORD dwTime;
  UINT32 historyCount;
  INT32 InputData;
  DWORD dwKeyStates;
  UINT64 PerformanceCount;
  INT32 ButtonChangeType;
};

struct DmPointerTouchInfo {
  DmPointerInfo pointerInfo;
  UINT32 touchFlags;
  UINT32 touchMask;
  RECT rcContact;
  RECT rcContactRaw;
  UINT32 orientation;
  UINT32 pressure;
};

struct DmPointerPenInfo {
  DmPointerInfo pointerInfo;
  UINT32 penFlags;
  UINT32 penMask;
  UINT32 pressure;
  UINT32 rotation;
  INT32 tiltX;
  INT32 tiltY;
};

#if defined(_WIN64)
static_assert(sizeof(DmPointerInfo) == 96, "POINTER_INFO x64 size mismatch");
static_assert(offsetof(DmPointerPenInfo, penFlags) == 96,
              "POINTER_PEN_INFO::penFlags x64 offset mismatch");
static_assert(offsetof(DmPointerPenInfo, penMask) == 100,
              "POINTER_PEN_INFO::penMask x64 offset mismatch");
static_assert(offsetof(DmPointerPenInfo, pressure) == 104,
              "POINTER_PEN_INFO::pressure x64 offset mismatch");
static_assert(offsetof(DmPointerPenInfo, tiltX) == 112,
              "POINTER_PEN_INFO::tiltX x64 offset mismatch");
static_assert(offsetof(DmPointerPenInfo, tiltY) == 116,
              "POINTER_PEN_INFO::tiltY x64 offset mismatch");
#endif

struct DmPointerTypeInfo {
  DWORD type;
  union {
    DmPointerTouchInfo touchInfo;
    DmPointerPenInfo penInfo;
  };
};

#if defined(_WIN64)
static_assert(sizeof(DmPointerTouchInfo) == 144,
              "POINTER_TOUCH_INFO x64 size mismatch");
static_assert(offsetof(DmPointerTouchInfo, touchFlags) == 96,
              "POINTER_TOUCH_INFO::touchFlags x64 offset mismatch");
static_assert(offsetof(DmPointerTouchInfo, pressure) == 140,
              "POINTER_TOUCH_INFO::pressure x64 offset mismatch");
static_assert(sizeof(DmPointerPenInfo) == 120,
              "POINTER_PEN_INFO x64 size mismatch");
static_assert(sizeof(DmPointerTypeInfo) == 152,
              "POINTER_TYPE_INFO x64 size mismatch");
static_assert(offsetof(DmPointerTypeInfo, touchInfo) == 8,
              "POINTER_TYPE_INFO::touchInfo x64 offset mismatch");
static_assert(offsetof(DmPointerTypeInfo, penInfo) == 8,
              "POINTER_TYPE_INFO::penInfo x64 offset mismatch");
#endif

using FnInitializeTouchInjection = BOOL(WINAPI*)(UINT32 maxCount, DWORD dwMode);
using FnInjectTouchInput = BOOL(WINAPI*)(UINT32 count,
                                         const DmPointerTouchInfo* contacts);
using FnCreateSyntheticPointerDevice = HANDLE(WINAPI*)(DWORD pointerType,
                                                       ULONG maxCount,
                                                       DWORD mode);
using FnInjectSyntheticPointerInput = BOOL(WINAPI*)(
    HANDLE device, const DmPointerTypeInfo* pointerInfo, UINT32 count);
using FnDestroySyntheticPointerDevice = VOID(WINAPI*)(HANDLE device);

struct Win32TouchInjectionApi {
  FnInitializeTouchInjection init{nullptr};
  FnInjectTouchInput inject{nullptr};
  bool ready{false};
};

struct Win32PenInjectionApi {
  FnCreateSyntheticPointerDevice create_device{nullptr};
  FnInjectSyntheticPointerInput inject{nullptr};
  FnDestroySyntheticPointerDevice destroy_device{nullptr};
  bool available{false};
};

class ScopedPerMonitorV2Dpi {
 public:
  ScopedPerMonitorV2Dpi() {
    prev_ = SetThreadDpiAwarenessContext(
        DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
  }
  ~ScopedPerMonitorV2Dpi() {
    if (prev_ != nullptr) {
      (void)SetThreadDpiAwarenessContext(prev_);
    }
  }
  ScopedPerMonitorV2Dpi(const ScopedPerMonitorV2Dpi&) = delete;
  ScopedPerMonitorV2Dpi& operator=(const ScopedPerMonitorV2Dpi&) = delete;

 private:
  DPI_AWARENESS_CONTEXT prev_{nullptr};
};

// InitializeTouchInjection creates/resets the process-wide kernel touch
// context and DWM feedback layer; invoking it repeatedly from UI timers causes
// periodic desktop micro-stutters, so initialize at most once per process.
const Win32TouchInjectionApi& win32_touch_api() {
  static std::once_flag once;
  static Win32TouchInjectionApi api;
  std::call_once(once, [] {
    ScopedPerMonitorV2Dpi dpi_guard;
    HMODULE user32 = GetModuleHandleW(L"user32.dll");
    if (user32 != nullptr) {
      api.init = reinterpret_cast<FnInitializeTouchInjection>(
          reinterpret_cast<void*>(
              GetProcAddress(user32, "InitializeTouchInjection")));
      api.inject = reinterpret_cast<FnInjectTouchInput>(
          reinterpret_cast<void*>(GetProcAddress(user32, "InjectTouchInput")));
      if (api.init != nullptr && api.inject != nullptr) {
        api.ready = (api.init(10, TOUCH_FEEDBACK_DEFAULT) != FALSE);
      }
    }
  });
  return api;
}

const Win32PenInjectionApi& win32_pen_api() {
  static std::once_flag once;
  static Win32PenInjectionApi api;
  std::call_once(once, [] {
    HMODULE user32 = GetModuleHandleW(L"user32.dll");
    if (user32 != nullptr) {
      api.create_device = reinterpret_cast<FnCreateSyntheticPointerDevice>(
          reinterpret_cast<void*>(
              GetProcAddress(user32, "CreateSyntheticPointerDevice")));
      api.inject = reinterpret_cast<FnInjectSyntheticPointerInput>(
          reinterpret_cast<void*>(
              GetProcAddress(user32, "InjectSyntheticPointerInput")));
      api.destroy_device = reinterpret_cast<FnDestroySyntheticPointerDevice>(
          reinterpret_cast<void*>(
              GetProcAddress(user32, "DestroySyntheticPointerDevice")));
      api.available =
          (api.create_device != nullptr && api.inject != nullptr);
    }
  });
  return api;
}

#ifndef SECURITY_MANDATORY_HIGH_RID
#define SECURITY_MANDATORY_HIGH_RID (0x00003000L)
#endif

std::int64_t monotonic_ms() noexcept {
  return std::chrono::duration_cast<std::chrono::milliseconds>(
             std::chrono::steady_clock::now().time_since_epoch())
      .count();
}

bool is_uipi_access_error(DWORD err) noexcept {
  return err == ERROR_ACCESS_DENIED || err == ERROR_PRIVILEGE_NOT_HELD;
}

std::string wide_to_utf8_uipi(const wchar_t* wide, int len) {
  if (wide == nullptr || len <= 0) {
    return {};
  }
  const int bytes = WideCharToMultiByte(CP_UTF8, 0, wide, len, nullptr, 0,
                                        nullptr, nullptr);
  if (bytes <= 0) {
    return {};
  }
  std::string out(static_cast<std::size_t>(bytes), '\0');
  (void)WideCharToMultiByte(CP_UTF8, 0, wide, len, out.data(), bytes, nullptr,
                            nullptr);
  return out;
}

std::string extract_process_basename_utf8(HANDLE proc) {
  if (proc == nullptr) {
    return {};
  }
  std::array<wchar_t, 1024> buf{};
  DWORD size = static_cast<DWORD>(buf.size());
  if (QueryFullProcessImageNameW(proc, 0, buf.data(), &size) == FALSE ||
      size == 0) {
    return {};
  }
  std::wstring_view full(buf.data(), static_cast<std::size_t>(size));
  const std::size_t slash = full.find_last_of(L"\\/");
  const std::wstring_view base =
      (slash == std::wstring_view::npos) ? full : full.substr(slash + 1);
  return wide_to_utf8_uipi(base.data(), static_cast<int>(base.size()));
}

enum class TargetWindowPrivilege {
  Unknown,
  Normal,
  Elevated,
};

struct TargetWindowProbeResult {
  TargetWindowPrivilege privilege{TargetWindowPrivilege::Unknown};
  std::string process_name;
};

TargetWindowProbeResult probe_window_privilege(HWND hwnd) {
  TargetWindowProbeResult result;
  if (hwnd == nullptr) {
    return result;
  }
  if (HWND root = GetAncestor(hwnd, GA_ROOT); root != nullptr) {
    hwnd = root;
  }
  std::array<char, 128> cls{};
  const int cls_len =
      GetClassNameA(hwnd, cls.data(), static_cast<int>(cls.size()));
  if (cls_len > 0 &&
      is_harmless_shell_window_class(
          std::string_view(cls.data(), static_cast<std::size_t>(cls_len)))) {
    return result;
  }
  DWORD pid = 0;
  (void)GetWindowThreadProcessId(hwnd, &pid);
  if (pid == 0 || pid == GetCurrentProcessId()) {
    return result;
  }

  HANDLE proc = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid);
  if (proc == nullptr) {
    if (GetLastError() == ERROR_ACCESS_DENIED) {
      result.privilege = TargetWindowPrivilege::Elevated;
    }
    return result;
  }
  result.process_name = extract_process_basename_utf8(proc);

  HANDLE tok = nullptr;
  if (OpenProcessToken(proc, TOKEN_QUERY, &tok) == FALSE) {
    const DWORD err = GetLastError();
    CloseHandle(proc);
    if (err == ERROR_ACCESS_DENIED) {
      result.privilege = TargetWindowPrivilege::Elevated;
    }
    return result;
  }

  TOKEN_ELEVATION elev{};
  DWORD ret_len = 0;
  if (GetTokenInformation(tok, TokenElevation, &elev, sizeof(elev),
                          &ret_len) != FALSE &&
      elev.TokenIsElevated != 0) {
    CloseHandle(tok);
    CloseHandle(proc);
    result.privilege = TargetWindowPrivilege::Elevated;
    return result;
  }

  DWORD il_len = 0;
  (void)GetTokenInformation(tok, TokenIntegrityLevel, nullptr, 0, &il_len);
  if (il_len > 0 && il_len <= 4096) {
    std::vector<BYTE> il_buf(il_len);
    if (GetTokenInformation(tok, TokenIntegrityLevel, il_buf.data(), il_len,
                            &il_len) != FALSE) {
      const auto* tml =
          reinterpret_cast<const TOKEN_MANDATORY_LABEL*>(il_buf.data());
      if (tml->Label.Sid != nullptr) {
        if (PUCHAR sub_count = GetSidSubAuthorityCount(tml->Label.Sid);
            sub_count != nullptr && *sub_count > 0) {
          const DWORD rid = *GetSidSubAuthority(
              tml->Label.Sid, static_cast<DWORD>(*sub_count - 1));
          if (rid >= static_cast<DWORD>(SECURITY_MANDATORY_HIGH_RID)) {
            CloseHandle(tok);
            CloseHandle(proc);
            result.privilege = TargetWindowPrivilege::Elevated;
            return result;
          }
        }
      }
    }
  }

  CloseHandle(tok);
  CloseHandle(proc);
  result.privilege = TargetWindowPrivilege::Normal;
  return result;
}

TargetWindowProbeResult probe_target_window(bool has_point, int screen_x,
                                            int screen_y) {
  HWND hwnd = nullptr;
  if (has_point) {
    POINT pt{screen_x, screen_y};
    hwnd = WindowFromPoint(pt);
    if (hwnd != nullptr) {
      if (HWND root = GetAncestor(hwnd, GA_ROOT); root != nullptr) {
        hwnd = root;
      }
    }
  }
  if (hwnd == nullptr) {
    hwnd = GetForegroundWindow();
  }
  return probe_window_privilege(hwnd);
}

class Win32TouchInputSink final : public TouchInputSink {
 public:
  Win32TouchInputSink() {
    const auto& api = win32_touch_api();
    init_touch_ = api.init;
    inject_touch_ = api.inject;
    touch_ready_ = api.ready;
    const auto& pen_api = win32_pen_api();
    create_pen_device_ = pen_api.create_device;
    inject_pen_ = pen_api.inject;
    destroy_pen_device_ = pen_api.destroy_device;
    pen_available_ = pen_api.available;
  }

  ~Win32TouchInputSink() override {
    reset_native_touch();
    destroy_owned_touch_device();
    reset_pen_input();
    destroy_owned_pen_device();
  }

  void warp_cursor(int x, int y) override {
    ScopedPerMonitorV2Dpi dpi_guard;
    SetCursorPos(x, y);
  }

  bool current_cursor_location(int& x, int& y) override {
    ScopedPerMonitorV2Dpi dpi_guard;
    POINT pt{};
    if (!GetCursorPos(&pt)) {
      return false;
    }
    x = pt.x;
    y = pt.y;
    return true;
  }

  bool post_mouse(MouseActionKind action, int x, int y) override {
    ScopedPerMonitorV2Dpi dpi_guard;
    (void)SetCursorPos(x, y);
    int abs_x = 0;
    int abs_y = 0;
    to_virtual_absolute(x, y, abs_x, abs_y);
    INPUT input{};
    input.type = INPUT_MOUSE;
    input.mi.dx = abs_x;
    input.mi.dy = abs_y;
    input.mi.dwFlags =
        MOUSEEVENTF_ABSOLUTE | MOUSEEVENTF_VIRTUALDESK | MOUSEEVENTF_MOVE;
    switch (action) {
      case MouseActionKind::Move:
      case MouseActionKind::LeftDrag:
        break;
      case MouseActionKind::LeftDown:
        input.mi.dwFlags |= MOUSEEVENTF_LEFTDOWN;
        break;
      case MouseActionKind::LeftUp:
        input.mi.dwFlags |= MOUSEEVENTF_LEFTUP;
        break;
      case MouseActionKind::RightDown:
        input.mi.dwFlags |= MOUSEEVENTF_RIGHTDOWN;
        break;
      case MouseActionKind::RightUp:
        input.mi.dwFlags |= MOUSEEVENTF_RIGHTUP;
        break;
      case MouseActionKind::MiddleDown:
        input.mi.dwFlags |= MOUSEEVENTF_MIDDLEDOWN;
        break;
      case MouseActionKind::MiddleUp:
        input.mi.dwFlags |= MOUSEEVENTF_MIDDLEUP;
        break;
    }
    const bool ok = SendInput(1, &input, sizeof(input)) == 1;
    if (!ok) {
      handle_signal_a_failure(GetLastError(), true, x, y);
    } else if (action == MouseActionKind::LeftDown ||
               action == MouseActionKind::RightDown ||
               action == MouseActionKind::MiddleDown) {
      maybe_probe_signal_b(true, x, y, true);
    }
    return ok;
  }

  bool post_scroll(int x, int y, int delta_x, int delta_y) override {
    ScopedPerMonitorV2Dpi dpi_guard;
    if (x != 0 || y != 0) {
      POINT pt{};
      if (!GetCursorPos(&pt) || std::abs(pt.x - x) > 4 ||
          std::abs(pt.y - y) > 4) {
        (void)SetCursorPos(x, y);
      }
    }
    bool ok = send_wheel_inputs(delta_x, delta_y);
    if (!ok) {
      handle_signal_a_failure(GetLastError(), x != 0 || y != 0, x, y);
    }
    return ok;
  }

  bool post_shortcut(ShortcutKey shortcut) override {
    std::vector<INPUT> inputs;
    auto push_key = [&](WORD vk, bool up) {
      INPUT in{};
      in.type = INPUT_KEYBOARD;
      in.ki.wVk = vk;
      in.ki.dwFlags = up ? KEYEVENTF_KEYUP : 0;
      inputs.push_back(in);
    };
    switch (shortcut) {
      case ShortcutKey::ZoomIn:
        push_key(VK_CONTROL, false);
        push_key(VK_OEM_PLUS, false);
        push_key(VK_OEM_PLUS, true);
        push_key(VK_CONTROL, true);
        break;
      case ShortcutKey::ZoomOut:
        push_key(VK_CONTROL, false);
        push_key(VK_OEM_MINUS, false);
        push_key(VK_OEM_MINUS, true);
        push_key(VK_CONTROL, true);
        break;
      case ShortcutKey::PrevDesktop:
        push_key(VK_LWIN, false);
        push_key(VK_CONTROL, false);
        push_key(VK_LEFT, false);
        push_key(VK_LEFT, true);
        push_key(VK_CONTROL, true);
        push_key(VK_LWIN, true);
        break;
      case ShortcutKey::NextDesktop:
        push_key(VK_LWIN, false);
        push_key(VK_CONTROL, false);
        push_key(VK_RIGHT, false);
        push_key(VK_RIGHT, true);
        push_key(VK_CONTROL, true);
        push_key(VK_LWIN, true);
        break;
      case ShortcutKey::TaskView:
        push_key(VK_LWIN, false);
        push_key(VK_TAB, false);
        push_key(VK_TAB, true);
        push_key(VK_LWIN, true);
        break;
      case ShortcutKey::ShowDesktop:
        push_key(VK_LWIN, false);
        push_key('D', false);
        push_key('D', true);
        push_key(VK_LWIN, true);
        break;
    }
    if (inputs.empty()) {
      return false;
    }
    const bool ok =
        SendInput(static_cast<UINT>(inputs.size()), inputs.data(),
                  sizeof(INPUT)) == inputs.size();
    if (!ok) {
      handle_signal_a_failure(GetLastError(), false, 0, 0);
    } else {
      maybe_probe_signal_b(false, 0, 0, true);
    }
    return ok;
  }

  bool post_key(std::uint32_t keycode, bool down) override {
    INPUT input{};
    input.type = INPUT_KEYBOARD;
    input.ki.wVk = static_cast<WORD>(keycode);
    input.ki.dwFlags = down ? 0 : KEYEVENTF_KEYUP;
    const bool ok = SendInput(1, &input, sizeof(input)) == 1;
    if (!ok) {
      handle_signal_a_failure(GetLastError(), false, 0, 0);
    } else if (down) {
      maybe_probe_signal_b(false, 0, 0, true);
    }
    return ok;
  }

  bool post_mouse_relative(int dx, int dy) override {
    INPUT input{};
    input.type = INPUT_MOUSE;
    input.mi.dx = dx;
    input.mi.dy = dy;
    input.mi.dwFlags = MOUSEEVENTF_MOVE;
    const bool ok = SendInput(1, &input, sizeof(input)) == 1;
    if (!ok) {
      handle_signal_a_failure(GetLastError(), false, 0, 0);
    }
    return ok;
  }

  bool post_mouse_button(MouseButtonKind button, bool down) override {
    INPUT input{};
    input.type = INPUT_MOUSE;
    switch (button) {
      case MouseButtonKind::Left:
        input.mi.dwFlags = down ? MOUSEEVENTF_LEFTDOWN : MOUSEEVENTF_LEFTUP;
        break;
      case MouseButtonKind::Right:
        input.mi.dwFlags = down ? MOUSEEVENTF_RIGHTDOWN : MOUSEEVENTF_RIGHTUP;
        break;
      case MouseButtonKind::Middle:
        input.mi.dwFlags = down ? MOUSEEVENTF_MIDDLEDOWN : MOUSEEVENTF_MIDDLEUP;
        break;
      case MouseButtonKind::Back:
        input.mi.dwFlags = down ? MOUSEEVENTF_XDOWN : MOUSEEVENTF_XUP;
        input.mi.mouseData = XBUTTON1;
        break;
      case MouseButtonKind::Forward:
        input.mi.dwFlags = down ? MOUSEEVENTF_XDOWN : MOUSEEVENTF_XUP;
        input.mi.mouseData = XBUTTON2;
        break;
    }
    const bool ok = SendInput(1, &input, sizeof(input)) == 1;
    if (!ok) {
      handle_signal_a_failure(GetLastError(), false, 0, 0);
    } else if (down) {
      maybe_probe_signal_b(false, 0, 0, true);
    }
    return ok;
  }

  bool post_wheel_delta(int delta_x, int delta_y) override {
    bool ok = send_wheel_inputs(delta_x, delta_y);
    if (!ok) {
      handle_signal_a_failure(GetLastError(), false, 0, 0);
    }
    return ok;
  }

  bool post_scancode_key(std::uint16_t scancode, bool extended,
                         bool down) override {
    INPUT input{};
    input.type = INPUT_KEYBOARD;
    // Standard Windows layouts map Set-1 scan codes 0x64..0x6B to VK_F13..VK_F20.
    // On custom layouts where VSC->VK translation returns 0, fall back to explicit
    // VK_F13..VK_F20 so dictation/hotkey listeners still receive the key.
    if (!extended && scancode >= 0x64 && scancode <= 0x6B &&
        MapVirtualKeyW(scancode, MAPVK_VSC_TO_VK_EX) == 0) {
      input.ki.wVk = static_cast<WORD>(VK_F13 + (scancode - 0x64));
      input.ki.wScan = scancode;
      input.ki.dwFlags = down ? 0 : KEYEVENTF_KEYUP;
    } else {
      input.ki.wScan = scancode;
      input.ki.dwFlags = KEYEVENTF_SCANCODE |
                         (extended ? KEYEVENTF_EXTENDEDKEY : 0) |
                         (down ? 0 : KEYEVENTF_KEYUP);
    }
    const bool ok = SendInput(1, &input, sizeof(input)) == 1;
    if (!ok) {
      handle_signal_a_failure(GetLastError(), false, 0, 0);
    } else if (down) {
      maybe_probe_signal_b(false, 0, 0, true);
    }
    return ok;
  }

  bool post_vk_key(std::uint16_t vk, bool down) override {
    INPUT input{};
    input.type = INPUT_KEYBOARD;
    input.ki.wVk = vk;
    input.ki.dwFlags = down ? 0 : KEYEVENTF_KEYUP;
    const bool ok = SendInput(1, &input, sizeof(input)) == 1;
    if (!ok) {
      handle_signal_a_failure(GetLastError(), false, 0, 0);
    } else if (down) {
      maybe_probe_signal_b(false, 0, 0, true);
    }
    return ok;
  }

  DesktopRect desktop_union_bounds(const InjectorTarget& fallback) override {
    ScopedPerMonitorV2Dpi dpi_guard;
    const int w = GetSystemMetrics(SM_CXVIRTUALSCREEN);
    const int h = GetSystemMetrics(SM_CYVIRTUALSCREEN);
    if (w <= 0 || h <= 0) {
      return {fallback.left, fallback.top, fallback.width, fallback.height};
    }
    return {GetSystemMetrics(SM_XVIRTUALSCREEN),
            GetSystemMetrics(SM_YVIRTUALSCREEN), w, h};
  }

  DesktopRect primary_screen_bounds(const InjectorTarget& fallback) override {
    ScopedPerMonitorV2Dpi dpi_guard;
    const int w = GetSystemMetrics(SM_CXSCREEN);
    const int h = GetSystemMetrics(SM_CYSCREEN);
    if (w > 0 && h > 0) {
      return {0, 0, w, h};
    }
    return desktop_union_bounds(fallback);
  }

  [[nodiscard]] bool native_touch_available() const override {
    return pen_available_ || touch_ready_;
  }

  bool send_native_touch(
      const std::vector<TouchContactSample>& contacts) override {
    if (pen_available_ && create_pen_device_ != nullptr &&
        inject_pen_ != nullptr) {
      ScopedPerMonitorV2Dpi dpi_guard;
      const DesktopRect vbounds = query_virtual_screen_bounds();
      if (!ensure_touch_device_for_bounds(vbounds)) {
        return false;
      }
      auto dispatch = [&]() -> bool {
        int next_primary = touch_primary_id_;
        const auto items = plan_synthetic_touch_frame(
            prev_contacts_, contacts, next_primary, vbounds, false);
        if (items.empty()) {
          prev_contacts_.clear();
          touch_primary_id_ = -1;
          return true;
        }
        const bool has_new_down = std::any_of(
            contacts.begin(), contacts.end(),
            [&](const TouchContactSample& c) {
              return prev_contacts_.count(c.id) == 0;
            });
        if (inject_synthetic_touch_items(touch_device_, items)) {
          std::map<int, TouchContactSample> next_prev;
          for (const auto& c : contacts) {
            if (next_prev.size() >= 10) {
              break;
            }
            next_prev[c.id] = c;
          }
          prev_contacts_ = std::move(next_prev);
          touch_primary_id_ = next_primary;
          if (has_new_down && !contacts.empty()) {
            maybe_probe_signal_b(true, contacts.front().screen_x,
                                 contacts.front().screen_y, true);
          }
          return true;
        }
        return false;
      };
      if (dispatch()) {
        return true;
      }
      const DWORD err = GetLastError();
      if (err == ERROR_INVALID_HANDLE) {
        destroy_owned_touch_device();
        prev_contacts_.clear();
        touch_primary_id_ = -1;
        if (ensure_touch_device_for_bounds(vbounds)) {
          if (dispatch()) {
            return true;
          }
          handle_signal_a_failure(
              GetLastError(), !contacts.empty(),
              contacts.empty() ? 0 : contacts.front().screen_x,
              contacts.empty() ? 0 : contacts.front().screen_y);
          release_touch_on_device(touch_device_, vbounds);
          return false;
        }
      }
      handle_signal_a_failure(
          err, !contacts.empty(),
          contacts.empty() ? 0 : contacts.front().screen_x,
          contacts.empty() ? 0 : contacts.front().screen_y);
      release_touch_on_device(touch_device_, vbounds);
      return false;
    }
    if (!touch_ready_ || inject_touch_ == nullptr) {
      return false;
    }
    ScopedPerMonitorV2Dpi dpi_guard;
    std::vector<DmPointerTouchInfo> payload;
    std::map<int, TouchContactSample> next_prev;
    bool has_new_down = false;

    for (const auto& c : contacts) {
      if (payload.size() >= 10) {
        break;
      }
      const bool existed = prev_contacts_.count(c.id) != 0;
      if (!existed) {
        has_new_down = true;
      }
      DmPointerTouchInfo info{};
      info.pointerInfo.pointerType = PT_TOUCH;
      info.pointerInfo.pointerId = static_cast<UINT32>(c.id);
      info.pointerInfo.pointerFlags =
          POINTER_FLAG_INRANGE | POINTER_FLAG_INCONTACT |
          (existed ? POINTER_FLAG_UPDATE : POINTER_FLAG_DOWN);
      info.pointerInfo.ptPixelLocation.x = c.screen_x;
      info.pointerInfo.ptPixelLocation.y = c.screen_y;
      info.pointerInfo.ptPixelLocationRaw = info.pointerInfo.ptPixelLocation;
      info.pointerInfo.historyCount = 1;
      info.touchMask = 0x00000001 | 0x00000002 | 0x00000004;
      info.rcContact = {c.screen_x - 2, c.screen_y - 2, c.screen_x + 2,
                        c.screen_y + 2};
      info.rcContactRaw = info.rcContact;
      info.orientation = 90;
      info.pressure = 512;
      payload.push_back(info);
      next_prev[c.id] = c;
    }
    for (const auto& [old_id, old_sample] : prev_contacts_) {
      if (next_prev.count(old_id) == 0 && payload.size() < 10) {
        DmPointerTouchInfo info{};
        info.pointerInfo.pointerType = PT_TOUCH;
        info.pointerInfo.pointerId = static_cast<UINT32>(old_id);
        info.pointerInfo.pointerFlags = POINTER_FLAG_UP;
        info.pointerInfo.ptPixelLocation.x = old_sample.screen_x;
        info.pointerInfo.ptPixelLocation.y = old_sample.screen_y;
        info.pointerInfo.ptPixelLocationRaw = info.pointerInfo.ptPixelLocation;
        info.pointerInfo.historyCount = 1;
        payload.push_back(info);
      }
    }
    if (payload.empty()) {
      prev_contacts_.clear();
      return true;
    }
    if (inject_touch_(static_cast<UINT32>(payload.size()), payload.data()) !=
        FALSE) {
      prev_contacts_ = std::move(next_prev);
      if (has_new_down && !contacts.empty()) {
        maybe_probe_signal_b(true, contacts.front().screen_x,
                             contacts.front().screen_y, true);
      }
      return true;
    }
    const DWORD touch_err = GetLastError();
    handle_signal_a_failure(
        touch_err, !contacts.empty(),
        contacts.empty() ? 0 : contacts.front().screen_x,
        contacts.empty() ? 0 : contacts.front().screen_y);
    // Injection failed (e.g. UIPI): release any previously active contacts so
    // none stay dangling in the kernel touch context, and reset local tracking.
    if (!prev_contacts_.empty()) {
      std::vector<DmPointerTouchInfo> cancel_payload;
      for (const auto& [old_id, old_sample] : prev_contacts_) {
        if (cancel_payload.size() >= 10) {
          break;
        }
        DmPointerTouchInfo info{};
        info.pointerInfo.pointerType = PT_TOUCH;
        info.pointerInfo.pointerId = static_cast<UINT32>(old_id);
        info.pointerInfo.pointerFlags = POINTER_FLAG_UP | POINTER_FLAG_CANCELED;
        info.pointerInfo.ptPixelLocation.x = old_sample.screen_x;
        info.pointerInfo.ptPixelLocation.y = old_sample.screen_y;
        info.pointerInfo.ptPixelLocationRaw = info.pointerInfo.ptPixelLocation;
        info.pointerInfo.historyCount = 1;
        cancel_payload.push_back(info);
      }
      if (!cancel_payload.empty()) {
        (void)inject_touch_(static_cast<UINT32>(cancel_payload.size()),
                            cancel_payload.data());
      }
      prev_contacts_.clear();
    }
    return false;
  }

  void reset_native_touch() override {
    if (prev_contacts_.empty()) {
      touch_primary_id_ = -1;
      return;
    }
    if (pen_available_ && touch_device_ != nullptr) {
      ScopedPerMonitorV2Dpi dpi_guard;
      release_touch_on_device(touch_device_, touch_virtual_bounds_);
      return;
    }
    (void)send_native_touch({});
  }

  [[nodiscard]] bool pen_injection_available() const override {
    return pen_available_;
  }

  void notify_display_topology_changed() override {
    pen_topology_dirty_ = true;
    touch_topology_dirty_ = true;
  }

  void set_uipi_callbacks(UipiSignalCallbacks callbacks) override {
    uipi_ = std::move(callbacks);
  }

  bool send_pen_input(const PenContactSample& sample) override {
    if (!pen_available_ || inject_pen_ == nullptr) {
      return false;
    }
    ScopedPerMonitorV2Dpi dpi_guard;
    const DesktopRect vbounds = query_virtual_screen_bounds();
    if (!ensure_pen_device_for_bounds(vbounds)) {
      return false;
    }

    auto dispatch = [&]() {
      return inject_pen_to_device(pen_device_, vbounds, sample);
    };
    if (dispatch()) {
      if (sample.phase == deskmate::protocol::PenPhase::Down ||
          sample.barrel) {
        maybe_probe_signal_b(true, sample.screen_x, sample.screen_y, true);
      }
      return true;
    }
    const DWORD err = GetLastError();
    if (err == ERROR_INVALID_HANDLE) {
      destroy_owned_pen_device();
      pen_in_range_ = false;
      pen_in_contact_ = false;
      if (ensure_pen_device_for_bounds(vbounds)) {
        if (dispatch()) {
          if (sample.phase == deskmate::protocol::PenPhase::Down ||
              sample.barrel) {
            maybe_probe_signal_b(true, sample.screen_x, sample.screen_y, true);
          }
          return true;
        }
        handle_signal_a_failure(GetLastError(), true, sample.screen_x,
                                sample.screen_y);
        return false;
      }
    }
    handle_signal_a_failure(err, true, sample.screen_x, sample.screen_y);
    return false;
  }

  void reset_pen_input() override {
    if (!pen_available_ || pen_device_ == nullptr ||
        (!pen_in_range_ && !pen_in_contact_)) {
      pen_in_range_ = false;
      pen_in_contact_ = false;
      return;
    }
    ScopedPerMonitorV2Dpi dpi_guard;
    release_pen_on_device(pen_device_, pen_virtual_bounds_);
  }

 private:
  static DesktopRect query_virtual_screen_bounds() {
    const int vx = GetSystemMetrics(SM_XVIRTUALSCREEN);
    const int vy = GetSystemMetrics(SM_YVIRTUALSCREEN);
    const int vw = GetSystemMetrics(SM_CXVIRTUALSCREEN);
    const int vh = GetSystemMetrics(SM_CYVIRTUALSCREEN);
    return {vx, vy, std::max(0, vw), std::max(0, vh)};
  }

  void destroy_owned_pen_device() {
    if (pen_device_ != nullptr && destroy_pen_device_ != nullptr) {
      destroy_pen_device_(pen_device_);
    }
    pen_device_ = nullptr;
    pen_virtual_bounds_ = {};
  }

  bool inject_pen_to_device(HANDLE device, const DesktopRect& vbounds,
                            const PenContactSample& sample) {
    if (device == nullptr || inject_pen_ == nullptr) {
      return false;
    }
    const SyntheticPoint pt =
        to_synthetic_pointer_pixel(sample.screen_x, sample.screen_y, vbounds);
    const auto steps =
        plan_synthetic_pen_frames(pen_in_range_, pen_in_contact_, sample);
    if (steps.empty()) {
      return true;
    }

    for (const auto& step : steps) {
      DmPointerTypeInfo pti{};
      pti.type = PT_PEN;
      auto& pen = pti.penInfo;
      pen.pointerInfo.pointerType = PT_PEN;
      pen.pointerInfo.pointerId = 1;
      pen.pointerInfo.pointerFlags = step.pointer_flags;
      pen.pointerInfo.ptPixelLocation.x = pt.x;
      pen.pointerInfo.ptPixelLocation.y = pt.y;
      pen.pointerInfo.ptPixelLocationRaw.x = pt.x;
      pen.pointerInfo.ptPixelLocationRaw.y = pt.y;
      pen.pointerInfo.historyCount = 1;
      pen.pointerInfo.dwTime = 0;
      pen.pointerInfo.PerformanceCount = 0;
      pen.pointerInfo.ButtonChangeType = step.button_change_type;
      pen.penFlags = step.pen_flags;
      pen.penMask = step.pen_mask;
      pen.pressure = step.pressure;
      pen.rotation = step.rotation;
      pen.tiltX = step.tilt_x;
      pen.tiltY = step.tilt_y;

      if (inject_pen_(device, &pti, 1) == FALSE) {
        return false;
      }
      pen_last_x_ = sample.screen_x;
      pen_last_y_ = sample.screen_y;
      pen_in_range_ = step.next_in_range;
      pen_in_contact_ = step.next_in_contact;
    }
    return true;
  }

  void release_pen_on_device(HANDLE device, const DesktopRect& vbounds) {
    if (device == nullptr || (!pen_in_range_ && !pen_in_contact_)) {
      pen_in_range_ = false;
      pen_in_contact_ = false;
      return;
    }
    const int last_x = pen_last_x_;
    const int last_y = pen_last_y_;
    if (pen_in_contact_) {
      PenContactSample cancel_sample{};
      cancel_sample.phase = deskmate::protocol::PenPhase::Cancel;
      cancel_sample.screen_x = last_x;
      cancel_sample.screen_y = last_y;
      cancel_sample.in_range = false;
      cancel_sample.in_contact = false;
      (void)inject_pen_to_device(device, vbounds, cancel_sample);
    }
    if (pen_in_range_) {
      PenContactSample exit_sample{};
      exit_sample.phase = deskmate::protocol::PenPhase::HoverExit;
      exit_sample.screen_x = last_x;
      exit_sample.screen_y = last_y;
      exit_sample.in_range = false;
      exit_sample.in_contact = false;
      (void)inject_pen_to_device(device, vbounds, exit_sample);
    }
    pen_in_range_ = false;
    pen_in_contact_ = false;
  }

  bool ensure_pen_device_for_bounds(const DesktopRect& vbounds) {
    if (create_pen_device_ == nullptr || inject_pen_ == nullptr) {
      return false;
    }
    const bool need_rebuild =
        (pen_device_ == nullptr) || pen_topology_dirty_ ||
        virtual_bounds_changed(pen_virtual_bounds_, vbounds);
    if (!need_rebuild) {
      return true;
    }
    if (pen_device_ != nullptr) {
      release_pen_on_device(pen_device_, pen_virtual_bounds_);
      destroy_owned_pen_device();
    }
    pen_in_range_ = false;
    pen_in_contact_ = false;
    pen_device_ =
        create_pen_device_(PT_PEN, 1, POINTER_FEEDBACK_DEFAULT);
    if (pen_device_ == nullptr) {
      pen_topology_dirty_ = true;
      return false;
    }
    pen_virtual_bounds_ = vbounds;
    pen_topology_dirty_ = false;
    return true;
  }

  static void to_virtual_absolute(int sx, int sy, int& abs_x, int& abs_y) {
    ScopedPerMonitorV2Dpi dpi_guard;
    const int vw = std::max(1, GetSystemMetrics(SM_CXVIRTUALSCREEN) - 1);
    const int vh = std::max(1, GetSystemMetrics(SM_CYVIRTUALSCREEN) - 1);
    const int vx = GetSystemMetrics(SM_XVIRTUALSCREEN);
    const int vy = GetSystemMetrics(SM_YVIRTUALSCREEN);
    abs_x = static_cast<int>(
        std::lround(static_cast<double>(sx - vx) * 65535.0 / vw));
    abs_y = static_cast<int>(
        std::lround(static_cast<double>(sy - vy) * 65535.0 / vh));
  }

  void destroy_owned_touch_device() {
    if (touch_device_ != nullptr && destroy_pen_device_ != nullptr) {
      destroy_pen_device_(touch_device_);
    }
    touch_device_ = nullptr;
    touch_virtual_bounds_ = {};
  }

  bool inject_synthetic_touch_items(
      HANDLE device, const std::vector<SyntheticTouchFrameItem>& items) {
    if (device == nullptr || inject_pen_ == nullptr) {
      return false;
    }
    if (items.empty()) {
      return true;
    }
    std::vector<DmPointerTypeInfo> payload;
    payload.reserve(items.size());
    for (const auto& item : items) {
      DmPointerTypeInfo pti{};
      pti.type = PT_TOUCH;
      auto& ti = pti.touchInfo;
      ti.pointerInfo.pointerType = PT_TOUCH;
      ti.pointerInfo.pointerId = item.pointer_id;
      ti.pointerInfo.pointerFlags = item.pointer_flags;
      ti.pointerInfo.ptPixelLocation.x = item.x;
      ti.pointerInfo.ptPixelLocation.y = item.y;
      ti.pointerInfo.ptPixelLocationRaw.x = item.x;
      ti.pointerInfo.ptPixelLocationRaw.y = item.y;
      ti.pointerInfo.historyCount = 1;
      ti.pointerInfo.dwTime = 0;
      ti.pointerInfo.PerformanceCount = 0;
      ti.pointerInfo.ButtonChangeType = item.button_change_type;
      ti.touchMask = 0x00000001 | 0x00000002 | 0x00000004;
      ti.rcContact = {item.contact_left, item.contact_top, item.contact_right,
                      item.contact_bottom};
      ti.rcContactRaw = ti.rcContact;
      ti.orientation = 90;
      ti.pressure = 512;
      payload.push_back(pti);
    }
    return inject_pen_(device, payload.data(),
                       static_cast<UINT32>(payload.size())) != FALSE;
  }

  void release_touch_on_device(HANDLE device, const DesktopRect& vbounds) {
    if (device == nullptr || prev_contacts_.empty()) {
      prev_contacts_.clear();
      touch_primary_id_ = -1;
      return;
    }
    int tmp_primary = touch_primary_id_;
    const auto cancel_items = plan_synthetic_touch_frame(
        prev_contacts_, {}, tmp_primary, vbounds, true);
    if (!cancel_items.empty()) {
      (void)inject_synthetic_touch_items(device, cancel_items);
    }
    prev_contacts_.clear();
    touch_primary_id_ = -1;
  }

  bool ensure_touch_device_for_bounds(const DesktopRect& vbounds) {
    if (create_pen_device_ == nullptr || inject_pen_ == nullptr) {
      return false;
    }
    const bool need_rebuild =
        (touch_device_ == nullptr) || touch_topology_dirty_ ||
        virtual_bounds_changed(touch_virtual_bounds_, vbounds);
    if (!need_rebuild) {
      return true;
    }
    if (touch_device_ != nullptr) {
      release_touch_on_device(touch_device_, touch_virtual_bounds_);
      destroy_owned_touch_device();
    }
    prev_contacts_.clear();
    touch_primary_id_ = -1;
    touch_device_ = create_pen_device_(PT_TOUCH, 10, POINTER_FEEDBACK_INDIRECT);
    if (touch_device_ == nullptr) {
      touch_topology_dirty_ = true;
      return false;
    }
    touch_virtual_bounds_ = vbounds;
    touch_topology_dirty_ = false;
    return true;
  }

  FnInitializeTouchInjection init_touch_{};
  FnInjectTouchInput inject_touch_{};
  bool touch_ready_{false};
  FnCreateSyntheticPointerDevice create_pen_device_{};
  FnInjectSyntheticPointerInput inject_pen_{};
  FnDestroySyntheticPointerDevice destroy_pen_device_{};
  bool pen_available_{false};
  HANDLE pen_device_{nullptr};
  DesktopRect pen_virtual_bounds_{};
  bool pen_topology_dirty_{true};
  bool pen_in_range_{false};
  bool pen_in_contact_{false};
  int pen_last_x_{0};
  int pen_last_y_{0};
  bool send_wheel_inputs(int delta_x, int delta_y) {
    bool ok = true;
    if (delta_y != 0) {
      INPUT v{};
      v.type = INPUT_MOUSE;
      v.mi.dwFlags = MOUSEEVENTF_WHEEL;
      v.mi.mouseData = static_cast<DWORD>(delta_y);
      ok = ok && (SendInput(1, &v, sizeof(v)) == 1);
    }
    if (delta_x != 0) {
      INPUT h{};
      h.type = INPUT_MOUSE;
      h.mi.dwFlags = MOUSEEVENTF_HWHEEL;
      h.mi.mouseData = static_cast<DWORD>(delta_x);
      ok = ok && (SendInput(1, &h, sizeof(h)) == 1);
    }
    return ok;
  }

  void handle_signal_a_failure(DWORD err, bool has_point, int screen_x,
                               int screen_y) {
    if (uipi_.self_elevated || !uipi_.on_blocked ||
        !is_uipi_access_error(err)) {
      return;
    }
    HDESK input_desk = OpenInputDesktop(0, FALSE, DESKTOP_READOBJECTS);
    if (input_desk == nullptr) {
      if (GetLastError() == ERROR_ACCESS_DENIED) {
        return;
      }
    } else {
      CloseDesktop(input_desk);
    }

    const auto res = probe_target_window(has_point, screen_x, screen_y);
    if (res.privilege == TargetWindowPrivilege::Elevated) {
      uipi_.on_blocked(res.process_name, monotonic_ms());
      return;
    }

    TargetWindowProbeResult fg{};
    if (has_point) {
      fg = probe_window_privilege(GetForegroundWindow());
      if (fg.privilege == TargetWindowPrivilege::Elevated) {
        uipi_.on_blocked(fg.process_name, monotonic_ms());
        return;
      }
    }

    if (res.privilege == TargetWindowPrivilege::Normal ||
        (has_point && fg.privilege == TargetWindowPrivilege::Normal)) {
      return;
    }

    uipi_.on_blocked({}, monotonic_ms());
  }

  void maybe_probe_signal_b(bool has_point, int screen_x, int screen_y,
                            bool injection_ok) {
    if (uipi_.self_elevated || !uipi_.should_probe_target) {
      return;
    }
    const std::int64_t now_ms = monotonic_ms();
    if (!uipi_.should_probe_target(now_ms)) {
      return;
    }
    const auto res = probe_target_window(has_point, screen_x, screen_y);
    if (res.privilege == TargetWindowPrivilege::Elevated) {
      if (uipi_.on_blocked) {
        uipi_.on_blocked(res.process_name, now_ms);
      }
    } else if (res.privilege == TargetWindowPrivilege::Normal &&
               injection_ok) {
      if (uipi_.on_normal_input) {
        uipi_.on_normal_input(now_ms);
      }
    }
  }

  HANDLE touch_device_{nullptr};
  DesktopRect touch_virtual_bounds_{};
  bool touch_topology_dirty_{true};
  int touch_primary_id_{-1};
  std::map<int, TouchContactSample> prev_contacts_;
  UipiSignalCallbacks uipi_;
};

#else

class NullTouchInputSink final : public TouchInputSink {
 public:
  void warp_cursor(int, int) override {}
  bool current_cursor_location(int&, int&) override { return false; }
  bool post_mouse(MouseActionKind, int, int) override { return true; }
  bool post_scroll(int, int, int, int) override { return true; }
  bool post_shortcut(ShortcutKey) override { return true; }
  bool post_key(std::uint32_t, bool) override { return false; }
  bool post_mouse_relative(int, int) override { return true; }
  bool post_mouse_button(MouseButtonKind, bool) override { return true; }
  bool post_wheel_delta(int, int) override { return true; }
  bool post_scancode_key(std::uint16_t, bool, bool) override { return true; }
  bool post_vk_key(std::uint16_t, bool) override { return true; }
  DesktopRect desktop_union_bounds(const InjectorTarget& fallback) override {
    return {fallback.left, fallback.top, fallback.width, fallback.height};
  }
  DesktopRect primary_screen_bounds(const InjectorTarget& fallback) override {
    if (fallback.width > 0 && fallback.height > 0) {
      return {fallback.left, fallback.top, fallback.width, fallback.height};
    }
    return {0, 0, 1920, 1200};
  }
  [[nodiscard]] bool native_touch_available() const override { return false; }
  bool send_native_touch(const std::vector<TouchContactSample>&) override {
    return false;
  }
  void reset_native_touch() override {}
};

#endif

}  // namespace

std::unique_ptr<TouchInputSink> make_win32_touch_sink() {
#ifdef _WIN32
  return std::make_unique<Win32TouchInputSink>();
#else
  return std::make_unique<NullTouchInputSink>();
#endif
}

std::vector<std::uint16_t> utf8_to_utf16_code_units(std::string_view utf8) {
  if (utf8.empty()) {
    return {};
  }
  std::vector<std::uint16_t> out;
  out.reserve(utf8.size());
  const std::size_t n = utf8.size();
  std::size_t i = 0;
  while (i < n) {
    const auto b0 = static_cast<std::uint8_t>(utf8[i]);
    std::uint32_t code_point = 0;
    if (b0 < 0x80U) {
      code_point = b0;
      i += 1;
    } else if (b0 >= 0xC2U && b0 <= 0xDFU) {
      if (i + 1 >= n) {
        return {};
      }
      const auto b1 = static_cast<std::uint8_t>(utf8[i + 1]);
      if (b1 < 0x80U || b1 > 0xBFU) {
        return {};
      }
      code_point =
          ((static_cast<std::uint32_t>(b0 & 0x1FU)) << 6U) |
          static_cast<std::uint32_t>(b1 & 0x3FU);
      i += 2;
    } else if (b0 >= 0xE0U && b0 <= 0xEFU) {
      if (i + 2 >= n) {
        return {};
      }
      const auto b1 = static_cast<std::uint8_t>(utf8[i + 1]);
      const auto b2 = static_cast<std::uint8_t>(utf8[i + 2]);
      if (b2 < 0x80U || b2 > 0xBFU) {
        return {};
      }
      if (b0 == 0xE0U) {
        if (b1 < 0xA0U || b1 > 0xBFU) {
          return {};
        }
      } else if (b0 == 0xEDU) {
        // Reject UTF-16 surrogates (U+D800..U+DFFF).
        if (b1 < 0x80U || b1 > 0x9FU) {
          return {};
        }
      } else if (b1 < 0x80U || b1 > 0xBFU) {
        return {};
      }
      code_point =
          ((static_cast<std::uint32_t>(b0 & 0x0FU)) << 12U) |
          ((static_cast<std::uint32_t>(b1 & 0x3FU)) << 6U) |
          static_cast<std::uint32_t>(b2 & 0x3FU);
      i += 3;
    } else if (b0 >= 0xF0U && b0 <= 0xF4U) {
      if (i + 3 >= n) {
        return {};
      }
      const auto b1 = static_cast<std::uint8_t>(utf8[i + 1]);
      const auto b2 = static_cast<std::uint8_t>(utf8[i + 2]);
      const auto b3 = static_cast<std::uint8_t>(utf8[i + 3]);
      if (b2 < 0x80U || b2 > 0xBFU || b3 < 0x80U || b3 > 0xBFU) {
        return {};
      }
      if (b0 == 0xF0U) {
        if (b1 < 0x90U || b1 > 0xBFU) {
          return {};
        }
      } else if (b0 == 0xF4U) {
        if (b1 < 0x80U || b1 > 0x8FU) {
          return {};
        }
      } else if (b1 < 0x80U || b1 > 0xBFU) {
        return {};
      }
      code_point =
          ((static_cast<std::uint32_t>(b0 & 0x07U)) << 18U) |
          ((static_cast<std::uint32_t>(b1 & 0x3FU)) << 12U) |
          ((static_cast<std::uint32_t>(b2 & 0x3FU)) << 6U) |
          static_cast<std::uint32_t>(b3 & 0x3FU);
      i += 4;
    } else {
      return {};
    }

    if (code_point <= 0xFFFFU) {
      out.push_back(static_cast<std::uint16_t>(code_point));
    } else {
      const std::uint32_t adjusted = code_point - 0x10000U;
      out.push_back(static_cast<std::uint16_t>(0xD800U + (adjusted >> 10U)));
      out.push_back(static_cast<std::uint16_t>(0xDC00U + (adjusted & 0x3FFU)));
    }
  }
  return out;
}

bool inject_text_input(std::string_view utf8) {
  const std::vector<std::uint16_t> units = utf8_to_utf16_code_units(utf8);
  if (units.empty()) {
    return false;
  }
#ifdef _WIN32
  std::vector<INPUT> inputs;
  inputs.reserve(units.size() * 2U);
  for (const std::uint16_t unit : units) {
    INPUT down{};
    down.type = INPUT_KEYBOARD;
    down.ki.wVk = 0;
    down.ki.wScan = static_cast<WORD>(unit);
    down.ki.dwFlags = KEYEVENTF_UNICODE;
    inputs.push_back(down);

    INPUT up{};
    up.type = INPUT_KEYBOARD;
    up.ki.wVk = 0;
    up.ki.wScan = static_cast<WORD>(unit);
    up.ki.dwFlags = KEYEVENTF_UNICODE | KEYEVENTF_KEYUP;
    inputs.push_back(up);
  }
  const UINT sent =
      SendInput(static_cast<UINT>(inputs.size()), inputs.data(), sizeof(INPUT));
  return sent == static_cast<UINT>(inputs.size());
#else
  return false;
#endif
}

}  // namespace deskmate::windows
