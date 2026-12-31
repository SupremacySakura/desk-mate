#include "deskmate/windows/host_controller.hpp"
#include "deskmate/windows/studio_ui_model.hpp"

#include <algorithm>
#include <array>
#include <cctype>
#include <chrono>
#include <cstring>
#include <limits>
#include <new>
#include <thread>

#ifdef _WIN32
#include <windows.h>
#include <objbase.h>
#include <shellapi.h>  // must follow windows.h
#include <wtsapi32.h>
#endif

namespace deskmate::windows {

namespace {

#ifdef _WIN32
static_assert(sizeof(wchar_t) == sizeof(std::uint16_t));

ClipboardWriteOps make_win32_clipboard_ops(
    std::function<void()> before_empty,
    std::function<void(bool backup_restored,
                       const std::vector<std::uint16_t>& backup_utf16)>
        on_write_failed,
    DWORD& out_last_error) {
  ClipboardWriteOps ops;
  ops.convert_to_utf16 = [&out_last_error](
                             const std::string& text,
                             std::vector<std::uint16_t>& out_utf16) {
    const int needed = MultiByteToWideChar(
        CP_UTF8, 0, text.data(), static_cast<int>(text.size()), nullptr, 0);
    if (needed <= 0) {
      out_last_error = GetLastError();
      return false;
    }
    out_utf16.assign(static_cast<std::size_t>(needed) + 1U, 0);
    const int written = MultiByteToWideChar(
        CP_UTF8, 0, text.data(), static_cast<int>(text.size()),
        reinterpret_cast<wchar_t*>(out_utf16.data()), needed);
    if (written <= 0) {
      out_last_error = GetLastError();
      out_utf16.clear();
      return false;
    }
    out_utf16[static_cast<std::size_t>(written)] = 0;
    out_utf16.resize(static_cast<std::size_t>(written) + 1U);
    return true;
  };
  ops.prepare_global_mem = [&out_last_error](
                               const std::vector<std::uint16_t>& utf16) {
    if (utf16.empty() || utf16.back() != 0) {
      if (out_last_error == 0) {
        out_last_error = ERROR_INVALID_PARAMETER;
      }
      return std::uintptr_t{0};
    }
    const std::size_t bytes = utf16.size() * sizeof(std::uint16_t);
    HGLOBAL mem = GlobalAlloc(GMEM_MOVEABLE, bytes);
    if (mem == nullptr) {
      if (out_last_error == 0) {
        out_last_error = GetLastError();
      }
      return std::uintptr_t{0};
    }
    void* ptr = GlobalLock(mem);
    if (ptr == nullptr) {
      if (out_last_error == 0) {
        out_last_error = GetLastError();
      }
      GlobalFree(mem);
      return std::uintptr_t{0};
    }
    std::memcpy(ptr, utf16.data(), bytes);
    GlobalUnlock(mem);
    return reinterpret_cast<std::uintptr_t>(mem);
  };
  ops.free_global_mem = [](std::uintptr_t mem) {
    if (mem != 0) {
      GlobalFree(reinterpret_cast<HGLOBAL>(mem));
    }
  };
  ops.create_owner_window = [&out_last_error]() {
    // Use a dedicated message-only owner window on the calling thread so
    // EmptyClipboard assigns a valid non-NULL owner without racing or
    // deadlocking on WM_DESTROYCLIPBOARD against WindowsHostEvents' thread.
    const HWND hwnd =
        CreateWindowExW(0, L"STATIC", L"", 0, 0, 0, 0, 0, HWND_MESSAGE, nullptr,
                        GetModuleHandleW(nullptr), nullptr);
    if (hwnd == nullptr) {
      out_last_error = GetLastError();
      return std::uintptr_t{0};
    }
    return reinterpret_cast<std::uintptr_t>(hwnd);
  };
  ops.destroy_owner_window = [](std::uintptr_t owner_hwnd) {
    if (owner_hwnd != 0) {
      DestroyWindow(reinterpret_cast<HWND>(owner_hwnd));
    }
  };
  ops.open_clipboard = [&out_last_error](std::uintptr_t owner_hwnd) {
    const HWND hwnd = reinterpret_cast<HWND>(owner_hwnd);
    if (hwnd == nullptr) {
      out_last_error = ERROR_INVALID_WINDOW_HANDLE;
      return false;
    }
    for (int attempt = 0; attempt < 5; ++attempt) {
      if (OpenClipboard(hwnd) != FALSE) {
        out_last_error = 0;
        return true;
      }
      out_last_error = GetLastError();
      if (attempt + 1 < 5) {
        std::this_thread::sleep_for(std::chrono::milliseconds(10));
      }
    }
    return false;
  };
  ops.snapshot_existing_utf16 = [](std::vector<std::uint16_t>& out_utf16) {
    out_utf16.clear();
    if (IsClipboardFormatAvailable(CF_UNICODETEXT) == FALSE) {
      return false;
    }
    HANDLE handle = GetClipboardData(CF_UNICODETEXT);
    if (handle == nullptr) {
      return false;
    }
    const SIZE_T byte_size = GlobalSize(handle);
    if (byte_size < sizeof(std::uint16_t)) {
      return false;
    }
    const void* raw = GlobalLock(handle);
    if (raw == nullptr) {
      return false;
    }
    bool ok = false;
    try {
      const std::size_t max_chars = byte_size / sizeof(std::uint16_t);
      const auto* wide = static_cast<const std::uint16_t*>(raw);
      std::size_t len = 0;
      while (len < max_chars && wide[len] != 0) {
        ++len;
      }
      if (len < max_chars) {
        out_utf16.assign(wide, wide + len + 1U);
      } else {
        out_utf16.assign(wide, wide + max_chars);
        out_utf16.push_back(0);
      }
      ok = true;
    } catch (const std::bad_alloc&) {
      out_utf16.clear();
      ok = false;
    }
    GlobalUnlock(handle);
    return ok;
  };
  ops.before_empty_clipboard = std::move(before_empty);
  ops.on_write_failed = std::move(on_write_failed);
  ops.empty_clipboard = [&out_last_error]() {
    if (EmptyClipboard() != FALSE) {
      return true;
    }
    out_last_error = GetLastError();
    return false;
  };
  ops.set_clipboard_data = [&out_last_error](std::uintptr_t mem) {
    if (SetClipboardData(CF_UNICODETEXT, reinterpret_cast<HGLOBAL>(mem)) !=
        nullptr) {
      return true;
    }
    if (out_last_error == 0) {
      out_last_error = GetLastError();
    }
    return false;
  };
  ops.close_clipboard = []() { CloseClipboard(); };
  return ops;
}
#endif

bool is_session_alive_for_deferred_mic_stop(
    const LinkSession* session) noexcept {
  if (session == nullptr) {
    return false;
  }
  const auto st = session->state();
  return st != deskmate::protocol::SessionState::Idle &&
         st != deskmate::protocol::SessionState::Stopping &&
         st != deskmate::protocol::SessionState::Stopped &&
         st != deskmate::protocol::SessionState::Failed;
}

}  // namespace

std::optional<bool> query_windows_session_locked() noexcept {
#ifdef _WIN32
  WTSINFOEXW* info = nullptr;
  DWORD bytes = 0;
  if (WTSQuerySessionInformationW(WTS_CURRENT_SERVER_HANDLE,
                                  WTS_CURRENT_SESSION, WTSSessionInfoEx,
                                  reinterpret_cast<LPWSTR*>(&info),
                                  &bytes) == FALSE ||
      info == nullptr) {
    return std::nullopt;
  }
  std::optional<bool> locked;
  if (info->Level == 1 && bytes >= sizeof(WTSINFOEXW)) {
    const DWORD flags =
        static_cast<DWORD>(info->Data.WTSInfoExLevel1.SessionFlags);
    if (flags == static_cast<DWORD>(WTS_SESSIONSTATE_LOCK)) {
      locked = true;
    } else if (flags == static_cast<DWORD>(WTS_SESSIONSTATE_UNLOCK)) {
      locked = false;
    }
  }
  WTSFreeMemory(info);
  return locked;
#else
  return std::nullopt;
#endif
}

ClipboardWriteOutcome execute_clipboard_write_transaction(
    const std::string& utf8, const ClipboardWriteOps& ops) {
  if (!ops.convert_to_utf16 || !ops.prepare_global_mem || !ops.free_global_mem ||
      !ops.create_owner_window || !ops.destroy_owner_window ||
      !ops.open_clipboard || !ops.empty_clipboard || !ops.set_clipboard_data ||
      !ops.close_clipboard) {
    return {false, "invalid_ops", true, false, false};
  }

  // Step 1: Convert UTF-8 to UTF-16 before touching the clipboard.
  std::vector<std::uint16_t> utf16;
  if (!ops.convert_to_utf16(utf8, utf16) || utf16.empty() ||
      utf16.back() != 0) {
    return {false, "convert_utf16", true, false, false};
  }

  // Step 2: Allocate, lock, copy, and unlock global memory before touching the
  // clipboard so allocation failures never destroy existing clipboard contents.
  std::uintptr_t mem = ops.prepare_global_mem(utf16);
  if (mem == 0) {
    return {false, "alloc_global_mem", true, false, false};
  }

  auto free_mem_if_owned = [&]() {
    if (mem != 0) {
      ops.free_global_mem(mem);
      mem = 0;
    }
  };

  // Step 3: Create a valid non-null owner window for OpenClipboard.
  const std::uintptr_t owner_hwnd = ops.create_owner_window();
  if (owner_hwnd == 0) {
    free_mem_if_owned();
    return {false, "create_owner_window", true, false, false};
  }

  // Step 4: Open clipboard associated with the valid owner window.
  if (!ops.open_clipboard(owner_hwnd)) {
    ops.destroy_owner_window(owner_hwnd);
    free_mem_if_owned();
    return {false, "open_clipboard", true, false, false};
  }

  // Step 5: Snapshot existing CF_UNICODETEXT before EmptyClipboard() so a
  // subsequent SetClipboardData() failure can restore previous text.
  std::vector<std::uint16_t> backup_utf16;
  bool has_backup = false;
  if (ops.snapshot_existing_utf16) {
    has_backup = ops.snapshot_existing_utf16(backup_utf16) &&
                 !backup_utf16.empty() && backup_utf16.back() == 0;
    if (!has_backup) {
      backup_utf16.clear();
    }
  }

  // Step 6: Record loop-guard suppression right before mutating the clipboard
  // so WM_CLIPBOARDUPDATE sees it immediately.
  if (ops.before_empty_clipboard) {
    ops.before_empty_clipboard();
  }

  // Step 7: Clear and set clipboard data. Ownership of `mem` transfers to the
  // OS only if SetClipboardData succeeds. If SetClipboardData fails after
  // EmptyClipboard already cleared the clipboard, free the failed buffer and
  // attempt to restore the previously snapshotted CF_UNICODETEXT while the
  // clipboard is still open.
  const char* error_stage = nullptr;
  bool original_preserved = true;
  bool original_lost = false;
  bool backup_restored = false;
  if (!ops.empty_clipboard()) {
    error_stage = "empty_clipboard";
    original_preserved = true;
    original_lost = false;
    if (ops.on_write_failed) {
      ops.on_write_failed(false, backup_utf16);
    }
  } else if (!ops.set_clipboard_data(mem)) {
    error_stage = "set_clipboard_data";
    free_mem_if_owned();
    if (has_backup) {
      std::uintptr_t backup_mem = ops.prepare_global_mem(backup_utf16);
      if (backup_mem != 0) {
        if (ops.set_clipboard_data(backup_mem)) {
          backup_mem = 0;  // Ownership transferred to the OS.
          backup_restored = true;
        } else {
          ops.free_global_mem(backup_mem);
          backup_mem = 0;
        }
      }
    }
    original_preserved = backup_restored;
    original_lost = !backup_restored;
    if (ops.on_write_failed) {
      ops.on_write_failed(backup_restored, backup_utf16);
    }
  } else {
    mem = 0;
    original_preserved = false;
    original_lost = false;
  }

  // Step 8: Always close clipboard before destroying owner window; free `mem`
  // only if SetClipboardData did not take ownership and it wasn't already freed.
  ops.close_clipboard();
  ops.destroy_owner_window(owner_hwnd);
  free_mem_if_owned();

  if (error_stage != nullptr) {
    return {false, error_stage, original_preserved, original_lost,
            backup_restored};
  }
  return {true, nullptr, false, false, false};
}

namespace {

constexpr const char* kClipboardTooLargeToast =
    "剪贴板文本超过 64 KB，已跳过同步";

std::uint64_t monotonic_clipboard_now_ms() noexcept {
  return static_cast<std::uint64_t>(
      std::chrono::duration_cast<std::chrono::milliseconds>(
          std::chrono::steady_clock::now().time_since_epoch())
          .count());
}

#ifdef _WIN32
class ScopedStaCom {
 public:
  ScopedStaCom() noexcept {
    const HRESULT hr = CoInitializeEx(
        nullptr, COINIT_APARTMENTTHREADED | COINIT_DISABLE_OLE1DDE);
    should_uninit_ = SUCCEEDED(hr);
  }
  ~ScopedStaCom() {
    if (should_uninit_) {
      CoUninitialize();
    }
  }
  ScopedStaCom(const ScopedStaCom&) = delete;
  ScopedStaCom& operator=(const ScopedStaCom&) = delete;

