#include "deskmate/windows/window_snapback.hpp"
#include "deskmate/platform/utf8_path.hpp"

#include <algorithm>
#include <chrono>
#include <filesystem>
#include <sstream>
#include <string>
#include <utility>
#include <vector>

#ifdef _WIN32
#include <windows.h>
#include <dwmapi.h>

#ifndef DWMWA_CLOAKED
#define DWMWA_CLOAKED 14
#endif
#endif

namespace deskmate::windows {

namespace {

constexpr auto kPeriodicSampleMinInterval = std::chrono::seconds(4);

#ifdef _WIN32

std::string wide_to_utf8(const wchar_t* text, int length = -1) {
  if (text == nullptr || length == 0) {
    return {};
  }
  const int needed =
      WideCharToMultiByte(CP_UTF8, 0, text, length, nullptr, 0, nullptr, nullptr);
  if (needed <= 0) {
    return {};
  }
  std::string out(static_cast<std::size_t>(needed), '\0');
  WideCharToMultiByte(CP_UTF8, 0, text, length, out.data(), needed, nullptr,
                      nullptr);
  if (length < 0 && !out.empty() && out.back() == '\0') {
    out.pop_back();
  }
  return out;
}

SnapbackRect rect_from_win32(const RECT& r) noexcept {
  return SnapbackRect{
      static_cast<int>(r.left),
      static_cast<int>(r.top),
      static_cast<int>(r.right - r.left),
      static_cast<int>(r.bottom - r.top),
  };
}

struct ResolvedMonitorInfo {
  HMONITOR handle{nullptr};
  SnapbackRect bounds;
  SnapbackRect work_area;
  bool valid{false};
};

ResolvedMonitorInfo resolve_target_monitor(std::uintptr_t monitor_handle,
                                           const SnapbackRect& hint_rect) {
  ResolvedMonitorInfo info;
  HMONITOR hmon = reinterpret_cast<HMONITOR>(monitor_handle);
  MONITORINFO mi{};
  mi.cbSize = sizeof(mi);

  if (hmon != nullptr && GetMonitorInfoW(hmon, &mi) != FALSE) {
    info.handle = hmon;
    info.bounds = rect_from_win32(mi.rcMonitor);
    info.work_area = rect_from_win32(mi.rcWork);
    info.valid = info.bounds.valid() && info.work_area.valid();
    return info;
  }

  if (hint_rect.valid()) {
    RECT r{};
    r.left = hint_rect.left;
    r.top = hint_rect.top;
    r.right = hint_rect.right();
    r.bottom = hint_rect.bottom();
    HMONITOR fallback = MonitorFromRect(&r, MONITOR_DEFAULTTONULL);
    if (fallback != nullptr && GetMonitorInfoW(fallback, &mi) != FALSE) {
      const SnapbackRect bounds = rect_from_win32(mi.rcMonitor);
      if (bounds.contains_center_of(hint_rect)) {
        info.handle = fallback;
        info.bounds = bounds;
        info.work_area = rect_from_win32(mi.rcWork);
        info.valid = info.bounds.valid() && info.work_area.valid();
        return info;
      }
    }
  }
  return info;
}

std::string query_process_app_id(DWORD pid) {
  HANDLE proc = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid);
  if (proc == nullptr) {
    return {};
  }
  wchar_t buf[MAX_PATH * 4]{};
  DWORD size = static_cast<DWORD>(sizeof(buf) / sizeof(buf[0]));
  std::string app_id;
  if (QueryFullProcessImageNameW(proc, 0, buf, &size) != FALSE && size > 0) {
    app_id = normalize_snapback_app_id(
        wide_to_utf8(buf, static_cast<int>(size)));
  }
  CloseHandle(proc);
  return app_id;
}

std::string query_window_title(HWND hwnd) {
  const int len = GetWindowTextLengthW(hwnd);
  if (len <= 0) {
    return {};
  }
  std::wstring buf(static_cast<std::size_t>(len) + 1U, L'\0');
  const int copied = GetWindowTextW(hwnd, buf.data(), len + 1);
  if (copied <= 0) {
    return {};
  }
  return snapback_trim(wide_to_utf8(buf.c_str(), copied));
}

bool is_window_cloaked(HWND hwnd) {
  DWORD cloaked = 0;
  const HRESULT hr =
      DwmGetWindowAttribute(hwnd, DWMWA_CLOAKED, &cloaked, sizeof(cloaked));
  return SUCCEEDED(hr) && cloaked != 0;
}

struct EnumWindowsContext {
  DWORD self_pid{0};
  HMONITOR target_hmon{nullptr};
  SnapbackRect target_bounds;
  SnapbackRect target_work_area;
  std::vector<LiveWindowCandidate> candidates;
};

BOOL CALLBACK enum_windows_proc(HWND hwnd, LPARAM lparam) {
  auto* ctx = reinterpret_cast<EnumWindowsContext*>(lparam);
  if (ctx == nullptr || hwnd == nullptr) {
    return TRUE;
  }
  if (!IsWindowVisible(hwnd) || IsIconic(hwnd)) {
    return TRUE;
  }
  // Skip owned popups/dialogs without taskbar presence or tool windows.
  const LONG_PTR ex_style = GetWindowLongPtrW(hwnd, GWL_EXSTYLE);
  if ((ex_style & WS_EX_TOOLWINDOW) != 0) {
    return TRUE;
  }
  if (GetWindow(hwnd, GW_OWNER) != nullptr &&
      (ex_style & WS_EX_APPWINDOW) == 0) {
    return TRUE;
  }
  if (is_window_cloaked(hwnd)) {
    return TRUE;
  }

  DWORD pid = 0;
  GetWindowThreadProcessId(hwnd, &pid);
  if (pid == 0 || pid == ctx->self_pid) {
    return TRUE;
  }

  wchar_t class_buf[256]{};
  const int class_len = GetClassNameW(hwnd, class_buf, 256);
  if (class_len <= 0) {
    return TRUE;
  }
  const std::string class_name = wide_to_utf8(class_buf, class_len);
  if (is_snapback_excluded_window_class(class_name)) {
    return TRUE;
  }

  RECT win_rect{};
  if (GetWindowRect(hwnd, &win_rect) == FALSE) {
    return TRUE;
  }
  const SnapbackRect current_rect = rect_from_win32(win_rect);
  if (current_rect.width < 40 || current_rect.height < 40) {
    return TRUE;
  }

  const std::string app_id = query_process_app_id(pid);
  if (app_id.empty()) {
    return TRUE;
  }

  const HMONITOR win_mon = MonitorFromWindow(hwnd, MONITOR_DEFAULTTONULL);
  const bool on_target =
      (ctx->target_hmon != nullptr && win_mon == ctx->target_hmon) ||
      ctx->target_bounds.contains_center_of(current_rect);

  WINDOWPLACEMENT wp{};
  wp.length = sizeof(wp);
  bool is_maximized = (IsZoomed(hwnd) != FALSE);
  SnapbackRect normal_rect = current_rect;
  if (GetWindowPlacement(hwnd, &wp) != FALSE) {
    if (wp.showCmd == SW_SHOWMAXIMIZED) {
      is_maximized = true;
    }
    if (is_maximized) {
      const SnapbackRect rc_normal_ws = rect_from_win32(wp.rcNormalPosition);
      SnapbackRect normal_mon_bounds;
      SnapbackRect normal_mon_work;
      HMONITOR normal_hmon =
          MonitorFromRect(&wp.rcNormalPosition, MONITOR_DEFAULTTONEAREST);
      if (normal_hmon == nullptr) {
        normal_hmon =
            win_mon != nullptr
                ? win_mon
                : MonitorFromWindow(hwnd, MONITOR_DEFAULTTONEAREST);
      }
      MONITORINFO normal_mi{};
      normal_mi.cbSize = sizeof(normal_mi);
      if (normal_hmon != nullptr &&
          GetMonitorInfoW(normal_hmon, &normal_mi) != FALSE) {
        normal_mon_bounds = rect_from_win32(normal_mi.rcMonitor);
        normal_mon_work = rect_from_win32(normal_mi.rcWork);
      }
      if (on_target) {
        normal_rect = resolve_maximized_normal_rect_for_target(
            rc_normal_ws, normal_mon_bounds, normal_mon_work,
            ctx->target_bounds, ctx->target_work_area);
      } else if (rc_normal_ws.valid()) {
        normal_rect = workspace_rect_to_screen_rect(
            rc_normal_ws, normal_mon_bounds, normal_mon_work);
      }
    }
  }

  LiveWindowCandidate cand;
  cand.window_handle =
      static_cast<std::uint64_t>(reinterpret_cast<std::uintptr_t>(hwnd));
  cand.app_id = app_id;
  cand.title = query_window_title(hwnd);
  cand.current_rect = current_rect;
  cand.normal_rect = normal_rect;
  cand.is_maximized = is_maximized;
  cand.is_on_target_display = on_target;
  ctx->candidates.push_back(std::move(cand));
  return TRUE;
}

std::vector<LiveWindowCandidate> enumerate_live_windows(
    HMONITOR target_hmon, const SnapbackRect& target_bounds,
    const SnapbackRect& target_work_area) {
  EnumWindowsContext ctx;
  ctx.self_pid = GetCurrentProcessId();
  ctx.target_hmon = target_hmon;
  ctx.target_bounds = target_bounds;
  ctx.target_work_area = target_work_area;
  ctx.candidates.reserve(64);
  EnumWindows(&enum_windows_proc, reinterpret_cast<LPARAM>(&ctx));
  return ctx.candidates;
}

#endif  // _WIN32

}  // namespace

