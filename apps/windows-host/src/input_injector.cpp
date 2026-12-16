#include "deskmate/windows/input_injector.hpp"

#include "deskmate/windows/trackpad_engine.hpp"
#include "deskmate/windows/uipi_guard.hpp"

#include <algorithm>
#include <array>
#include <string_view>
#include <chrono>
#include <cmath>
#include <cstddef>
#include <mutex>
#include <vector>

#ifdef _WIN32
#include <windows.h>
#endif

namespace deskmate::windows {

const char* touch_mode_id(TouchInputMode mode) noexcept {
  switch (mode) {
    case TouchInputMode::NativeTouch:
      return "native_touch";
    case TouchInputMode::VirtualTrackpad:
      return "virtual_trackpad";
    case TouchInputMode::CompatibleGestures:
      return "compatible_gestures";
    case TouchInputMode::SingleTouchOnly:
      return "single_touch_only";
    case TouchInputMode::GameTouch:
      return "game_touch";
  }
  return "compatible_gestures";
}

TouchInputMode touch_mode_from_id(const std::string& id) noexcept {
  if (id == "native_touch") {
    return TouchInputMode::NativeTouch;
  }
  if (id == "virtual_trackpad") {
    return TouchInputMode::VirtualTrackpad;
  }
  if (id == "single_touch_only") {
    return TouchInputMode::SingleTouchOnly;
  }
  if (id == "game_touch") {
    return TouchInputMode::GameTouch;
  }
  return TouchInputMode::CompatibleGestures;
}

std::string touch_mode_display_name(TouchInputMode mode) {
  switch (mode) {
    case TouchInputMode::NativeTouch:
      return "原生屏幕触控 (实验性)";
    case TouchInputMode::VirtualTrackpad:
      return "虚拟触控板";
    case TouchInputMode::CompatibleGestures:
      return "兼容手势映射";
    case TouchInputMode::SingleTouchOnly:
      return "仅单点触控";
    case TouchInputMode::GameTouch:
      return "触屏游戏模式（卡牌/策略直控）";
  }
  return "兼容手势映射";
}

std::string touch_mode_short_label(TouchInputMode mode) {
  switch (mode) {
    case TouchInputMode::NativeTouch:
      return "原生触控";
    case TouchInputMode::VirtualTrackpad:
      return "虚拟触控板";
    case TouchInputMode::CompatibleGestures:
      return "兼容手势";
    case TouchInputMode::SingleTouchOnly:
      return "仅单点触控";
    case TouchInputMode::GameTouch:
      return "触屏游戏";
  }
  return "兼容手势";
}

std::string touch_mode_summary_text(TouchInputMode mode) {
  switch (mode) {
    case TouchInputMode::NativeTouch:
      return "将客户端触点通过 Windows 触摸注入传给应用，支持最多 10 个独立触点；不可用时自动采用兼容手势映射。";
    case TouchInputMode::VirtualTrackpad:
      return "与键鼠模式同款物理触控板引擎：支持单指精准移动/轻拍拖拽、双指 120 Hz 惯性滚动/右键/捏合与三指拖移手势。";
    case TouchInputMode::CompatibleGestures:
      return "将客户端触控映射为鼠标操作与 Windows 系统快捷键。";
    case TouchInputMode::SingleTouchOnly:
      return "保留单指点击和拖动，关闭多指手势。";
    case TouchInputMode::GameTouch:
      return "无需鼠标先移到副屏，落指零延迟绝对定位左键点击/拖拽，内置最小按压保底防漏点，并关闭三/四指系统手势防误切桌面。";
  }
  return {};
}

std::vector<TouchGestureRow> touch_mode_gesture_rows(TouchInputMode mode) {
  if (mode == TouchInputMode::GameTouch) {
    return {
        {"单指", "落指即精准左键点击/拖拽（自动跨屏直达，防 60 FPS 游戏漏点）"},
        {"双指轻点", "在双指中点触发鼠标右键（取消选牌/查看详情）"},
        {"双指滑动", "在当前位置平滑滚轮滚动（缩放视野/列表翻页）"},
        {"三指 / 四指", "已禁用系统快捷键，避免游戏中误切桌面"},
    };
  }
  if (mode != TouchInputMode::CompatibleGestures) {
    return {};
  }
  return {
      {"单指", "点击、拖动与指针移动"},
      {"双指", "滚动、右键与前台应用缩放（Ctrl+/-）"},
      {"三指 / 四指", "虚拟桌面切换、任务视图与显示桌面"},
  };
}

std::vector<std::string> touch_mode_trackpad_guidance(TouchInputMode mode) {
  if (mode != TouchInputMode::VirtualTrackpad) {
    return {};
  }
  return {
      "单指相对移动/轻点左键/双击轻拍拖拽，双指轻点右键、惯性滚动与捏合缩放，三指拖移与系统手势。",
      "可在平板端「系统设置 → 触控板指针/滚动速度」中实时调校灵敏度。",
  };
}

namespace {

double monotonic_seconds() {
  return std::chrono::duration<double>(
             std::chrono::steady_clock::now().time_since_epoch())
      .count();
}

float clamp01(float v) { return std::clamp(v, 0.0F, 1.0F); }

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
    }
    const bool ok = SendInput(1, &input, sizeof(input)) == 1;
    if (!ok) {
      handle_signal_a_failure(GetLastError(), true, x, y);
    } else if (action == MouseActionKind::LeftDown ||
               action == MouseActionKind::RightDown) {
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
    if (button == MouseButtonKind::Left) {
      input.mi.dwFlags = down ? MOUSEEVENTF_LEFTDOWN : MOUSEEVENTF_LEFTUP;
    } else {
      input.mi.dwFlags = down ? MOUSEEVENTF_RIGHTDOWN : MOUSEEVENTF_RIGHTUP;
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
    if (!ok) {
      handle_signal_a_failure(GetLastError(), false, 0, 0);
    }
    return ok;
  }

  bool post_scancode_key(std::uint16_t scancode, bool extended,
                         bool down) override {
    INPUT input{};
    input.type = INPUT_KEYBOARD;
    input.ki.wScan = scancode;
    input.ki.dwFlags = KEYEVENTF_SCANCODE |
                       (extended ? KEYEVENTF_EXTENDEDKEY : 0) |
                       (down ? 0 : KEYEVENTF_KEYUP);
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

InputInjector::InputInjector(InjectorTarget target, TouchInputSink* custom_sink,
                             TouchInputMode mode)
    : target_(target), mode_(mode) {
  if (custom_sink != nullptr) {
    sink_ = custom_sink;
  } else {
    owned_sink_ = make_win32_touch_sink();
    sink_ = owned_sink_.get();
  }
  MultiFingerGestureConfig router_cfg{};
  router_cfg.mode = multi_finger_gesture_mode_;
  router_cfg.use_physical_mm = false;
  router_cfg.invert_horizontal_desktop_swipe = true;
  multi_finger_router_.set_config(router_cfg);
  trackpad_ = std::make_unique<TrackpadEngine>(sink_);
  trackpad_->set_multi_finger_gesture_mode(multi_finger_gesture_mode_);
}

InputInjector::~InputInjector() = default;

bool InputInjector::has_active_momentum() const {
  return trackpad_ != nullptr && trackpad_->has_active_momentum();
}

void InputInjector::set_target(InjectorTarget target) {
  if (target.left == target_.left && target.top == target_.top &&
      target.width == target_.width && target.height == target_.height) {
    return;
  }
  target_ = target;
  has_last_cursor_ = false;
  reset();
  if (sink_ != nullptr) {
    sink_->notify_display_topology_changed();
  }
}

void InputInjector::notify_display_topology_changed() {
  if (sink_ != nullptr) {
    sink_->notify_display_topology_changed();
  }
}

void InputInjector::set_uipi_callbacks(UipiSignalCallbacks callbacks) {
  if (sink_ != nullptr) {
    sink_->set_uipi_callbacks(std::move(callbacks));
  }
}

bool InputInjector::primary_down() const {
  return primary_down_ ||
         (trackpad_ != nullptr && trackpad_->left_button_held());
}

void InputInjector::set_mode(TouchInputMode mode) {
  if (mode == mode_) {
    return;
  }
  reset();
  mode_ = mode;
}

void InputInjector::set_multi_finger_gesture_mode(
    MultiFingerGestureMode mode) {
  if (mode == multi_finger_gesture_mode_) {
    return;
  }
  multi_finger_gesture_mode_ = mode;
  multi_finger_router_.set_mode(mode);
  if (trackpad_ != nullptr) {
    trackpad_->set_multi_finger_gesture_mode(mode);
  }
}

void InputInjector::set_game_touch_multi_finger_gestures(bool enabled) {
  game_touch_multi_finger_gestures_ = enabled;
}

void InputInjector::set_drawing_tablet_mode(bool enabled) {
  if (drawing_tablet_mode_ == enabled) {
    return;
  }
  drawing_tablet_mode_ = enabled;
  if (trackpad_ != nullptr) {
    trackpad_->set_suppress_taps(enabled);
  }
  reset();
}

TouchCapabilityStatus describe_touch_capability(TouchInputMode mode,
                                                  bool native_available) {
  switch (mode) {
    case TouchInputMode::NativeTouch:
      if (native_available) {
        return {true, false, "Windows 原生触摸注入 (最多 10 触点)",
                "已启用 Windows 合成指针 / 原生多点触控注入通路。"};
      }
      return {false, true, "兼容手势映射（回退）",
              "当前环境未初始化 Windows 触摸注入，已自动回退为兼容手势映射。"};
    case TouchInputMode::VirtualTrackpad:
      return {native_available, false, "相对触控板手势映射",
              "使用相对指针移动 + 长按拖拽锁存与系统桌面手势。"};
    case TouchInputMode::CompatibleGestures:
      return {native_available, false, "兼容手势映射",
              "使用 SendInput 鼠标/滚轮事件与系统快捷键执行单指与多指操作。"};
    case TouchInputMode::SingleTouchOnly:
      return {native_available, false, "仅单点触控",
              "仅处理主触点点击与拖动，忽略多指手势。"};
    case TouchInputMode::GameTouch:
      return {native_available, false, "触屏游戏直控（鼠标绝对定位）",
              "单指零延迟左键点击/拖拽与 28 ms 防漏点保底，双指右键/滚轮，已禁用三/四指系统手势。"};
  }
  return {};
}

TouchCapabilityStatus InputInjector::capability_status() const {
  const bool native_ok = sink_ != nullptr && sink_->native_touch_available();
  return describe_touch_capability(mode_, native_ok);
}

bool InputInjector::pen_injection_available() const {
  return sink_ != nullptr && sink_->pen_injection_available();
}

void InputInjector::release_canvas_pinch_ctrl() {
  if (!canvas_pinch_ctrl_held_) {
    return;
  }
  canvas_pinch_ctrl_held_ = false;
  if (sink_ != nullptr &&
      (trackpad_ == nullptr || !trackpad_->is_ctrl_held())) {
    (void)sink_->post_scancode_key(0x1D, false, false);
  }
}

void InputInjector::flush_pending_game_release() {
  if (!pending_game_release_) {
    return;
  }
  pending_game_release_ = false;
  if (sink_ != nullptr) {
    sink_->post_mouse(MouseActionKind::LeftUp, pending_game_release_x_,
                      pending_game_release_y_);
  }
  primary_down_ = false;
}

void InputInjector::flush_pending_game_right_release() {
  if (!pending_game_right_release_) {
    return;
  }
  pending_game_right_release_ = false;
  if (sink_ != nullptr) {
    sink_->post_mouse(MouseActionKind::RightUp, pending_game_right_release_x_,
                      pending_game_right_release_y_);
  }
}

void InputInjector::start_game_right_click(int x, int y, double now) {
  flush_pending_game_right_release();
  last_cursor_x_ = x;
  last_cursor_y_ = y;
  has_last_cursor_ = true;
  sink_->warp_cursor(x, y);
  sink_->post_mouse(MouseActionKind::Move, x, y);
  sink_->post_mouse(MouseActionKind::RightDown, x, y);
  pending_game_right_release_ = true;
  pending_game_right_release_time_ = now + 0.032;
  pending_game_right_release_x_ = x;
  pending_game_right_release_y_ = y;
}

void InputInjector::commit_game_single_press(double now) {
  if (!has_pending_single_ || single_dragging_) {
    return;
  }
  flush_pending_game_release();
  flush_pending_game_right_release();
  last_cursor_x_ = pending_single_.start_x;
  last_cursor_y_ = pending_single_.start_y;
  has_last_cursor_ = true;
  sink_->warp_cursor(pending_single_.start_x, pending_single_.start_y);
  sink_->post_mouse(MouseActionKind::Move, pending_single_.start_x,
                    pending_single_.start_y);
  sink_->post_mouse(MouseActionKind::LeftDown, pending_single_.start_x,
                    pending_single_.start_y);
  has_pending_single_ = false;
  single_dragging_ = true;
  primary_down_ = true;
  game_press_down_time_ = now;
  game_press_x_ = pending_single_.start_x;
  game_press_y_ = pending_single_.start_y;
}

void InputInjector::release_residual_single_finger_press() {
  if (contacts_.size() > 1 || two_finger_active_ || two_finger_did_scroll_ ||
      multi_swipe_active_ || canvas_touch_active_ ||
      max_fingers_in_gesture_ > 1) {
    return;
  }
  flush_pending_game_release();
  flush_pending_game_right_release();
  if (sink_ != nullptr) {
    if (single_dragging_ || trackpad_latch_dragging_ || primary_down_) {
      const int x =
          has_last_cursor_ ? last_cursor_x_ : target_.left + target_.width / 2;
      const int y =
          has_last_cursor_ ? last_cursor_y_ : target_.top + target_.height / 2;
      sink_->post_mouse(MouseActionKind::LeftUp, x, y);
    }
    if (native_touch_active_) {
      sink_->reset_native_touch();
    }
  }
  if (trackpad_ != nullptr && trackpad_->left_button_held()) {
    trackpad_->reset_touch_only();
  }
  contacts_.clear();
  frame_touched_ids_.clear();
  frame_saw_up_or_cancel_ = false;
  primary_id_ = -1;
  max_fingers_in_gesture_ = 0;
  has_pending_single_ = false;
  single_dragging_ = false;
  trackpad_latch_dragging_ = false;
  native_touch_active_ = false;
  primary_down_ = false;
  primary_pointer_ = 0xFFU;
}

bool InputInjector::is_pen_palm_protected(double now) const noexcept {
  if (pen_active_) {
    return true;
  }
  if (!has_pen_last_inactive_) {
    return false;
  }
  const double elapsed = now - pen_last_inactive_time_;
  return elapsed >= 0.0 && elapsed < (0.450 - 1.0e-6);
}

void InputInjector::reset_touch_state_only(bool release_keys) {
  release_canvas_pinch_ctrl();
  flush_pending_game_release();
  flush_pending_game_right_release();
  if (trackpad_ != nullptr) {
    if (release_keys) {
      trackpad_->release_all();
    } else {
      trackpad_->reset_touch_only();
    }
  }
  if (sink_ != nullptr) {
    if (single_dragging_ || trackpad_latch_dragging_ || primary_down_) {
      const int x =
          has_last_cursor_ ? last_cursor_x_ : target_.left + target_.width / 2;
      const int y =
          has_last_cursor_ ? last_cursor_y_ : target_.top + target_.height / 2;
      sink_->post_mouse(MouseActionKind::LeftUp, x, y);
    }
    if (native_touch_active_) {
      sink_->reset_native_touch();
    }
  }
  contacts_.clear();
  frame_touched_ids_.clear();
  frame_saw_up_or_cancel_ = false;
  primary_id_ = -1;
  max_fingers_in_gesture_ = 0;
  gesture_cooldown_until_zero_ = false;
  has_pending_single_ = false;
  single_dragging_ = false;
  trackpad_latch_dragging_ = false;
  has_trackpad_cursor_ = false;
  has_trackpad_last_norm_ = false;
  two_finger_active_ = false;
  two_finger_locked_pinch_ = false;
  two_finger_did_scroll_ = false;
  multi_swipe_active_ = false;
  multi_finger_dragging_ = false;
  multi_finger_router_.reset();
  scroll_rem_x_ = 0.0;
  scroll_rem_y_ = 0.0;
  native_touch_active_ = false;
  canvas_touch_active_ = false;
  canvas_touch_fallback_active_ = false;
  canvas_prev_dist_px_ = 0.0;
  canvas_zoom_rem_ = 0.0;
  primary_down_ = false;
  primary_pointer_ = 0xFFU;
}

void InputInjector::release_pen_contact_if_down() {
  if (!pen_contact_down_ || sink_ == nullptr) {
    return;
  }
  const int x =
      has_last_cursor_ ? last_cursor_x_ : target_.left + target_.width / 2;
  const int y =
      has_last_cursor_ ? last_cursor_y_ : target_.top + target_.height / 2;
  if (sink_->pen_injection_available()) {
    PenContactSample up_sample{};
    up_sample.phase = deskmate::protocol::PenPhase::Up;
    up_sample.screen_x = x;
    up_sample.screen_y = y;
    up_sample.pressure = 0U;
    up_sample.in_range = true;
    up_sample.in_contact = false;
    (void)sink_->send_pen_input(up_sample);
  } else {
    (void)sink_->post_mouse(MouseActionKind::LeftUp, x, y);
  }
  pen_contact_down_ = false;
}

void InputInjector::reset() {
  reset_touch_state_only(true);
  if ((pen_active_ || pen_in_proximity_ || pen_contact_down_) &&
      sink_ != nullptr) {
    if (sink_->pen_injection_available()) {
      sink_->reset_pen_input();
    } else if (pen_contact_down_) {
      const int x =
          has_last_cursor_ ? last_cursor_x_ : target_.left + target_.width / 2;
      const int y =
          has_last_cursor_ ? last_cursor_y_ : target_.top + target_.height / 2;
      sink_->post_mouse(MouseActionKind::LeftUp, x, y);
    }
  }
  pen_active_ = false;
  pen_in_proximity_ = false;
  pen_contact_down_ = false;
  has_pen_last_inactive_ = false;
  pen_last_inactive_time_ = 0.0;
}

bool InputInjector::inject_pen(const deskmate::protocol::PenInputEvent& event,
                               double now_seconds) {
  using deskmate::protocol::PenPhase;
  if (!std::isfinite(event.x) || !std::isfinite(event.y) ||
      !std::isfinite(event.pressure) || !std::isfinite(event.tilt_x) ||
      !std::isfinite(event.tilt_y) || !std::isfinite(event.twist) ||
      sink_ == nullptr || target_.width <= 0 || target_.height <= 0) {
    ++dropped_;
    return false;
  }
  const double now = now_seconds >= 0.0 ? now_seconds : monotonic_seconds();
  // Stylus always takes highest priority and bypasses all 4 touch modes
  // (including VirtualTrackpad). Cancel any active finger drag/gesture first
  // without releasing held ExpressKeys (e.g. Space/Shift) on tip contact.
  const bool is_hover_or_active =
      (event.phase == PenPhase::HoverEnter ||
       event.phase == PenPhase::HoverMove ||
       event.phase == PenPhase::Down ||
       event.phase == PenPhase::Move);
  const bool is_tip_contact =
      (event.phase == PenPhase::Down) ||
      (event.phase == PenPhase::Move &&
       (event.flags & deskmate::protocol::kPenFlagTipDown) != 0);
  if (is_tip_contact) {
    if (!contacts_.empty() || single_dragging_ || trackpad_latch_dragging_ ||
        primary_down_ || native_touch_active_ || canvas_touch_active_ ||
        canvas_pinch_ctrl_held_ ||
        (trackpad_ != nullptr && trackpad_->has_active_touch_or_momentum())) {
      reset_touch_state_only(false);
    }
  } else if (is_hover_or_active) {
    // Preserve active multi-finger gestures while hovering, but safely release
    // any lingering single-finger press so left mouse button never sticks.
    release_residual_single_finger_press();
  }

  int sx = 0;
  int sy = 0;
  if ((event.phase == PenPhase::HoverExit || event.phase == PenPhase::Cancel) &&
      has_last_cursor_) {
    sx = last_cursor_x_;
    sy = last_cursor_y_;
  } else {
    map_point(event.x, event.y, sx, sy);
    last_cursor_x_ = sx;
    last_cursor_y_ = sy;
    has_last_cursor_ = true;
  }

  PenContactSample sample{};
  sample.phase = event.phase;
  sample.screen_x = sx;
  sample.screen_y = sy;
  sample.pressure = static_cast<std::uint32_t>(
      std::lround(std::clamp(event.pressure, 0.0F, 1.0F) * 1024.0F));
  sample.tilt_x = static_cast<std::int32_t>(
      std::lround(std::clamp(event.tilt_x, -90.0F, 90.0F)));
  sample.tilt_y = static_cast<std::int32_t>(
      std::lround(std::clamp(event.tilt_y, -90.0F, 90.0F)));
  const float twist_mod = std::fmod(event.twist, 360.0F);
  sample.rotation = static_cast<std::uint32_t>(
      std::lround(twist_mod < 0.0F ? twist_mod + 360.0F : twist_mod)) % 360U;
  sample.in_range =
      (event.phase != PenPhase::HoverExit && event.phase != PenPhase::Cancel);
  sample.in_contact =
      (event.phase == PenPhase::Down || event.phase == PenPhase::Move);
  sample.barrel =
      (event.flags & deskmate::protocol::kPenFlagBarrelPrimary) != 0 ||
      (event.flags & deskmate::protocol::kPenFlagBarrelSecondary) != 0;
  sample.eraser = (event.flags & deskmate::protocol::kPenFlagEraser) != 0;
  sample.inverted = sample.eraser;

  bool ok = false;
  const bool use_pen_api = sink_->pen_injection_available();
  if (use_pen_api) {
    if ((event.phase == PenPhase::HoverExit ||
         event.phase == PenPhase::HoverEnter ||
         event.phase == PenPhase::HoverMove) &&
        pen_contact_down_) {
      PenContactSample up_sample = sample;
      up_sample.phase = PenPhase::Up;
      up_sample.pressure = 0U;
      up_sample.in_range = true;
      up_sample.in_contact = false;
      if (!sink_->send_pen_input(up_sample)) {
        if (event.phase == PenPhase::HoverExit) {
          sink_->reset_pen_input();
          pen_contact_down_ = false;
          pen_in_proximity_ = false;
          pen_active_ = false;
          has_pen_last_inactive_ = true;
          pen_last_inactive_time_ = now;
        }
        ++dropped_;
        return false;
      }
      pen_contact_down_ = false;
      pen_active_ = true;
      pen_in_proximity_ = true;
    }
    ok = sink_->send_pen_input(sample);
  } else {
    // Fallback for Windows builds older than 1809 without synthetic pen API.
    switch (event.phase) {
      case PenPhase::Down:
        ok = sink_->post_mouse(MouseActionKind::LeftDown, sx, sy);
        break;
      case PenPhase::Move:
        if (pen_contact_down_) {
          ok = sink_->post_mouse(MouseActionKind::LeftDrag, sx, sy);
        } else if ((event.flags & deskmate::protocol::kPenFlagTipDown) != 0) {
          ok = sink_->post_mouse(MouseActionKind::LeftDown, sx, sy);
        } else {
          ok = sink_->post_mouse(MouseActionKind::Move, sx, sy);
        }
        break;
      case PenPhase::Up:
      case PenPhase::Cancel:
      case PenPhase::HoverExit:
        ok = pen_contact_down_
                 ? sink_->post_mouse(MouseActionKind::LeftUp, sx, sy)
                 : true;
        break;
      case PenPhase::HoverEnter:
      case PenPhase::HoverMove:
        if (pen_contact_down_) {
          if (!sink_->post_mouse(MouseActionKind::LeftUp, sx, sy)) {
            ++dropped_;
            return false;
          }
          pen_contact_down_ = false;
        }
        ok = sink_->post_mouse(MouseActionKind::Move, sx, sy);
        break;
    }
  }
  const bool is_exit_or_cancel =
      (event.phase == PenPhase::HoverExit || event.phase == PenPhase::Cancel);
  if (is_hover_or_active) {
    pen_active_ = true;
    pen_in_proximity_ = true;
  } else {
    pen_active_ = false;
    has_pen_last_inactive_ = true;
    pen_last_inactive_time_ = now;
    if (is_exit_or_cancel) {
      pen_in_proximity_ = false;
    }
  }
  if (ok) {
    if (use_pen_api) {
      pen_contact_down_ = sample.in_contact;
    } else if (event.phase == PenPhase::Down) {
      pen_contact_down_ = true;
    } else if (event.phase == PenPhase::Move) {
      pen_contact_down_ =
          pen_contact_down_ ||
          ((event.flags & deskmate::protocol::kPenFlagTipDown) != 0);
    } else {
      pen_contact_down_ = false;
    }
    ++injected_;
  } else {
    if (is_exit_or_cancel) {
      if (use_pen_api) {
        sink_->reset_pen_input();
      } else if (pen_contact_down_) {
        (void)sink_->post_mouse(MouseActionKind::LeftUp, sx, sy);
      }
      pen_contact_down_ = false;
      pen_in_proximity_ = false;
      pen_active_ = false;
    }
    ++dropped_;
  }
  return ok;
}

bool InputInjector::inject(const deskmate::protocol::InputEvent& event,
                           double now_seconds) {
  using deskmate::protocol::InputKind;
  if (!std::isfinite(event.x) || !std::isfinite(event.y) ||
      !std::isfinite(event.dx) || !std::isfinite(event.dy)) {
    ++dropped_;
    return false;
  }
  if (sink_ == nullptr) {
    ++dropped_;
    return false;
  }
  const double now = now_seconds >= 0.0 ? now_seconds : monotonic_seconds();

  if (event.kind == InputKind::Key ||
      (event.flags & deskmate::protocol::kInputFlagTrackpadSurface) != 0) {
    if (event.kind != InputKind::Key) {
      if (pen_contact_down_ && (event.kind == InputKind::TouchDown ||
                                event.kind == InputKind::TouchMove)) {
        release_pen_contact_if_down();
      }
      if (trackpad_ != nullptr) {
        trackpad_->set_surface_width_mm(120.0);
      }
    }
    const bool ok =
        trackpad_ != nullptr && trackpad_->process_event(event, now);
    ok ? ++injected_ : ++dropped_;
    return ok;
  }

  if (target_.width <= 0 || target_.height <= 0) {
    ++dropped_;
    return false;
  }

  const bool has_canvas_touch =
      (event.flags & deskmate::protocol::kInputFlagCanvasTouch) != 0;
  const int reported_contact_count = static_cast<int>(
      (event.flags & deskmate::protocol::kInputFlagContactCountMask) >>
      deskmate::protocol::kInputFlagContactCountShift);
  const bool is_touch_pointer =
      (event.kind == InputKind::TouchDown ||
       event.kind == InputKind::TouchMove ||
       event.kind == InputKind::TouchUp ||
       event.kind == InputKind::TouchCancel);
  const bool is_single_finger_touch =
      is_touch_pointer && !has_canvas_touch && reported_contact_count <= 1;
  const bool is_active_multitouch_gesture =
      contacts_.size() >= 2 || two_finger_active_ || two_finger_did_scroll_ ||
      multi_swipe_active_ || max_fingers_in_gesture_ >= 2 ||
      canvas_touch_active_;
  if (is_single_finger_touch && !is_active_multitouch_gesture &&
      is_pen_palm_protected(now)) {
    release_residual_single_finger_press();
    ++dropped_;
    return false;
  }

  if (has_canvas_touch && !canvas_touch_active_) {
    release_residual_single_finger_press();
    canvas_touch_active_ = true;
    canvas_touch_fallback_active_ = false;
    canvas_prev_dist_px_ = 0.0;
    canvas_zoom_rem_ = 0.0;
  }

  if (!has_canvas_touch && !canvas_touch_active_ &&
      mode_ == TouchInputMode::VirtualTrackpad) {
    if (event.kind == InputKind::TouchDown && trackpad_ != nullptr &&
        !trackpad_->has_active_touch_or_momentum()) {
      int cx = 0;
      int cy = 0;
      if (sink_->current_cursor_location(cx, cy)) {
        const bool outside =
            cx < target_.left || cx >= target_.left + target_.width ||
            cy < target_.top || cy >= target_.top + target_.height;
        if (outside) {
          const int mid_x = target_.left + target_.width / 2;
          const int mid_y = target_.top + target_.height / 2;
          sink_->warp_cursor(mid_x, mid_y);
        }
      }
    }
    deskmate::protocol::InputEvent adapted = event;
    adapted.flags = static_cast<std::uint16_t>(
        adapted.flags | deskmate::protocol::kInputFlagTrackpadSurface);
    adapted.dx = static_cast<float>(target_.width) /
                 static_cast<float>(std::max(1, target_.height));
    const std::uint32_t pointer_wire = (event.keycode >> 16) & 0xFFFFU;
    const std::uint32_t scroll_wire = event.keycode & 0xFFFFU;
    adapted.dy = (pointer_wire >= 400U && pointer_wire <= 4000U)
                     ? (static_cast<float>(pointer_wire) / 1000.0F)
                     : 0.0F;
    adapted.keycode =
        (scroll_wire >= 250U && scroll_wire <= 4000U) ? scroll_wire : 0U;
    if (trackpad_ != nullptr) {
      // Full-screen tablet display is ~1.9x wider than the half-width keyboard trackpad box.
      trackpad_->set_surface_width_mm(230.0);
    }
    const bool ok =
        trackpad_ != nullptr && trackpad_->process_event(adapted, now);
    ok ? ++injected_ : ++dropped_;
    return ok;
  }

  const bool is_multitouch =
      (event.flags & deskmate::protocol::kInputFlagMultiTouchFrame) != 0;
  if (!is_multitouch) {
    return process_legacy(event, now);
  }

  const float nx = clamp01(event.x);
  const float ny = clamp01(event.y);
  const int id = static_cast<int>(event.pointer_id);
  const bool commit =
      (event.flags & deskmate::protocol::kInputFlagFrameCommit) != 0;

  switch (event.kind) {
    case InputKind::TouchDown: {
      contacts_[id] =
          ActiveContact{id, nx, ny, nx, ny, now, now, nx, ny};
      frame_touched_ids_.push_back(id);
      if (primary_id_ < 0) {
        primary_id_ = id;
      }
      break;
    }
    case InputKind::TouchMove: {
      auto it = contacts_.find(id);
      if (it != contacts_.end()) {
        it->second.last_norm_x = it->second.norm_x;
        it->second.last_norm_y = it->second.norm_y;
        it->second.norm_x = nx;
        it->second.norm_y = ny;
        it->second.last_update_time = now;
      } else {
        contacts_[id] =
            ActiveContact{id, nx, ny, nx, ny, now, now, nx, ny};
        if (primary_id_ < 0) {
          primary_id_ = id;
        }
      }
      frame_touched_ids_.push_back(id);
      break;
    }
    case InputKind::TouchUp:
      contacts_.erase(id);
      frame_saw_up_or_cancel_ = true;
      break;
    case InputKind::TouchCancel:
      if (has_canvas_touch || canvas_touch_active_) {
        frame_saw_up_or_cancel_ = true;
        if (commit) {
          contacts_.clear();
        } else {
          contacts_.erase(id);
        }
      } else {
        reset_touch_state_only(false);
        ++injected_;
        return true;
      }
      break;
    case InputKind::Scroll:
    case InputKind::Key:
    case InputKind::Pen:
      ++dropped_;
      return false;
  }

  if (!commit) {
    ++injected_;
    return true;
  }

  if (reported_contact_count == 0) {
    if (frame_saw_up_or_cancel_ && !contacts_.empty()) {
      contacts_.clear();
    }
  } else if (reported_contact_count > 0 &&
             static_cast<int>(contacts_.size()) > reported_contact_count) {
    auto was_touched_this_frame = [&](int cid) {
      return std::find(frame_touched_ids_.begin(), frame_touched_ids_.end(),
                       cid) != frame_touched_ids_.end();
    };
    while (static_cast<int>(contacts_.size()) > reported_contact_count) {
      auto victim = contacts_.end();
      bool victim_touched = true;
      for (auto it = contacts_.begin(); it != contacts_.end(); ++it) {
        const bool touched = was_touched_this_frame(it->first);
        if (victim == contacts_.end() || (!touched && victim_touched) ||
            (touched == victim_touched &&
             it->second.last_update_time < victim->second.last_update_time)) {
          victim = it;
          victim_touched = touched;
        }
      }
      if (victim == contacts_.end()) {
        break;
      }
      const int erased_id = victim->first;
      contacts_.erase(victim);
      if (primary_id_ == erased_id) {
        primary_id_ = contacts_.empty() ? -1 : contacts_.begin()->first;
      }
    }
  }
  frame_touched_ids_.clear();
  frame_saw_up_or_cancel_ = false;

  max_fingers_in_gesture_ =
      std::max(max_fingers_in_gesture_, static_cast<int>(contacts_.size()));

  const bool ok = evaluate_frame(now);
  ok ? ++injected_ : ++dropped_;
  return ok;
}

void InputInjector::tick(double now_seconds) {
  if (sink_ == nullptr) {
    return;
  }
  const double now = now_seconds >= 0.0 ? now_seconds : monotonic_seconds();
  if (trackpad_ != nullptr) {
    trackpad_->tick(now);
  }
  if (pending_game_release_ && now >= pending_game_release_time_) {
    flush_pending_game_release();
  }
  if (pending_game_right_release_ && now >= pending_game_right_release_time_) {
    flush_pending_game_right_release();
  }
  if (target_.width <= 0 || target_.height <= 0) {
    return;
  }
  if (gesture_cooldown_until_zero_ || canvas_touch_active_ ||
      contacts_.size() != 1 || is_pen_palm_protected(now)) {
    return;
  }

  switch (mode_) {
    case TouchInputMode::CompatibleGestures:
      if (has_pending_single_ && (now - pending_single_.start_time) >= 0.045) {
        commit_single_press_if_needed(now);
      }
      break;
    case TouchInputMode::NativeTouch:
      if (!sink_->native_touch_available() && has_pending_single_ &&
          (now - pending_single_.start_time) >= 0.045) {
        commit_single_press_if_needed(now);
      }
      break;
    case TouchInputMode::VirtualTrackpad:
      // Handled by trackpad_->tick(now) above.
      break;
    case TouchInputMode::SingleTouchOnly:
      break;
    case TouchInputMode::GameTouch:
      if (has_pending_single_ && (now - pending_single_.start_time) >= 0.024) {
        commit_game_single_press(now);
      }
      break;
  }
}

bool InputInjector::evaluate_frame(double now) {
  if (canvas_touch_active_) {
    if (!canvas_touch_fallback_active_ && sink_->native_touch_available()) {
      if (dispatch_native_touch()) {
        if (contacts_.empty()) {
          canvas_touch_active_ = false;
          canvas_touch_fallback_active_ = false;
        }
        return true;
      }
      // Native PT_TOUCH failed (e.g. UIPI on an elevated window): reset any
      // active kernel contacts and smoothly degrade for this gesture.
      sink_->reset_native_touch();
      native_touch_active_ = false;
      canvas_touch_fallback_active_ = true;
    } else {
      canvas_touch_fallback_active_ = true;
    }
    return evaluate_canvas_touch_fallback(now);
  }

  switch (mode_) {
    case TouchInputMode::NativeTouch:
      if (sink_->native_touch_available()) {
        const int count = static_cast<int>(contacts_.size());
        if (count == 0) {
          if (multi_swipe_active_ || gesture_cooldown_until_zero_) {
            end_multi_finger_drag_if_active();
            reset_gesture_tracking_only();
            if (native_touch_active_) {
              sink_->reset_native_touch();
              native_touch_active_ = false;
            }
            return true;
          }
          if (native_touch_active_) {
            if (dispatch_native_touch()) {
              return true;
            }
            sink_->reset_native_touch();
            native_touch_active_ = false;
          }
          return evaluate_compatible_gestures(now);
        }
        if (gesture_cooldown_until_zero_) {
          return true;
        }
        if (count >= 3 &&
            multi_finger_router_.should_intercept_native_touch(count)) {
          if (native_touch_active_) {
            sink_->reset_native_touch();
            native_touch_active_ = false;
          }
          return handle_multi_finger_swipe(count, now);
        }
        if (multi_swipe_active_) {
          (void)multi_finger_router_.end_or_drop(count);
          end_multi_finger_drag_if_active();
          multi_swipe_active_ = false;
          gesture_cooldown_until_zero_ = true;
          return true;
        }
        if (dispatch_native_touch()) {
          return true;
        }
        sink_->reset_native_touch();
        native_touch_active_ = false;
      }
      return evaluate_compatible_gestures(now);
    case TouchInputMode::VirtualTrackpad:
      return evaluate_relative_trackpad(now);
    case TouchInputMode::CompatibleGestures:
      return evaluate_compatible_gestures(now);
    case TouchInputMode::SingleTouchOnly:
      return evaluate_single_touch_only(now);
    case TouchInputMode::GameTouch:
      return evaluate_game_touch(now);
  }
  return false;
}

bool InputInjector::evaluate_canvas_touch_fallback(double now) {
  const int count = static_cast<int>(contacts_.size());
  if (count == 0) {
    release_canvas_pinch_ctrl();
    reset_gesture_tracking_only();
    canvas_touch_active_ = false;
    canvas_touch_fallback_active_ = false;
    canvas_prev_dist_px_ = 0.0;
    canvas_zoom_rem_ = 0.0;
    return true;
  }

  if (count != 2) {
    release_canvas_pinch_ctrl();
    two_finger_active_ = false;
    two_finger_locked_pinch_ = false;
    two_finger_did_scroll_ = false;
    gesture_cooldown_until_zero_ = true;
    return true;
  }

  if (gesture_cooldown_until_zero_) {
    return true;
  }

  auto it = contacts_.begin();
  const auto& c0 = it->second;
  ++it;
  const auto& c1 = it->second;

  const float mx = (c0.norm_x + c1.norm_x) * 0.5F;
  const float my = (c0.norm_y + c1.norm_y) * 0.5F;
  const double dist_px =
      std::hypot(static_cast<double>(c0.norm_x - c1.norm_x) * target_.width,
                 static_cast<double>(c0.norm_y - c1.norm_y) * target_.height);

  int sx = 0;
  int sy = 0;
  map_point(mx, my, sx, sy);

  if (!two_finger_active_) {
    two_finger_active_ = true;
    two_finger_start_time_ = now;
    two_finger_start_mid_x_ = mx;
    two_finger_start_mid_y_ = my;
    two_finger_prev_mid_x_ = mx;
    two_finger_prev_mid_y_ = my;
    two_finger_start_dist_px_ = dist_px;
    canvas_prev_dist_px_ = dist_px;
    canvas_zoom_rem_ = 0.0;
    two_finger_locked_pinch_ = false;
    two_finger_did_scroll_ = false;
    scroll_rem_x_ = 0.0;
    scroll_rem_y_ = 0.0;
    sink_->warp_cursor(sx, sy);
    sink_->post_mouse(MouseActionKind::Move, sx, sy);
    last_cursor_x_ = sx;
    last_cursor_y_ = sy;
    has_last_cursor_ = true;
    return true;
  }

  if (!has_last_cursor_ || last_cursor_x_ != sx || last_cursor_y_ != sy) {
    sink_->warp_cursor(sx, sy);
    sink_->post_mouse(MouseActionKind::Move, sx, sy);
    last_cursor_x_ = sx;
    last_cursor_y_ = sy;
    has_last_cursor_ = true;
  }

  const double center_px = std::hypot(
      static_cast<double>(mx - two_finger_start_mid_x_) * target_.width,
      static_cast<double>(my - two_finger_start_mid_y_) * target_.height);
  const double dist_change_px = std::abs(dist_px - two_finger_start_dist_px_);
  const double step_dist_px = dist_px - canvas_prev_dist_px_;

  if (!two_finger_did_scroll_ &&
      (two_finger_locked_pinch_ ||
       (dist_change_px > 14.0 && dist_change_px > center_px * 1.15))) {
    two_finger_locked_pinch_ = true;
    if (!canvas_pinch_ctrl_held_) {
      if (trackpad_ == nullptr || !trackpad_->is_ctrl_held()) {
        (void)sink_->post_scancode_key(0x1D, false, true);
      }
      canvas_pinch_ctrl_held_ = true;
    }
    canvas_zoom_rem_ += step_dist_px;
    canvas_prev_dist_px_ = dist_px;
    const int wheel = static_cast<int>(std::trunc(canvas_zoom_rem_));
    if (wheel != 0) {
      canvas_zoom_rem_ -= static_cast<double>(wheel);
      (void)sink_->post_wheel_delta(0, wheel);
    }
    return true;
  }

  if (!two_finger_locked_pinch_ &&
      (two_finger_did_scroll_ || center_px > 6.0)) {
    const float dx_norm = mx - two_finger_prev_mid_x_;
    const float dy_norm = my - two_finger_prev_mid_y_;
    two_finger_prev_mid_x_ = mx;
    two_finger_prev_mid_y_ = my;
    canvas_prev_dist_px_ = dist_px;

    scroll_rem_y_ += static_cast<double>(dy_norm) * target_.height * 0.75;
    scroll_rem_x_ += static_cast<double>(dx_norm) * target_.width * 0.75;
    const int vert = static_cast<int>(std::trunc(scroll_rem_y_));
    const int horiz = static_cast<int>(std::trunc(scroll_rem_x_));
    scroll_rem_y_ -= vert;
    scroll_rem_x_ -= horiz;
    if (vert != 0 || horiz != 0) {
      (void)sink_->post_scroll(sx, sy, -horiz, vert);
      two_finger_did_scroll_ = true;
    }
  }
  return true;
}

bool InputInjector::dispatch_native_touch() {
  std::vector<TouchContactSample> samples;
  samples.reserve(std::min<std::size_t>(10, contacts_.size()));
  for (const auto& [id, c] : contacts_) {
    if (samples.size() >= 10) {
      break;
    }
    int sx = 0;
    int sy = 0;
    map_point(c.norm_x, c.norm_y, sx, sy);
    samples.push_back(TouchContactSample{id, sx, sy});
  }
  native_touch_active_ = !samples.empty();
  if (contacts_.empty()) {
    gesture_cooldown_until_zero_ = false;
    max_fingers_in_gesture_ = 0;
    primary_id_ = -1;
  }
  return sink_->send_native_touch(samples);
}

bool InputInjector::evaluate_relative_trackpad(double now) {
  const int count = static_cast<int>(contacts_.size());
  if (count == 0) {
    end_multi_finger_drag_if_active();
    if (trackpad_latch_dragging_ || single_dragging_) {
      int cx = 0;
      int cy = 0;
      current_trackpad_cursor(cx, cy);
      sink_->post_mouse(MouseActionKind::LeftUp, cx, cy);
      trackpad_latch_dragging_ = false;
      single_dragging_ = false;
      primary_down_ = false;
    } else if (has_pending_single_ && !pending_single_.moved_exceeds_tap &&
               !gesture_cooldown_until_zero_ && max_fingers_in_gesture_ <= 1 &&
               (now - pending_single_.start_time) < 0.26) {
      int cx = 0;
      int cy = 0;
      current_trackpad_cursor(cx, cy);
      perform_left_click(cx, cy, now);
    } else if (two_finger_active_ && max_fingers_in_gesture_ == 2 &&
               !gesture_cooldown_until_zero_ && !two_finger_did_scroll_ &&
               !two_finger_locked_pinch_ &&
               (now - two_finger_start_time_) < 0.30) {
      int cx = 0;
      int cy = 0;
      current_trackpad_cursor(cx, cy);
      perform_right_click(cx, cy);
    }
    reset_gesture_tracking_only();
    return true;
  }

  if (gesture_cooldown_until_zero_) {
    return true;
  }

  if (count >= 3) {
    if (trackpad_latch_dragging_ || single_dragging_) {
      int cx = 0;
      int cy = 0;
      current_trackpad_cursor(cx, cy);
      sink_->post_mouse(MouseActionKind::LeftUp, cx, cy);
      trackpad_latch_dragging_ = false;
      single_dragging_ = false;
      primary_down_ = false;
    }
    has_pending_single_ = false;
    two_finger_active_ = false;
    two_finger_locked_pinch_ = false;
    return handle_multi_finger_swipe(count, now);
  }

  if (count == 2) {
    if (max_fingers_in_gesture_ > 2) {
      if (multi_swipe_active_) {
        (void)multi_finger_router_.end_or_drop(count);
        end_multi_finger_drag_if_active();
        multi_swipe_active_ = false;
      }
      gesture_cooldown_until_zero_ = true;
      return true;
    }
    has_pending_single_ = false;
    if (trackpad_latch_dragging_ || single_dragging_) {
      int cx = 0;
      int cy = 0;
      current_trackpad_cursor(cx, cy);
      sink_->post_mouse(MouseActionKind::LeftUp, cx, cy);
      trackpad_latch_dragging_ = false;
      single_dragging_ = false;
      primary_down_ = false;
    }
    return handle_two_finger_frame(true, now);
  }

  // count == 1
  if (max_fingers_in_gesture_ > 1) {
    if (multi_swipe_active_) {
      (void)multi_finger_router_.end_or_drop(count);
      end_multi_finger_drag_if_active();
      multi_swipe_active_ = false;
    }
    two_finger_active_ = false;
    two_finger_locked_pinch_ = false;
    gesture_cooldown_until_zero_ = true;
    return true;
  }

  const auto& c = contacts_.begin()->second;
  const DesktopRect desktop = sink_->desktop_union_bounds(target_);

  if (has_pending_single_ && pending_single_.id == c.id) {
    int prev_x = 0;
    int prev_y = 0;
    current_trackpad_cursor(prev_x, prev_y);
    const float prev_nx =
        has_trackpad_last_norm_ ? trackpad_last_norm_x_ : c.last_norm_x;
    const float prev_ny =
        has_trackpad_last_norm_ ? trackpad_last_norm_y_ : c.last_norm_y;
    trackpad_last_norm_x_ = c.norm_x;
    trackpad_last_norm_y_ = c.norm_y;
    has_trackpad_last_norm_ = true;

    constexpr double kGain = 1.25;
    int next_x = prev_x + static_cast<int>(std::lround(
                              static_cast<double>(c.norm_x - prev_nx) *
                              target_.width * kGain));
    int next_y = prev_y + static_cast<int>(std::lround(
                              static_cast<double>(c.norm_y - prev_ny) *
                              target_.height * kGain));
    clamp_to_rect(next_x, next_y, desktop);
    trackpad_cursor_x_ = next_x;
    trackpad_cursor_y_ = next_y;
    has_trackpad_cursor_ = true;
    last_cursor_x_ = next_x;
    last_cursor_y_ = next_y;
    has_last_cursor_ = true;

    const double total_move = std::hypot(
        static_cast<double>(c.norm_x - pending_single_.start_norm_x) *
            target_.width,
        static_cast<double>(c.norm_y - pending_single_.start_norm_y) *
            target_.height);
    if (total_move >= 10.0) {
      pending_single_.moved_exceeds_tap = true;
    }

    if (!trackpad_latch_dragging_ && !pending_single_.moved_exceeds_tap &&
        (now - pending_single_.start_time) >= 0.36) {
      trackpad_latch_dragging_ = true;
      sink_->post_mouse(MouseActionKind::LeftDown, next_x, next_y);
      single_dragging_ = true;
      primary_down_ = true;
    } else if (trackpad_latch_dragging_ || single_dragging_) {
      if (next_x != prev_x || next_y != prev_y) {
        sink_->post_mouse(MouseActionKind::LeftDrag, next_x, next_y);
      }
    } else if (next_x != prev_x || next_y != prev_y) {
      sink_->post_mouse(MouseActionKind::Move, next_x, next_y);
    }
  } else {
    int cx = 0;
    int cy = 0;
    current_trackpad_cursor(cx, cy);
    trackpad_cursor_x_ = cx;
    trackpad_cursor_y_ = cy;
    has_trackpad_cursor_ = true;
    last_cursor_x_ = cx;
    last_cursor_y_ = cy;
    has_last_cursor_ = true;
    trackpad_last_norm_x_ = c.norm_x;
    trackpad_last_norm_y_ = c.norm_y;
    has_trackpad_last_norm_ = true;
    int sx = 0;
    int sy = 0;
    map_point(c.norm_x, c.norm_y, sx, sy);
    pending_single_ = PendingSinglePress{
        c.id, sx, sy, c.norm_x, c.norm_y, now, false};
    has_pending_single_ = true;
  }
  return true;
}

bool InputInjector::evaluate_compatible_gestures(double now) {
  const int count = static_cast<int>(contacts_.size());
  if (count == 0) {
    end_multi_finger_drag_if_active();
    if (single_dragging_) {
      const int x =
          has_last_cursor_ ? last_cursor_x_ : target_.left + target_.width / 2;
      const int y =
          has_last_cursor_ ? last_cursor_y_ : target_.top + target_.height / 2;
      sink_->post_mouse(MouseActionKind::LeftUp, x, y);
      single_dragging_ = false;
      primary_down_ = false;
    } else if (has_pending_single_ && !gesture_cooldown_until_zero_ &&
               max_fingers_in_gesture_ <= 1) {
      perform_left_click(pending_single_.start_x, pending_single_.start_y, now);
    } else if (two_finger_active_ && max_fingers_in_gesture_ == 2 &&
               !gesture_cooldown_until_zero_ && !two_finger_did_scroll_ &&
               !two_finger_locked_pinch_ &&
               (now - two_finger_start_time_) < 0.30) {
      int rx = 0;
      int ry = 0;
      map_point(two_finger_start_mid_x_, two_finger_start_mid_y_, rx, ry);
      perform_right_click(rx, ry);
    }
    reset_gesture_tracking_only();
    return true;
  }

  if (gesture_cooldown_until_zero_) {
    return true;
  }

  if (count >= 3) {
    if (single_dragging_) {
      const int x =
          has_last_cursor_ ? last_cursor_x_ : target_.left + target_.width / 2;
      const int y =
          has_last_cursor_ ? last_cursor_y_ : target_.top + target_.height / 2;
      sink_->post_mouse(MouseActionKind::LeftUp, x, y);
      single_dragging_ = false;
      primary_down_ = false;
    }
    has_pending_single_ = false;
    two_finger_active_ = false;
    two_finger_locked_pinch_ = false;
    return handle_multi_finger_swipe(count, now);
  }

  if (count == 2) {
    if (max_fingers_in_gesture_ > 2) {
      if (multi_swipe_active_) {
        (void)multi_finger_router_.end_or_drop(count);
        end_multi_finger_drag_if_active();
        multi_swipe_active_ = false;
      }
      gesture_cooldown_until_zero_ = true;
      return true;
    }
    if (single_dragging_) {
      const int x =
          has_last_cursor_ ? last_cursor_x_ : target_.left + target_.width / 2;
      const int y =
          has_last_cursor_ ? last_cursor_y_ : target_.top + target_.height / 2;
      sink_->post_mouse(MouseActionKind::LeftUp, x, y);
      single_dragging_ = false;
      primary_down_ = false;
    }
    has_pending_single_ = false;
    return handle_two_finger_frame(false, now);
  }

  // count == 1
  if (max_fingers_in_gesture_ > 1) {
    if (multi_swipe_active_) {
      (void)multi_finger_router_.end_or_drop(count);
      end_multi_finger_drag_if_active();
      multi_swipe_active_ = false;
    }
    two_finger_active_ = false;
    two_finger_locked_pinch_ = false;
    gesture_cooldown_until_zero_ = true;
    return true;
  }

  const auto& c = contacts_.begin()->second;
  int px = 0;
  int py = 0;
  map_point(c.norm_x, c.norm_y, px, py);

  if (single_dragging_) {
    last_cursor_x_ = px;
    last_cursor_y_ = py;
    has_last_cursor_ = true;
    sink_->post_mouse(MouseActionKind::LeftDrag, px, py);
  } else if (has_pending_single_ && pending_single_.id == c.id) {
    const double travel = std::hypot(px - pending_single_.start_x,
                                     py - pending_single_.start_y);
    if (travel >= 8.0 || (now - pending_single_.start_time) >= 0.045) {
      commit_single_press_if_needed(pending_single_.start_time);
      if (single_dragging_ &&
          (px != pending_single_.start_x || py != pending_single_.start_y)) {
        last_cursor_x_ = px;
        last_cursor_y_ = py;
        has_last_cursor_ = true;
        sink_->post_mouse(MouseActionKind::LeftDrag, px, py);
      }
    }
  } else {
    pending_single_ = PendingSinglePress{
        c.id, px, py, c.norm_x, c.norm_y, now, false};
    has_pending_single_ = true;
  }
  return true;
}

void InputInjector::commit_single_press_if_needed(double now) {
  (void)now;
  if (!has_pending_single_ || single_dragging_) {
    return;
  }
  last_cursor_x_ = pending_single_.start_x;
  last_cursor_y_ = pending_single_.start_y;
  has_last_cursor_ = true;
  sink_->warp_cursor(pending_single_.start_x, pending_single_.start_y);
  sink_->post_mouse(MouseActionKind::Move, pending_single_.start_x,
                    pending_single_.start_y);
  sink_->post_mouse(MouseActionKind::LeftDown, pending_single_.start_x,
                    pending_single_.start_y);
  single_dragging_ = true;
  primary_down_ = true;
  has_pending_single_ = false;
}

bool InputInjector::handle_two_finger_frame(bool use_trackpad_cursor,
                                            double now) {
  if (contacts_.size() < 2) {
    return false;
  }
  auto it = contacts_.begin();
  const auto& c0 = it->second;
  ++it;
  const auto& c1 = it->second;

  const float mx = (c0.norm_x + c1.norm_x) * 0.5F;
  const float my = (c0.norm_y + c1.norm_y) * 0.5F;
  const float norm_dist = std::hypot(c0.norm_x - c1.norm_x, c0.norm_y - c1.norm_y);
  const double dist_px =
      std::hypot(static_cast<double>(c0.norm_x - c1.norm_x) * target_.width,
                 static_cast<double>(c0.norm_y - c1.norm_y) * target_.height);

  if (!two_finger_active_) {
    two_finger_active_ = true;
    two_finger_start_time_ = now;
    two_finger_start_mid_x_ = mx;
    two_finger_start_mid_y_ = my;
    two_finger_prev_mid_x_ = mx;
    two_finger_prev_mid_y_ = my;
    two_finger_start_dist_px_ = dist_px;
    two_finger_pinch_ref_dist_norm_ = norm_dist;
    two_finger_locked_pinch_ = false;
    two_finger_did_scroll_ = false;
    scroll_rem_x_ = 0.0;
    scroll_rem_y_ = 0.0;
    return true;
  }

  const double center_px = std::hypot(
      static_cast<double>(mx - two_finger_start_mid_x_) * target_.width,
      static_cast<double>(my - two_finger_start_mid_y_) * target_.height);
  const double dist_change_px = std::abs(dist_px - two_finger_start_dist_px_);

  if (!two_finger_did_scroll_ &&
      (two_finger_locked_pinch_ ||
       (dist_change_px > 22.0 && dist_change_px > center_px * 1.25))) {
    two_finger_locked_pinch_ = true;
    if (two_finger_pinch_ref_dist_norm_ > 0.001F) {
      const float ratio = norm_dist / two_finger_pinch_ref_dist_norm_;
      const float delta = norm_dist - two_finger_pinch_ref_dist_norm_;
      if (ratio >= 1.11F || delta >= 0.042F) {
        sink_->post_shortcut(ShortcutKey::ZoomIn);
        two_finger_pinch_ref_dist_norm_ = norm_dist;
      } else if (ratio <= 0.90F || delta <= -0.042F) {
        sink_->post_shortcut(ShortcutKey::ZoomOut);
        two_finger_pinch_ref_dist_norm_ = norm_dist;
      }
    } else {
      two_finger_pinch_ref_dist_norm_ = norm_dist;
    }
    return true;
  }

  if (!two_finger_locked_pinch_ &&
      (two_finger_did_scroll_ || center_px > 10.0)) {
    const float dx_norm = mx - two_finger_prev_mid_x_;
    const float dy_norm = my - two_finger_prev_mid_y_;
    two_finger_prev_mid_x_ = mx;
    two_finger_prev_mid_y_ = my;

    int sx = 0;
    int sy = 0;
    if (use_trackpad_cursor) {
      current_trackpad_cursor(sx, sy);
    } else {
      map_point(mx, my, sx, sy);
      if (!has_last_cursor_ || last_cursor_x_ < target_.left ||
          last_cursor_x_ >= target_.left + target_.width ||
          last_cursor_y_ < target_.top ||
          last_cursor_y_ >= target_.top + target_.height) {
        sink_->warp_cursor(sx, sy);
        sink_->post_mouse(MouseActionKind::Move, sx, sy);
        last_cursor_x_ = sx;
        last_cursor_y_ = sy;
        has_last_cursor_ = true;
      }
    }

    // Scale normalized motion to Win32 WHEEL_DELTA (120) notches.
    scroll_rem_y_ += static_cast<double>(dy_norm) * target_.height * 0.75;
    scroll_rem_x_ += static_cast<double>(dx_norm) * target_.width * 0.75;
    const int vert = static_cast<int>(std::trunc(scroll_rem_y_));
    const int horiz = static_cast<int>(std::trunc(scroll_rem_x_));
    scroll_rem_y_ -= vert;
    scroll_rem_x_ -= horiz;
    if (vert != 0 || horiz != 0) {
      sink_->post_scroll(sx, sy, -horiz, vert);
      two_finger_did_scroll_ = true;
    }
  }
  return true;
}

void InputInjector::end_multi_finger_drag_if_active() {
  if (!multi_finger_dragging_) {
    return;
  }
  multi_finger_dragging_ = false;
  if (sink_ != nullptr) {
    const int x =
        has_last_cursor_ ? last_cursor_x_ : target_.left + target_.width / 2;
    const int y =
        has_last_cursor_ ? last_cursor_y_ : target_.top + target_.height / 2;
    sink_->post_mouse(MouseActionKind::LeftUp, x, y);
  }
  primary_down_ = false;
}

bool InputInjector::handle_multi_finger_swipe(int count, double now) {
  if (count < 3 || contacts_.empty()) {
    return false;
  }
  float sum_x = 0.0F;
  float sum_y = 0.0F;
  for (const auto& [id, c] : contacts_) {
    (void)id;
    sum_x += c.norm_x;
    sum_y += c.norm_y;
  }
  const float cx = sum_x / static_cast<float>(contacts_.size());
  const float cy = sum_y / static_cast<float>(contacts_.size());
  multi_swipe_active_ = true;

  const MultiFingerFrameResult res = multi_finger_router_.update(
      count, cx, cy, static_cast<double>(target_.width),
      static_cast<double>(target_.height), now, drawing_tablet_mode_);
  switch (res.action) {
    case MultiFingerActionKind::None:
    case MultiFingerActionKind::CooldownOnly:
      break;
    case MultiFingerActionKind::TriggerShortcut:
      sink_->post_shortcut(res.shortcut);
      break;
    case MultiFingerActionKind::TriggerAltTab:
      break;
    case MultiFingerActionKind::ThreeFingerDragBegin: {
      int px = 0;
      int py = 0;
      map_point(cx, cy, px, py);
      last_cursor_x_ = px;
      last_cursor_y_ = py;
      has_last_cursor_ = true;
      sink_->warp_cursor(px, py);
      sink_->post_mouse(MouseActionKind::LeftDown, px, py);
      multi_finger_dragging_ = true;
      primary_down_ = true;
      break;
    }
    case MultiFingerActionKind::ThreeFingerDragMove:
      if (multi_finger_dragging_) {
        int px = 0;
        int py = 0;
        map_point(cx, cy, px, py);
        last_cursor_x_ = px;
        last_cursor_y_ = py;
        has_last_cursor_ = true;
        sink_->post_mouse(MouseActionKind::LeftDrag, px, py);
      }
      break;
    case MultiFingerActionKind::ThreeFingerDragEnd:
      end_multi_finger_drag_if_active();
      break;
  }
  if (res.entered_cooldown) {
    gesture_cooldown_until_zero_ = true;
  }
  return true;
}

bool InputInjector::evaluate_single_touch_only(double now) {
  const int count = static_cast<int>(contacts_.size());
  if (count == 0) {
    end_multi_finger_drag_if_active();
    if (single_dragging_) {
      const int x =
          has_last_cursor_ ? last_cursor_x_ : target_.left + target_.width / 2;
      const int y =
          has_last_cursor_ ? last_cursor_y_ : target_.top + target_.height / 2;
      sink_->post_mouse(MouseActionKind::LeftUp, x, y);
      single_dragging_ = false;
      primary_down_ = false;
    }
    reset_gesture_tracking_only();
    return true;
  }
  if (gesture_cooldown_until_zero_) {
    return true;
  }
  if (count >= 3) {
    if (single_dragging_) {
      const int x =
          has_last_cursor_ ? last_cursor_x_ : target_.left + target_.width / 2;
      const int y =
          has_last_cursor_ ? last_cursor_y_ : target_.top + target_.height / 2;
      sink_->post_mouse(MouseActionKind::LeftUp, x, y);
      single_dragging_ = false;
      primary_down_ = false;
    }
    return handle_multi_finger_swipe(count, now);
  }
  if (multi_swipe_active_) {
    (void)multi_finger_router_.end_or_drop(count);
    end_multi_finger_drag_if_active();
    multi_swipe_active_ = false;
    gesture_cooldown_until_zero_ = true;
    return true;
  }
  if (primary_id_ < 0) {
    primary_id_ = contacts_.begin()->first;
  }
  auto it = contacts_.find(primary_id_);
  if (it == contacts_.end()) {
    if (single_dragging_) {
      const int x =
          has_last_cursor_ ? last_cursor_x_ : target_.left + target_.width / 2;
      const int y =
          has_last_cursor_ ? last_cursor_y_ : target_.top + target_.height / 2;
      sink_->post_mouse(MouseActionKind::LeftUp, x, y);
      single_dragging_ = false;
      primary_down_ = false;
    }
    gesture_cooldown_until_zero_ = true;
    return true;
  }

  int px = 0;
  int py = 0;
  map_point(it->second.norm_x, it->second.norm_y, px, py);
  if (!single_dragging_) {
    last_cursor_x_ = px;
    last_cursor_y_ = py;
    has_last_cursor_ = true;
    sink_->warp_cursor(px, py);
    sink_->post_mouse(MouseActionKind::Move, px, py);
    sink_->post_mouse(MouseActionKind::LeftDown, px, py);
    single_dragging_ = true;
    primary_down_ = true;
  } else if (!has_last_cursor_ || last_cursor_x_ != px ||
             last_cursor_y_ != py) {
    last_cursor_x_ = px;
    last_cursor_y_ = py;
    has_last_cursor_ = true;
    sink_->post_mouse(MouseActionKind::LeftDrag, px, py);
  }
  return true;
}

bool InputInjector::evaluate_game_touch(double now) {
  constexpr double kMinHoldSec = 0.028;
  constexpr double kGameTwoFingerGraceSec = 0.024;
  constexpr double kGameRightClickMaxSec = 0.40;
  const double min_dim =
      static_cast<double>(std::min(target_.width, target_.height));
  const double drag_break_px = std::max(10.0, min_dim * 0.008);
  const double scroll_threshold_px = std::max(28.0, min_dim * 0.018);
  const int count = static_cast<int>(contacts_.size());

  if (count == 0) {
    end_multi_finger_drag_if_active();
    if (has_pending_single_) {
      flush_pending_game_release();
      flush_pending_game_right_release();
      const int x = pending_single_.start_x;
      const int y = pending_single_.start_y;
      last_cursor_x_ = x;
      last_cursor_y_ = y;
      has_last_cursor_ = true;
      sink_->warp_cursor(x, y);
      sink_->post_mouse(MouseActionKind::Move, x, y);
      sink_->post_mouse(MouseActionKind::LeftDown, x, y);
      has_pending_single_ = false;
      primary_down_ = true;
      game_press_down_time_ = now;
      game_press_x_ = x;
      game_press_y_ = y;
      pending_game_release_ = true;
      pending_game_release_time_ = now + kMinHoldSec;
      pending_game_release_x_ = x;
      pending_game_release_y_ = y;
    } else if (single_dragging_) {
      const int x = has_last_cursor_ ? last_cursor_x_ : game_press_x_;
      const int y = has_last_cursor_ ? last_cursor_y_ : game_press_y_;
      const double held = now - game_press_down_time_;
      single_dragging_ = false;
      if (held >= kMinHoldSec) {
        sink_->post_mouse(MouseActionKind::LeftUp, x, y);
        primary_down_ = false;
      } else {
        pending_game_release_ = true;
        pending_game_release_time_ = game_press_down_time_ + kMinHoldSec;
        pending_game_release_x_ = x;
        pending_game_release_y_ = y;
      }
    } else if (two_finger_active_ && max_fingers_in_gesture_ == 2 &&
               !gesture_cooldown_until_zero_ && !two_finger_did_scroll_ &&
               (now - two_finger_start_time_) < kGameRightClickMaxSec) {
      int rx = 0;
      int ry = 0;
      map_point(two_finger_start_mid_x_, two_finger_start_mid_y_, rx, ry);
      start_game_right_click(rx, ry, now);
    }
    reset_gesture_tracking_only();
    return true;
  }

  if (count >= 3) {
    flush_pending_game_release();
    flush_pending_game_right_release();
    has_pending_single_ = false;
    if (single_dragging_) {
      const int x = has_last_cursor_ ? last_cursor_x_ : game_press_x_;
      const int y = has_last_cursor_ ? last_cursor_y_ : game_press_y_;
      sink_->post_mouse(MouseActionKind::LeftUp, x, y);
      single_dragging_ = false;
      primary_down_ = false;
    }
    two_finger_active_ = false;
    if (game_touch_multi_finger_gestures_ && !gesture_cooldown_until_zero_) {
      return handle_multi_finger_swipe(count, now);
    }
    gesture_cooldown_until_zero_ = true;
    // By default never emit 3/4-finger OS shortcuts in game mode so players
    // are not switched out to desktop mid-game.
    return true;
  }

  if (count == 2) {
    if (pending_game_release_) {
      flush_pending_game_release();
    }
    if (has_pending_single_) {
      has_pending_single_ = false;
    } else if (single_dragging_) {
      const int x = has_last_cursor_ ? last_cursor_x_ : game_press_x_;
      const int y = has_last_cursor_ ? last_cursor_y_ : game_press_y_;
      start_game_right_click(x, y, now);
      sink_->post_mouse(MouseActionKind::LeftUp, x, y);
      single_dragging_ = false;
      primary_down_ = false;
      two_finger_active_ = false;
      gesture_cooldown_until_zero_ = true;
      return true;
    }
    if (gesture_cooldown_until_zero_) {
      return true;
    }
    if (max_fingers_in_gesture_ > 2) {
      if (multi_swipe_active_) {
        (void)multi_finger_router_.end_or_drop(count);
        end_multi_finger_drag_if_active();
        multi_swipe_active_ = false;
      }
      gesture_cooldown_until_zero_ = true;
      return true;
    }
    auto it = contacts_.begin();
    const auto& c0 = it->second;
    ++it;
    const auto& c1 = it->second;
    const float mx = (c0.norm_x + c1.norm_x) * 0.5F;
    const float my = (c0.norm_y + c1.norm_y) * 0.5F;
    if (!two_finger_active_) {
      two_finger_active_ = true;
      two_finger_start_time_ = now;
      two_finger_start_mid_x_ = mx;
      two_finger_start_mid_y_ = my;
      two_finger_prev_mid_x_ = mx;
      two_finger_prev_mid_y_ = my;
      two_finger_did_scroll_ = false;
      two_finger_locked_pinch_ = false;
      scroll_rem_x_ = 0.0;
      scroll_rem_y_ = 0.0;
      return true;
    }
    const double center_px = std::hypot(
        static_cast<double>(mx - two_finger_start_mid_x_) * target_.width,
        static_cast<double>(my - two_finger_start_mid_y_) * target_.height);
    if (two_finger_did_scroll_ || center_px > scroll_threshold_px) {
      const float dx_norm = mx - two_finger_prev_mid_x_;
      const float dy_norm = my - two_finger_prev_mid_y_;
      two_finger_prev_mid_x_ = mx;
      two_finger_prev_mid_y_ = my;
      int sx = 0;
      int sy = 0;
      map_point(mx, my, sx, sy);
      scroll_rem_y_ += static_cast<double>(dy_norm) * target_.height * 0.75;
      scroll_rem_x_ += static_cast<double>(dx_norm) * target_.width * 0.75;
      const int vert = static_cast<int>(std::trunc(scroll_rem_y_));
      const int horiz = static_cast<int>(std::trunc(scroll_rem_x_));
      scroll_rem_y_ -= vert;
      scroll_rem_x_ -= horiz;
      if (vert != 0 || horiz != 0) {
        if (pending_game_right_release_) {
          flush_pending_game_right_release();
        }
        sink_->post_scroll(sx, sy, -horiz, vert);
        two_finger_did_scroll_ = true;
      }
    }
    return true;
  }

  // count == 1
  if (gesture_cooldown_until_zero_) {
    return true;
  }
  if (max_fingers_in_gesture_ > 1) {
    if (multi_swipe_active_) {
      (void)multi_finger_router_.end_or_drop(count);
      end_multi_finger_drag_if_active();
      multi_swipe_active_ = false;
    }
    if (!two_finger_active_ || two_finger_did_scroll_ ||
        max_fingers_in_gesture_ > 2) {
      two_finger_active_ = false;
      gesture_cooldown_until_zero_ = true;
    }
    return true;
  }

  const auto& c = contacts_.begin()->second;
  int px = 0;
  int py = 0;
  map_point(c.norm_x, c.norm_y, px, py);

  if (!single_dragging_ && !has_pending_single_) {
    flush_pending_game_release();
    flush_pending_game_right_release();
    last_cursor_x_ = px;
    last_cursor_y_ = py;
    has_last_cursor_ = true;
    sink_->warp_cursor(px, py);
    sink_->post_mouse(MouseActionKind::Move, px, py);
    pending_single_ =
        PendingSinglePress{c.id, px, py, c.norm_x, c.norm_y, now, false};
    has_pending_single_ = true;
  } else if (has_pending_single_) {
    const double travel = std::hypot(px - pending_single_.start_x,
                                     py - pending_single_.start_y);
    if (travel >= drag_break_px ||
        (now - pending_single_.start_time) >= kGameTwoFingerGraceSec) {
      commit_game_single_press(now);
      if (single_dragging_ &&
          (px != pending_single_.start_x || py != pending_single_.start_y)) {
        last_cursor_x_ = px;
        last_cursor_y_ = py;
        has_last_cursor_ = true;
        sink_->post_mouse(MouseActionKind::LeftDrag, px, py);
      }
    }
  } else if (!has_last_cursor_ || last_cursor_x_ != px ||
             last_cursor_y_ != py) {
    last_cursor_x_ = px;
    last_cursor_y_ = py;
    has_last_cursor_ = true;
    sink_->post_mouse(MouseActionKind::LeftDrag, px, py);
  }
  return true;
}

bool InputInjector::process_legacy(const deskmate::protocol::InputEvent& event,
                                   double now) {
  (void)now;
  using deskmate::protocol::InputKind;
  if (event.kind == InputKind::Scroll) {
    if (mode_ == TouchInputMode::SingleTouchOnly) {
      ++dropped_;
      return false;
    }
    const int delta_y = static_cast<int>(
        std::lround(-static_cast<double>(event.dy) * target_.height * 0.5));
    const int delta_x = static_cast<int>(
        std::lround(static_cast<double>(event.dx) * target_.width * 0.5));
    int sx = 0;
    int sy = 0;
    map_point(event.x, event.y, sx, sy);
    const bool ok = sink_->post_scroll(sx, sy, delta_x, delta_y);
    ok ? ++injected_ : ++dropped_;
    return ok;
  }
  if (event.kind == InputKind::TouchCancel) {
    reset();
    ++injected_;
    return true;
  }

  int sx = 0;
  int sy = 0;
  map_point(event.x, event.y, sx, sy);
  last_cursor_x_ = sx;
  last_cursor_y_ = sy;
  has_last_cursor_ = true;

  const bool primary =
      (event.flags & deskmate::protocol::kInputFlagPrimaryButton) != 0;
  MouseActionKind action = MouseActionKind::Move;
  if (event.kind == InputKind::TouchDown && primary && !primary_down_) {
    action = MouseActionKind::LeftDown;
    primary_down_ = true;
    primary_pointer_ = event.pointer_id;
  } else if (event.kind == InputKind::TouchUp && primary_down_ &&
             event.pointer_id == primary_pointer_) {
    action = MouseActionKind::LeftUp;
    primary_down_ = false;
    primary_pointer_ = 0xFFU;
  } else if (primary_down_) {
    action = MouseActionKind::LeftDrag;
  }

  const bool ok = sink_->post_mouse(action, sx, sy);
  ok ? ++injected_ : ++dropped_;
  return ok;
}

void InputInjector::perform_left_click(int x, int y, double now) {
  (void)now;
  last_cursor_x_ = x;
  last_cursor_y_ = y;
  has_last_cursor_ = true;
  sink_->warp_cursor(x, y);
  sink_->post_mouse(MouseActionKind::Move, x, y);
  sink_->post_mouse(MouseActionKind::LeftDown, x, y);
  sink_->post_mouse(MouseActionKind::LeftUp, x, y);
}

void InputInjector::perform_right_click(int x, int y) {
  last_cursor_x_ = x;
  last_cursor_y_ = y;
  has_last_cursor_ = true;
  sink_->warp_cursor(x, y);
  sink_->post_mouse(MouseActionKind::Move, x, y);
  sink_->post_mouse(MouseActionKind::RightDown, x, y);
  sink_->post_mouse(MouseActionKind::RightUp, x, y);
}

void InputInjector::reset_gesture_tracking_only() {
  has_pending_single_ = false;
  has_trackpad_last_norm_ = false;
  two_finger_active_ = false;
  two_finger_locked_pinch_ = false;
  two_finger_did_scroll_ = false;
  multi_swipe_active_ = false;
  multi_finger_dragging_ = false;
  multi_finger_router_.reset();
  gesture_cooldown_until_zero_ = false;
  max_fingers_in_gesture_ = 0;
  primary_id_ = -1;
  scroll_rem_x_ = 0.0;
  scroll_rem_y_ = 0.0;
}

void InputInjector::current_trackpad_cursor(int& x, int& y) {
  if (has_trackpad_cursor_) {
    x = trackpad_cursor_x_;
    y = trackpad_cursor_y_;
    return;
  }
  if (sink_->current_cursor_location(x, y)) {
    return;
  }
  if (has_last_cursor_) {
    x = last_cursor_x_;
    y = last_cursor_y_;
    return;
  }
  x = target_.left + target_.width / 2;
  y = target_.top + target_.height / 2;
}

void InputInjector::map_point(float nx, float ny, int& x, int& y) const {
  x = target_.left +
      static_cast<int>(std::lround(clamp01(nx) * target_.width));
  y = target_.top +
      static_cast<int>(std::lround(clamp01(ny) * target_.height));
  clamp_to_rect(x, y, {target_.left, target_.top, target_.width, target_.height});
}

void InputInjector::clamp_to_rect(int& x, int& y,
                                  const DesktopRect& rect) const {
  const int max_x = std::max(rect.left, rect.left + rect.width - 1);
  const int max_y = std::max(rect.top, rect.top + rect.height - 1);
  x = std::clamp(x, rect.left, max_x);
  y = std::clamp(y, rect.top, max_y);
}

SyntheticPoint to_synthetic_pointer_pixel(
    int screen_x, int screen_y, const DesktopRect& virtual_bounds) noexcept {
  return {screen_x - virtual_bounds.left, screen_y - virtual_bounds.top};
}

bool virtual_bounds_changed(const DesktopRect& prev,
                            const DesktopRect& curr) noexcept {
  return prev.left != curr.left || prev.top != curr.top ||
         prev.width != curr.width || prev.height != curr.height;
}

std::vector<SyntheticTouchFrameItem> plan_synthetic_touch_frame(
    const std::map<int, TouchContactSample>& prev_contacts,
    const std::vector<TouchContactSample>& next_contacts,
    int& primary_contact_id, const DesktopRect& virtual_bounds, bool canceled) {
  constexpr std::uint32_t kPtrFlagNew = 0x00000001U;
  constexpr std::uint32_t kPtrFlagInRange = 0x00000002U;
  constexpr std::uint32_t kPtrFlagInContact = 0x00000004U;
  constexpr std::uint32_t kPtrFlagFirstButton = 0x00000010U;
  constexpr std::uint32_t kPtrFlagPrimary = 0x00002000U;
  constexpr std::uint32_t kPtrFlagCanceled = 0x00008000U;
  constexpr std::uint32_t kPtrFlagDown = 0x00010000U;
  constexpr std::uint32_t kPtrFlagUpdate = 0x00020000U;
  constexpr std::uint32_t kPtrFlagUp = 0x00040000U;
  constexpr std::int32_t kBtnChangeNone = 0;
  constexpr std::int32_t kBtnChangeFirstDown = 1;
  constexpr std::int32_t kBtnChangeFirstUp = 2;
  constexpr std::size_t kMaxContacts = 10U;

  std::vector<SyntheticTouchFrameItem> items;
  if (canceled) {
    items.reserve(std::min<std::size_t>(kMaxContacts, prev_contacts.size()));
    for (const auto& [old_id, old_sample] : prev_contacts) {
      if (items.size() >= kMaxContacts) {
        break;
      }
      const SyntheticPoint pt = to_synthetic_pointer_pixel(
          old_sample.screen_x, old_sample.screen_y, virtual_bounds);
      SyntheticTouchFrameItem item{};
      item.pointer_id = static_cast<std::uint32_t>(old_id);
      item.pointer_flags = kPtrFlagUp | kPtrFlagCanceled;
      if (old_id == primary_contact_id) {
        item.pointer_flags |= kPtrFlagPrimary;
      }
      item.button_change_type = kBtnChangeFirstUp;
      item.x = pt.x;
      item.y = pt.y;
      item.contact_left = pt.x - 2;
      item.contact_top = pt.y - 2;
      item.contact_right = pt.x + 2;
      item.contact_bottom = pt.y + 2;
      items.push_back(item);
    }
    primary_contact_id = -1;
    return items;
  }

  std::vector<TouchContactSample> active;
  active.reserve(std::min<std::size_t>(kMaxContacts, next_contacts.size()));
  for (const auto& c : next_contacts) {
    if (active.size() >= kMaxContacts) {
      break;
    }
    const bool dup = std::any_of(active.begin(), active.end(),
                                 [&](const TouchContactSample& s) {
                                   return s.id == c.id;
                                 });
    if (!dup) {
      active.push_back(c);
    }
  }
  auto is_active = [&](int cid) {
    return std::any_of(active.begin(), active.end(),
                       [&](const TouchContactSample& s) {
                         return s.id == cid;
                       });
  };

  int frame_primary_id = -1;
  if (primary_contact_id >= 0 &&
      (prev_contacts.count(primary_contact_id) != 0 ||
       is_active(primary_contact_id))) {
    frame_primary_id = primary_contact_id;
  } else if (!active.empty()) {
    primary_contact_id = active.front().id;
    frame_primary_id = primary_contact_id;
  } else {
    primary_contact_id = -1;
  }

  items.reserve(std::min<std::size_t>(kMaxContacts,
                                      active.size() + prev_contacts.size()));
  for (const auto& c : active) {
    const bool existed = prev_contacts.count(c.id) != 0;
    const SyntheticPoint pt =
        to_synthetic_pointer_pixel(c.screen_x, c.screen_y, virtual_bounds);
    SyntheticTouchFrameItem item{};
    item.pointer_id = static_cast<std::uint32_t>(c.id);
    if (!existed) {
      item.pointer_flags = kPtrFlagNew | kPtrFlagInRange | kPtrFlagInContact |
                           kPtrFlagDown | kPtrFlagFirstButton;
      item.button_change_type = kBtnChangeFirstDown;
    } else {
      item.pointer_flags = kPtrFlagInRange | kPtrFlagInContact |
                           kPtrFlagUpdate | kPtrFlagFirstButton;
      item.button_change_type = kBtnChangeNone;
    }
    if (c.id == frame_primary_id) {
      item.pointer_flags |= kPtrFlagPrimary;
    }
    item.x = pt.x;
    item.y = pt.y;
    item.contact_left = pt.x - 2;
    item.contact_top = pt.y - 2;
    item.contact_right = pt.x + 2;
    item.contact_bottom = pt.y + 2;
    items.push_back(item);
  }

  for (const auto& [old_id, old_sample] : prev_contacts) {
    if (items.size() >= kMaxContacts) {
      break;
    }
    if (is_active(old_id)) {
      continue;
    }
    const SyntheticPoint pt = to_synthetic_pointer_pixel(
        old_sample.screen_x, old_sample.screen_y, virtual_bounds);
    SyntheticTouchFrameItem item{};
    item.pointer_id = static_cast<std::uint32_t>(old_id);
    item.pointer_flags = kPtrFlagUp;
    if (old_id == frame_primary_id) {
      item.pointer_flags |= kPtrFlagPrimary;
    }
    item.button_change_type = kBtnChangeFirstUp;
    item.x = pt.x;
    item.y = pt.y;
    item.contact_left = pt.x - 2;
    item.contact_top = pt.y - 2;
    item.contact_right = pt.x + 2;
    item.contact_bottom = pt.y + 2;
    items.push_back(item);
  }

  if (active.empty()) {
    primary_contact_id = -1;
  } else if (!is_active(primary_contact_id)) {
    primary_contact_id = active.front().id;
  }
  return items;
}

std::vector<SyntheticPenFrameSpec> plan_synthetic_pen_frames(
    bool prev_in_range, bool prev_in_contact, const PenContactSample& sample) {
  using deskmate::protocol::PenPhase;
  constexpr std::uint32_t kPtrFlagNew = 0x00000001U;
  constexpr std::uint32_t kPtrFlagInRange = 0x00000002U;
  constexpr std::uint32_t kPtrFlagInContact = 0x00000004U;
  constexpr std::uint32_t kPtrFlagFirstButton = 0x00000010U;
  constexpr std::uint32_t kPtrFlagSecondButton = 0x00000020U;
  constexpr std::uint32_t kPtrFlagPrimary = 0x00002000U;
  constexpr std::uint32_t kPtrFlagCanceled = 0x00008000U;
  constexpr std::uint32_t kPtrFlagDown = 0x00010000U;
  constexpr std::uint32_t kPtrFlagUpdate = 0x00020000U;
  constexpr std::uint32_t kPtrFlagUp = 0x00040000U;
  constexpr std::int32_t kBtnChangeNone = 0;
  constexpr std::int32_t kBtnChangeFirstDown = 1;
  constexpr std::int32_t kBtnChangeFirstUp = 2;
  constexpr std::uint32_t kPenFlagBarrel = 0x00000001U;
  constexpr std::uint32_t kPenFlagInverted = 0x00000002U;
  constexpr std::uint32_t kPenFlagEraser = 0x00000004U;
  constexpr std::uint32_t kPenMaskPressure = 0x00000001U;
  constexpr std::uint32_t kPenMaskRotation = 0x00000002U;
  constexpr std::uint32_t kPenMaskTiltX = 0x00000004U;
  constexpr std::uint32_t kPenMaskTiltY = 0x00000008U;

  std::vector<SyntheticPenFrameSpec> steps;
  auto make_step = [&](std::uint32_t pflags, std::int32_t button_change,
                       bool next_in_range, bool next_in_contact,
                       std::uint32_t pressure) {
    SyntheticPenFrameSpec spec{};
    if (sample.barrel && next_in_range) {
      pflags |= kPtrFlagSecondButton;
    }
    spec.pointer_flags = pflags | kPtrFlagPrimary;
    std::uint32_t pen_flags = 0U;
    if (sample.barrel) pen_flags |= kPenFlagBarrel;
    if (sample.inverted) pen_flags |= kPenFlagInverted;
    if (sample.eraser) pen_flags |= kPenFlagEraser;
    spec.pen_flags = pen_flags;
    std::uint32_t pen_mask =
        kPenMaskPressure | kPenMaskTiltX | kPenMaskTiltY;
    if (sample.rotation != 0U) {
      pen_mask |= kPenMaskRotation;
    }
    spec.pen_mask = pen_mask;
    spec.pressure = next_in_contact ? std::min<std::uint32_t>(1024U, pressure)
                                    : 0U;
    spec.rotation = sample.rotation % 360U;
    spec.tilt_x = std::clamp<std::int32_t>(sample.tilt_x, -90, 90);
    spec.tilt_y = std::clamp<std::int32_t>(sample.tilt_y, -90, 90);
    spec.button_change_type = button_change;
    spec.next_in_range = next_in_range;
    spec.next_in_contact = next_in_contact;
    return spec;
  };

  bool in_range = prev_in_range;
  bool in_contact = prev_in_contact;
  auto ensure_in_range = [&]() {
    if (!in_range) {
      steps.push_back(make_step(kPtrFlagInRange | kPtrFlagNew | kPtrFlagUpdate,
                                kBtnChangeNone, true, false, 0U));
      in_range = true;
      in_contact = false;
    }
  };

  switch (sample.phase) {
    case PenPhase::HoverEnter:
    case PenPhase::HoverMove: {
      if (in_contact) {
        steps.push_back(make_step(kPtrFlagInRange | kPtrFlagUp,
                                  kBtnChangeFirstUp, true, false, 0U));
        in_range = true;
        in_contact = false;
      }
      const std::uint32_t new_flag = in_range ? 0U : kPtrFlagNew;
      steps.push_back(make_step(kPtrFlagInRange | kPtrFlagUpdate | new_flag,
                                kBtnChangeNone, true, false, 0U));
      break;
    }
    case PenPhase::Down: {
      ensure_in_range();
      if (in_contact) {
        steps.push_back(make_step(kPtrFlagInRange | kPtrFlagInContact |
                                      kPtrFlagUpdate | kPtrFlagFirstButton,
                                  kBtnChangeNone, true, true, sample.pressure));
      } else {
        steps.push_back(make_step(kPtrFlagInRange | kPtrFlagInContact |
                                      kPtrFlagDown | kPtrFlagFirstButton,
                                  kBtnChangeFirstDown, true, true,
                                  sample.pressure));
      }
      break;
    }
    case PenPhase::Move: {
      ensure_in_range();
      if (!in_contact) {
        steps.push_back(make_step(kPtrFlagInRange | kPtrFlagInContact |
                                      kPtrFlagDown | kPtrFlagFirstButton,
                                  kBtnChangeFirstDown, true, true,
                                  sample.pressure));
      } else {
        steps.push_back(make_step(kPtrFlagInRange | kPtrFlagInContact |
                                      kPtrFlagUpdate | kPtrFlagFirstButton,
                                  kBtnChangeNone, true, true, sample.pressure));
      }
      break;
    }
    case PenPhase::Up: {
      if (in_contact) {
        steps.push_back(make_step(kPtrFlagInRange | kPtrFlagUp,
                                  kBtnChangeFirstUp, true, false, 0U));
      } else if (in_range) {
        steps.push_back(make_step(kPtrFlagInRange | kPtrFlagUpdate,
                                  kBtnChangeNone, true, false, 0U));
      }
      break;
    }
    case PenPhase::HoverExit: {
      if (in_contact) {
        steps.push_back(make_step(kPtrFlagInRange | kPtrFlagUp,
                                  kBtnChangeFirstUp, true, false, 0U));
        in_range = true;
        in_contact = false;
      }
      if (in_range) {
        steps.push_back(make_step(kPtrFlagUpdate, kBtnChangeNone, false, false,
                                  0U));
      }
      break;
    }
    case PenPhase::Cancel: {
      if (in_contact || in_range) {
        steps.push_back(make_step(
            kPtrFlagCanceled | (in_contact ? kPtrFlagUp : kPtrFlagUpdate),
            in_contact ? kBtnChangeFirstUp : kBtnChangeNone, false, false, 0U));
      }
      break;
    }
  }
  return steps;
}

}  // namespace deskmate::windows