 private:
  bool should_uninit_{false};
};
#endif

struct ElevatedLaunchResult {
  bool ok{false};
  std::string message;
  std::string log_line;
};

ElevatedLaunchResult launch_elevated_instance(const HostOptions& opts) {
#ifdef _WIN32
  ScopedStaCom com_guard;

  std::array<wchar_t, 1024> exe_buf{};
  const DWORD exe_len = GetModuleFileNameW(
      nullptr, exe_buf.data(), static_cast<DWORD>(exe_buf.size()));
  if (exe_len == 0 || exe_len >= exe_buf.size()) {
    const DWORD err = GetLastError();
    const std::string msg =
        "无法获取程序路径，提权重启失败（错误码 " + std::to_string(err) + "）";
    return {false, msg, "[uipi] " + msg};
  }

  std::wstring params =
      L"--wait-for-pid " + std::to_wstring(GetCurrentProcessId());
  if (!opts.auto_match) {
    params += L" --no-auto-match";
  }
  if (opts.headless) {
    params += L" --headless";
  }
  if (opts.dry_run) {
    params += L" --dry-run";
  }
  if (opts.size_explicit) {
    params += L" --width " + std::to_wstring(opts.width) + L" --height " +
              std::to_wstring(opts.height);
  }
  if (opts.refresh_hz_explicit) {
    params += L" --fps " + std::to_wstring(opts.refresh_hz);
  }
  if (opts.codec_explicit) {
    params += opts.hevc ? L" --codec hevc" : L" --codec h264";
  }

  SHELLEXECUTEINFOW sei{};
  sei.cbSize = sizeof(sei);
  sei.fMask = SEE_MASK_NOASYNC;
  sei.lpVerb = L"runas";
  sei.lpFile = exe_buf.data();
  sei.lpParameters = params.c_str();
  sei.nShow = SW_SHOWNORMAL;

  if (ShellExecuteExW(&sei) == FALSE) {
    const DWORD err = GetLastError();
    std::string msg;
    if (err == ERROR_CANCELLED) {
      msg = "已取消管理员授权，当前继续以普通权限运行";
    } else {
      msg = "无法以管理员身份重启（错误码 " + std::to_string(err) + "）";
    }
    return {false, msg, "[uipi] " + msg};
  }

  return {true, "正在以管理员身份重启桌伴副屏…",
          "[uipi] 已拉起管理员实例，正在优雅退出旧进程并交接 USB 与虚拟屏"};
#else
  (void)opts;
  return {false, "当前平台不支持 Windows UAC 提权重启", {}};
#endif
}

}  // namespace

void HostController::set_service_running(bool enabled) {
  if (enabled) {
    start_service_internal();
  } else {
    stop_service_internal();
  }
}

void HostController::set_video_enabled(bool enabled) {
  std::vector<std::shared_ptr<LinkChannel>> list;
  {
    std::lock_guard lock(mutex_);
    video_enabled_ = enabled;
    for (auto& [id, ch] : channels_) {
      (void)id;
      ch->capture_dirty.store(true, std::memory_order_release);
      list.push_back(ch);
    }
  }
  for (auto& ch : list) {
    request_capture_sync(ch, true);
    {
      std::lock_guard wlock(ch->wake_mutex);
      ch->wakeup = true;
    }
    wake_channel(ch);
  }
}

void HostController::set_input_enabled(bool enabled) {
  std::lock_guard lock(mutex_);
  allow_input_ = enabled;
  store_.prefs().allow_input = enabled;
  store_.save();
  if (!enabled) {
    for (auto& [id, ch] : channels_) {
      (void)id;
      if (ch->injector != nullptr) {
        std::lock_guard ilock(ch->injector_mutex);
        ch->injector->reset();
      }
    }
  }
}

void HostController::set_link_video_enabled(std::uint64_t link_id,
                                            bool enabled) {
  std::shared_ptr<LinkChannel> ch;
  {
    std::lock_guard lock(mutex_);
    auto it = channels_.find(link_id);
    if (it == channels_.end() || it->second == nullptr) {
      return;
    }
    ch = it->second;
    ch->video_enabled.store(enabled, std::memory_order_release);
    ch->capture_dirty.store(true, std::memory_order_release);
  }
  append_log("[link " + std::to_string(link_id) +
             (enabled ? "] 已开启该设备画面发送" : "] 已暂停该设备画面发送"));
  if (!enabled) {
    stop_capture_for_channel(ch);
  } else {
    request_capture_sync(ch, true);
  }
  {
    std::lock_guard wlock(ch->wake_mutex);
    ch->wakeup = true;
  }
  wake_channel(ch);
}

void HostController::set_link_input_enabled(std::uint64_t link_id,
                                            bool enabled) {
  std::shared_ptr<LinkChannel> ch;
  {
    std::lock_guard lock(mutex_);
    auto it = channels_.find(link_id);
    if (it == channels_.end() || it->second == nullptr) {
      return;
    }
    ch = it->second;
    ch->input_enabled.store(enabled, std::memory_order_release);
    if (!enabled && ch->injector != nullptr) {
      std::lock_guard ilock(ch->injector_mutex);
      ch->injector->reset();
    }
  }
  append_log("[link " + std::to_string(link_id) +
             (enabled ? "] 已开启该设备触控与键鼠输入"
                      : "] 已暂停该设备触控与键鼠输入"));
}

void HostController::set_clipboard_sync_enabled(bool enabled) {
  std::lock_guard lock(mutex_);
  clipboard_sync_enabled_.store(enabled, std::memory_order_release);
  store_.prefs().clipboard_sync_enabled = enabled;
  store_.save();
}

void HostController::show_clipboard_toast(std::string text, bool is_warning) {
  std::lock_guard lock(mutex_);
  clipboard_toast_text_ = std::move(text);
  clipboard_toast_warning_ = is_warning;
  ++clipboard_toast_seq_;
}

bool HostController::should_capture_local_clipboard() const {
  if (!clipboard_sync_enabled_.load(std::memory_order_acquire)) {
    return false;
  }
  std::lock_guard lock(mutex_);
  if (!service_running_ || options_.dry_run) {
    return false;
  }
  for (const auto& [id, ch] : channels_) {
    (void)id;
    if (ch->session != nullptr &&
        ch->session->state() == deskmate::protocol::SessionState::Streaming &&
        ch->session->clipboard_sync_negotiated()) {
      return true;
    }
  }
  return false;
}

void HostController::notify_clipboard_too_large() {
  if (!should_capture_local_clipboard()) {
    return;
  }
  show_clipboard_toast(kClipboardTooLargeToast, true);
}

void HostController::on_local_clipboard_text(const std::string& utf8) {
  if (utf8.empty() ||
      !clipboard_sync_enabled_.load(std::memory_order_acquire)) {
    return;
  }
  std::vector<std::shared_ptr<LinkChannel>> targets;
  {
    std::lock_guard lock(mutex_);
    if (!service_running_ || options_.dry_run) {
      return;
    }
    for (const auto& [id, ch] : channels_) {
      (void)id;
      if (ch->session != nullptr &&
          ch->session->state() == deskmate::protocol::SessionState::Streaming &&
          ch->session->clipboard_sync_negotiated()) {
        targets.push_back(ch);
      }
    }
  }
  if (targets.empty()) {
    return;
  }

  const auto check = clipboard_guard_.evaluate_local_change(
      utf8, monotonic_clipboard_now_ms());
  if (check.decision == deskmate::platform::ClipboardOutgoingDecision::TooLarge) {
    show_clipboard_toast(kClipboardTooLargeToast, true);
    return;
  }
  if (check.decision != deskmate::platform::ClipboardOutgoingDecision::Send) {
    return;
  }

  for (const auto& ch : targets) {
    if (ch->session->send_clipboard_text(utf8) ==
        deskmate::protocol::ClipboardSendStatus::Sent) {
      {
        std::lock_guard wlock(ch->wake_mutex);
        ch->wakeup = true;
      }
      wake_channel(ch);
    }
  }
}

ClipboardWriteResult HostController::handle_remote_clipboard_text(
    const std::string& utf8) {
  if (utf8.empty() ||
      utf8.size() > deskmate::protocol::kClipboardMaxUtf8Bytes ||
      !deskmate::protocol::is_valid_utf8(utf8) ||
      !clipboard_sync_enabled_.load(std::memory_order_acquire) ||
      screen_locked_.load(std::memory_order_acquire)) {
    return ClipboardWriteResult::Skipped;
  }

#ifdef _WIN32
  DWORD last_error = 0;
  const auto ops = make_win32_clipboard_ops(
      [this, &utf8]() {
        clipboard_guard_.record_remote_write(utf8,
                                             monotonic_clipboard_now_ms());
      },
      [this](bool backup_restored,
             const std::vector<std::uint16_t>& backup_utf16) {
        if (backup_restored && backup_utf16.size() > 1U &&
            backup_utf16.size() - 1U <=
                static_cast<std::size_t>((std::numeric_limits<int>::max)())) {
          const int wide_len = static_cast<int>(backup_utf16.size() - 1U);
          const int utf8_len = WideCharToMultiByte(
              CP_UTF8, 0,
              reinterpret_cast<const wchar_t*>(backup_utf16.data()), wide_len,
              nullptr, 0, nullptr, nullptr);
          if (utf8_len > 0) {
            std::string restored_utf8(static_cast<std::size_t>(utf8_len), '\0');
            const int written = WideCharToMultiByte(
                CP_UTF8, 0,
                reinterpret_cast<const wchar_t*>(backup_utf16.data()), wide_len,
                restored_utf8.data(), utf8_len, nullptr, nullptr);
            if (written > 0) {
              restored_utf8.resize(static_cast<std::size_t>(written));
              clipboard_guard_.record_remote_write(
                  restored_utf8, monotonic_clipboard_now_ms());
              return;
            }
          }
        }
        clipboard_guard_.reset();
      },
      last_error);
  const auto outcome = execute_clipboard_write_transaction(utf8, ops);
  if (!outcome.ok) {
    const std::string stage =
        outcome.error_stage != nullptr ? outcome.error_stage : "unknown";
    const char* preservation_msg = outcome.backup_restored
                                       ? "已恢复原有剪贴板文本"
                                       : (outcome.original_preserved
                                              ? "已保留原有剪贴板内容"
                                              : "原有剪贴板内容可能已丢失");
    append_log("[clipboard] 写入剪贴板失败（阶段=" + stage +
               "，错误码=" + std::to_string(last_error) + "），" +
               preservation_msg);
    return ClipboardWriteResult::Failed;
  }
  show_clipboard_toast("已同步移动设备剪贴板", false);
  return ClipboardWriteResult::Written;
#else
  clipboard_guard_.record_remote_write(utf8, monotonic_clipboard_now_ms());
  show_clipboard_toast("已同步移动设备剪贴板", false);
  return ClipboardWriteResult::Written;
#endif
}

void HostController::set_audio_device_enabled(const std::string& device_id,
                                              bool enabled) {
  if (device_id.empty()) {
    return;
  }
  {
    std::lock_guard lock(mutex_);
    if (enabled) {
      audio_target_device_ids_.insert(device_id);
    } else {
      audio_target_device_ids_.erase(device_id);
    }
    store_.prefs().audio_target_device_ids = audio_target_device_ids_;
    store_.save();
  }
  sync_audio_capture();
}

void HostController::set_audio_mute_host(bool muted) {
  {
    std::lock_guard lock(mutex_);
    audio_mute_host_ = muted;
    store_.prefs().audio_mute_host = muted;
    store_.save();
  }
  sync_audio_capture();
}

HostController::MicAcquireResult HostController::acquire_mic_ownership_for_link(
    const std::shared_ptr<LinkChannel>& ch,
    const deskmate::protocol::MicControlMessage& control_msg,
    bool skip_if_lan_silenced) {
  MicAcquireResult result;
  if (ch == nullptr || ch->session == nullptr) {
    return result;
  }
  if (skip_if_lan_silenced && ch->session->is_lan_silenced()) {
    result.skipped_silenced = true;
    return result;
  }

  std::lock_guard mic_lock(mic_owner_mutex_);
  if (skip_if_lan_silenced && ch->session->is_lan_silenced()) {
    result.skipped_silenced = true;
    return result;
  }
  if (ch->session->state() != deskmate::protocol::SessionState::Streaming) {
    ch->mic_enabled.store(false, std::memory_order_release);
    ch->mic_muted.store(false, std::memory_order_release);
    ch->mic_owner_gen.store(0, std::memory_order_release);
    ch->mic_rms_level.store(0.0F, std::memory_order_release);
    if (active_mic_link_id_.load(std::memory_order_acquire) == ch->link_id) {
      active_mic_link_id_.store(0, std::memory_order_release);
      ++mic_owner_gen_;
      virtual_mic_.clear_owner_and_silence();
      virtual_mic_.stop();
    }
    result.send_failed = true;
    result.start_error = "当前会话未处于传输状态，无法开启麦克风";
    return result;
  }

  std::string start_err;
  if (!virtual_mic_.start(&start_err)) {
    ch->mic_enabled.store(false, std::memory_order_release);
    ch->mic_owner_gen.store(0, std::memory_order_release);
    if (active_mic_link_id_.load(std::memory_order_acquire) == ch->link_id) {
      active_mic_link_id_.store(0, std::memory_order_release);
      ++mic_owner_gen_;
      virtual_mic_.clear_owner_and_silence();
    }
    result.start_error = std::move(start_err);
    return result;
  }

  const std::uint64_t prev_id =
      active_mic_link_id_.load(std::memory_order_acquire);
  std::shared_ptr<LinkChannel> previous;
  {
    std::lock_guard lock(mutex_);
    result.auto_switch_default_input =
        auto_switch_default_input_for_virtual_mic_;
    if (prev_id != 0 && prev_id != ch->link_id) {
      if (auto pit = channels_.find(prev_id); pit != channels_.end()) {
        previous = pit->second;
      }
    }
  }

  if (previous != nullptr) {
    previous->mic_enabled.store(false, std::memory_order_release);
    previous->mic_muted.store(false, std::memory_order_release);
    previous->mic_owner_gen.store(0, std::memory_order_release);
    previous->mic_rms_level.store(0.0F, std::memory_order_release);
    if (previous->session != nullptr) {
      deskmate::protocol::MicControlMessage stop_prev{};
      stop_prev.command = deskmate::protocol::MicControlCommand::Stop;
      if (previous->session->send_mic_control(stop_prev)) {
        previous->mic_stop_pending.store(false, std::memory_order_release);
      } else if (is_session_alive_for_deferred_mic_stop(
                     previous->session.get())) {
        previous->mic_stop_pending.store(true, std::memory_order_release);
        result.preempted_stop_deferred = true;
      } else {
        previous->mic_stop_pending.store(false, std::memory_order_release);
      }
    } else {
      previous->mic_stop_pending.store(false, std::memory_order_release);
    }
    active_mic_link_id_.store(0, std::memory_order_release);
    virtual_mic_.clear_owner_and_silence();
    result.preempted = previous;
  }

  if (!ch->session->send_mic_control(control_msg)) {
    // Roll back cleanly so host ownership/UI state stays consistent with the
    // device (which did not receive Start/Ack).
    ch->mic_enabled.store(false, std::memory_order_release);
    ch->mic_muted.store(false, std::memory_order_release);
    ch->mic_owner_gen.store(0, std::memory_order_release);
    ch->mic_rms_level.store(0.0F, std::memory_order_release);
    active_mic_link_id_.store(0, std::memory_order_release);
    ++mic_owner_gen_;
    virtual_mic_.clear_owner_and_silence();
    virtual_mic_.stop();
    result.send_failed = true;
    result.start_error = "发送麦克风控制指令失败（会话未就绪）";
    return result;
  }

  const std::uint64_t new_gen = ++mic_owner_gen_;
  // Atomically switch writer owner/generation and purge any residual PCM from
  // the previous owner before advertising the new owner.
  virtual_mic_.set_owner_and_clear(ch->link_id, new_gen);
  active_mic_link_id_.store(ch->link_id, std::memory_order_release);
  result.generation = new_gen;
  ch->mic_stop_pending.store(false, std::memory_order_release);
  ch->mic_owner_gen.store(new_gen, std::memory_order_release);
  ch->mic_muted.store(false, std::memory_order_release);
  ch->mic_permission_denied.store(false, std::memory_order_release);
  ch->mic_rms_level.store(0.0F, std::memory_order_release);
  ch->mic_enabled.store(true, std::memory_order_release);
  result.active_device_name = virtual_mic_.active_device_name();
  result.acquired = true;
  return result;
}

void HostController::release_mic_ownership_for_link(
    const std::shared_ptr<LinkChannel>& ch) {
  if (ch == nullptr) {
    return;
  }
  std::lock_guard mic_lock(mic_owner_mutex_);
  const std::uint64_t ch_gen =
      ch->mic_owner_gen.load(std::memory_order_acquire);
  ch->mic_enabled.store(false, std::memory_order_release);
  ch->mic_muted.store(false, std::memory_order_release);
  ch->mic_owner_gen.store(0, std::memory_order_release);
  ch->mic_rms_level.store(0.0F, std::memory_order_release);
  ch->mic_stop_pending.store(false, std::memory_order_release);
  if (active_mic_link_id_.load(std::memory_order_acquire) == ch->link_id) {
    active_mic_link_id_.store(0, std::memory_order_release);
    ++mic_owner_gen_;
    virtual_mic_.clear_owner_and_silence();
    virtual_mic_.stop();
  } else if (ch_gen != 0) {
    (void)virtual_mic_.clear_owner_if_matches(ch->link_id, ch_gen);
  }
}

bool HostController::release_mic_ownership_and_send_stop(
    const std::shared_ptr<LinkChannel>& ch, bool* stop_deferred_out) {
  if (stop_deferred_out != nullptr) {
    *stop_deferred_out = false;
  }
  if (ch == nullptr) {
    return false;
  }
  std::lock_guard mic_lock(mic_owner_mutex_);
  const std::uint64_t ch_gen =
      ch->mic_owner_gen.load(std::memory_order_acquire);
  // Always immediately stop local consumption and release local ownership.
  ch->mic_enabled.store(false, std::memory_order_release);
  ch->mic_muted.store(false, std::memory_order_release);
  ch->mic_owner_gen.store(0, std::memory_order_release);
  ch->mic_rms_level.store(0.0F, std::memory_order_release);
  if (active_mic_link_id_.load(std::memory_order_acquire) == ch->link_id) {
    active_mic_link_id_.store(0, std::memory_order_release);
    ++mic_owner_gen_;
    virtual_mic_.clear_owner_and_silence();
    virtual_mic_.stop();
  } else if (ch_gen != 0) {
    (void)virtual_mic_.clear_owner_if_matches(ch->link_id, ch_gen);
  }

  if (ch->session == nullptr) {
    ch->mic_stop_pending.store(false, std::memory_order_release);
    return false;
  }
  deskmate::protocol::MicControlMessage stop_msg{};
  stop_msg.command = deskmate::protocol::MicControlCommand::Stop;
  if (ch->session->send_mic_control(stop_msg)) {
    ch->mic_stop_pending.store(false, std::memory_order_release);
    return true;
  }
  if (is_session_alive_for_deferred_mic_stop(ch->session.get())) {
    ch->mic_stop_pending.store(true, std::memory_order_release);
    if (stop_deferred_out != nullptr) {
      *stop_deferred_out = true;
    }
    return false;
  }
  ch->mic_stop_pending.store(false, std::memory_order_release);
  return false;
}

bool HostController::flush_pending_mic_stop_for_channel(
    const std::shared_ptr<LinkChannel>& ch) {
  if (ch == nullptr || !ch->mic_stop_pending.load(std::memory_order_acquire)) {
    return false;
  }
  std::lock_guard mic_lock(mic_owner_mutex_);
  if (!ch->mic_stop_pending.load(std::memory_order_acquire)) {
    return false;
  }
  if (ch->mic_enabled.load(std::memory_order_acquire)) {
    ch->mic_stop_pending.store(false, std::memory_order_release);
    return false;
  }
  if (ch->session == nullptr) {
    ch->mic_stop_pending.store(false, std::memory_order_release);
    return false;
  }
  if (ch->session->state() != deskmate::protocol::SessionState::Streaming) {
    if (!is_session_alive_for_deferred_mic_stop(ch->session.get())) {
      ch->mic_stop_pending.store(false, std::memory_order_release);
    }
    return false;
  }
  deskmate::protocol::MicControlMessage stop_msg{};
  stop_msg.command = deskmate::protocol::MicControlCommand::Stop;
  if (ch->session->send_mic_control(stop_msg)) {
    ch->mic_stop_pending.store(false, std::memory_order_release);
    return true;
  }
  if (!is_session_alive_for_deferred_mic_stop(ch->session.get())) {
    ch->mic_stop_pending.store(false, std::memory_order_release);
  }
  return false;
}

void HostController::clear_all_mic_ownership(bool reset_channels) {
  std::lock_guard mic_lock(mic_owner_mutex_);
  active_mic_link_id_.store(0, std::memory_order_release);
  ++mic_owner_gen_;
  virtual_mic_.clear_owner_and_silence();
  virtual_mic_.stop();
  if (reset_channels) {
    std::lock_guard lock(mutex_);
    for (auto& [id, ch] : channels_) {
      (void)id;
      ch->mic_enabled.store(false, std::memory_order_release);
      ch->mic_muted.store(false, std::memory_order_release);
      ch->mic_owner_gen.store(0, std::memory_order_release);
      ch->mic_stop_pending.store(false, std::memory_order_release);
      ch->mic_rms_level.store(0.0F, std::memory_order_release);
    }
  }
}

bool HostController::is_mic_owner_current(std::uint64_t link_id,
                                          std::uint64_t generation) const {
  std::lock_guard mic_lock(mic_owner_mutex_);
  return active_mic_link_id_.load(std::memory_order_acquire) == link_id &&
         mic_owner_gen_ == generation;
}

void HostController::set_auto_switch_default_input_for_virtual_mic(
    bool enabled) {
  {
    std::lock_guard lock(mutex_);
    auto_switch_default_input_for_virtual_mic_ = enabled;
    store_.prefs().auto_switch_default_input_for_virtual_mic = enabled;
    store_.save();
  }
  bool mic_active = false;
  {
    std::lock_guard mic_lock(mic_owner_mutex_);
    mic_active = (active_mic_link_id_.load(std::memory_order_acquire) != 0) &&
                 virtual_mic_.running();
  }
  std::string switch_log;
  virtual_mic_.sync_default_input(mic_active, enabled, &switch_log);
  if (!switch_log.empty()) {
    append_log("[mic] " + switch_log);
  }
}

void HostController::refresh_virtual_mic_driver() {
  const auto status = VirtualMicOutput::probe_vbcable();
  {
    std::lock_guard lock(mutex_);
    vbcable_installed_ = status.installed;
    vbcable_device_name_ = status.device_name;
    vbcable_status_detail_ = status.detail;
  }
  if (status.installed) {
    append_log("[mic] 检测到虚拟麦克风驱动: " + status.device_name);
  } else {
    append_log("[mic] 未检测到 VB-Cable (CABLE Input)");
  }
}

void HostController::toggle_link_mic(std::uint64_t link_id) {
  std::shared_ptr<LinkChannel> target;
  bool currently_enabled = false;
  bool has_driver = false;
  {
    std::lock_guard lock(mutex_);
    auto it = channels_.find(link_id);
    if (it == channels_.end()) {
      return;
    }
    target = it->second;
    currently_enabled = target->mic_enabled.load(std::memory_order_acquire);
    has_driver = vbcable_installed_;
  }
  if (target == nullptr || target->session == nullptr) {
    return;
  }

  if (currently_enabled) {
    bool stop_deferred = false;
    const bool stop_sent =
        release_mic_ownership_and_send_stop(target, &stop_deferred);
    {
      std::lock_guard wlock(target->wake_mutex);
      target->wakeup = true;
    }
    wake_channel(target);
    if (stop_sent) {
      append_log("[link " + std::to_string(link_id) + "] 已关闭设备麦克风");
    } else if (stop_deferred) {
      append_log("[link " + std::to_string(link_id) +
                 "] 已停止本地麦克风采集；会话暂未就绪，将在恢复传输后补发停止指令");
    } else {
      append_log("[link " + std::to_string(link_id) +
                 "] 已停止本地麦克风采集（停止指令未能送达，会话已结束或不可用）");
    }
    return;
  }

  if (!has_driver) {
    refresh_virtual_mic_driver();
    {
      std::lock_guard lock(mutex_);
      has_driver = vbcable_installed_;
    }
  }
  if (!has_driver) {
    show_clipboard_toast(
        "未检测到 VB-Cable 驱动，请前往「设置 → 环境与驱动」安装后重试", true);
    append_log("[mic] 开启失败：未检测到 VB-Cable (CABLE Input)");
    return;
  }

  deskmate::protocol::MicControlMessage start_msg{};
  start_msg.command = deskmate::protocol::MicControlCommand::Start;
  start_msg.sample_rate_hz = deskmate::protocol::kDefaultMicSampleRateHz;
  start_msg.channels = deskmate::protocol::kDefaultMicChannels;
  start_msg.flags = deskmate::protocol::kMicControlFlagAecNsEnabled;
  const MicAcquireResult acq =
      acquire_mic_ownership_for_link(target, start_msg, false);
  if (acq.preempted != nullptr) {
    {
      std::lock_guard wlock(acq.preempted->wake_mutex);
      acq.preempted->wakeup = true;
    }
    wake_channel(acq.preempted);
    if (acq.preempted_stop_deferred) {
      append_log("[link " + std::to_string(acq.preempted->link_id) +
                 "] 已被抢占并停止本地采集；会话暂未就绪，将在恢复传输后补发停止指令");
    }
  }
  if (!acq.acquired) {
    show_clipboard_toast(
        acq.start_error.empty() ? (acq.send_failed
                                       ? "发送麦克风开启指令失败（会话未就绪）"
                                       : "启动 VB-Cable 虚拟麦克风失败")
                                : acq.start_error,
        true);
    append_log(std::string("[mic] ") +
               (acq.send_failed ? "开启指令发送失败: " : "启动 VB-Cable 失败: ") +
               acq.start_error);
    return;
  }
  if (is_mic_owner_current(link_id, acq.generation)) {
    std::string switch_log;
    virtual_mic_.sync_default_input(true, acq.auto_switch_default_input,
                                    &switch_log);
    if (!switch_log.empty()) {
      append_log("[mic] " + switch_log);
    }
  }
  {
    std::lock_guard wlock(target->wake_mutex);
    target->wakeup = true;
  }
  wake_channel(target);
  append_log("[link " + std::to_string(link_id) +
             "] 已开启设备麦克风 -> " + acq.active_device_name);
}

void HostController::set_touch_input_mode(TouchInputMode mode) {
  std::lock_guard lock(mutex_);
  touch_mode_ = mode;
  touch_mode_atomic_.store(mode, std::memory_order_release);
  store_.prefs().touch_input_mode = mode;
  store_.save();
  for (auto& [id, ch] : channels_) {
    (void)id;
    if (ch->injector != nullptr) {
      std::lock_guard ilock(ch->injector_mutex);
      ch->injector->set_mode(mode);
    }
  }
}

void HostController::set_multi_finger_gesture_mode(
    MultiFingerGestureMode mode) {
  std::lock_guard lock(mutex_);
  multi_finger_gesture_mode_ = mode;
  store_.prefs().multi_finger_gesture_mode = mode;
  store_.save();
  for (auto& [id, ch] : channels_) {
    (void)id;
    if (ch->injector != nullptr) {
      std::lock_guard ilock(ch->injector_mutex);
      ch->injector->set_multi_finger_gesture_mode(mode);
    }
  }
}

void HostController::set_game_touch_multi_finger_gestures(bool enabled) {
  std::lock_guard lock(mutex_);
  game_touch_multi_finger_gestures_ = enabled;
  store_.prefs().game_touch_multi_finger_gestures = enabled;
  store_.save();
  for (auto& [id, ch] : channels_) {
    (void)id;
    if (ch->injector != nullptr) {
      std::lock_guard ilock(ch->injector_mutex);
      ch->injector->set_game_touch_multi_finger_gestures(enabled);
    }
  }
}

void HostController::set_auto_virtual_display(bool enabled) {
  {
    std::lock_guard lock(mutex_);
    auto_virtual_display_ = enabled;
    store_.prefs().auto_virtual_display = enabled;
    store_.save();
    for (auto& [id, ch] : channels_) {
      (void)id;
      ch->session->set_accept_device_resolution(enabled &&
                                                !options_.size_explicit);
    }
  }
  if (enabled) {
    vdd_.grant_manual_retry_once();
  }
  restart_all_captures();
}

void HostController::set_window_snapback_enabled(bool enabled) {
  {
    std::lock_guard lock(mutex_);
    window_snapback_enabled_ = enabled;
    store_.prefs().window_snapback_enabled = enabled;
    store_.save();
  }
  window_snapback_.set_enabled(enabled);
}

void HostController::set_idle_fps_policy(bool enabled, int idle_fps) {
  const int normalized = normalize_idle_fps_value(enabled, idle_fps);
  std::lock_guard lock(mutex_);
  idle_fps_policy_enabled_.store(enabled, std::memory_order_release);
  idle_fps_.store(normalized, std::memory_order_release);
  store_.prefs().idle_fps_policy_enabled = enabled;
  store_.prefs().idle_fps = normalized;
  store_.save();
  if (dry_run_capture_ != nullptr) {
    dry_run_capture_->set_idle_fps_policy(enabled, normalized);
  }
  for (auto& [id, ch] : channels_) {
    (void)id;
    if (ch->capture != nullptr) {
      ch->capture->set_idle_fps_policy(enabled, normalized);
    }
  }
}

void HostController::choose_monitor(std::uintptr_t handle) {
  {
    std::lock_guard lock(mutex_);
    selected_monitor_ = handle;
    manual_monitor_selection_ = {};
    for (const auto& m : monitors_) {
      if (m.handle == handle) {
        manual_monitor_selection_ = m;
        for (const auto& [id, ch] : channels_) {
          (void)id;
          ch->dpi_scale_applied = false;
        }
        store_.prefs().preferred_monitor_name = m.name;
        store_.save();
        break;
      }
    }
  }
  restart_all_captures();
}

void HostController::set_default_position(DisplayPosition pos) {
  {
    std::lock_guard lock(mutex_);
    default_position_ = pos;
    store_.prefs().default_position = pos;
    store_.save();
    if (selected_link_id_ != 0) {
      auto it = channels_.find(selected_link_id_);
      if (it != channels_.end()) {
        it->second->position = pos;
        it->second->saved_placement.reset();
        if (!it->second->device_id.empty()) {
          store_.set_preferred_position(it->second->device_id, pos,
                                        it->second->identity.serial);
          store_.set_preferred_placement(it->second->device_id, std::nullopt,
                                         it->second->identity.serial);
        }
      }
    }
  }
  rearrange_monitors();
}

void HostController::set_default_virtual_scale_percent(int scale_percent) {
  const int norm = normalize_dpi_scale_percent(scale_percent);
  std::vector<std::pair<std::uint64_t, std::uintptr_t>> active_targets;
  {
    std::lock_guard lock(mutex_);
    default_virtual_scale_percent_ = norm;
    store_.prefs().default_virtual_scale_percent = norm;
    store_.save();
    for (auto& [id, ch] : channels_) {
      ch->scale_percent = 0;
      ch->scale_preset = DisplayScalePreset::Standard;
      ch->dpi_scale_applied = false;
      if (!ch->device_id.empty()) {
        store_.set_scale_percent(ch->device_id, 0);
        store_.set_scale_preset(ch->device_id, DisplayScalePreset::Standard);
      }
      if (ch->monitor_handle != 0 && ch->session != nullptr &&
          ch->session->work_mode() ==
              deskmate::protocol::WorkMode::ExtendedDisplay) {
        active_targets.emplace_back(id, ch->monitor_handle);
      }
    }
  }
  for (const auto& [lid, handle] : active_targets) {
    std::string log_out;
    if (vdd_.apply_dpi_scale_percent(handle, norm, log_out)) {
      std::lock_guard lock(mutex_);
      if (auto it = channels_.find(lid); it != channels_.end()) {
        it->second->dpi_scale_applied = true;
        if (it->second->injector != nullptr) {
          std::lock_guard ilock(it->second->injector_mutex);
          it->second->injector->notify_display_topology_changed();
        }
      }
    }
    if (!log_out.empty()) {
      append_log("[link " + std::to_string(lid) + "] 屏幕缩放: " + log_out);
    }
  }
}

void HostController::select_link(std::uint64_t link_id) {
  std::lock_guard lock(mutex_);
  if (channels_.count(link_id) != 0) {
    selected_link_id_ = link_id;
  }
}

void HostController::set_link_position(std::uint64_t link_id,
                                       DisplayPosition pos) {
  {
    std::lock_guard lock(mutex_);
    auto it = channels_.find(link_id);
    if (it != channels_.end()) {
      it->second->position = pos;
      it->second->saved_placement.reset();
      selected_link_id_ = link_id;
      if (!it->second->device_id.empty()) {
        store_.set_preferred_position(it->second->device_id, pos,
                                      it->second->identity.serial);
        store_.set_preferred_placement(it->second->device_id, std::nullopt,
                                       it->second->identity.serial);
      }
    } else {
      default_position_ = pos;
      store_.prefs().default_position = pos;
      store_.save();
    }
  }
  rearrange_monitors();
}

void HostController::set_link_work_mode(std::uint64_t link_id,
                                        deskmate::protocol::WorkMode mode) {
  std::shared_ptr<LinkChannel> ch;
  std::string device_scope;
  {
    std::lock_guard lock(mutex_);
    auto it = channels_.find(link_id);
    if (it == channels_.end()) {
      return;
    }
    ch = it->second;
    if (!ch->device_id.empty()) {
      device_scope = ch->device_id;
    } else if (!ch->identity.serial.empty()) {
      device_scope = ch->identity.serial;
    } else if (!ch->arbiter_key.empty()) {
      device_scope = ch->arbiter_key;
    } else {
      device_scope = ch->key;
    }
    refresh_monitors_locked();
    if (ch->session != nullptr) {
      ch->session->set_mirror_available(has_physical_monitor_locked());
    }
  }
  if (ch == nullptr || ch->session == nullptr) {
    return;
  }
  const auto status = ch->session->set_work_mode(mode);
  if (status == deskmate::protocol::SessionCommandStatus::Ok) {
    if (mode == deskmate::protocol::WorkMode::ExtendedDisplay) {
      vdd_.grant_manual_retry_once(device_scope);
      std::lock_guard lock(mutex_);
      ch->retry_after = {};
      ch->retry_after_ns.store(0, std::memory_order_release);
    }
    if (ch->injector != nullptr) {
      std::lock_guard ilock(ch->injector_mutex);
      ch->injector->set_drawing_tablet_mode(
          mode == deskmate::protocol::WorkMode::DrawingTablet);
      ch->injector->reset();
    }
    ch->capture_dirty.store(true, std::memory_order_release);
    {
      std::lock_guard wlock(ch->wake_mutex);
      ch->wakeup = true;
    }
    wake_channel(ch);
    append_log("[link " + std::to_string(link_id) + "] 切换工作模式 -> " +
               std::string(deskmate::protocol::work_mode_name(mode)));
  } else {
    append_log("[link " + std::to_string(link_id) + "] 切换工作模式失败 (" +
               std::string(deskmate::protocol::work_mode_name(mode)) + ")");
  }
}

void HostController::set_link_scale_preset(std::uint64_t link_id,
                                           DisplayScalePreset preset) {
  std::uintptr_t handle = 0;
  bool is_extended = false;
  {
    std::lock_guard lock(mutex_);
    auto it = channels_.find(link_id);
    if (it == channels_.end()) {
      return;
    }
    auto& ch = it->second;
    ch->scale_preset = preset;
    ch->scale_percent = 0;
    ch->dpi_scale_applied = false;
    if (!ch->device_id.empty()) {
      store_.set_scale_preset(ch->device_id, preset);
      store_.set_scale_percent(ch->device_id, 0);
    }
    handle = ch->monitor_handle;
    is_extended = ch->session != nullptr &&
                  ch->session->work_mode() ==
                      deskmate::protocol::WorkMode::ExtendedDisplay;
  }
  if (is_extended && handle != 0) {
    std::string log_out;
    if (vdd_.apply_dpi_scale_preset(handle, preset, log_out)) {
      std::lock_guard lock(mutex_);
      if (auto it = channels_.find(link_id); it != channels_.end()) {
        it->second->dpi_scale_applied = true;
      }
    }
    if (!log_out.empty()) {
      append_log("[link " + std::to_string(link_id) + "] 快捷缩放: " + log_out);
    }
  }
}

void HostController::set_link_scale_percent(std::uint64_t link_id,
                                            int scale_percent) {
  const int norm = normalize_dpi_scale_percent(scale_percent);
  std::uintptr_t handle = 0;
  bool is_extended = false;
  {
    std::lock_guard lock(mutex_);
    auto it = channels_.find(link_id);
    if (it == channels_.end()) {
      return;
    }
    auto& ch = it->second;
    ch->scale_percent = norm;
    ch->scale_preset = DisplayScalePreset::Standard;
    ch->dpi_scale_applied = false;
    if (!ch->device_id.empty()) {
      store_.set_scale_percent(ch->device_id, norm);
      store_.set_scale_preset(ch->device_id, DisplayScalePreset::Standard);
    }
    handle = ch->monitor_handle;
    is_extended = ch->session != nullptr &&
                  ch->session->work_mode() ==
                      deskmate::protocol::WorkMode::ExtendedDisplay;
  }
  if (is_extended && handle != 0) {
    std::string log_out;
    if (vdd_.apply_dpi_scale_percent(handle, norm, log_out)) {
      std::lock_guard lock(mutex_);
      if (auto it = channels_.find(link_id); it != channels_.end()) {
        it->second->dpi_scale_applied = true;
        if (it->second->injector != nullptr) {
          std::lock_guard ilock(it->second->injector_mutex);
          it->second->injector->notify_display_topology_changed();
        }
      }
    }
    if (!log_out.empty()) {
      append_log("[link " + std::to_string(link_id) + "] 屏幕缩放: " + log_out);
    }
  }
}

void HostController::set_link_mirror_source(
    std::uint64_t link_id, const std::string& monitor_device_name) {
  std::shared_ptr<LinkChannel> ch;
  bool in_mirror = false;
  bool in_tablet = false;
  std::uint32_t target_w = 0;
  std::uint32_t target_h = 0;
  {
    std::lock_guard lock(mutex_);
    auto it = channels_.find(link_id);
    if (it == channels_.end()) {
      return;
    }
    ch = it->second;
    ch->mirror_source_device_name = monitor_device_name;
    clear_mirror_source_identity_cache(
        ch->monitor_handle, ch->monitor_adapter_low, ch->monitor_adapter_high,
        ch->monitor_target_id);
    ch->monitor_display_id = 0;
    if (!ch->device_id.empty()) {
      store_.set_mirror_source(ch->device_id, monitor_device_name);
    }
    if (ch->session != nullptr) {
      const auto wm = ch->session->work_mode();
      in_mirror = (wm == deskmate::protocol::WorkMode::MirrorDisplay);
      in_tablet = (wm == deskmate::protocol::WorkMode::DrawingTablet);
    }
    if (in_tablet) {
      refresh_monitors_locked();
      ch->session->set_mirror_available(has_physical_monitor_locked());
      if (const auto* phys = pick_physical_mirror_monitor_locked(ch);
          phys != nullptr) {
        ch->monitor_handle = phys->handle;
        ch->monitor_device_name = phys->name;
        ch->monitor_display_id = phys->display_id;
        ch->monitor_adapter_low = phys->adapter_low;
        ch->monitor_adapter_high = phys->adapter_high;
        ch->monitor_target_id = phys->target_id;
        target_w = static_cast<std::uint32_t>(std::max(0, phys->width));
        target_h = static_cast<std::uint32_t>(std::max(0, phys->height));
        if (ch->injector != nullptr) {
          std::lock_guard ilock(ch->injector_mutex);
          ch->injector->set_target(InjectorTarget{phys->left, phys->top,
                                                  phys->width, phys->height});
        }
        ch->capture_error.clear();
      } else {
        ch->monitor_device_name.clear();
        ch->capture_error =
            "当前宿主机没有可用的物理显示器，无法进入数位板模式。";
      }
    }
  }
  if (ch != nullptr && in_tablet) {
    if (target_w > 0 && target_h > 0 && ch->session != nullptr) {
      ch->session->send_tablet_target_info(target_w, target_h);
    }
    {
      std::lock_guard wlock(ch->wake_mutex);
      ch->wakeup = true;
    }
    wake_channel(ch);
  } else if (ch != nullptr && in_mirror) {
    ch->capture_dirty.store(true, std::memory_order_release);
    {
      std::lock_guard wlock(ch->wake_mutex);
      ch->wakeup = true;
    }
    wake_channel(ch);
  }
}

void HostController::apply_display_layout(
    const std::vector<MonitorPlacement>& placements) {
  if (placements.empty()) {
    return;
  }
  {
    std::lock_guard lock(mutex_);
    suppress_layout_capture_until_ =
        std::chrono::steady_clock::now() + std::chrono::milliseconds(1500);
  }
  MonitorLayoutApplyResult apply_result;
  if (!apply_monitor_layout(placements, &apply_result)) {
    append_log("[topology] 应用多屏拓扑布局失败: " +
               (apply_result.summary.empty() ? std::string("unknown error")
                                             : apply_result.summary));
    return;
  }
  if (!apply_result.summary.empty()) {
    append_log("[topology] 多屏拓扑布局复核告警: " + apply_result.summary);
  }

  std::lock_guard lock(mutex_);
  refresh_monitors_locked();

  std::vector<TopologyDisplayItem> all_items;
  all_items.reserve(monitors_.size());
  for (const auto& m : monitors_) {
    all_items.push_back(make_topology_item_locked(m, true));
  }

  const MonitorInfo* primary = nullptr;
  for (const auto& m : monitors_) {
    if (m.primary) {
      primary = &m;
      break;
    }
  }
  if (primary == nullptr && !monitors_.empty()) {
    primary = &monitors_.front();
  }

  if (primary != nullptr) {
    TopologyDisplayItem p_item;
    p_item.x = static_cast<double>(primary->left);
    p_item.y = static_cast<double>(primary->top);
    p_item.width = static_cast<double>(primary->width);
    p_item.height = static_cast<double>(primary->height);

    for (auto& [id, ch] : channels_) {
      (void)id;
      if (!ch->display_binding_ready ||
          ch->capture_work_mode != ch->session->work_mode() ||
          ch->capture_work_mode == deskmate::protocol::WorkMode::MirrorDisplay ||
          ch->capture_work_mode == deskmate::protocol::WorkMode::DrawingTablet) {
        continue;
      }
      const MonitorInfo* matched = resolve_bound_extended_monitor_locked(*ch);
      if (matched != nullptr) {
        ch->monitor_handle = matched->handle;
        ch->monitor_device_name = matched->name;
        ch->monitor_display_id = matched->display_id;
        ch->monitor_adapter_low = matched->adapter_low;
        ch->monitor_adapter_high = matched->adapter_high;
        ch->monitor_target_id = matched->target_id;
        ch->last_applied_origin = {matched->left, matched->top};
        if (ch->injector != nullptr) {
          std::lock_guard ilock(ch->injector_mutex);
          ch->injector->set_target(InjectorTarget{
              matched->left, matched->top, matched->width, matched->height});
        }
        TopologyDisplayItem t_item;
        t_item.x = static_cast<double>(matched->left);
        t_item.y = static_cast<double>(matched->top);
        t_item.width = static_cast<double>(matched->width);
        t_item.height = static_cast<double>(matched->height);
        const int code = infer_cardinal_position_code(p_item, t_item);
        const auto pos = static_cast<DisplayPosition>(std::clamp(code, 0, 3));
        ch->position = pos;
        const auto captured =
            capture_display_placement(all_items, matched->display_id);
        ch->saved_placement = captured;
        if (!ch->device_id.empty()) {
          store_.set_preferred_position(ch->device_id, pos,
                                        ch->identity.serial);
          if (captured.has_value()) {
            store_.set_preferred_placement(ch->device_id, captured,
                                           ch->identity.serial);
          }
        }
      }
    }
  }
  append_log("[topology] 已更新系统多屏拓扑排列 (" +
             std::to_string(placements.size()) + " 块屏幕, staged=" +
             std::to_string(apply_result.staged_count) + ", unchanged=" +
             std::to_string(apply_result.unchanged_count) + ")");
}

TopologyDisplayItem HostController::make_topology_item_locked(
    const MonitorInfo& m, bool include_deskmate_flag) {
  TopologyDisplayItem item;
  item.id = m.display_id;
  item.handle = m.handle;
  item.device_name = m.name;
  item.anchor_key = make_monitor_anchor_key(
      m.primary, m.adapter_low, m.adapter_high, m.target_id, m.name);
  item.x = static_cast<double>(m.left);
  item.y = static_cast<double>(m.top);
  item.width = static_cast<double>(m.width);
  item.height = static_cast<double>(m.height);
  item.is_primary = m.primary;
  item.is_virtual = m.is_virtual;
  if (include_deskmate_flag) {
    for (const auto& [id, ch] : channels_) {
      (void)id;
      if (ch->monitor_handle == m.handle ||
          (!ch->monitor_device_name.empty() &&
           ch->monitor_device_name == m.name)) {
        item.is_deskmate_virtual = true;
        break;
      }
    }
  }
  return item;
}

void HostController::refresh_displays() {
  invalidate_vdd_status();
  auto monitors = enumerate_monitors();
  struct TabletTargetUpdate {
    std::shared_ptr<LinkChannel> ch;
    std::uint32_t width;
    std::uint32_t height;
  };
  std::vector<TabletTargetUpdate> tablet_updates;
  bool need_ccd_reapply = false;
  {
    std::lock_guard lock(mutex_);
    monitors_ = std::move(monitors);
    const auto now = std::chrono::steady_clock::now();
    const bool sleeping = system_sleeping_.load(std::memory_order_acquire);
    const bool allow_external_capture =
        !sleeping && now >= suppress_layout_capture_until_;
    const bool in_verify_window =
        !sleeping && now < layout_verify_until_ && !layout_reapply_attempted_;
    const bool has_phys = has_physical_monitor_locked();

    std::vector<TopologyDisplayItem> all_items;
    auto ensure_all_items = [&]() {
      if (!all_items.empty()) {
        return;
      }
      all_items.reserve(monitors_.size());
      for (const auto& m : monitors_) {
        all_items.push_back(make_topology_item_locked(m, true));
      }
    };

    for (auto& [id, ch] : channels_) {
      (void)id;
      if (ch->session == nullptr) {
        continue;
      }
      ch->session->set_mirror_available(has_phys);
      const auto wm = ch->session->work_mode();
      if (!ch->display_binding_ready || wm != ch->capture_work_mode) {
        continue;
      }
      const bool mirror_or_tablet =
          wm == deskmate::protocol::WorkMode::DrawingTablet ||
          wm == deskmate::protocol::WorkMode::MirrorDisplay;
      const MonitorInfo* matched =
          mirror_or_tablet ? pick_physical_mirror_monitor_locked(ch)
                           : resolve_bound_extended_monitor_locked(*ch);
      if (matched == nullptr) {
        if (!mirror_or_tablet && auto_virtual_display_) {
          ch->monitor_handle = 0;
        }
        if (ch->injector != nullptr) {
          std::lock_guard ilock(ch->injector_mutex);
          ch->input_target_mode.reset();
          ch->injector->reset();
          ch->injector->notify_display_topology_changed();
        }
        continue;
      }
      const InjectorTarget next_target{matched->left, matched->top,
                                       matched->width, matched->height};
      bool bounds_changed = true;
      bool size_changed = true;
      if (ch->injector != nullptr) {
        std::lock_guard ilock(ch->injector_mutex);
        const InjectorTarget cur = ch->injector->target();
        bounds_changed =
            (cur.left != next_target.left || cur.top != next_target.top ||
             cur.width != next_target.width || cur.height != next_target.height);
        size_changed = (cur.width != next_target.width ||
                        cur.height != next_target.height);
        if (bounds_changed) {
          ch->injector->set_target(next_target);
        }
        ch->injector->notify_display_topology_changed();
        ch->input_target_mode = wm;
      }
      if (ch->monitor_handle != matched->handle ||
          ch->monitor_device_name != matched->name || bounds_changed) {
        ch->monitor_handle = matched->handle;
        ch->monitor_device_name = matched->name;
        ch->monitor_display_id = matched->display_id;
        ch->monitor_adapter_low = matched->adapter_low;
        ch->monitor_adapter_high = matched->adapter_high;
        ch->monitor_target_id = matched->target_id;
      }
      if (!mirror_or_tablet && !matched->primary &&
          ch->last_applied_origin.has_value()) {
        const int dx = std::abs(matched->left - ch->last_applied_origin->first);
        const int dy = std::abs(matched->top - ch->last_applied_origin->second);
        if (in_verify_window && (dx > 4 || dy > 4)) {
          need_ccd_reapply = true;
          layout_reapply_attempted_ = true;
        } else if (allow_external_capture && (dx > 2 || dy > 2)) {
          ensure_all_items();
          if (const auto captured =
                  capture_display_placement(all_items, matched->display_id);
              captured.has_value()) {
            const auto pos = static_cast<DisplayPosition>(
                std::clamp(captured->cardinal_fallback, 0, 3));
            ch->position = pos;
            ch->saved_placement = captured;
            ch->last_applied_origin = {matched->left, matched->top};
            if (!ch->device_id.empty()) {
              store_.set_preferred_position(ch->device_id, pos,
                                            ch->identity.serial);
              store_.set_preferred_placement(ch->device_id, captured,
                                             ch->identity.serial);
            }
          }
        }
      }
      if (wm == deskmate::protocol::WorkMode::DrawingTablet && size_changed) {
        const std::uint32_t next_w =
            static_cast<std::uint32_t>(std::max(0, matched->width));
        const std::uint32_t next_h =
            static_cast<std::uint32_t>(std::max(0, matched->height));
        if (next_w > 0 && next_h > 0) {
          tablet_updates.push_back(TabletTargetUpdate{ch, next_w, next_h});
        }
      }
    }
  }
  if (need_ccd_reapply) {
    append_log("[topology] 检测到系统显示配置偏移，重新校准虚拟屏排列");
    rearrange_monitors();
  }
  for (const auto& update : tablet_updates) {
    update.ch->session->send_tablet_target_info(update.width, update.height);
    {
      std::lock_guard wlock(update.ch->wake_mutex);
      update.ch->wakeup = true;
    }
    wake_channel(update.ch);
  }
}

void HostController::disconnect_link(std::uint64_t link_id) {
  std::lock_guard lock(mutex_);
  auto it = channels_.find(link_id);
  if (it != channels_.end()) {
    const auto& ch = it->second;
    if (!ch->device_id.empty()) {
      manually_disconnected_ids_.insert(ch->device_id);
      manually_disconnected_names_[ch->device_id] =
          ch->device_name.empty() ? store_.display_name_for(ch->device_id)
                                  : ch->device_name;
      passively_disconnected_reasons_.erase(ch->device_id);
    }
    ch->disconnect_requested.store(true, std::memory_order_release);
    wake_channel(ch);
  }
}

void HostController::reconnect_device(const std::string& device_id) {
  vdd_.grant_manual_retry_once(device_id);
  bool running_now = false;
  std::vector<std::shared_ptr<LinkChannel>> to_wake;
  {
    std::lock_guard lock(mutex_);
    running_now = service_running_;
    if (device_id.empty()) {
      manually_disconnected_ids_.clear();
      manually_disconnected_names_.clear();
      passively_disconnected_reasons_.clear();
      discovery_error_.clear();
    } else {
      manually_disconnected_ids_.erase(device_id);
      manually_disconnected_names_.erase(device_id);
      passively_disconnected_reasons_.erase(device_id);
    }
    for (auto& [id, ch] : channels_) {
      (void)id;
      if (device_id.empty() || ch->device_id == device_id) {
        ch->retry_after = {};
        ch->retry_after_ns.store(0, std::memory_order_release);
      }
    }
    for (auto& ch : standby_channels_) {
      if (device_id.empty() || ch->device_id == device_id) {
        to_wake.push_back(ch);
      }
    }
    driver_missing_ = false;
    driver_hint_.clear();
  }
  if (!running_now) {
    start_service_internal();
    return;
  }
  for (auto& ch : to_wake) {
    ch->reconnect_requested.store(true, std::memory_order_release);
    wake_channel(ch);
  }
  if (auto disc = snapshot_discovery(); disc != nullptr) {
    disc->clear_cooldowns();
  }
  append_log(device_id.empty()
                 ? "[service] 手动触发重新连接所有设备"
                 : ("[service] 手动触发重新连接设备: " + device_id));
  notify_device_change();
}

void HostController::set_launch_at_login(bool enabled) {
  std::lock_guard lock(mutex_);
  startup_status_ = startup_manager_.set_launch_at_login(enabled);
}

void HostController::open_startup_settings() {
  startup_manager_.open_startup_settings();
}

void HostController::set_auto_start_service(bool enabled) {
  std::lock_guard lock(mutex_);
  auto_start_service_ = enabled;
  store_.prefs().auto_start_service = enabled;
  store_.save();
}

void HostController::set_auto_connect_on_plug(bool enabled) {
  {
    std::lock_guard lock(mutex_);
    auto_connect_on_plug_.store(enabled, std::memory_order_release);
    store_.prefs().auto_connect_on_plug = enabled;
    store_.save();
  }
  notify_device_change();
}

void HostController::bind_winusb_driver() {
  std::shared_ptr<RelaunchLifecycle> lifecycle;
  {
    std::lock_guard lock(mutex_);
    if (winusb_binding_) {
      return;
    }
    winusb_binding_ = true;
    winusb_bind_message_ = "正在请求管理员权限并绑定 WinUSB 驱动…";
    lifecycle = relaunch_lifecycle_;
  }
  append_log("[driver] 启动内置 wdi-bind 助手绑定 AOA WinUSB 驱动");
  if (lifecycle == nullptr) {
    return;
  }
  std::thread([lifecycle = std::move(lifecycle)]() {
    const WinUsbBindResult res = run_wdi_bind_helper();
    if (res.ok) {
      // Allow Windows PnP a brief settle window after WinUSB binding before
      // resuming discovery scans.
      std::this_thread::sleep_for(std::chrono::milliseconds(600));
    }
    std::lock_guard life_lock(lifecycle->mutex);
    if (!lifecycle->alive || lifecycle->owner == nullptr) {
      return;
    }
    HostController* owner = lifecycle->owner;
    {
      std::lock_guard lock(owner->mutex_);
      owner->winusb_binding_ = false;
      owner->winusb_bind_message_ = res.message;
      if (res.ok) {
        owner->driver_missing_ = false;
        owner->driver_hint_.clear();
      }
    }
    owner->append_log("[driver] " + res.message);
    if (res.ok) {
      if (auto disc = owner->snapshot_discovery(); disc != nullptr) {
        disc->clear_cooldowns();
      }
      owner->notify_device_change();
    }
  }).detach();
}

void HostController::install_usbdk_driver() {
  std::shared_ptr<RelaunchLifecycle> lifecycle;
  {
    std::lock_guard lock(mutex_);
    if (usbdk_installing_) {
      return;
    }
    usbdk_installing_ = true;
    usbdk_install_message_ = "正在请求管理员权限并安装 UsbDk 驱动…";
    lifecycle = relaunch_lifecycle_;
  }
  append_log("[driver] 启动随附 UsbDk MSI 安装程序");
  if (lifecycle == nullptr) {
    return;
  }
  std::thread([lifecycle = std::move(lifecycle)]() {
    const UsbDkInstallResult res = run_usbdk_installer();
    if (res.ok) {
      // Allow the UsbDk kernel service a brief settle window before hot-reloading
      // the libusb discovery context with LIBUSB_OPTION_USE_USBDK.
      std::this_thread::sleep_for(std::chrono::milliseconds(800));
    }
    std::lock_guard life_lock(lifecycle->mutex);
    if (!lifecycle->alive || lifecycle->owner == nullptr) {
      return;
    }
    HostController* owner = lifecycle->owner;
    {
      std::lock_guard lock(owner->mutex_);
      owner->usbdk_installing_ = false;
      owner->usbdk_install_message_ = res.message;
      if (res.ok) {
        owner->driver_missing_ = false;
        owner->candidate_driver_missing_ = false;
        owner->driver_hint_.clear();
      }
    }
    owner->append_log("[driver] " + res.message);
    if (res.ok) {
      owner->discovery_reload_requested_.store(true, std::memory_order_release);
      owner->notify_device_change();
    }
  }).detach();
}

void HostController::resolve_usb_conflicts() {
  std::vector<UsbConflictInfo> snapshot;
  std::shared_ptr<RelaunchLifecycle> lifecycle;
  {
    std::lock_guard lock(mutex_);
    if (usb_conflicts_resolving_) {
      return;
    }
    snapshot = usb_conflicts_;
    usb_conflicts_resolving_ = true;
    usb_conflicts_dismissed_ = false;
    usb_conflicts_message_ = "正在关闭冲突进程…";
    lifecycle = relaunch_lifecycle_;
  }
  if (snapshot.empty()) {
    snapshot = scan_usb_conflicts();
  }
  if (snapshot.empty()) {
    std::lock_guard lock(mutex_);
    usb_conflicts_resolving_ = false;
    usb_conflicts_.clear();
    usb_conflicts_manual_scan_ = false;
    usb_conflicts_message_ = "当前未检测到冲突进程。";
    return;
  }
  append_log("[usb] 一键关闭冲突进程: " + format_usb_conflict_names(snapshot));
  if (lifecycle == nullptr) {
    return;
  }
  std::thread([lifecycle = std::move(lifecycle),
               snapshot = std::move(snapshot)]() {
    const ConflictResolveResult res =
        deskmate::windows::resolve_usb_conflicts(snapshot);
    auto refreshed = scan_usb_conflicts();
    std::lock_guard life_lock(lifecycle->mutex);
    if (!lifecycle->alive || lifecycle->owner == nullptr) {
      return;
    }
    HostController* owner = lifecycle->owner;
    {
      std::lock_guard lock(owner->mutex_);
      owner->usb_conflicts_resolving_ = false;
      owner->usb_conflicts_ = std::move(refreshed);
      owner->usb_conflicts_manual_scan_ =
          owner->usb_conflicts_manual_scan_ && !owner->usb_conflicts_.empty();
      owner->usb_conflicts_message_ = res.message;
      owner->last_conflict_scan_at_ = std::chrono::steady_clock::now();
    }
    owner->append_log("[usb] " + res.message);
    if (res.ok) {
      if (auto disc = owner->snapshot_discovery(); disc != nullptr) {
        disc->clear_cooldowns();
      }
      owner->notify_device_change();
    }
  }).detach();
}

void HostController::scan_usb_conflicts_now() {
  auto detected = scan_usb_conflicts();
  std::lock_guard lock(mutex_);
  usb_conflicts_ = std::move(detected);
  usb_conflicts_dismissed_ = false;
  usb_conflicts_manual_scan_ = true;
  last_conflict_scan_at_ = std::chrono::steady_clock::now();
  if (usb_conflicts_.empty()) {
    usb_conflicts_message_ = "未检测到 adb / hdc / 手机助手等冲突进程。";
  } else {
    usb_conflicts_message_.clear();
  }
}

void HostController::dismiss_usb_conflicts() {
  std::lock_guard lock(mutex_);
  usb_conflicts_dismissed_ = true;
  usb_conflicts_manual_scan_ = false;
  usb_conflicts_message_.clear();
}

void HostController::start_update_scheduler() {
  const auto now_s = std::chrono::duration_cast<std::chrono::seconds>(
                         std::chrono::steady_clock::now().time_since_epoch())
                         .count();
  bool auto_check = true;
  {
    std::lock_guard lock(mutex_);
    auto_check = store_.prefs().auto_check_updates;
  }
  std::lock_guard sched_lock(update_sched_mutex_);
  if (update_sched_thread_.joinable()) {
    return;
  }
  update_sched_stop_ = false;
  update_sched_wakeup_ = false;
  update_sched_immediate_ = false;
  update_scheduler_.reset(now_s);
  update_scheduler_.set_auto_check_enabled(auto_check, now_s);
  update_sched_thread_ = std::thread([this] { update_scheduler_loop(); });
}

void HostController::stop_update_scheduler() {
  std::thread to_join;
  {
    std::lock_guard sched_lock(update_sched_mutex_);
    update_sched_stop_ = true;
    update_sched_wakeup_ = true;
    update_sched_immediate_ = false;
    to_join = std::move(update_sched_thread_);
  }
  update_sched_cv_.notify_all();
  if (to_join.joinable()) {
    to_join.join();
  }
}

void HostController::wake_update_scheduler(bool request_immediate_check) {
  {
    std::lock_guard sched_lock(update_sched_mutex_);
    if (request_immediate_check) {
      update_sched_immediate_ = true;
    }
    update_sched_wakeup_ = true;
  }
  update_sched_cv_.notify_all();
}

void HostController::notify_update_ui_changed() {
  std::function<void()> cb;
  {
    std::lock_guard cb_lock(update_ui_cb_mutex_);
    cb = update_ui_cb_;
  }
  if (cb) {
    cb();
  }
}

void HostController::update_scheduler_loop() {
  for (;;) {
    bool do_check = false;
    {
      std::unique_lock<std::mutex> sched_lock(update_sched_mutex_);
      if (update_sched_stop_) {
        return;
      }
      const auto now_s =
          std::chrono::duration_cast<std::chrono::seconds>(
              std::chrono::steady_clock::now().time_since_epoch())
              .count();
      if (update_sched_immediate_) {
        update_sched_immediate_ = false;
        update_sched_wakeup_ = false;
        if (update_scheduler_.auto_check_enabled()) {
          update_scheduler_.record_attempt(now_s);
          do_check = true;
        }
      } else if (update_scheduler_.is_due(now_s)) {
        update_sched_wakeup_ = false;
        update_scheduler_.record_attempt(now_s);
        do_check = true;
      } else {
        const std::int64_t wait_s = update_scheduler_.next_wait_seconds(now_s);
        if (wait_s < 0) {
          update_sched_cv_.wait(sched_lock, [this] {
            return update_sched_stop_ || update_sched_wakeup_;
          });
        } else {
          update_sched_cv_.wait_for(
              sched_lock, std::chrono::seconds(std::max<std::int64_t>(1, wait_s)),
              [this] { return update_sched_stop_ || update_sched_wakeup_; });
        }
        update_sched_wakeup_ = false;
        continue;
      }
    }
    if (do_check) {
      updater_.check_for_updates(false);
    }
  }
}

void HostController::check_for_updates(bool manual) {
  if (manual) {
    const auto now_s = std::chrono::duration_cast<std::chrono::seconds>(
                           std::chrono::steady_clock::now().time_since_epoch())
                           .count();
    {
      std::lock_guard sched_lock(update_sched_mutex_);
      update_scheduler_.record_attempt(now_s);
      update_sched_wakeup_ = true;
    }
    update_sched_cv_.notify_all();
  }
  updater_.check_for_updates(manual);
}

void HostController::skip_available_update() {
  const std::string skipped = updater_.skip_available_update();
  if (skipped.empty()) {
    return;
  }
  {
    std::lock_guard lock(mutex_);
    store_.prefs().skipped_update_version = skipped;
    store_.save();
  }
  notify_update_ui_changed();
}

void HostController::clear_skipped_update() {
  updater_.clear_skipped_update();
}

void HostController::mark_update_notified(const std::string& version) {
  if (version.empty()) {
    return;
  }
  {
    std::lock_guard lock(mutex_);
    if (store_.prefs().last_notified_update_version == version) {
      return;
    }
    store_.prefs().last_notified_update_version = version;
    store_.save();
  }
  updater_.set_last_notified_version(version);
}

void HostController::set_update_state_changed_callback(
    std::function<void()> callback) {
  std::lock_guard cb_lock(update_ui_cb_mutex_);
  update_ui_cb_ = std::move(callback);
}

void HostController::notify_system_resume() {
  bool should_check = false;
  {
    const auto now_s = std::chrono::duration_cast<std::chrono::seconds>(
                           std::chrono::steady_clock::now().time_since_epoch())
                           .count();
    std::lock_guard sched_lock(update_sched_mutex_);
    should_check = update_scheduler_.should_check_on_wake(now_s);
  }
  if (should_check) {
    wake_update_scheduler(true);
  }
}

void HostController::notify_window_shown() {
  bool should_check = false;
  {
    const auto now_s = std::chrono::duration_cast<std::chrono::seconds>(
                           std::chrono::steady_clock::now().time_since_epoch())
                           .count();
    std::lock_guard sched_lock(update_sched_mutex_);
    should_check = update_scheduler_.should_check_on_window_shown(now_s);
  }
  if (should_check) {
    wake_update_scheduler(true);
  }
}

void HostController::install_available_update() {
  std::shared_ptr<RelaunchLifecycle> lifecycle;
  {
    std::lock_guard lock(mutex_);
    lifecycle = relaunch_lifecycle_;
  }
  updater_.download_and_install([lifecycle = std::move(lifecycle)]() {
    if (lifecycle == nullptr) {
      return;
    }
    std::lock_guard life_lock(lifecycle->mutex);
    if (!lifecycle->alive || lifecycle->owner == nullptr) {
      return;
    }
    lifecycle->owner->append_log(
        "[update] 正在停止后台服务并释放虚拟显示器以完成更新替换...");
    lifecycle->owner->stop_service_internal();
  });
}

void HostController::set_auto_check_updates(bool enabled) {
  std::string mirror;
  {
    std::lock_guard lock(mutex_);
    store_.prefs().auto_check_updates = enabled;
    store_.save();
    mirror = store_.prefs().update_mirror_prefix;
  }
  updater_.set_preferences(enabled, mirror);
  {
    const auto now_s = std::chrono::duration_cast<std::chrono::seconds>(
                           std::chrono::steady_clock::now().time_since_epoch())
                           .count();
    std::lock_guard sched_lock(update_sched_mutex_);
    update_scheduler_.set_auto_check_enabled(enabled, now_s);
    update_sched_wakeup_ = true;
  }
  update_sched_cv_.notify_all();
}

void HostController::set_update_mirror_prefix(const std::string& prefix) {
  bool auto_check = true;
  std::string trimmed = prefix;
  while (!trimmed.empty() &&
         std::isspace(static_cast<unsigned char>(trimmed.front())) != 0) {
    trimmed.erase(trimmed.begin());
  }
  while (!trimmed.empty() &&
         std::isspace(static_cast<unsigned char>(trimmed.back())) != 0) {
    trimmed.pop_back();
  }
  {
    std::lock_guard lock(mutex_);
    store_.prefs().update_mirror_prefix = trimmed;
    store_.save();
    auto_check = store_.prefs().auto_check_updates;
  }
  updater_.set_preferences(auto_check, trimmed);
}

void HostController::cleanup_legacy_update_files() {
  const auto summary = updater_.cleanup_legacy_artifacts();
  if (!summary.message.empty()) {
    append_log("[update] " + summary.message);
  }
}

void HostController::set_link_quality_preset(
    std::uint64_t link_id, deskmate::protocol::StreamQualityPreset preset) {
  std::shared_ptr<LinkChannel> ch;
  {
    std::lock_guard lock(mutex_);
    auto it = channels_.find(link_id);
    if (it == channels_.end()) {
      return;
    }
    ch = it->second;
    ch->quality_override = preset;
    ch->capture_force_restart.store(true, std::memory_order_release);
    ch->capture_dirty.store(true, std::memory_order_release);
  }
  if (ch != nullptr) {
    request_capture_sync(ch, true);
    {
      std::lock_guard wlock(ch->wake_mutex);
      ch->wakeup = true;
    }
    wake_channel(ch);
  }
}

void HostController::apply_effective_performance_preset_locked(
    const std::shared_ptr<LinkChannel>& ch, bool trigger_sync) {
  if (ch == nullptr) {
    return;
  }
  const std::string effective =
      ch->performance_preset_override.value_or(global_performance_preset_);
  const auto spec = performance_preset_spec(effective);
  if (!spec.has_value()) {
    return;
  }
  const bool quality_changed = !ch->quality_override.has_value() ||
                               *ch->quality_override != spec->quality_preset;
  ch->quality_override = spec->quality_preset;
  if (ch->capture != nullptr && spec->updates_idle_policy) {
    ch->capture->set_idle_fps_policy(spec->idle_fps_enabled, spec->idle_fps);
  }
  if (trigger_sync && quality_changed) {
    ch->capture_dirty.store(true, std::memory_order_release);
  }
}

void HostController::rebalance_priority_bitrate_budgets() {
  struct TargetUpdate {
    std::shared_ptr<LinkChannel> ch;
    std::uint32_t kbps;
    double weight;
  };
  std::vector<TargetUpdate> updates;
  {
    std::lock_guard lock(mutex_);
    // Compute relative weights strictly across active video sessions.
    // Non-video sessions (KeyboardTrackpad, DrawingTablet, InputShare,
    // video-disabled, LAN-silenced) consume 0 video quota.
    std::vector<std::shared_ptr<LinkChannel>> video_channels;
    std::vector<PriorityBudgetEntry> budget_entries;
    for (const auto& [id, ch] : channels_) {
      (void)id;
      if (ch == nullptr || ch->session == nullptr || ch->capture == nullptr) {
        continue;
      }
      if (!video_enabled_.load(std::memory_order_acquire) ||
          !ch->video_enabled.load(std::memory_order_acquire) ||
          ch->session->is_lan_silenced()) {
        continue;
      }
      const auto mode = ch->session->work_mode();
      const bool is_video =
          (mode == deskmate::protocol::WorkMode::ExtendedDisplay ||
           mode == deskmate::protocol::WorkMode::MirrorDisplay);
      if (!is_video) {
        continue;
      }
      const double w = priority_tier_weight(ch->priority_tier);
      const auto prof = ch->session->negotiated_profile();
      const int width = prof.has_value() ? prof->resolution.width : options_.width;
      const int height = prof.has_value() ? prof->resolution.height : options_.height;
      const int fps =
          prof.has_value()
              ? std::max(1, static_cast<int>(std::lround(
                                deskmate::protocol::decode_refresh_hz(
                                    prof->resolution.refresh_hz))))
              : std::max(1, static_cast<int>(options_.refresh_hz));
      const bool hevc =
          prof.has_value()
              ? (prof->encoder == deskmate::protocol::VideoEncoder::Hevc)
              : options_.hevc;
      const auto sq = ch->session->stream_quality();
      const std::string effective_preset =
          ch->performance_preset_override.value_or(global_performance_preset_);
      const auto spec = performance_preset_spec(effective_preset);
      const auto qpreset =
          spec.has_value() ? spec->quality_preset
                           : ch->quality_override.value_or(sq.preset);
      const double preset_scale = spec.has_value() ? spec->bitrate_scale : 1.0;
      const bool usb_hs_cap = ch->session->is_usb_high_speed_or_slower();
      const std::uint32_t user_max_kbps =
          resolve_user_max_bitrate_kbps(qpreset, sq.max_bitrate_mbps, usb_hs_cap);
      const std::uint32_t base_bps = compute_target_bitrate_bps(
          width, height, fps, hevc, qpreset, sq.max_bitrate_mbps, usb_hs_cap);
      const std::uint32_t link_abr_kbps =
          ch->is_lan ? ch->session->lan_metrics().target_bitrate_kbps : 0U;
      const std::uint32_t scaled_kbps = static_cast<std::uint32_t>(
          std::clamp<std::int64_t>(
              std::llround(static_cast<double>(base_bps) * preset_scale / 1000.0),
              static_cast<std::int64_t>(kMinDynamicBitrateKbps),
              static_cast<std::int64_t>(kMaxDynamicBitrateKbps)));
      video_channels.push_back(ch);
      budget_entries.push_back(PriorityBudgetEntry{
          user_max_kbps,
          link_abr_kbps,
          scaled_kbps,
          w,
          kMinDynamicBitrateKbps,
          kMaxDynamicBitrateKbps,
      });
    }
    if (video_channels.empty()) {
      return;
    }
    const auto allocations = allocate_priority_bitrate_budgets(budget_entries);
    for (std::size_t i = 0; i < video_channels.size(); ++i) {
      auto& ch = video_channels[i];
      const auto& alloc = allocations[i];
      ch->last_applied_priority_weight = alloc.relative_share;
      updates.push_back(
          TargetUpdate{ch, alloc.final_bitrate_kbps, alloc.relative_share});
    }
  }
  for (const auto& u : updates) {
    std::lock_guard lock(mutex_);
    if (u.ch->capture != nullptr) {
      u.ch->capture->set_dynamic_bitrate_kbps(u.kbps);
      const std::uint32_t applied =
          u.ch->capture->last_applied_dynamic_bitrate_kbps();
      if (applied > 0U) {
        u.ch->last_applied_abr_bitrate_kbps = applied;
      }
    }
  }
}

bool HostController::set_global_performance_preset(
    const std::string& preset_id) {
  const auto normalized = normalize_performance_preset_id(preset_id);
  if (!normalized.has_value()) {
    return false;
  }
  std::vector<std::shared_ptr<LinkChannel>> to_sync;
  {
    std::lock_guard lock(mutex_);
    global_performance_preset_ = *normalized;
    store_.prefs().performance_preset = *normalized;
    if (const auto spec = performance_preset_spec(*normalized);
        spec.has_value() && spec->updates_idle_policy) {
      const int norm_idle =
          normalize_idle_fps_value(spec->idle_fps_enabled, spec->idle_fps);
      idle_fps_policy_enabled_.store(spec->idle_fps_enabled,
                                     std::memory_order_release);
      idle_fps_.store(norm_idle, std::memory_order_release);
      store_.prefs().idle_fps_policy_enabled = spec->idle_fps_enabled;
      store_.prefs().idle_fps = norm_idle;
      if (dry_run_capture_ != nullptr) {
        dry_run_capture_->set_idle_fps_policy(spec->idle_fps_enabled, norm_idle);
      }
    }
    store_.save();
    for (auto& [id, ch] : channels_) {
      (void)id;
      if (ch == nullptr || ch->performance_preset_override.has_value()) {
        // Never override an explicit per-device preset override.
        continue;
      }
      apply_effective_performance_preset_locked(ch, true);
      if (ch->capture_dirty.load(std::memory_order_acquire)) {
        to_sync.push_back(ch);
      }
    }
  }
  for (const auto& ch : to_sync) {
    request_capture_sync(ch, true);
    {
      std::lock_guard wlock(ch->wake_mutex);
      ch->wakeup = true;
    }
    wake_channel(ch);
  }
  rebalance_priority_bitrate_budgets();
  return true;
}

bool HostController::set_device_performance_preset(
    const std::string& device_id, std::uint64_t link_id,
    const std::optional<std::string>& preset_id) {
  std::optional<std::string> normalized;
  if (preset_id.has_value() && !preset_id->empty()) {
    normalized = normalize_performance_preset_id(*preset_id);
    if (!normalized.has_value()) {
      return false;
    }
  }
  std::vector<std::shared_ptr<LinkChannel>> to_sync;
  {
    std::lock_guard lock(mutex_);
    std::string persist_id = device_id;
    std::string persist_serial;
    for (auto& [id, ch] : channels_) {
      (void)id;
      if (ch == nullptr) {
        continue;
      }
      const bool match = (link_id != 0 && ch->link_id == link_id) ||
                         (!device_id.empty() && ch->device_id == device_id);
      if (!match) {
        continue;
      }
      if (persist_id.empty()) {
        persist_id = ch->device_id;
      }
      if (persist_serial.empty()) {
        persist_serial = ch->identity.serial;
      }
      ch->performance_preset_override = normalized;
      // Applies the override, or reverts to the global preset when cleared.
      apply_effective_performance_preset_locked(ch, true);
      if (ch->capture_dirty.load(std::memory_order_acquire)) {
        to_sync.push_back(ch);
      }
    }
    if (!persist_id.empty()) {
      store_.set_performance_preset(persist_id, normalized, persist_serial);
    }
  }
  for (const auto& ch : to_sync) {
    request_capture_sync(ch, true);
    {
      std::lock_guard wlock(ch->wake_mutex);
      ch->wakeup = true;
    }
    wake_channel(ch);
  }
  rebalance_priority_bitrate_budgets();
  return true;
}

bool HostController::set_device_priority_tier(const std::string& device_id,
                                              std::uint64_t link_id,
                                              const std::string& priority_id) {
  const auto normalized = normalize_priority_tier_id(priority_id);
  if (!normalized.has_value()) {
    return false;
  }
  {
    std::lock_guard lock(mutex_);
    std::string persist_id = device_id;
    std::string persist_serial;
    for (auto& [id, ch] : channels_) {
      (void)id;
      if (ch == nullptr) {
        continue;
      }
      const bool match = (link_id != 0 && ch->link_id == link_id) ||
                         (!device_id.empty() && ch->device_id == device_id);
      if (!match) {
        continue;
      }
      if (persist_id.empty()) {
        persist_id = ch->device_id;
      }
      if (persist_serial.empty()) {
        persist_serial = ch->identity.serial;
      }
      ch->priority_tier = *normalized;
    }
    if (!persist_id.empty()) {
      store_.set_priority_tier(persist_id, *normalized, persist_serial);
    }
  }
  rebalance_priority_bitrate_budgets();
  return true;
}

void HostController::set_ui_theme_mode(const std::string& mode) {
  std::lock_guard lock(mutex_);
  ui_theme_mode_ = normalize_theme_mode(mode);
  store_.prefs().ui_theme_mode = ui_theme_mode_;
  store_.save();
}

void HostController::set_ui_accent_preset(const std::string& preset) {
  std::lock_guard lock(mutex_);
  ui_accent_preset_ = normalize_accent_preset(preset);
  store_.prefs().ui_accent_preset = ui_accent_preset_;
  store_.save();
}

void HostController::set_ui_accent_custom_hex(const std::string& hex) {
  std::lock_guard lock(mutex_);
  ui_accent_custom_hex_ = normalize_hex_color(hex, ui_accent_custom_hex_);
  ui_accent_preset_ = "custom";
  store_.prefs().ui_accent_custom_hex = ui_accent_custom_hex_;
  store_.prefs().ui_accent_preset = ui_accent_preset_;
  store_.save();
}

void HostController::set_ui_reduce_motion(bool enabled) {
  std::lock_guard lock(mutex_);
  ui_reduce_motion_ = enabled;
  store_.prefs().ui_reduce_motion = enabled;
  store_.save();
}

void HostController::set_ui_sidebar_collapsed(bool collapsed) {
  std::lock_guard lock(mutex_);
  ui_sidebar_collapsed_ = collapsed;
  store_.prefs().ui_sidebar_collapsed = collapsed;
  store_.save();
}

void HostController::set_perf_window_pinned(bool pinned) {
  std::lock_guard lock(mutex_);
  perf_window_pinned_ = pinned;
  store_.prefs().perf_window_pinned = pinned;
  store_.save();
}

void HostController::set_perf_window_compact(bool compact) {
  std::lock_guard lock(mutex_);
  perf_window_compact_ = compact;
  store_.prefs().perf_window_compact = compact;
  store_.save();
}

void HostController::set_perf_window_details_expanded(bool expanded) {
  std::lock_guard lock(mutex_);
  perf_window_details_expanded_ = expanded;
  store_.prefs().perf_window_details_expanded = expanded;
  store_.save();
}

void HostController::set_perf_window_position(int x, int y) {
  std::lock_guard lock(mutex_);
  perf_window_has_pos_ = true;
  perf_window_x_ = x;
  perf_window_y_ = y;
  store_.prefs().perf_window_has_pos = true;
  store_.prefs().perf_window_x = x;
  store_.prefs().perf_window_y = y;
  store_.save();
}

bool is_current_process_elevated() noexcept {
#ifdef _WIN32
  HANDLE token = nullptr;
  if (OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &token) == FALSE) {
    return false;
  }
  TOKEN_ELEVATION elevation{};
  DWORD ret_len = 0;
  const BOOL ok = GetTokenInformation(token, TokenElevation, &elevation,
                                      sizeof(elevation), &ret_len);
  CloseHandle(token);
  return ok != FALSE && elevation.TokenIsElevated != 0;
#else
  return false;
#endif
}

