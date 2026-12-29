#include "capture_encoder_async.hpp"
#include "deskmate/platform/annex_b.hpp"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdio>

#ifdef _WIN32
#include <windows.h>
#include <objbase.h>
#endif

namespace deskmate::windows {

namespace capture_detail {

#ifdef _WIN32
void signal_win32_encoder_event(void* handle) {
  (void)SetEvent(handle);
}

bool wait_for_win32_encoder_events(std::span<void* const> handles,
                                   std::uint32_t timeout_ms) {
  const auto count = static_cast<DWORD>(handles.size());
  const DWORD result =
      WaitForMultipleObjects(count, handles.data(), FALSE, timeout_ms);
  return result - WAIT_OBJECT_0 < count;
}
#endif

bool finish_retired_mft_resources(MftEventLifecycle* lifecycle,
                                  std::chrono::milliseconds drain_timeout,
                                  const MftShutdownAction& action,
                                  const std::atomic<bool>* stopping) {
  if (lifecycle != nullptr) {
    lifecycle->request_close();
    if (!lifecycle->wait_drained(drain_timeout, stopping)) {
      return false;
    }
  }
  if (stopping != nullptr && stopping->load()) {
    return false;
  }
  action();
  return true;
}

MftReaper::MftReaper(std::chrono::milliseconds drain_timeout,
                     std::chrono::milliseconds retry_delay,
                     std::size_t max_retries,
                     std::chrono::milliseconds abandoned_poll_interval)
    : drain_timeout_(drain_timeout),
      retry_delay_(retry_delay),
      max_retries_(std::max<std::size_t>(1, max_retries)),
      abandoned_poll_interval_(
          abandoned_poll_interval.count() > 0
              ? abandoned_poll_interval
              : std::clamp(retry_delay * 2, std::chrono::milliseconds(10),
                           std::chrono::milliseconds(500))),
      sync_(std::make_shared<Sync>()) {}

MftReaper::~MftReaper() {
  {
    std::lock_guard lock(sync_->mutex);
    stopping_.store(true);
    if (active_) {
      active_->wake_drain_waiters();
    }
  }
  sync_->cv.notify_all();
  if (thread_.joinable()) {
    thread_.join();
  }
}

void MftReaper::retire(std::shared_ptr<MftEventLifecycle> lifecycle,
                        MftShutdownAction action) {
  {
    std::lock_guard lock(sync_->mutex);
    if (!thread_.joinable()) {
      thread_ = std::thread([this] { run(); });
    }
    queue_.push_back({std::move(lifecycle), std::move(action), 0});
  }
  sync_->cv.notify_all();
}

bool MftReaper::wait_until_idle(std::chrono::milliseconds timeout) {
  std::unique_lock lock(sync_->mutex);
  return sync_->cv.wait_for(lock, timeout, [this] {
    return queue_.empty() && !active_item_;
  });
}

MftReaper::Stats MftReaper::stats() const {
  std::lock_guard lock(sync_->mutex);
  Stats out;
  out.pending_count = queue_.size() + (active_item_ ? 1U : 0U);
  out.abandoned_count = abandoned_.size() + abandoned_checking_;
  out.reaped_count = reaped_count_;
  return out;
}

void MftReaper::try_reap_abandoned() {
  std::deque<Item> check;
  {
    std::lock_guard lock(sync_->mutex);
    if (abandoned_.empty() || stopping_.load()) {
      return;
    }
    check.swap(abandoned_);
    abandoned_checking_ = check.size();
  }
  std::deque<Item> still_abandoned;
  std::uint64_t reaped_here = 0;
  for (auto& item : check) {
    if (stopping_.load()) {
      still_abandoned.push_back(std::move(item));
      continue;
    }
    if (item.lifecycle == nullptr ||
        item.lifecycle->wait_drained(std::chrono::milliseconds(0),
                                     &stopping_)) {
      if (!stopping_.load()) {
        if (item.lifecycle != nullptr) {
          item.lifecycle->set_on_drained({});
        }
        if (item.action) {
          item.action();
        }
        item = {};
        ++reaped_here;
      } else {
        still_abandoned.push_back(std::move(item));
      }
    } else {
      still_abandoned.push_back(std::move(item));
    }
  }
  {
    std::lock_guard lock(sync_->mutex);
    abandoned_checking_ = 0;
    for (auto& item : still_abandoned) {
      abandoned_.push_back(std::move(item));
    }
    reaped_count_ += reaped_here;
    if (reaped_here > 0) {
      sync_->cv.notify_all();
    }
  }
}

void MftReaper::run() {
#ifdef _WIN32
  const HRESULT com_hr = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
#endif
  {
    std::unique_lock lock(sync_->mutex);
    while (!stopping_.load()) {
      if (queue_.empty() && !sync_->abandoned_wake) {
        if (abandoned_.empty()) {
          sync_->cv.wait(lock, [this] {
            return stopping_.load() || !queue_.empty() ||
                   sync_->abandoned_wake;
          });
        } else {
          sync_->cv.wait_for(lock, abandoned_poll_interval_, [this] {
            return stopping_.load() || !queue_.empty() ||
                   sync_->abandoned_wake;
          });
        }
      }
      if (stopping_.load()) {
        break;
      }
      if (queue_.empty()) {
        sync_->abandoned_wake = false;
        const bool check_abandoned = !abandoned_.empty();
        lock.unlock();
        if (check_abandoned) {
          try_reap_abandoned();
        }
        lock.lock();
        continue;
      }
      sync_->abandoned_wake = false;
      auto item = std::move(queue_.front());
      queue_.pop_front();
      active_item_ = true;
      active_ = item.lifecycle;
      lock.unlock();
      // Opportunistically reap any previously abandoned items whose callbacks
      // finally exited without blocking the live queue.
      try_reap_abandoned();
      const bool finished = finish_retired_mft_resources(
          item.lifecycle.get(), drain_timeout_, item.action, &stopping_);
      if (finished) {
        if (item.lifecycle != nullptr) {
          item.lifecycle->set_on_drained({});
        }
        item = {};
      }
      bool log_abandoned = false;
      std::size_t abandoned_attempts = 0;
      std::size_t pending_now = 0;
      std::size_t abandoned_now = 0;
      std::uint64_t reaped_now = 0;
      std::shared_ptr<MftEventLifecycle> abandoned_life;
      lock.lock();
      auto active = std::move(active_);
      active_item_ = false;
      if (finished) {
        ++reaped_count_;
      } else if (!stopping_.load()) {
        ++item.attempts;
        if (item.attempts >= max_retries_) {
          abandoned_attempts = item.attempts;
          abandoned_life = item.lifecycle;
          abandoned_.push_back(std::move(item));
          pending_now = queue_.size();
          abandoned_now = abandoned_.size() + abandoned_checking_;
          reaped_now = reaped_count_;
          log_abandoned = true;
        } else {
          queue_.push_back(std::move(item));
          sync_->cv.wait_for(lock, retry_delay_,
                             [this] { return stopping_.load(); });
        }
      }
      sync_->cv.notify_all();
      // Destroy any last COM-state reference outside the queue mutex.
      lock.unlock();
      if (log_abandoned) {
        if (abandoned_life != nullptr) {
          abandoned_life->set_on_drained(
              [weak = std::weak_ptr<Sync>(sync_)] {
                if (auto s = weak.lock()) {
                  {
                    std::lock_guard wlock(s->mutex);
                    s->abandoned_wake = true;
                  }
                  s->cv.notify_all();
                }
              });
        }
        std::fprintf(
            stderr,
            "[capture] MftReaper: abandoning stuck async MFT callback after "
            "%zu retries (pending=%zu, abandoned=%zu, reaped=%llu)\n",
            abandoned_attempts, pending_now, abandoned_now,
            static_cast<unsigned long long>(reaped_now));
      }
      abandoned_life.reset();
      active.reset();
      lock.lock();
    }
    std::deque<Item> remaining;
    remaining.swap(queue_);
    std::deque<Item> remaining_abandoned;
    remaining_abandoned.swap(abandoned_);
    lock.unlock();
    for (auto& item : remaining_abandoned) {
      if (item.lifecycle != nullptr) {
        item.lifecycle->set_on_drained({});
      }
    }
    // Stop waiting at process exit. RTWorkQ still owns any running callback,
    // whose state pins the generator, transform and DXGI device manager.
  }
#ifdef _WIN32
  if (SUCCEEDED(com_hr)) {
    CoUninitialize();
  }
#endif
}

std::shared_ptr<MftReaper> shared_global_mft_reaper() {
  static const auto reaper = std::make_shared<MftReaper>();
  return reaper;
}

}  // namespace capture_detail

MftReaperDiagnostics mft_reaper_diagnostics() {
  return capture_detail::shared_global_mft_reaper()->stats();
}

double resolve_effective_refresh_hz(double negotiated_hz,
                                    double fallback_hz) noexcept {
  if (negotiated_hz > 0.0) {
    return std::clamp(negotiated_hz, 1.0, 240.0);
  }
  return fallback_hz > 0.0 ? std::clamp(fallback_hz, 1.0, 240.0) : 60.0;
}

int resolve_advertised_refresh_hz(bool explicit_fallback,
                                  int fallback_hz) noexcept {
  if (explicit_fallback) {
    return fallback_hz > 0 ? fallback_hz : 60;
  }
  return 144;
}

int normalize_idle_fps_value(bool enabled, int idle_fps) noexcept {
  if (!enabled) {
    return kIdleFpsModeOff;
  }
  if (idle_fps == kIdleFpsModeAuto) {
    return kIdleFpsModeAuto;
  }
  if (idle_fps < 0) {
    return kIdleFpsModeMatchTarget;
  }
  return std::clamp(idle_fps, 1, 120);
}

const char* idle_fps_policy_mode_id(bool enabled, int idle_fps) noexcept {
  if (!enabled || idle_fps == kIdleFpsModeOff) {
    return "off";
  }
  if (idle_fps == kIdleFpsModeAuto) {
    return "auto";
  }
  if (idle_fps < 0) {
    return "match_target";
  }
  return "fixed";
}

double resolve_smart_idle_keepalive_hz(double effective_hz, bool enabled,
                                       int idle_fps,
                                       std::int64_t idle_elapsed_us) noexcept {
  if (!enabled || idle_fps == kIdleFpsModeOff) {
    return 0.0;
  }
  const double active_hz = std::clamp(effective_hz, 1.0, 240.0);
  if (idle_fps == kIdleFpsModeAuto) {
    if (idle_elapsed_us < 1'000'000LL) {
      return active_hz;
    }
    if (idle_elapsed_us < 5'000'000LL) {
      return std::min(active_hz, 30.0);
    }
    if (idle_elapsed_us < 30'000'000LL) {
      return std::min(active_hz, 10.0);
    }
    return std::min(active_hz, 2.0);
  }
  return idle_fps < 0
             ? active_hz
             : std::min(active_hz,
                        static_cast<double>(std::clamp(idle_fps, 1, 120)));
}

double resolve_idle_keepalive_hz(double effective_hz, bool enabled,
                                 int idle_fps) noexcept {
  return resolve_smart_idle_keepalive_hz(effective_hz, enabled, idle_fps, 0);
}

std::uint32_t compute_idle_acquire_wait_ms(std::int64_t now_us,
                                           std::int64_t next_idle_deadline_us,
                                           bool urgent_retry) noexcept {
  if (urgent_retry) {
    return 4U;
  }
  if (next_idle_deadline_us <= 0) {
    return 8U;
  }
  const std::int64_t remaining_us = next_idle_deadline_us - now_us;
  // Once inside the final ~4.5 ms before the deadline, let capture_loop()
  // finish the sleep on CREATE_WAITABLE_TIMER_HIGH_RESOLUTION and call
  // AcquireNextFrame(0), avoiding Windows 11 15.6 ms background coalescing.
  constexpr std::int64_t kHighResTailUs = 4'500;
  if (remaining_us <= kHighResTailUs) {
    return 0U;
  }
  return static_cast<std::uint32_t>(
      std::clamp<std::int64_t>((remaining_us - 3'500) / 1000, 1, 8));
}

FramePacer::FramePacer(double fps)
    : period_us_(std::llround(1'000'000.0 / std::clamp(fps, 1.0, 240.0))) {}

std::int64_t FramePacer::next_deadline_us(
    std::int64_t submitted_at_us) noexcept {
  if (next_deadline_us_ < 0 ||
      submitted_at_us - next_deadline_us_ >= period_us_) {
    next_deadline_us_ = submitted_at_us;
  }
  next_deadline_us_ += period_us_;
  return next_deadline_us_;
}

std::int64_t compute_min_frame_interval_us(double fps) noexcept {
  const std::int64_t frame_period_us =
      std::llround(1'000'000.0 / std::clamp(fps, 1.0, 240.0));
  return (frame_period_us * 92) / 100;
}

CapturePacingWaitDecision resolve_capture_wait_deadline_us(
    std::int64_t next_tick_us, std::int64_t last_submit_us,
    std::int64_t min_frame_interval_us, bool need_immediate) noexcept {
  if (next_tick_us <= 0) {
    return CapturePacingWaitDecision{0, false};
  }
  if (need_immediate || last_submit_us <= 0 || min_frame_interval_us <= 0) {
    return CapturePacingWaitDecision{next_tick_us, false};
  }
  const std::int64_t min_allowed_us = last_submit_us + min_frame_interval_us;
  if (min_allowed_us > next_tick_us) {
    return CapturePacingWaitDecision{min_allowed_us, true};
  }
  return CapturePacingWaitDecision{next_tick_us, false};
}

bool is_capture_min_interval_satisfied(
    std::int64_t now_us, std::int64_t last_submit_us,
    std::int64_t min_frame_interval_us) noexcept {
  return last_submit_us <= 0 || min_frame_interval_us <= 0 ||
         (now_us - last_submit_us) >= min_frame_interval_us;
}

bool record_capture_submit_result(std::int64_t& last_submit_us,
                                  std::int64_t attempt_us,
                                  bool submitted) noexcept {
  if (!submitted) {
    return false;
  }
  last_submit_us = attempt_us;
  return true;
}

std::uint32_t compute_target_bitrate_bps(int width, int height, int fps,
                                         bool hevc) noexcept {
  return compute_target_bitrate_bps(
      width, height, fps, hevc,
      deskmate::protocol::StreamQualityPreset::Standard, 0);
}

std::uint32_t compute_target_bitrate_bps(
    int width, int height, int fps, bool hevc,
    deskmate::protocol::StreamQualityPreset preset,
    std::uint16_t max_bitrate_mbps, bool usb_high_speed_cap) noexcept {
  if (max_bitrate_mbps > 0) {
    const std::int64_t manual_bps =
        static_cast<std::int64_t>(std::clamp<int>(max_bitrate_mbps, 5, 120)) *
        1'000'000LL;
    return static_cast<std::uint32_t>(manual_bps);
  }
  const double safe_w = static_cast<double>(std::max(1, width));
  const double safe_h = static_cast<double>(std::max(1, height));
  const double clamped_fps = static_cast<double>(std::clamp(fps, 1, 144));
  const double effective_fps =
      clamped_fps <= 60.0 ? clamped_fps : (60.0 + (clamped_fps - 60.0) * 0.5);
  const bool text_sharp =
      preset == deskmate::protocol::StreamQualityPreset::TextSharp;
  const double bpp =
      text_sharp ? (hevc ? 0.125 : 0.165) : (hevc ? 0.065 : 0.09);
  const double raw = safe_w * safe_h * effective_fps * bpp;
  const std::int64_t ceiling_bps =
      text_sharp ? (usb_high_speed_cap ? 36'000'000LL : 60'000'000LL)
                 : 24'000'000LL;
  const std::int64_t floor_bps = std::min<std::int64_t>(8'000'000LL, ceiling_bps);
  return static_cast<std::uint32_t>(
      std::clamp<std::int64_t>(std::llround(raw), floor_bps, ceiling_bps));
}

std::uint32_t compute_vbv_buffer_bytes(std::uint32_t target_bitrate_bps,
                                       bool usb_high_speed_cap) noexcept {
  // Keep single-frame burst safely below 64 * 12 KiB = 768 KiB (~600 KiB cap),
  // tightened to 300 KiB on verified USB 2.0 High-Speed links to prevent pipe
  // stalls during complex frame bursts.
  const std::uint32_t max_frame_burst_bytes =
      usb_high_speed_cap ? 300'000U : 600'000U;
  const std::uint32_t proportional =
      static_cast<std::uint32_t>(static_cast<std::uint64_t>(target_bitrate_bps) /
                                 32ULL);
  return std::clamp(proportional, 128'000U, max_frame_burst_bytes);
}

std::pair<std::uint16_t, std::uint16_t> compute_mirror_output_size(
    int source_w, int source_h, int max_w, int max_h) noexcept {
  if (source_w < 2 || source_h < 2) {
    return {1920, 1080};
  }
  const int box_w = max_w >= 2 ? max_w : source_w;
  const int box_h = max_h >= 2 ? max_h : source_h;
  const double scale =
      std::min({1.0, static_cast<double>(box_w) / static_cast<double>(source_w),
                static_cast<double>(box_h) / static_cast<double>(source_h)});
  int out_w = std::max(2, static_cast<int>(std::floor(source_w * scale)) & ~1);
  int out_h = std::max(2, static_cast<int>(std::floor(source_h * scale)) & ~1);
  if (out_w > box_w) out_w = std::max(2, box_w & ~1);
  if (out_h > box_h) out_h = std::max(2, box_h & ~1);
  return {static_cast<std::uint16_t>(out_w),
          static_cast<std::uint16_t>(out_h)};
}

ScaledCursorMetrics compute_scaled_cursor_metrics(
    int icon_width, int icon_height, int hotspot_x, int hotspot_y,
    int system_dpi, int monitor_dpi, int max_patch_size) noexcept {
  const int base_w = std::max(1, icon_width);
  const int base_h = std::max(1, icon_height);
  const int sys_dpi = std::clamp(system_dpi > 0 ? system_dpi : 96, 48, 576);
  const int mon_dpi = std::clamp(monitor_dpi > 0 ? monitor_dpi : 96, 48, 576);
  const int limit = std::max(32, max_patch_size);
  const double scale =
      static_cast<double>(mon_dpi) / static_cast<double>(sys_dpi);
  int dst_w = std::max(1, static_cast<int>(std::lround(base_w * scale)));
  int dst_h = std::max(1, static_cast<int>(std::lround(base_h * scale)));
  if (dst_w > limit || dst_h > limit) {
    const double fit = std::min(static_cast<double>(limit) / dst_w,
                                static_cast<double>(limit) / dst_h);
    dst_w = std::max(1, static_cast<int>(std::lround(dst_w * fit)));
    dst_h = std::max(1, static_cast<int>(std::lround(dst_h * fit)));
  }
  const int hs_x = std::clamp(
      static_cast<int>(
          std::lround(static_cast<double>(hotspot_x) * dst_w / base_w)),
      0, dst_w - 1);
  const int hs_y = std::clamp(
      static_cast<int>(
          std::lround(static_cast<double>(hotspot_y) * dst_h / base_h)),
      0, dst_h - 1);
  return ScaledCursorMetrics{dst_w, dst_h, hs_x, hs_y};
}

bool annex_b_has_vcl_nal(std::span<const std::uint8_t> annex_b,
                         bool hevc) noexcept {
  for (const auto& unit : deskmate::platform::split_annex_b(annex_b)) {
    if (unit.size == 0) {
      continue;
    }
    const std::uint8_t header = annex_b[unit.offset];
    if (hevc) {
      const std::uint8_t type =
          static_cast<std::uint8_t>((header >> 1U) & 0x3FU);
      if (type <= 31U) {
        return true;
      }
    } else {
      const std::uint8_t type = static_cast<std::uint8_t>(header & 0x1FU);
      if (type >= 1U && type <= 5U) {
        return true;
      }
    }
  }
  return false;
}

std::string format_duplication_failure_reason(std::uint32_t hr) {
  switch (hr) {
    case 0x887A0022U:  // DXGI_ERROR_NOT_CURRENTLY_AVAILABLE
      return "not_currently_available";
    case 0x887A0026U:  // DXGI_ERROR_ACCESS_LOST
      return "access_lost";
    case 0x887A0001U:  // DXGI_ERROR_INVALID_CALL
      return "invalid_call";
    case 0x80070005U:  // E_ACCESSDENIED
      return "access_denied";
    case 0x887A0004U:  // DXGI_ERROR_UNSUPPORTED
      return "unsupported";
    case 0x887A0027U:  // DXGI_ERROR_SESSION_DISCONNECTED
      return "session_disconnected";
    case 0x887A0005U:  // DXGI_ERROR_DEVICE_REMOVED
      return "device_removed";
    case 0x887A0007U:  // DXGI_ERROR_DEVICE_RESET
      return "device_reset";
    case 0x80070057U:  // E_INVALIDARG
      return "invalid_arg";
    default:
      return "other";
  }
}

const char* capture_backend_name(CaptureBackend backend) noexcept {
  switch (backend) {
    case CaptureBackend::Dxgi1:
      return "dxgi1";
    case CaptureBackend::Dxgi0:
      return "dxgi0";
    case CaptureBackend::Wgc:
      return "wgc";
    case CaptureBackend::Gdi:
      return "gdi";
  }
  return "unknown";
}

std::string format_acquire_diagnostics(CaptureBackend backend,
                                       std::uint32_t last_acquire_hr,
                                       const AcquireFailureCounts& counts) {
  char buf[160]{};
  std::snprintf(buf, sizeof(buf),
                "backend=%s lastAcquireHr=0x%08lX "
                "acqFail{al=%llu,ic=%llu,ad=%llu,ot=%llu}",
                capture_backend_name(backend),
                static_cast<unsigned long>(last_acquire_hr),
                static_cast<unsigned long long>(counts.access_lost),
                static_cast<unsigned long long>(counts.invalid_call),
                static_cast<unsigned long long>(counts.access_denied),
                static_cast<unsigned long long>(counts.other));
  return buf;
}

std::string format_strict_no_present_hint(std::uint64_t dupl_lost_count,
                                          bool non_primary_adapter) {
  std::string out(kStrictVirtualNoPresentHint);
  if (dupl_lost_count >= 5U && non_primary_adapter) {
    out += "；";
    out += kOptimusHybridGpuHint;
  }
  return out;
}

bool validate_strict_wgc_target(
    const std::vector<MonitorInfo>& monitors,
    const std::optional<DisplayPathAddress>& strict_target,
    std::uintptr_t active_monitor_handle, std::string_view active_device_name,
    bool item_closed) noexcept {
  if (!strict_target.has_value()) {
    return true;
  }
  if (item_closed || active_monitor_handle == 0) {
    return false;
  }
  const MonitorInfo* source =
      resolve_strict_virtual_capture_source(monitors, *strict_target);
  if (source == nullptr || !source->independent_virtual_source ||
      source->handle != active_monitor_handle) {
    return false;
  }
  if (!active_device_name.empty()) {
    if (source->name.size() != active_device_name.size()) {
      return false;
    }
    for (std::size_t i = 0; i < source->name.size(); ++i) {
      const unsigned char a = static_cast<unsigned char>(source->name[i]);
      const unsigned char b = static_cast<unsigned char>(active_device_name[i]);
      if (std::tolower(a) != std::tolower(b)) {
        return false;
      }
    }
  }
  return true;
}

std::string describe_windows_os_version() {
#ifdef _WIN32
  using RtlGetVersionFn = LONG(WINAPI*)(OSVERSIONINFOEXW*);
  HMODULE ntdll = GetModuleHandleW(L"ntdll.dll");
  if (ntdll != nullptr) {
    auto fn = reinterpret_cast<RtlGetVersionFn>(
        reinterpret_cast<void*>(GetProcAddress(ntdll, "RtlGetVersion")));
    if (fn != nullptr) {
      OSVERSIONINFOEXW info{};
      info.dwOSVersionInfoSize = sizeof(info);
      if (fn(&info) == 0) {
        const char* marketing =
            (info.dwMajorVersion == 10 && info.dwBuildNumber >= 22000)
                ? "Windows 11"
                : (info.dwMajorVersion == 10 ? "Windows 10" : "Windows");
        char buf[96]{};
        std::snprintf(buf, sizeof(buf), "%s %lu.%lu.%lu", marketing,
                      static_cast<unsigned long>(info.dwMajorVersion),
                      static_cast<unsigned long>(info.dwMinorVersion),
                      static_cast<unsigned long>(info.dwBuildNumber));
        return buf;
      }
    }
  }
  return "Windows (version unknown)";
#else
  return "non-Windows";
#endif
}

}  // namespace deskmate::windows