WindowSnapbackManager::WindowSnapbackManager(std::string storage_path)
    : store_(std::move(storage_path)) {}

WindowSnapbackManager::~WindowSnapbackManager() { shutdown(); }

void WindowSnapbackManager::set_storage_path(std::string path) {
  std::lock_guard<std::mutex> lock(store_mutex_);
  store_.set_storage_path(std::move(path));
}

void WindowSnapbackManager::set_log_callback(LogCallback cb) {
  std::lock_guard<std::mutex> lock(log_mutex_);
  log_cb_ = std::move(cb);
}

void WindowSnapbackManager::set_enabled(bool enabled) noexcept {
  enabled_.store(enabled, std::memory_order_relaxed);
  if (!enabled) {
    cancel_all();
  }
}

bool WindowSnapbackManager::enabled() const noexcept {
  return enabled_.load(std::memory_order_relaxed);
}

std::string WindowSnapbackManager::default_storage_path_for_settings(
    const std::string& settings_path) {
  if (settings_path.empty()) {
    return {};
  }
  const std::filesystem::path p =
      deskmate::platform::utf8_to_fs_path(settings_path);
  return deskmate::platform::fs_path_to_utf8(p.parent_path() /
                                             "window-snapback-v1.json");
}

void WindowSnapbackManager::capture_before_destroy(
    const std::string& device_id, std::uintptr_t monitor_handle,
    SnapbackRect monitor_rect) {
  if (device_id.empty()) {
    return;
  }
  cancel_for_device(device_id);
  if (!enabled()) {
    return;
  }
  // Pre-destroy capture uses display_online_and_extended = false so that if
  // the display is already tearing down and returns 0 windows, it NEVER wipes
  // an existing valid snapshot.
  run_sample(device_id, monitor_handle, monitor_rect, false);
}