void HostController::dismiss_uipi_prompt() {
  {
    std::lock_guard ulock(uipi_mutex_);
    uipi_guard_.dismiss();
  }
  std::lock_guard lock(mutex_);
  if (!uipi_relaunch_in_progress_ && !elevated_restart_requested_) {
    uipi_relaunch_message_.clear();
    uipi_relaunch_message_until_ = {};
  }
}

bool HostController::trigger_elevated_restart() {
  if (is_elevated_) {
    return false;
  }
  HostOptions opts;
  std::shared_ptr<RelaunchLifecycle> lifecycle;
  {
    std::lock_guard lock(mutex_);
    if (uipi_relaunch_in_progress_ || elevated_restart_requested_) {
      return false;
    }
    uipi_relaunch_in_progress_ = true;
    uipi_relaunch_active_.store(
        uipi_relaunch_in_progress_ || elevated_restart_requested_,
        std::memory_order_release);
    uipi_relaunch_message_ = "正在请求管理员权限…";
    uipi_relaunch_message_until_ = {};
    opts = options_;
    lifecycle = relaunch_lifecycle_;
  }
  if (lifecycle == nullptr) {
    return false;
  }

  std::thread([lifecycle = std::move(lifecycle), opts]() {
    const ElevatedLaunchResult res = launch_elevated_instance(opts);
    std::lock_guard life_lock(lifecycle->mutex);
    if (!lifecycle->alive || lifecycle->owner == nullptr) {
      return;
    }
    HostController* owner = lifecycle->owner;
    {
      std::lock_guard lock(owner->mutex_);
      if (res.ok) {
        owner->elevated_restart_requested_ = true;
        owner->uipi_relaunch_message_ = res.message;
        owner->uipi_relaunch_message_until_ = {};
      } else {
        owner->uipi_relaunch_in_progress_ = false;
        owner->uipi_relaunch_message_ = res.message;
        owner->uipi_relaunch_message_until_ =
            std::chrono::steady_clock::now() + std::chrono::seconds(8);
      }
      owner->uipi_relaunch_active_.store(
          owner->uipi_relaunch_in_progress_ ||
              owner->elevated_restart_requested_,
          std::memory_order_release);
    }
    if (!res.log_line.empty()) {
      owner->append_log(res.log_line);
    }
  }).detach();
  return true;
}

bool HostController::request_elevated_restart(std::string& message) {
  if (is_elevated_) {
    message = "当前已以管理员身份运行";
    return false;
  }
  HostOptions opts;
  {
    std::lock_guard lock(mutex_);
    if (uipi_relaunch_in_progress_ || elevated_restart_requested_) {
      message = "正在请求以管理员身份重启…";
      return false;
    }
    uipi_relaunch_in_progress_ = true;
    uipi_relaunch_active_.store(
        uipi_relaunch_in_progress_ || elevated_restart_requested_,
        std::memory_order_release);
    uipi_relaunch_message_ = "正在请求管理员权限…";
    uipi_relaunch_message_until_ = {};
    opts = options_;
  }

  const ElevatedLaunchResult res = launch_elevated_instance(opts);
  message = res.message;
  {
    std::lock_guard lock(mutex_);
    if (res.ok) {
      elevated_restart_requested_ = true;
      uipi_relaunch_message_ = message;
      uipi_relaunch_message_until_ = {};
    } else {
      uipi_relaunch_in_progress_ = false;
      uipi_relaunch_message_ = message;
      uipi_relaunch_message_until_ =
          std::chrono::steady_clock::now() + std::chrono::seconds(8);
    }
    uipi_relaunch_active_.store(
        uipi_relaunch_in_progress_ || elevated_restart_requested_,
        std::memory_order_release);
  }
  if (!res.log_line.empty()) {
    append_log(res.log_line);
  }
  return res.ok;
}