void WindowSnapbackManager::request_periodic_sample(
    const std::string& device_id, std::uintptr_t monitor_handle,
    SnapbackRect monitor_rect) {
  if (device_id.empty() || !enabled()) {
    return;
  }
  const auto now = std::chrono::steady_clock::now();
  {
    std::lock_guard<std::mutex> lock(worker_mutex_);
    if (worker_stop_) {
      return;
    }
    // Skip periodic sampling while a restore is still pending for this device.
    if (pending_restores_.find(device_id) != pending_restores_.end()) {
      return;
    }
    const auto it = last_periodic_sample_at_.find(device_id);
    if (it != last_periodic_sample_at_.end() &&
        (now - it->second) < kPeriodicSampleMinInterval) {
      return;
    }
    last_periodic_sample_at_[device_id] = now;
    // Coalesce duplicate pending sample for the same device.
    for (auto& existing : pending_samples_) {
      if (existing.device_id == device_id) {
        existing.monitor_handle = monitor_handle;
        existing.monitor_rect = monitor_rect;
        ensure_worker_started_locked();
        worker_cv_.notify_one();
        return;
      }
    }
    pending_samples_.push_back(
        PendingSample{device_id, monitor_handle, monitor_rect});
    ensure_worker_started_locked();
  }
  worker_cv_.notify_one();
}