void HostController::refresh_devices() {
  if (snapshot_discovery() == nullptr) {
    LibusbAoaDiscovery temp;
    if (!temp.initialized()) {
      return;
    }
    const auto scanned = temp.scan_all_devices();
    std::lock_guard lock(mutex_);
    online_device_ids_.clear();
    for (const auto& d : scanned) {
      const std::string id = deskmate::platform::aoa_device_id(d.identity);
      const std::string name = deskmate::platform::aoa_display_name(d.identity);
      if (!id.empty()) {
        online_device_ids_.insert(id);
        store_.record_seen_device(id, name, d.identity.manufacturer,
                                  d.identity.serial, {}, false);
      }
    }
    return;
  }
  {
    std::lock_guard lock(discovery_mutex_);
    discovery_wakeup_ = true;
  }
  discovery_cv_.notify_one();
}

void HostController::set_device_allowed(const std::string& device_id,
                                        bool allowed) {
  std::vector<std::shared_ptr<LinkChannel>> to_disconnect;
  {
    std::lock_guard lock(mutex_);
    store_.set_allowed(device_id, allowed);
    if (!allowed) {
      manually_disconnected_ids_.erase(device_id);
      manually_disconnected_names_.erase(device_id);
      passively_disconnected_reasons_.erase(device_id);
      for (auto& [id, ch] : channels_) {
        (void)id;
        if (ch->device_id == device_id) {
          to_disconnect.push_back(ch);
        }
      }
      for (auto& ch : standby_channels_) {
        if (ch->device_id == device_id) {
          ch->stop_requested.store(true, std::memory_order_release);
          to_disconnect.push_back(ch);
        }
      }
    }
  }
  for (auto& ch : to_disconnect) {
    if (!ch->stop_requested.load(std::memory_order_acquire)) {
      ch->disconnect_requested.store(true, std::memory_order_release);
    }
    wake_channel(ch);
  }
  {
    std::lock_guard lock(discovery_mutex_);
    discovery_wakeup_ = true;
  }
  discovery_cv_.notify_one();
}

void HostController::set_device_manual_connect_only(
    const std::string& device_id, bool manual_only) {
  if (device_id.empty()) {
    return;
  }
  {
    std::lock_guard lock(mutex_);
    store_.set_manual_connect_only(device_id, manual_only);
    if (!manual_only) {
      manual_connect_allow_until_.erase(device_id);
    }
  }
  notify_device_change();
}

void HostController::connect_pending_device(const std::string& device_id) {
  if (device_id.empty()) {
    return;
  }
  vdd_.grant_manual_retry_once(device_id);
  bool running_now = false;
  {
    std::lock_guard lock(mutex_);
    running_now = service_running_;
    manual_connect_allow_until_[device_id] =
        std::chrono::steady_clock::now() + std::chrono::seconds(20);
    manually_disconnected_ids_.erase(device_id);
    manually_disconnected_names_.erase(device_id);
    passively_disconnected_reasons_.erase(device_id);
    driver_missing_ = false;
    driver_hint_.clear();
  }
  if (!running_now) {
    start_service_internal();
    return;
  }
  if (auto disc = snapshot_discovery(); disc != nullptr) {
    disc->clear_cooldowns();
  }
  append_log("[service] 手动连接待接入设备: " + device_id);
  notify_device_change();
}

void HostController::set_device_preferred_position(
    const std::string& device_id, std::optional<DisplayPosition> pos) {
  bool moved = false;
  {
    std::lock_guard lock(mutex_);
    store_.set_preferred_position(device_id, pos);
    store_.set_preferred_placement(device_id, std::nullopt);
    if (pos.has_value()) {
      for (auto& [id, ch] : channels_) {
        (void)id;
        if (ch->device_id == device_id) {
          ch->position = *pos;
          ch->saved_placement.reset();
          moved = true;
        }
      }
    }
  }
  if (moved) {
    rearrange_monitors();
  }
}