void WindowSnapbackManager::schedule_restore(const std::string& device_id,
                                             std::uint64_t link_id,
                                             std::uintptr_t monitor_handle,
                                             SnapbackRect monitor_rect,
                                             int delay_ms) {
  if (device_id.empty() || !enabled()) {
    return;
  }
  const int safe_delay = std::clamp(delay_ms, 0, 5000);
  {
    std::lock_guard<std::mutex> lock(worker_mutex_);
    if (worker_stop_) {
      return;
    }
    PendingRestore job;
    job.device_id = device_id;
    job.link_id = link_id;
    job.generation = next_generation_++;
    job.monitor_handle = monitor_handle;
    job.monitor_rect = monitor_rect;
    job.run_at = std::chrono::steady_clock::now() +
                 std::chrono::milliseconds(safe_delay);
    pending_restores_[device_id] = std::move(job);
    ensure_worker_started_locked();
  }
  worker_cv_.notify_one();
}

void WindowSnapbackManager::cancel_for_device(const std::string& device_id) {
  if (device_id.empty()) {
    return;
  }
  {
    std::lock_guard<std::mutex> lock(worker_mutex_);
    pending_restores_.erase(device_id);
    pending_samples_.erase(
        std::remove_if(pending_samples_.begin(), pending_samples_.end(),
                       [&](const PendingSample& s) {
                         return s.device_id == device_id;
                       }),
        pending_samples_.end());
  }
  worker_cv_.notify_all();
}

void WindowSnapbackManager::cancel_for_link(std::uint64_t link_id) {
  if (link_id == 0) {
    return;
  }
  {
    std::lock_guard<std::mutex> lock(worker_mutex_);
    for (auto it = pending_restores_.begin(); it != pending_restores_.end();) {
      if (it->second.link_id == link_id) {
        it = pending_restores_.erase(it);
      } else {
        ++it;
      }
    }
  }
  worker_cv_.notify_all();
}

void WindowSnapbackManager::cancel_all() {
  {
    std::lock_guard<std::mutex> lock(worker_mutex_);
    pending_restores_.clear();
    pending_samples_.clear();
  }
  worker_cv_.notify_all();
}

void WindowSnapbackManager::shutdown() {
  {
    std::lock_guard<std::mutex> lock(worker_mutex_);
    worker_stop_ = true;
    pending_samples_.clear();
    pending_restores_.clear();
  }
  worker_cv_.notify_all();
  if (worker_.joinable()) {
    worker_.join();
  }
  set_log_callback(nullptr);
}

void WindowSnapbackManager::ensure_worker_started_locked() {
  if (worker_started_) {
    return;
  }
  worker_started_ = true;
  worker_ = std::thread([this]() { worker_loop(); });
}

void WindowSnapbackManager::worker_loop() {
  for (;;) {
    std::optional<PendingSample> sample_job;
    std::optional<PendingRestore> restore_job;

    {
      std::unique_lock<std::mutex> lock(worker_mutex_);
      for (;;) {
        if (worker_stop_) {
          return;
        }
        const auto now = std::chrono::steady_clock::now();

        // Check for any due restore job first.
        std::string due_key;
        std::chrono::steady_clock::time_point earliest_restore{};
        bool has_restore = false;
        for (const auto& [dev, job] : pending_restores_) {
          if (job.run_at <= now) {
            due_key = dev;
            break;
          }
          if (!has_restore || job.run_at < earliest_restore) {
            earliest_restore = job.run_at;
            has_restore = true;
          }
        }
        if (!due_key.empty()) {
          restore_job = std::move(pending_restores_[due_key]);
          pending_restores_.erase(due_key);
          break;
        }

        if (!pending_samples_.empty()) {
          sample_job = std::move(pending_samples_.front());
          pending_samples_.erase(pending_samples_.begin());
          break;
        }

        if (has_restore) {
          worker_cv_.wait_until(lock, earliest_restore);
        } else {
          worker_cv_.wait(lock);
        }
      }
    }

    if (restore_job.has_value()) {
      run_restore(*restore_job);
    } else if (sample_job.has_value()) {
      run_sample(sample_job->device_id, sample_job->monitor_handle,
                 sample_job->monitor_rect, true);
    }
  }
}