void HostController::rename_device(const std::string& device_id,
                                   const std::string& name) {
  std::lock_guard lock(mutex_);
  store_.rename(device_id, name);
  const std::string resolved = store_.display_name_for(device_id);
  for (auto& [id, ch] : channels_) {
    (void)id;
    if (ch->device_id == device_id && !resolved.empty()) {
      ch->device_name = resolved;
    }
  }
}

void HostController::remove_device(const std::string& device_id) {
  std::vector<std::shared_ptr<LinkChannel>> to_disconnect;
  {
    std::lock_guard lock(mutex_);
    for (auto& [id, ch] : channels_) {
      (void)id;
      if (ch->device_id == device_id) {
        to_disconnect.push_back(ch);
      }
    }
    for (auto& ch : standby_channels_) {
      if (ch->device_id == device_id) {
        ch->stop_requested.store(true, std::memory_order_release);
        to_disconnect.push_back(ch);
      }
    }
    manual_connect_allow_until_.erase(device_id);
    manually_disconnected_ids_.erase(device_id);
    manually_disconnected_names_.erase(device_id);
    passively_disconnected_reasons_.erase(device_id);
    audio_target_device_ids_.erase(device_id);
    store_.prefs().audio_target_device_ids.erase(device_id);
    store_.remove(device_id);
  }
  for (auto& ch : to_disconnect) {
    if (!ch->stop_requested.load(std::memory_order_acquire)) {
      ch->disconnect_requested.store(true, std::memory_order_release);
    }
    wake_channel(ch);
  }
  sync_audio_capture();
}