void WindowSnapbackManager::run_sample(const std::string& device_id,
                                       std::uintptr_t monitor_handle,
                                       SnapbackRect monitor_rect,
                                       bool display_online_and_extended) {
#ifdef _WIN32
  const ResolvedMonitorInfo mon =
      resolve_target_monitor(monitor_handle, monitor_rect);
  if (!mon.valid) {
    return;
  }

  // Enumerate outside all locks.
  const std::vector<LiveWindowCandidate> all_windows =
      enumerate_live_windows(mon.handle, mon.bounds, mon.work_area);

  std::vector<SavedDisplayWindow> saved;
  saved.reserve(kMaxSnapbackWindowsPerDevice);
  for (const auto& cand : all_windows) {
    if (!cand.is_on_target_display) {
      continue;
    }
    saved.push_back(normalize_window_to_work_area(cand, mon.work_area));
    if (saved.size() >= kMaxSnapbackWindowsPerDevice) {
      break;
    }
  }

  bool changed = false;
  const std::size_t count = saved.size();
  {
    std::lock_guard<std::mutex> lock(store_mutex_);
    changed = store_.record_sample(device_id, std::move(saved),
                                   display_online_and_extended);
  }
  if (changed) {
    std::ostringstream oss;
    oss << "Snapback saved " << count << " window(s) for device " << device_id;
    log(oss.str());
  }
#else
  (void)device_id;
  (void)monitor_handle;
  (void)monitor_rect;
  (void)display_online_and_extended;
#endif
}

void WindowSnapbackManager::run_restore(const PendingRestore& job) {
  if (!enabled()) {
    return;
  }
#ifdef _WIN32
  std::optional<WindowSnapbackSnapshot> snapshot;
  {
    std::lock_guard<std::mutex> lock(store_mutex_);
    snapshot = store_.snapshot_for(job.device_id);
  }
  if (!snapshot.has_value() || snapshot->windows.empty()) {
    return;
  }

  const ResolvedMonitorInfo mon =
      resolve_target_monitor(job.monitor_handle, job.monitor_rect);
  if (!mon.valid) {
    return;
  }

  // Enumerate & plan strictly outside all locks.
  const std::vector<LiveWindowCandidate> candidates =
      enumerate_live_windows(mon.handle, mon.bounds, mon.work_area);
  const std::vector<WindowSnapbackMove> moves =
      plan_window_snapback_moves(*snapshot, candidates, mon.work_area);
  if (moves.empty()) {
    return;
  }

  std::size_t moved_count = 0;
  for (const auto& mv : moves) {
    if (!enabled()) {
      break;
    }
    HWND hwnd = reinterpret_cast<HWND>(
        static_cast<std::uintptr_t>(mv.window_handle));
    if (hwnd == nullptr || !IsWindow(hwnd) || !IsWindowVisible(hwnd) ||
        IsIconic(hwnd)) {
      continue;
    }

    const UINT flags = SWP_NOZORDER | SWP_NOACTIVATE | SWP_ASYNCWINDOWPOS;
    if (mv.should_maximize) {
      if (IsZoomed(hwnd) != FALSE) {
        ShowWindowAsync(hwnd, SW_SHOWNORMAL);
      }
      if (SetWindowPos(hwnd, nullptr, mv.target_rect.left, mv.target_rect.top,
                       mv.target_rect.width, mv.target_rect.height,
                       flags) != FALSE) {
        ShowWindowAsync(hwnd, SW_SHOWMAXIMIZED);
        ++moved_count;
      }
      // UIPI / elevated target window failures are silently skipped.
    } else {
      if (IsZoomed(hwnd) != FALSE) {
        ShowWindowAsync(hwnd, SW_SHOWNORMAL);
      }
      if (SetWindowPos(hwnd, nullptr, mv.target_rect.left, mv.target_rect.top,
                       mv.target_rect.width, mv.target_rect.height,
                       flags) != FALSE) {
        ++moved_count;
      }
    }
  }

  if (moved_count > 0) {
    std::ostringstream oss;
    oss << "Snapback restored " << moved_count << "/" << moves.size()
        << " window(s) for device " << job.device_id;
    log(oss.str());
  }
#else
  (void)job;
#endif
}

void WindowSnapbackManager::log(std::string line) {
  LogCallback cb;
  {
    std::lock_guard<std::mutex> lock(log_mutex_);
    cb = log_cb_;
  }
  if (cb) {
    cb(std::move(line));
  }
}

}  // namespace deskmate::windows