void HostController::retry() {
  invalidate_vdd_status();
  vdd_.reset_create_backoff();
  std::string cleanup_log;
  vdd_.retry_pending_cleanup(cleanup_log);
  if (!cleanup_log.empty()) {
    append_log(cleanup_log);
  }
  bool running_now = false;
  std::vector<std::shared_ptr<LinkChannel>> to_wake;
  {
    std::lock_guard lock(mutex_);
    running_now = service_running_;
    manually_disconnected_ids_.clear();
    manually_disconnected_names_.clear();
    passively_disconnected_reasons_.clear();
    discovery_error_.clear();
    driver_missing_ = false;
    driver_hint_.clear();
    port_busy_error_ = false;
    refresh_monitors_locked();
    for (auto& [id, ch] : channels_) {
      (void)id;
      ch->capture_error.clear();
      ch->last_vdd_failure = {};
      ch->retry_after = {};
      ch->retry_after_ns.store(0, std::memory_order_release);
    }
    to_wake = standby_channels_;
  }
  if (!running_now) {
    start_service_internal();
    return;
  }
  for (auto& ch : to_wake) {
    ch->reconnect_requested.store(true, std::memory_order_release);
    wake_channel(ch);
  }
  if (auto disc = snapshot_discovery(); disc != nullptr) {
    disc->clear_cooldowns();
  }
  restart_all_captures();
  notify_device_change();
}

void HostController::notify_device_change() {
  {
    std::lock_guard lock(discovery_mutex_);
    discovery_wakeup_ = true;
  }
  discovery_cv_.notify_one();
}

void HostController::handle_host_event(deskmate::protocol::HostEvent event) {
  if (event == deskmate::protocol::HostEvent::WillSleep) {
    system_sleeping_.store(true, std::memory_order_release);
    window_snapback_.cancel_all();
    std::vector<std::shared_ptr<LinkChannel>> sleep_snap_targets;
    {
      std::lock_guard lock(mutex_);
      for (auto& [id, ch] : channels_) {
        (void)id;
        if (ch->owns_virtual_display &&
            ch->capture_work_mode ==
                deskmate::protocol::WorkMode::ExtendedDisplay) {
          sleep_snap_targets.push_back(ch);
        }
      }
    }
    for (const auto& ch : sleep_snap_targets) {
      capture_snapback_before_destroy_unlocked(ch);
    }
    {
      std::lock_guard lock(mutex_);
      sleep_started_at_ = std::chrono::steady_clock::now();
    }
    notify_device_change();
    stop_audio_capture();
    clear_all_mic_ownership(true);
  }
  std::vector<std::shared_ptr<LinkChannel>> list;
  {
    std::lock_guard lock(mutex_);
    for (auto& [id, ch] : channels_) {
      (void)id;
      list.push_back(ch);
    }
  }
  for (auto& ch : list) {
    if (ch->session != nullptr) {
      (void)ch->session->handle_host_event(event);
    }
    if (event == deskmate::protocol::HostEvent::WillSleep) {
      if (ch->injector != nullptr) {
        std::lock_guard ilock(ch->injector_mutex);
        ch->injector->reset();
      }
      ch->capture_dirty.store(true, std::memory_order_release);
      request_capture_sync(ch, true);
    }
    {
      std::lock_guard wlock(ch->wake_mutex);
      ch->wakeup = true;
    }
    wake_channel(ch);
  }
}

void HostController::handle_host_system_event(HostSystemEvent event) {
  if (event == HostSystemEvent::SessionEnding) {
    handle_session_ending();
    return;
  }
  handle_host_event(deskmate::protocol::HostEvent::WillSleep);
}

void HostController::handle_session_ending() {
  const auto policy =
      evaluate_host_system_event_policy(HostSystemEvent::SessionEnding);
  append_log("[system] Windows 会话即将结束，停止采集/音频并销毁虚拟显示器");
  system_sleeping_.store(true, std::memory_order_release);
  window_snapback_.cancel_all();

  std::unique_ptr<CaptureEncoder> dry_cap;
  std::vector<std::shared_ptr<LinkChannel>> targets;
  {
    std::lock_guard lock(mutex_);
    sleep_started_at_ = {};
    dry_cap = std::move(dry_run_capture_);
    for (auto& [id, ch] : channels_) {
      (void)id;
      targets.push_back(ch);
    }
    for (auto& ch : standby_channels_) {
      targets.push_back(ch);
    }
  }
  for (const auto& ch : targets) {
    if (ch == nullptr) {
      continue;
    }
    ch->stop_requested.store(true, std::memory_order_release);
    ch->capture_sync.request_stop();
  }
  if (policy.stop_audio_and_mic) {
    stop_audio_capture();
    clear_all_mic_ownership(true);
  }
  if (dry_cap != nullptr) {
    dry_cap->stop();
  }
  for (auto& ch : targets) {
    if (ch == nullptr) {
      continue;
    }
    ch->capture_sync.stop_and_join();
    bool should_capture_snapback = false;
    {
      std::lock_guard lock(mutex_);
      should_capture_snapback =
          ch->owns_virtual_display &&
          ch->capture_work_mode ==
              deskmate::protocol::WorkMode::ExtendedDisplay;
    }
    if (should_capture_snapback) {
      capture_snapback_before_destroy_unlocked(ch);
    }
    if (policy.stop_captures) {
      stop_capture_for_channel(ch);
    }
    if (policy.forward_will_sleep && ch->session != nullptr) {
      (void)ch->session->handle_host_event(
          deskmate::protocol::HostEvent::WillSleep);
    }
    if (ch->injector != nullptr) {
      std::lock_guard ilock(ch->injector_mutex);
      ch->injector->reset();
    }
    {
      std::lock_guard wlock(ch->wake_mutex);
      ch->wakeup = true;
    }
    wake_channel(ch);
  }
  if (policy.destroy_virtual_displays) {
    std::string vdd_log;
    vdd_.destroy_all(vdd_log);
    if (!vdd_log.empty()) {
      append_log(vdd_log);
    }
    std::lock_guard lock(mutex_);
    for (auto& ch : targets) {
      if (ch != nullptr) {
        ch->owns_virtual_display = false;
      }
    }
  }
  invalidate_vdd_status();
  update_power_assertion();
}

void HostController::handle_screen_lock_changed(bool locked) {
  const bool prev = screen_locked_.exchange(locked, std::memory_order_acq_rel);
  if (prev == locked) {
    return;
  }
  if (locked) {
    append_log("[system] Windows 已锁屏，保持 USB 会话与视频保活并暂停触控注入");
    std::vector<std::shared_ptr<LinkChannel>> list;
    {
      std::lock_guard lock(mutex_);
      for (auto& [id, ch] : channels_) {
        (void)id;
        list.push_back(ch);
      }
    }
    for (auto& ch : list) {
      if (ch->injector != nullptr) {
        std::lock_guard ilock(ch->injector_mutex);
        ch->injector->reset();
      }
    }
    return;
  }
  append_log("[system] Windows 已解锁，刷新活跃采集并请求关键帧");
  refresh_active_captures_after_resume("unlock");
}

bool HostController::is_screen_locked() const noexcept {
  return screen_locked_.load(std::memory_order_acquire);
}

bool HostController::is_system_sleeping() const noexcept {
  return system_sleeping_.load(std::memory_order_acquire);
}

std::optional<bool> HostController::query_session_locked_state() const {
  if (session_lock_query_) {
    return session_lock_query_();
  }
  return query_windows_session_locked();
}

void HostController::handle_system_resume() {
  system_sleeping_.store(false, std::memory_order_release);
  const bool was_locked = screen_locked_.load(std::memory_order_acquire);
  const std::optional<bool> os_locked = query_session_locked_state();
  const bool should_lock =
      resolve_screen_locked_on_resume(was_locked, os_locked);
  if (should_lock) {
    if (!was_locked) {
      handle_screen_lock_changed(true);
    } else {
      append_log("[system] 系统唤醒但会话仍处于锁屏状态，继续保持锁屏保护");
    }
  }
  append_log("[system] 系统从休眠唤醒，清理休眠缓存并重建虚拟屏/USB 状态");
  notify_system_resume();
  std::vector<std::shared_ptr<LinkChannel>> standby_to_wake;
  {
    std::lock_guard lock(mutex_);
    sleep_started_at_ = {};
    passively_disconnected_reasons_.clear();
    discovery_error_.clear();
    waiting_since_ = {};
    port_busy_error_ = false;
    driver_missing_ = false;
    candidate_driver_missing_ = false;
    driver_hint_.clear();
    consecutive_aoa_protocol_failures_ = 0;
    suspected_non_aoa_label_.clear();
    standby_to_wake = standby_channels_;
  }
  if (auto disc = snapshot_discovery(); disc != nullptr) {
    disc->clear_cooldowns();
  }
  discovery_reload_requested_.store(true, std::memory_order_release);
  for (auto& ch : standby_to_wake) {
    ch->reconnect_requested.store(true, std::memory_order_release);
    wake_channel(ch);
  }

  invalidate_vdd_status();
  auto monitors = enumerate_monitors();
  std::string vdd_log;
  const auto dropped_links = vdd_.verify_and_recover_after_resume(monitors, vdd_log);
  if (!vdd_log.empty()) {
    append_log("[vdd] 唤醒自检: " + vdd_log);
  }
  if (!dropped_links.empty()) {
    std::vector<std::shared_ptr<LinkChannel>> dropped_channels;
    {
      std::lock_guard lock(mutex_);
      for (const std::uint64_t lid : dropped_links) {
        auto it = channels_.find(lid);
        if (it != channels_.end()) {
          auto& ch = it->second;
          ch->owns_virtual_display = false;
          ch->monitor_handle = 0;
          ch->monitor_display_id = 0;
          ch->monitor_adapter_low = 0;
          ch->monitor_adapter_high = 0;
          ch->monitor_target_id = 0;
          ch->monitor_device_name.clear();
          ch->dpi_scale_applied = false;
          ch->capture_dirty.store(true, std::memory_order_release);
          ch->capture_force_restart.store(true, std::memory_order_release);
          dropped_channels.push_back(ch);
        }
      }
    }
    for (auto& ch : dropped_channels) {
      stop_capture_for_channel(ch);
      request_capture_sync(ch, true);
    }
  }

  struct ScaleRestore {
    std::uintptr_t monitor_handle;
    DisplayScalePreset preset;
    int percent;
  };
  std::vector<ScaleRestore> scale_restores;
  {
    std::lock_guard lock(mutex_);
    refresh_monitors_locked();
    for (auto& [id, ch] : channels_) {
      (void)id;
      if (ch->owns_virtual_display && ch->monitor_handle != 0 &&
          ch->capture_work_mode ==
              deskmate::protocol::WorkMode::ExtendedDisplay) {
        scale_restores.push_back(
            {ch->monitor_handle, ch->scale_preset, ch->scale_percent});
      }
    }
  }
  rearrange_monitors();
  for (const auto& item : scale_restores) {
    std::string dpi_log;
    if (item.percent > 0) {
      (void)vdd_.apply_dpi_scale_percent(item.monitor_handle, item.percent,
                                         dpi_log);
    } else if (item.preset != DisplayScalePreset::Standard) {
      (void)vdd_.apply_dpi_scale_preset(item.monitor_handle, item.preset,
                                        dpi_log);
    }
  }

  notify_device_change();
  refresh_active_captures_after_resume("power_resume");
  sync_audio_capture();
}

}  // namespace deskmate::windows
