#include "deskmate/windows/host_controller.hpp"
#include "deskmate/windows/host_session.hpp"
#include "deskmate/windows/studio_ui_model.hpp"

#include "deskmate/platform/connection_diagnostics.hpp"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <ctime>
#include <sstream>

#ifdef _WIN32
#include <windows.h>
#include <mmsystem.h>  // must follow windows.h for DWORD/DECLARE_HANDLE
#endif

namespace deskmate::windows {
namespace {

constexpr std::size_t kMaxLogLines = 200;

#ifdef _WIN32
void configure_realtime_process() {
  PROCESS_POWER_THROTTLING_STATE throttle{};
  throttle.Version = PROCESS_POWER_THROTTLING_CURRENT_VERSION;
  throttle.ControlMask = PROCESS_POWER_THROTTLING_IGNORE_TIMER_RESOLUTION |
                         PROCESS_POWER_THROTTLING_EXECUTION_SPEED;
  throttle.StateMask = 0;
  (void)SetProcessInformation(GetCurrentProcess(), ProcessPowerThrottling,
                              &throttle, sizeof(throttle));
}
#endif

std::string detect_local_host_name() {
#ifdef _WIN32
  wchar_t buf[MAX_COMPUTERNAME_LENGTH + 1]{};
  DWORD len = MAX_COMPUTERNAME_LENGTH + 1;
  if (GetComputerNameW(buf, &len) && len > 0) {
    const int utf8_len = WideCharToMultiByte(
        CP_UTF8, 0, buf, static_cast<int>(len), nullptr, 0, nullptr, nullptr);
    if (utf8_len > 0) {
      std::string out(static_cast<std::size_t>(utf8_len), '\0');
      WideCharToMultiByte(CP_UTF8, 0, buf, static_cast<int>(len), out.data(),
                          utf8_len, nullptr, nullptr);
      return out;
    }
  }
#endif
  return "Windows";
}

std::string state_badge_for(const std::string& state, bool streaming,
                            const std::string& err, bool is_lan,
                            deskmate::protocol::WorkMode work_mode) {
  if (!err.empty()) {
    return "出错";
  }
  if (state == "streaming" &&
      work_mode == deskmate::protocol::WorkMode::KeyboardTrackpad) {
    return "键盘与触控板";
  }
  if (state == "streaming" &&
      work_mode == deskmate::protocol::WorkMode::DrawingTablet) {
    return "数位板";
  }
  if (streaming) {
    return "会话已建立";
  }
  if (state == "awaiting_ready" || state == "awaiting_committed") {
    return "协商中";
  }
  if (state == "awaiting_client_hello" || state.rfind("awaiting_", 0) == 0 ||
      state == "paused") {
    return is_lan ? "局域网已连接" : "USB 已连接";
  }
  return is_lan ? "局域网已连接" : "USB 已连接";
}

}  // namespace

HostController::HostController(HostOptions options, std::string settings_path)
    : options_(options), store_(std::move(settings_path)) {
#ifdef _WIN32
  configure_realtime_process();
#endif
  const auto& prefs = store_.prefs();
  auto_virtual_display_ =
      options_.auto_match ? prefs.auto_virtual_display : false;
  idle_fps_policy_enabled_.store(prefs.idle_fps_policy_enabled,
                                 std::memory_order_relaxed);
  idle_fps_.store(prefs.idle_fps, std::memory_order_relaxed);
  if (const auto preset = normalize_performance_preset_id(prefs.performance_preset);
      preset.has_value()) {
    global_performance_preset_ = *preset;
  }
  default_position_ = prefs.default_position;
  default_virtual_scale_percent_ = prefs.default_virtual_scale_percent;
  allow_input_ = prefs.allow_input;
  clipboard_sync_enabled_.store(prefs.clipboard_sync_enabled,
                                std::memory_order_relaxed);
  touch_mode_ = prefs.touch_input_mode;
  touch_mode_atomic_.store(touch_mode_, std::memory_order_relaxed);
  multi_finger_gesture_mode_ = prefs.multi_finger_gesture_mode;
  game_touch_multi_finger_gestures_ = prefs.game_touch_multi_finger_gestures;
  audio_target_device_ids_ = prefs.audio_target_device_ids;
  audio_mute_host_ = prefs.audio_mute_host;
  auto_switch_default_input_for_virtual_mic_ =
      prefs.auto_switch_default_input_for_virtual_mic;
  auto_start_service_ = prefs.auto_start_service;
  auto_connect_on_plug_.store(prefs.auto_connect_on_plug,
                              std::memory_order_relaxed);
  lan_service_enabled_.store(prefs.lan_service_enabled,
                             std::memory_order_relaxed);
  lan_tcp_port_ = prefs.lan_tcp_port;
  lan_transport_preference_ = prefs.lan_transport_preference;
  ui_theme_mode_ = normalize_theme_mode(prefs.ui_theme_mode);
  ui_accent_preset_ = normalize_accent_preset(prefs.ui_accent_preset);
  ui_accent_custom_hex_ = normalize_hex_color(prefs.ui_accent_custom_hex, "#F5B82E");
  ui_reduce_motion_ = prefs.ui_reduce_motion;
  ui_sidebar_collapsed_ = prefs.ui_sidebar_collapsed;
  perf_window_pinned_ = prefs.perf_window_pinned;
  perf_window_compact_ = prefs.perf_window_compact;
  perf_window_details_expanded_ = prefs.perf_window_details_expanded;
  perf_window_has_pos_ = prefs.perf_window_has_pos;
  perf_window_x_ = prefs.perf_window_x;
  perf_window_y_ = prefs.perf_window_y;
  updater_.set_preferences(prefs.auto_check_updates, prefs.update_mirror_prefix);
  updater_.set_skip_and_notification_state(prefs.skipped_update_version,
                                           prefs.last_notified_update_version);
  window_snapback_enabled_ = prefs.window_snapback_enabled;
  window_snapback_.set_storage_path(
      WindowSnapbackManager::default_storage_path_for_settings(store_.path()));
  window_snapback_.set_enabled(window_snapback_enabled_);
  window_snapback_.set_log_callback(
      [this](std::string msg) { append_log(std::move(msg)); });

#ifdef _WIN32
  hevc_available_ = options_.codec_explicit
                        ? options_.hevc
                        : (options_.hevc && probe_hevc_encoder_available());
  hevc_main10_available_ =
      (hevc_available_ && !options_.dry_run)
          ? probe_hevc_main10_hardware_available()
          : false;
#else
  hevc_available_ = options_.hevc;
  hevc_main10_available_ = false;
#endif
  auto probe_sink = make_win32_touch_sink();
  native_touch_available_ = probe_sink && probe_sink->native_touch_available();
  is_elevated_ = is_current_process_elevated();
  uipi_guard_.set_self_elevated(is_elevated_);
  relaunch_lifecycle_ = std::make_shared<RelaunchLifecycle>();
  relaunch_lifecycle_->owner = this;
  {
    auto lifecycle = relaunch_lifecycle_;
    UpdateManagerCallbacks cbs;
    cbs.on_state_change = [lifecycle]() {
      std::function<void()> cb;
      {
        std::lock_guard life_lock(lifecycle->mutex);
        if (!lifecycle->alive || lifecycle->owner == nullptr) {
          return;
        }
        HostController* owner = lifecycle->owner;
        std::lock_guard cb_lock(owner->update_ui_cb_mutex_);
        cb = owner->update_ui_cb_;
      }
      if (cb) {
        cb();
      }
    };
    cbs.on_check_completed = [lifecycle](bool manual, bool succeeded) {
      std::lock_guard life_lock(lifecycle->mutex);
      if (!lifecycle->alive || lifecycle->owner == nullptr) {
        return;
      }
      HostController* owner = lifecycle->owner;
      const auto now_s = std::chrono::duration_cast<std::chrono::seconds>(
                             std::chrono::steady_clock::now().time_since_epoch())
                             .count();
      {
        std::lock_guard sched_lock(owner->update_sched_mutex_);
        owner->update_scheduler_.record_result(manual, succeeded, now_s);
        owner->update_sched_wakeup_ = true;
      }
      owner->update_sched_cv_.notify_all();
    };
    cbs.on_skipped_version_cleared = [lifecycle]() {
      std::lock_guard life_lock(lifecycle->mutex);
      if (!lifecycle->alive || lifecycle->owner == nullptr) {
        return;
      }
      HostController* owner = lifecycle->owner;
      std::lock_guard lock(owner->mutex_);
      if (!owner->store_.prefs().skipped_update_version.empty()) {
        owner->store_.prefs().skipped_update_version.clear();
        owner->store_.save();
      }
    };
    updater_.set_callbacks(std::move(cbs));
  }

  startup_status_ = startup_manager_.current_status();
  {
    const auto vm_status = VirtualMicOutput::probe_vbcable();
    std::lock_guard lock(mutex_);
    vbcable_installed_ = vm_status.installed;
    vbcable_device_name_ = vm_status.device_name;
    vbcable_status_detail_ = vm_status.detail;
    refresh_monitors_locked();
    if (!prefs.preferred_monitor_name.empty()) {
      for (const auto& m : monitors_) {
        if (m.name == prefs.preferred_monitor_name) {
          selected_monitor_ = m.handle;
          break;
        }
      }
    }
    if (selected_monitor_ == 0 && !monitors_.empty()) {
      for (const auto& m : monitors_) {
        if (!m.primary) {
          selected_monitor_ = m.handle;
          break;
        }
      }
      if (selected_monitor_ == 0) {
        selected_monitor_ = monitors_.front().handle;
      }
    }
    for (const auto& monitor : monitors_) {
      if (monitor.handle == selected_monitor_) {
        manual_monitor_selection_ = monitor;
        break;
      }
    }
  }
  touch_bar_.set_spectrum_interest_callback([this] { sync_audio_capture(); });
  touch_bar_.set_clipboard_write_callback([this](const std::string& utf8) {
    handle_remote_clipboard_text(utf8);
  });
}

HostController::~HostController() {
  stop();
  window_snapback_.set_log_callback(nullptr);
  window_snapback_.shutdown();
}

void HostController::start() {
  {
    std::lock_guard lock(mutex_);
    if (started_) {
      return;
    }
    started_ = true;
  }
  append_log("DeskMate Windows Host 启动");
  updater_.refresh_legacy_artifacts();
  if (auto_start_service_ || options_.dry_run || options_.headless) {
    start_service_internal();
  }
  if (!options_.dry_run) {
    start_update_scheduler();
  }
}

void HostController::stop() {
  if (relaunch_lifecycle_ != nullptr) {
    std::lock_guard life_lock(relaunch_lifecycle_->mutex);
    relaunch_lifecycle_->alive = false;
    relaunch_lifecycle_->owner = nullptr;
  }
  updater_.set_callbacks({});
  stop_update_scheduler();
  bool was_started = false;
  {
    std::lock_guard lock(mutex_);
    uipi_relaunch_in_progress_ = false;
    uipi_relaunch_active_.store(
        uipi_relaunch_in_progress_ || elevated_restart_requested_,
        std::memory_order_release);
    was_started = started_;
    started_ = false;
  }
  if (was_started) {
    stop_service_internal();
    touch_bar_.stop();
  }
  window_snapback_.set_log_callback(nullptr);
  window_snapback_.shutdown();
}

void HostController::start_service_internal() {
  invalidate_vdd_status();
  {
    std::lock_guard lock(mutex_);
    if (service_running_) {
      return;
    }
    service_running_ = true;
    discovery_error_.clear();
    driver_missing_ = false;
    driver_hint_.clear();
    port_busy_error_ = false;
    consecutive_aoa_protocol_failures_ = 0;
    suspected_non_aoa_label_.clear();
    waiting_since_ = {};
    uipi_relaunch_message_.clear();
    uipi_relaunch_message_until_ = {};
    refresh_monitors_locked();
  }
  {
    std::lock_guard ulock(uipi_mutex_);
    uipi_guard_.reset_session();
  }

  if (options_.dry_run) {
    auto capture = make_capture_encoder();
    CaptureOptions cap_opts;
    cap_opts.idle_fps_policy_enabled =
        idle_fps_policy_enabled_.load(std::memory_order_acquire);
    cap_opts.idle_fps = idle_fps_.load(std::memory_order_acquire);
    cap_opts.width = options_.width;
    cap_opts.height = options_.height;
    cap_opts.refresh_hz = options_.refresh_hz;
    cap_opts.hevc = hevc_available_;
    {
      std::lock_guard lock(mutex_);
      cap_opts.monitor_handle = selected_monitor_;
      for (const auto& m : monitors_) {
        if (m.handle == selected_monitor_) {
          cap_opts.monitor_device_name = m.name;
          cap_opts.monitor_adapter_low = m.adapter_low;
          cap_opts.monitor_adapter_high = m.adapter_high;
          cap_opts.monitor_target_id = m.target_id;
          break;
        }
      }
    }
    std::string err;
    if (!capture->start(
            cap_opts, [](EncodedAccessUnit) {},
            [this](std::string msg) {
              std::lock_guard lock(mutex_);
              dry_run_error_ = std::move(msg);
            },
            err)) {
      std::lock_guard lock(mutex_);
      dry_run_error_ = err;
      append_log("[dry-run] 采集启动失败: " + err);
    } else {
      capture->set_idle_fps_policy(
          idle_fps_policy_enabled_.load(std::memory_order_acquire),
          idle_fps_.load(std::memory_order_acquire));
      std::lock_guard lock(mutex_);
      dry_run_capture_ = std::move(capture);
      dry_run_error_.clear();
      append_log("[dry-run] 本地采集测试已启动");
    }
    return;
  }

  auto disc = std::make_shared<LibusbAoaDiscovery>();
  disc->set_log_callback([this](std::string msg) { append_log(msg); });
  if (!disc->initialized()) {
    {
      std::lock_guard lock(mutex_);
      discovery_error_ = disc->last_error();
      append_log("[discovery] 初始化失败: " + discovery_error_);
    }
    start_lan_services();
    return;
  }
  const bool usbdk_on = disc->using_usbdk();
  {
    std::lock_guard lock(mutex_);
    discovery_ = std::move(disc);
  }
  discovery_stop_.store(false, std::memory_order_release);
  discovery_reload_requested_.store(false, std::memory_order_release);
  discovery_thread_ = std::thread([this] { discovery_loop(); });
  append_log(std::string("[service] USB AOA 发现服务已启动（后端=") +
             (usbdk_on ? "WinUSB+UsbDk兜底）" : "WinUSB）"));
  start_lan_services();
}

void HostController::stop_service_internal() {
  stop_lan_services();
  stop_audio_capture();
  clear_all_mic_ownership(false);
  invalidate_vdd_status();
  discovery_stop_.store(true, std::memory_order_release);
  {
    std::lock_guard lock(discovery_mutex_);
    discovery_wakeup_ = true;
  }
  discovery_cv_.notify_all();
  if (discovery_thread_.joinable()) {
    discovery_thread_.join();
  }

  std::unique_ptr<CaptureEncoder> dry_cap;
  std::vector<std::shared_ptr<LinkChannel>> all;
  {
    std::lock_guard lock(mutex_);
    service_running_ = false;
    selected_link_id_ = 0;
    dry_cap = std::move(dry_run_capture_);
    for (auto& [id, ch] : channels_) {
      (void)id;
      all.push_back(ch);
    }
    for (auto& ch : standby_channels_) {
      all.push_back(ch);
    }
    for (auto& ch : finished_channels_) {
      all.push_back(ch);
    }
    channels_.clear();
    standby_channels_.clear();
    finished_channels_.clear();
    online_device_ids_.clear();
    pending_connect_devices_.clear();
    manual_connect_allow_until_.clear();
    manually_disconnected_ids_.clear();
    manually_disconnected_names_.clear();
    passively_disconnected_reasons_.clear();
    discovery_error_.clear();
    port_busy_error_ = false;
    has_enumerated_mobile_or_accessory_ = false;
    has_pnp_aoa_node_ = false;
    consecutive_aoa_protocol_failures_ = 0;
    suspected_non_aoa_label_.clear();
    waiting_since_ = {};
  }
  if (dry_cap != nullptr) {
    dry_cap->stop();
  }

  for (auto& ch : all) {
    ch->stop_requested.store(true, std::memory_order_release);
    ch->capture_sync.request_stop();
    wake_channel(ch);
    if (ch->session != nullptr) {
      ch->session->stop();
    }
  }
  for (auto& ch : all) {
    if (ch->worker.joinable()) {
      ch->worker.join();
    }
    ch->capture_sync.stop_and_join();
    stop_capture_for_channel(ch);
    release_virtual_display_for_channel(ch);
    if (ch->session != nullptr) {
      ch->session->close_transport();
    }
    if (ch->injector != nullptr) {
      ch->injector->reset();
    }
    touch_bar_.on_link_disconnected(ch->link_id);
  }
  window_snapback_.cancel_all();
  std::string vdd_log;
  vdd_.destroy_all(vdd_log);
  if (!vdd_log.empty()) {
    append_log(vdd_log);
  }
  invalidate_vdd_status();
  std::shared_ptr<LibusbAoaDiscovery> old_disc;
  {
    std::lock_guard lock(mutex_);
    old_disc = std::move(discovery_);
  }
  old_disc.reset();
  update_power_assertion();
  append_log("[service] USB AOA 服务已停止");
}

std::shared_ptr<LibusbAoaDiscovery> HostController::snapshot_discovery() const {
  std::lock_guard lock(mutex_);
  return discovery_;
}

void HostController::release_virtual_display_for_channel(
    const std::shared_ptr<LinkChannel>& ch, std::string_view removed_message) {
  vdd_.release_borrowed_target(ch->link_id);
  if (!vdd_.has_managed_display(ch->link_id)) {
    std::lock_guard lock(mutex_);
    ch->owns_virtual_display = false;
    return;
  }
  capture_snapback_before_destroy_unlocked(ch);
  window_snapback_.cancel_for_link(ch->link_id);

  std::string cleanup_log;
  const auto result = vdd_.destroy_display(ch->link_id, cleanup_log);
  invalidate_vdd_status();
  {
    std::lock_guard lock(mutex_);
    ch->display_binding_ready = false;
    ch->snapback_restored_for_display = false;
    if (result != VirtualDisplayDestroyResult::Retained) {
      ch->owns_virtual_display = false;
    }
  }
  const std::string prefix = "[link " + std::to_string(ch->link_id) + "] ";
  if (result == VirtualDisplayDestroyResult::Retained) {
    append_log(prefix + cleanup_log);
  } else if (result == VirtualDisplayDestroyResult::Removed &&
             !removed_message.empty()) {
    append_log(prefix + std::string(removed_message));
  }
}

void HostController::capture_snapback_before_destroy_unlocked(
    const std::shared_ptr<LinkChannel>& ch) {
  if (ch == nullptr) {
    return;
  }
  std::string device_id;
  std::uintptr_t monitor_handle = 0;
  SnapbackRect monitor_rect{};
  {
    std::lock_guard lock(mutex_);
    if (ch->device_id.empty() || ch->monitor_handle == 0 ||
        ch->capture_work_mode !=
            deskmate::protocol::WorkMode::ExtendedDisplay) {
      return;
    }
    device_id = ch->device_id;
    monitor_handle = ch->monitor_handle;
    for (const auto& m : monitors_) {
      if (m.handle == monitor_handle) {
        monitor_rect = SnapbackRect{m.left, m.top, m.width, m.height};
        break;
      }
    }
  }
  window_snapback_.capture_before_destroy(device_id, monitor_handle,
                                          monitor_rect);
}

void HostController::append_log(const std::string& line) {
  std::string stamped = line;
  if (!line.empty()) {
    const auto now = std::chrono::system_clock::now();
    const auto ms =
        std::chrono::duration_cast<std::chrono::milliseconds>(
            now.time_since_epoch())
            .count() %
        1000;
    const std::time_t tt = std::chrono::system_clock::to_time_t(now);
    std::tm tm_val{};
#ifdef _WIN32
    localtime_s(&tm_val, &tt);
#else
    localtime_r(&tt, &tm_val);
#endif
    char prefix[24]{};
    std::snprintf(prefix, sizeof(prefix), "%02d:%02d:%02d.%03lld ",
                  tm_val.tm_hour, tm_val.tm_min, tm_val.tm_sec,
                  static_cast<long long>(ms));
    stamped = std::string(prefix) + line;
  }
  std::lock_guard lock(log_mutex_);
  if (logs_.size() >= kMaxLogLines) {
    logs_.pop_front();
  }
  logs_.push_back(stamped);
  if (options_.headless) {
    std::fprintf(stderr, "%s\n", stamped.c_str());
  }
}

void HostController::update_power_assertion() {
#ifdef _WIN32
  bool any_streaming = false;
  {
    std::lock_guard lock(mutex_);
    if (dry_run_capture_ != nullptr) {
      any_streaming = true;
    }
    for (const auto& [id, ch] : channels_) {
      (void)id;
      if (ch->capture != nullptr ||
          (ch->session != nullptr &&
           ch->session->state() ==
               deskmate::protocol::SessionState::Streaming)) {
        any_streaming = true;
        break;
      }
    }
    if (any_streaming == power_boost_active_) {
      return;
    }
    power_boost_active_ = any_streaming;
  }
  auto set_process_streaming_timer_qos = [](bool enable) {
    struct Win32PowerThrottlingState {
      ULONG version;
      ULONG control_mask;
      ULONG state_mask;
    };
    using SetProcessInfoFn = BOOL(WINAPI*)(HANDLE, UINT, PVOID, ULONG);
    static const auto set_proc_info = reinterpret_cast<SetProcessInfoFn>(
        GetProcAddress(GetModuleHandleW(L"kernel32.dll"),
                       "SetProcessInformation"));
    if (set_proc_info == nullptr) {
      return;
    }
    // ProcessPowerThrottling (4): disable EXECUTION_SPEED (0x1) and
    // IGNORE_TIMER_RESOLUTION (0x4) while streaming so Windows 11 keeps 1 ms
    // timer granularity even when DeskMate is in the background or tray.
    Win32PowerThrottlingState state{1U, enable ? (0x1U | 0x4U) : 0U, 0U};
    (void)set_proc_info(GetCurrentProcess(), 4U, &state, sizeof(state));
  };
  auto set_nt_timer_resolution = [](bool enable) {
    using NtSetTimerResolutionFn = LONG(WINAPI*)(ULONG, BOOLEAN, PULONG);
    static const auto nt_set_timer_res =
        reinterpret_cast<NtSetTimerResolutionFn>(GetProcAddress(
            GetModuleHandleW(L"ntdll.dll"), "NtSetTimerResolution"));
    if (nt_set_timer_res == nullptr) {
      return;
    }
    ULONG actual_res = 0;
    (void)nt_set_timer_res(5000U, enable ? TRUE : FALSE, &actual_res);
  };
  if (any_streaming) {
    (void)SetPriorityClass(GetCurrentProcess(), HIGH_PRIORITY_CLASS);
    SetThreadExecutionState(ES_CONTINUOUS | ES_SYSTEM_REQUIRED |
                            ES_DISPLAY_REQUIRED);
    timeBeginPeriod(1);
    set_nt_timer_resolution(true);
    set_process_streaming_timer_qos(true);
  } else {
    set_process_streaming_timer_qos(false);
    set_nt_timer_resolution(false);
    timeEndPeriod(1);
    SetThreadExecutionState(ES_CONTINUOUS);
    (void)SetPriorityClass(GetCurrentProcess(), NORMAL_PRIORITY_CLASS);
  }
#endif
}

void HostController::wake_channel(const std::shared_ptr<LinkChannel>& ch) {
  signal_channel(ch);
}

void HostController::signal_channel(const std::shared_ptr<LinkChannel>& ch) {
  std::lock_guard lock(ch->wake_mutex);
#ifdef _WIN32
  if (ch->wake_event != nullptr) {
    (void)SetEvent(ch->wake_event);
  }
#endif
  ch->wake_cv.notify_all();
}

VirtualDisplayStatus HostController::vdd_status_cached(bool force_refresh) {
  // Cache VDD probe for 5 min; invalidate_vdd_status() refreshes on demand
  // whenever displays are created, destroyed, or explicitly refreshed.
  constexpr auto kTtl = std::chrono::seconds(300);
  {
    std::lock_guard lock(vdd_status_mutex_);
    const auto now = std::chrono::steady_clock::now();
    if (!force_refresh && vdd_status_valid_ &&
        now - vdd_status_fetched_at_ < kTtl) {
      return cached_vdd_status_;
    }
  }
  // Probe outside the cache lock: it enumerates monitors and opens the VDD
  // device interface, which can block for tens of milliseconds.
  VirtualDisplayStatus status = vdd_.probe_status();
  {
    std::lock_guard lock(vdd_status_mutex_);
    cached_vdd_status_ = status;
    vdd_status_valid_ = true;
    vdd_status_fetched_at_ = std::chrono::steady_clock::now();
  }
  return status;
}

void HostController::invalidate_vdd_status() {
  std::lock_guard lock(vdd_status_mutex_);
  vdd_status_valid_ = false;
}

HostUiState HostController::snapshot_ui_state() {
  const VirtualDisplayStatus vdd_status = vdd_status_cached(false);
  HostUiState view;
  static const std::string kHostName = detect_local_host_name();
  view.host_name = kHostName;
  std::unique_lock lock(mutex_);

  view.vdd_installed = vdd_status.driver_installed;
  view.vdd_backend_name = vdd_status.backend_name;
  view.vdd_status_detail = vdd_status.detail;
  view.vbcable_installed = vbcable_installed_;
  view.vbcable_device_name = vbcable_device_name_;
  view.vbcable_status_detail = vbcable_status_detail_;
  view.auto_switch_default_input_for_virtual_mic =
      auto_switch_default_input_for_virtual_mic_;

  view.service_running = service_running_;
  view.auto_start_service = auto_start_service_;
  view.auto_connect_on_plug =
      auto_connect_on_plug_.load(std::memory_order_acquire);
  view.ui_theme_mode = ui_theme_mode_;
  view.ui_accent_preset = ui_accent_preset_;
  view.ui_accent_custom_hex = ui_accent_custom_hex_;
  view.ui_reduce_motion = ui_reduce_motion_;
  view.ui_sidebar_collapsed = ui_sidebar_collapsed_;
  view.perf_window_pinned = perf_window_pinned_;
  view.perf_window_compact = perf_window_compact_;
  view.perf_window_details_expanded = perf_window_details_expanded_;
  view.perf_window_has_pos = perf_window_has_pos_;
  view.perf_window_x = perf_window_x_;
  view.perf_window_y = perf_window_y_;
  view.launch_at_login = startup_status_.launch_at_login_enabled;
  view.startup_summary = startup_status_.status_description;
  view.startup_error = startup_status_.error_message;
  view.paired_devices = store_.prefs().paired_devices;
  view.pending_connect_devices = pending_connect_devices_;
  view.online_device_ids = online_device_ids_;
  view.blocked_device_names = blocked_device_names_;
  view.blocked_device_name =
      blocked_device_names_.empty() ? std::string{}
                                    : blocked_device_names_.front();
  view.manually_disconnected_device_ids = manually_disconnected_ids_;
  for (const auto& id : manually_disconnected_ids_) {
    const auto name_it = manually_disconnected_names_.find(id);
    std::string name = (name_it != manually_disconnected_names_.end() &&
                        !name_it->second.empty())
                           ? name_it->second
                           : store_.display_name_for(id);
    view.manually_disconnected_device_names.push_back(
        name.empty() ? id : std::move(name));
  }
  for (const auto& [id, reason] : passively_disconnected_reasons_) {
    if (manually_disconnected_ids_.count(id) != 0) {
      continue;
    }
    view.passively_disconnected_device_ids.insert(id);
    std::string name = store_.display_name_for(id);
    view.passively_disconnected_device_names.push_back(
        name.empty() ? id : std::move(name));
    if (view.last_passive_disconnect_error.empty() && !reason.empty()) {
      view.last_passive_disconnect_error = reason;
    }
  }
  view.video_enabled = video_enabled_;
  view.input_enabled = allow_input_;
  view.clipboard_sync_enabled =
      clipboard_sync_enabled_.load(std::memory_order_acquire);
  view.clipboard_toast_text = clipboard_toast_text_;
  view.clipboard_toast_warning = clipboard_toast_warning_;
  view.clipboard_toast_seq = clipboard_toast_seq_;
  view.audio_target_device_ids = audio_target_device_ids_;
  view.audio_mute_host = audio_mute_host_;
  view.audio_active = audio_active_;
  view.audio_error = audio_error_;
  view.touch_input_mode = touch_mode_;
  view.multi_finger_gesture_mode = multi_finger_gesture_mode_;
  view.game_touch_multi_finger_gestures = game_touch_multi_finger_gestures_;
  view.touch_capability =
      describe_touch_capability(touch_mode_, native_touch_available_);
  view.auto_virtual_display = auto_virtual_display_;
  view.window_snapback_enabled = window_snapback_enabled_;
  view.idle_fps_policy_enabled =
      idle_fps_policy_enabled_.load(std::memory_order_acquire);
  view.idle_fps = idle_fps_.load(std::memory_order_acquire);
  view.performance_preset = global_performance_preset_;
#ifdef _WIN32
  {
    SYSTEM_POWER_STATUS sps{};
    if (GetSystemPowerStatus(&sps) != FALSE) {
      if ((sps.BatteryFlag & 128U) == 0U && sps.BatteryLifePercent <= 100U) {
        view.battery_percent = static_cast<std::uint8_t>(sps.BatteryLifePercent);
      } else {
        view.battery_percent.reset();
      }
      if (sps.ACLineStatus == 1U) {
        view.is_charging = true;
      } else if (sps.ACLineStatus == 0U) {
        view.is_charging = false;
      } else {
        view.is_charging.reset();
      }
    }
  }
#endif
  view.thermal_pressure = "unknown";
  view.default_virtual_scale_percent = default_virtual_scale_percent_;
  view.hevc_available = hevc_available_;
  view.hevc_main10_available = hevc_main10_available_;
  view.native_touch_available = native_touch_available_;
  const bool usb_tether_present =
      discovery_ != nullptr && discovery_->usb_tether_device_present();
  bool has_usb_ip_channel = false;
  for (const auto& [id, ch] : channels_) {
    (void)id;
    if (ch != nullptr && ch->is_usb_ip) {
      has_usb_ip_channel = true;
      break;
    }
  }
  const bool suppress_driver_prompt =
      !channels_.empty() || usb_tether_present || has_usb_ip_channel;
  view.driver_missing = driver_missing_ && !suppress_driver_prompt;
  view.candidate_driver_missing =
      candidate_driver_missing_ && view.driver_missing;
  view.driver_hint = view.driver_missing ? driver_hint_ : std::string{};
  view.has_wdi_bind_helper = has_wdi_bind_helper();
  view.winusb_binding = winusb_binding_;
  view.winusb_bind_message = winusb_bind_message_;
  view.usbdk_installed = is_usbdk_installed();
  view.usbdk_active = (discovery_ != nullptr && discovery_->using_usbdk());
  view.has_bundled_usbdk = has_bundled_usbdk_installer();
  view.usbdk_installing = usbdk_installing_;
  view.usbdk_install_message = usbdk_install_message_;
  if (channels_.empty() && !usb_conflicts_dismissed_) {
    view.usb_conflicts = usb_conflicts_;
  }
  view.usb_conflicts_resolving = usb_conflicts_resolving_;
  view.usb_conflicts_message = usb_conflicts_message_;
  view.selected_monitor = selected_monitor_;

  for (const auto& m : monitors_) {
    DisplayChoice choice;
    choice.handle = m.handle;
    choice.display_id = m.display_id;
    choice.name = m.name;
    choice.width = m.width;
    choice.height = m.height;
    choice.refresh_hz = m.refresh_hz;
    choice.primary = m.primary;
    choice.title = (m.primary ? "[主屏] " : "[扩展] ") +
                   (!m.friendly_name.empty() ? m.friendly_name : m.name) +
                   " · " + std::to_string(m.width) + "×" +
                   std::to_string(m.height) + "@" +
                   std::to_string(m.refresh_hz) + "Hz";
    if (!m.is_virtual) {
      view.physical_displays.push_back(choice);
    }
    view.choices.push_back(std::move(choice));
  }

  std::vector<std::shared_ptr<LinkChannel>> sorted;
  for (const auto& [id, ch] : channels_) {
    (void)id;
    sorted.push_back(ch);
  }
  std::sort(sorted.begin(), sorted.end(), [](const auto& a, const auto& b) {
    return a->link_id < b->link_id;
  });

  std::vector<TopologyDisplayItem> topo;
  topo.reserve(monitors_.size());
  for (const auto& m : monitors_) {
    std::shared_ptr<LinkChannel> matched;
    for (const auto& ch : sorted) {
      if (ch->monitor_handle == m.handle &&
          ch->capture_work_mode !=
              deskmate::protocol::WorkMode::MirrorDisplay &&
          ch->capture_work_mode !=
              deskmate::protocol::WorkMode::DrawingTablet) {
        matched = ch;
        break;
      }
    }
    TopologyDisplayItem item;
    item.id = m.display_id != 0
                  ? m.display_id
                  : static_cast<std::uint32_t>(m.handle & 0xFFFFFFFFu);
    item.handle = m.handle;
    item.device_name = m.name;
    item.is_primary = m.primary;
    item.is_virtual = m.is_virtual;
    item.is_deskmate_virtual = (matched != nullptr);
    if (matched != nullptr) {
      item.name = matched->device_name.empty()
                      ? ("设备 #" + std::to_string(matched->link_id))
                      : matched->device_name;
      item.link_id = matched->link_id;
      const std::string st(
          deskmate::protocol::session_state_name(matched->session->state()));
      item.streaming =
          (st == "streaming" && video_enabled_ &&
           matched->video_enabled.load(std::memory_order_acquire) &&
           !matched->session->is_lan_silenced() &&
           matched->capture != nullptr);
      item.live_fps = matched->live_fps;
    } else if (m.primary) {
      item.name = !m.friendly_name.empty() ? m.friendly_name : "WIN 主屏";
    } else {
      item.name = !m.friendly_name.empty() ? m.friendly_name : m.name;
    }
    item.x = static_cast<double>(m.left);
    item.y = static_cast<double>(m.top);
    item.width = static_cast<double>(m.width);
    item.height = static_cast<double>(m.height);
    item.pixel_width = m.width;
    item.pixel_height = m.height;
    item.refresh_hz = m.refresh_hz;
    topo.push_back(std::move(item));
  }
  sort_topology_displays(topo);
  for (std::size_t i = 0; i < topo.size(); ++i) {
    topo[i].index_number = static_cast<int>(i + 1);
  }
  view.topology_displays = std::move(topo);

  std::shared_ptr<LinkChannel> target;
  if (selected_link_id_ != 0) {
    auto it = channels_.find(selected_link_id_);
    if (it != channels_.end()) {
      target = it->second;
    }
  }
  if (target == nullptr && !sorted.empty()) {
    target = sorted.front();
  }
  view.selected_link_id = target != nullptr ? target->link_id : 0;
  view.position = target != nullptr ? target->position : default_position_;
  if (target != nullptr) {
    if (const auto neg_prof = target->session->negotiated_profile();
        neg_prof.has_value()) {
      view.negotiated_refresh_hz = neg_prof->resolution.refresh_hz;
      view.negotiated_refresh_label =
          deskmate::protocol::format_refresh_hz(
              neg_prof->resolution.refresh_hz) +
          " Hz";
    }
  }

  std::uint64_t total_inputs = 0;
  int total_fps = 0;
  double total_mbps = 0.0;
  bool any_input_wanted = false;
  std::string any_capture_error = dry_run_error_;

  const auto diag_now = std::chrono::steady_clock::now();
  bool has_active_streaming = false;
  bool has_healthy_active = false;
  bool in_awaiting_hello = false;
  std::int64_t awaiting_hello_ms = 0;

  // Group active links by arbiter key so dual-link sessions expose sibling
  // transport options and hide silenced duplicates when a sibling is active.
  auto transport_kind_for = [](const std::shared_ptr<LinkChannel>& l) -> std::string {
    if (!l->is_lan) {
      return "usb_aoa";
    }
    return l->is_usb_ip ? "usb_ip" : "lan";
  };
  auto transport_label_for_kind = [](const std::string& kind) -> std::string {
    if (kind == "usb_ip") {
      return "USB 共享网络";
    }
    if (kind == "lan") {
      return "局域网";
    }
    return "USB 有线";
  };
  std::unordered_map<std::string, std::vector<std::shared_ptr<LinkChannel>>>
      links_by_arbiter_key;
  for (const auto& ch : sorted) {
    const std::string akey =
        !ch->arbiter_key.empty() ? ch->arbiter_key : ch->device_id;
    if (!akey.empty()) {
      links_by_arbiter_key[akey].push_back(ch);
    }
  }

  for (const auto& ch : sorted) {
    const std::string akey =
        !ch->arbiter_key.empty() ? ch->arbiter_key : ch->device_id;
    std::vector<AvailableTransportOption> available_transports;
    bool has_active_sibling = false;
    const auto git =
        akey.empty() ? links_by_arbiter_key.end()
                     : links_by_arbiter_key.find(akey);
    if (git != links_by_arbiter_key.end() && !git->second.empty()) {
      for (const auto& peer : git->second) {
        const std::string pkind = transport_kind_for(peer);
        const bool pactive =
            (peer->session != nullptr && !peer->session->is_lan_silenced());
        if (pactive && peer->link_id != ch->link_id) {
          has_active_sibling = true;
        }
        available_transports.push_back(AvailableTransportOption{
            pkind, transport_label_for_kind(pkind), peer->link_id, pactive});
      }
    } else {
      const std::string ckind = transport_kind_for(ch);
      available_transports.push_back(AvailableTransportOption{
          ckind, transport_label_for_kind(ckind), ch->link_id,
          ch->session != nullptr && !ch->session->is_lan_silenced()});
    }
    if (ch->session->is_lan_silenced() && has_active_sibling) {
      continue;
    }

    const auto stats = ch->session->stats();
    const std::string st(
        deskmate::protocol::session_state_name(ch->session->state()));
    const bool link_video_on =
        ch->video_enabled.load(std::memory_order_acquire);
    const bool link_input_on =
        ch->input_enabled.load(std::memory_order_acquire);
    const bool is_streaming =
        (st == "streaming" && video_enabled_ && link_video_on &&
         !ch->session->is_lan_silenced() && ch->capture != nullptr);
    if (is_streaming) {
      has_active_streaming = true;
      has_healthy_active = true;
    } else if (st == "awaiting_ready" || st == "awaiting_committed" ||
               st == "negotiating" || st == "paused") {
      has_healthy_active = true;
    }
    if (ch->awaiting_client_hello_active &&
        (st == "awaiting_client_hello" || st == "starting" || st == "idle")) {
      in_awaiting_hello = true;
      if (ch->awaiting_client_hello_since.time_since_epoch().count() > 0) {
        const auto elapsed =
            std::chrono::duration_cast<std::chrono::milliseconds>(
                diag_now - ch->awaiting_client_hello_since)
                .count();
        if (elapsed > awaiting_hello_ms) {
          awaiting_hello_ms = elapsed;
        }
      }
    }
    const std::string err =
        !ch->capture_error.empty() ? ch->capture_error : ch->last_error;
    if (!ch->capture_error.empty() && any_capture_error.empty()) {
      any_capture_error = ch->capture_error;
    }
    if (ch->session->input_requested()) {
      any_input_wanted = true;
    }

    ActiveSessionView sv;
    sv.link_id = ch->link_id;
    sv.device_id = ch->device_id;
    sv.device_name = ch->device_name.empty()
                         ? ("设备 #" + std::to_string(ch->link_id))
                         : ch->device_name;
    auto resolved_plat = ch->session->peer_platform();
    if (resolved_plat == deskmate::protocol::ClientPlatform::Unknown) {
      for (const auto& pd : view.paired_devices) {
        if (pd.id == ch->device_id &&
            pd.platform != deskmate::protocol::ClientPlatform::Unknown) {
          resolved_plat = pd.platform;
          break;
        }
      }
    }
    if (resolved_plat == deskmate::protocol::ClientPlatform::Unknown) {
      resolved_plat =
          fallback_client_platform(ch->identity.manufacturer, sv.device_name);
    }
    sv.platform = resolved_plat;
    sv.state = st;
    sv.linked = (st != "idle" && st != "stopped");
    sv.streaming = is_streaming;
    sv.badge = (!vdd_status.driver_installed && auto_virtual_display_ &&
                !ch->capture_error.empty())
                   ? std::string("待装虚拟屏")
                   : state_badge_for(st, is_streaming, ch->capture_error,
                                     ch->is_lan, ch->session->work_mode());
    const std::string neg = ch->session->negotiated_summary();
    if (neg != "none") {
      sv.stream_summary = neg;
      for (char& c : sv.stream_summary) {
        c = static_cast<char>(std::toupper(static_cast<unsigned char>(c)));
      }
    }
    sv.position = ch->position;
    sv.work_mode = ch->session->work_mode();
    sv.scale_preset = ch->scale_preset;
    sv.scale_percent = ch->scale_percent;
    sv.mirror_source_device_name = ch->mirror_source_device_name;
    const auto sq = ch->session->stream_quality();
    sv.quality_preset = ch->quality_override.value_or(sq.preset);
    sv.max_bitrate_mbps = sq.max_bitrate_mbps;
    sv.effective_color_space_label = ch->effective_color_space_label;
    sv.pixel_format_label =
        (ch->active_capture_pixel_format == deskmate::protocol::PixelFormat::P010)
            ? "P010 (10-bit)"
            : "NV12 (8-bit)";
    sv.hdr10_active =
        (ch->capture_effective_dynamic_range ==
         deskmate::protocol::DynamicRangeMode::Hdr10Pq);
    sv.fallback_8bit = ch->capture_fallback_8bit;
    sv.parsec_vdd_hdr_limited = ch->capture_parsec_vdd_hdr_limited;
    const auto diag_now_ns = static_cast<std::uint64_t>(
        std::chrono::duration_cast<std::chrono::nanoseconds>(
            diag_now.time_since_epoch())
            .count());
    const auto mft_win = ch->mft_congestion_window.sample(diag_now_ns);
    const auto idr_win = ch->idr_reject_window.sample(diag_now_ns);
    const auto unrec_win = ch->unrecoverable_window.sample(diag_now_ns);
    const auto drop_win = ch->dropped_window.sample(diag_now_ns);

    sv.live_fps = ch->live_fps;
    sv.live_capture_fps = ch->live_capture_fps;
    sv.live_encode_fps = ch->live_encode_fps;
    sv.performance_preset =
        ch->performance_preset_override.value_or(global_performance_preset_);
    sv.priority_tier =
        normalize_priority_tier_id(ch->priority_tier).value_or("auto");
    sv.capture_new_fps = ch->live_capture_new_fps;
    sv.capture_idle_repeat_fps = ch->live_capture_idle_repeat_fps;
    sv.encode_fps = ch->live_encode_fps_opt;
    sv.send_fps = ch->live_send_fps_opt;
    sv.encode_ms = ch->live_encode_ms;
    sv.send_queue_depth = ch->live_send_queue_depth;
    sv.is_idle_paced = ch->live_is_idle_paced;
    sv.peer_protocol_caps =
        ch->cached_peer_protocol_caps.load(std::memory_order_relaxed);
    sv.peer_is_legacy =
        ch->cached_peer_is_legacy.load(std::memory_order_relaxed);
    sv.readiness_stage =
        ch->cached_readiness_stage.load(std::memory_order_relaxed);
    sv.surface_generation =
        ch->cached_surface_generation.load(std::memory_order_relaxed);
    sv.live_bitrate_mbps = ch->live_bitrate_mbps;
    sv.session_generation =
        ch->session_generation != 0 ? ch->session_generation
                                    : ch->session->session_generation();
    if (const auto neg_prof = ch->session->negotiated_profile();
        neg_prof.has_value()) {
      const double decoded_hz =
          deskmate::protocol::decode_refresh_hz(neg_prof->resolution.refresh_hz);
      sv.target_refresh_hz =
          decoded_hz > 0.5 ? static_cast<int>(std::lround(decoded_hz)) : 0;
      sv.codec_label =
          (neg_prof->encoder == deskmate::protocol::VideoEncoder::Hevc)
              ? "HEVC"
              : "H.264";
    } else if (ch->capture_refresh_hz > 0.5) {
      sv.target_refresh_hz =
          static_cast<int>(std::lround(ch->capture_refresh_hz));
    }
    sv.mft_congestion_window_delta = mft_win.window_delta;
    sv.idr_reject_window_delta = idr_win.window_delta;
    sv.lan_unrecoverable_window_delta = unrec_win.window_delta;
    sv.frames_dropped_backlog_delta = drop_win.window_delta;
    sv.input_event_count = stats.input_events;
    sv.display_id = ch->monitor_display_id;
    sv.mic_enabled = ch->mic_enabled.load(std::memory_order_acquire);
    sv.mic_muted = ch->mic_muted.load(std::memory_order_acquire);
    sv.mic_rms_level = ch->mic_rms_level.load(std::memory_order_acquire);
    sv.is_lan = ch->is_lan;
    sv.lan_silenced = ch->session->is_lan_silenced();
    sv.transport_kind = transport_kind_for(ch);
    sv.available_transports = std::move(available_transports);
    sv.video_enabled = link_video_on;
    sv.input_enabled = link_input_on;
    if (ch->is_lan) {
      const auto lm = ch->session->lan_metrics();
      if (ch->is_usb_ip) {
        sv.transport_label = (lm.udp_bound && !lm.fallback_tcp)
                                 ? "USB 共享网络 (UDP+FEC)"
                                 : "USB 共享网络 (TCP)";
      } else {
        sv.transport_label =
            (lm.udp_bound && !lm.fallback_tcp) ? "LAN UDP+FEC" : "LAN TCP";
      }
      sv.lan_rtt_us = lm.rtt_us;
      sv.lan_loss_ppm = lm.loss_ppm;
      sv.lan_fec_recovered = lm.fec_recovered_frames;
      sv.lan_target_bitrate_kbps = lm.target_bitrate_kbps;
      sv.lan_video_stream_id = lm.diag_video_stream_id;
      sv.lan_key_epoch = lm.diag_key_epoch;
      sv.lan_active_fallback_reason =
          deskmate::platform::lan_udp_fallback_reason_name(
              lm.active_fallback_reason);
    } else {
      sv.transport_label = "USB";
      sv.lan_active_fallback_reason = "none";
    }
    const double rtt_ms =
        sv.is_lan ? (static_cast<double>(sv.lan_rtt_us) / 1000.0) : 0.0;
    const double loss_pct =
        sv.is_lan ? (static_cast<double>(sv.lan_loss_ppm) / 10000.0) : 0.0;
    sv.has_active_anomaly =
        (sv.mft_congestion_window_delta > 0) ||
        (sv.idr_reject_window_delta > 0) ||
        (sv.lan_unrecoverable_window_delta > 0) ||
        (sv.frames_dropped_backlog_delta > 0) ||
        (loss_pct > 2.5) || (rtt_ms > 30.0);
    const bool has_encoded_any =
        ch->capture != nullptr && ch->capture->encoded_frame_count() > 0;
    sv.is_idle_static =
        is_streaming && sv.live_fps == 0 && has_encoded_any &&
        !sv.has_active_anomaly;
    sv.error = err;

    total_fps += sv.live_fps;
    total_mbps += sv.live_bitrate_mbps;
    total_inputs += sv.input_event_count;

    if (!sv.device_id.empty()) {
      view.connected_device_ids.insert(sv.device_id);
    }
    view.active_sessions.push_back(std::move(sv));
  }

  view.live_fps = total_fps;
  view.live_bitrate_mbps = total_mbps;
  view.input_event_count = total_inputs;
  if (target != nullptr) {
    view.connected_device_id = target->device_id;
    view.connected_device_name = target->device_name;
  }

  std::vector<std::string> stream_texts;
  for (const auto& s : view.active_sessions) {
    if (!s.stream_summary.empty()) {
      stream_texts.push_back(s.stream_summary);
    }
  }
  if (stream_texts.size() == 1) {
    view.stream_summary = stream_texts[0];
  } else if (stream_texts.size() > 1) {
    view.stream_summary =
        std::to_string(stream_texts.size()) + " 路并发 · " + stream_texts[0];
  }

  view.input = view.input_enabled
                   ? (touch_mode_short_label(touch_mode_) +
                      (any_input_wanted ? " · 已启用" : " · 待会话"))
                   : "未开启";

  const bool target_is_mirror =
      target != nullptr &&
      target->session->work_mode() ==
          deskmate::protocol::WorkMode::MirrorDisplay;
  const bool target_is_tablet =
      target != nullptr &&
      target->session->work_mode() ==
          deskmate::protocol::WorkMode::DrawingTablet;
  const auto* target_mon =
      target != nullptr
          ? ((target_is_mirror || target_is_tablet)
                 ? pick_physical_mirror_monitor_locked(target)
                 : pick_monitor_locked(target))
          : nullptr;
  view.vdd_active = (target_mon != nullptr && target_mon->is_virtual) ||
                    vdd_status.active_virtual_display;
  view.mirroring_primary = target_is_mirror;
  if (target_mon != nullptr) {
    if (target_is_tablet) {
      view.source = std::string("数位板映射 · ") +
                    (target_mon->primary ? "主显示器 " : "物理副屏 ") +
                    std::to_string(target_mon->width) + "×" +
                    std::to_string(target_mon->height);
    } else if (target_mon->is_virtual) {
      view.source = "虚拟扩展屏 · " + std::to_string(target_mon->width) + "×" +
                    std::to_string(target_mon->height) + "（" +
                    display_position_short_label(view.position) + "）";
    } else {
      view.source = (target_mon->primary ? "主显示器 · " : "物理副屏 · ") +
                    std::to_string(target_mon->width) + "×" +
                    std::to_string(target_mon->height) + "（" +
                    display_position_short_label(view.position) + "）";
    }
  } else {
    view.source = auto_virtual_display_
                      ? (!view.vdd_installed
                             ? std::string("待安装虚拟屏驱动（Parsec VDD / MttVDD）")
                             : ("待创建虚拟扩展屏（默认" +
                                display_position_short_label(default_position_) +
                                "）"))
                      : "未选择显示器";
  }

  const int streaming_count = static_cast<int>(std::count_if(
      view.active_sessions.begin(), view.active_sessions.end(),
      [](const ActiveSessionView& s) { return s.streaming; }));

  if (!service_running_) {
    view.title = "串流服务已停止";
    view.guidance =
        "当前未开启自动服务或已手动暂停；点击「启动服务」即可恢复监听 USB 设备连接。";
    view.badge = "已停止";
    view.can_retry = true;
  } else if (options_.dry_run) {
    view.title = "本机采集测试";
    view.guidance =
        "仅在本机执行 DXGI 采集与 Media Foundation 编码，不建立 USB 会话。";
    view.badge = "测试模式";
    view.video = dry_run_capture_ != nullptr ? "正在编码" : "未运行";
  } else if (auto_virtual_display_ && !view.vdd_installed &&
             !view.active_sessions.empty()) {
    view.title = "需要安装虚拟屏驱动以新建扩展屏";
    view.guidance =
        "Windows 需要通过 Parsec VDD / MttVDD 创建独立虚拟屏（不会占用您现有的真实显示器）。";
    view.badge = "待装虚拟屏";
    view.video = "等待虚拟屏";
    view.can_retry = true;
  } else if (!any_capture_error.empty()) {
    view.title = "暂时无法发送画面";
    view.guidance = any_capture_error;
    view.badge = "出错";
    view.can_retry = true;
  } else if (view.active_sessions.empty() &&
             !view.blocked_device_names.empty()) {
    view.title = "已拦截未允许的设备";
    view.guidance = "检测到 " + view.blocked_device_name +
                    " 接入，但该设备在「已配对设备」列表中已禁止连接。";
    view.badge = "已拦截";
  } else if (view.active_sessions.empty() &&
             !view.manually_disconnected_device_ids.empty()) {
    std::string names;
    for (std::size_t i = 0; i < view.manually_disconnected_device_names.size();
         ++i) {
      if (i > 0) names += "、";
      names += view.manually_disconnected_device_names[i];
    }
    view.title = "已手动断开连接";
    view.guidance = "已断开「" + names +
                    "」，USB 线仍保持连接；点击「重新连接」即可恢复副屏。";
    view.badge = "已手动断开";
    view.video = "已手动断开";
    view.can_retry = true;
  } else if (view.active_sessions.empty() &&
             !view.passively_disconnected_device_ids.empty()) {
    std::string names;
    for (std::size_t i = 0; i < view.passively_disconnected_device_names.size();
         ++i) {
      if (i > 0) names += "、";
      names += view.passively_disconnected_device_names[i];
    }
    view.title = "连接已意外断开";
    view.guidance = "与「" + names + "」的连接已中断" +
                    (!view.last_passive_disconnect_error.empty()
                         ? ("（" + view.last_passive_disconnect_error + "）")
                         : std::string{}) +
                    "；点击「重新连接」即可恢复，无需拔插数据线。";
    view.badge = "连接已断开";
    view.video = "连接已断开";
    view.can_retry = true;
  } else if (view.active_sessions.empty() && view.driver_missing) {
    view.title = "可选安装 AOA 驱动（推荐免驱 USB 共享网络）";
    view.guidance =
        !view.driver_hint.empty()
            ? view.driver_hint
            : "Windows 不再强制安装 AOA / WinUSB / UsbDk 驱动。"
              "推荐在手机/平板中开启「USB 网络共享」，免驱即可高速直连；"
              "仅在希望使用传统 USB AOA 通道时才需安装驱动。";
    view.badge = "可选驱动";
    view.can_retry = true;
  } else if (view.active_sessions.empty() && !discovery_error_.empty()) {
    view.title = "USB 连接重试中";
    view.guidance = "USB 通信状态异常（" + discovery_error_ + "），正在自动重连。";
    view.badge = "未连接";
    view.can_retry = true;
  } else if (view.active_sessions.size() >= 2) {
    view.linked = true;
    std::string names;
    for (std::size_t i = 0; i < view.active_sessions.size(); ++i) {
      if (i > 0) {
        names += "、";
      }
      names += view.active_sessions[i].device_name;
    }
    if (streaming_count == static_cast<int>(view.active_sessions.size())) {
      view.title = "正在向 " + std::to_string(view.active_sessions.size()) +
                   " 台设备输出副屏";
      view.guidance =
          "当前同时连接：" + names + "，每台设备拥有独立采集画面与触控通道。";
      view.badge = std::to_string(streaming_count) + " 台副屏运行中";
      view.video = "并发发送 (" + std::to_string(streaming_count) + " 路)";
    } else if (streaming_count > 0) {
      view.title = std::to_string(streaming_count) + "/" +
                   std::to_string(view.active_sessions.size()) +
                   " 台副屏推流中";
      view.guidance = "当前连接：" + names + "，其余设备正在等待画面或确认授权。";
      view.badge = std::to_string(view.active_sessions.size()) + " 台已连接";
      view.video = "并发发送 (" + std::to_string(streaming_count) + "/" +
                   std::to_string(view.active_sessions.size()) + ")";
    } else {
      view.title =
          "已接入 " + std::to_string(view.active_sessions.size()) + " 台设备";
      view.guidance =
          "当前连接：" + names + "，请在设备上打开桌伴副屏并允许 USB 配件连接。";
      view.badge = std::to_string(view.active_sessions.size()) + " 台已连接";
    }
  } else if (view.active_sessions.size() == 1) {
    const auto& s = view.active_sessions[0];
    view.linked = s.linked;
    if (!s.error.empty()) {
      view.title = "暂时无法发送画面";
      view.guidance = s.error;
      view.badge = "出错";
      view.can_retry = true;
    } else if (s.state == "awaiting_client_hello") {
      view.title = "等待「" + s.device_name + "」确认";
      view.guidance =
          s.is_lan ? "请在设备上打开桌伴副屏并确认连接。"
                   : "请在设备上打开桌伴副屏，并在系统提示中允许 USB 配件连接。";
      view.badge = s.is_lan ? "局域网已连接" : "USB 已连接";
    } else if (s.state == "awaiting_ready" ||
               s.state == "awaiting_committed") {
      view.title = "正在与「" + s.device_name + "」协商画面";
      view.guidance =
          s.is_lan ? "局域网已连通，正在协商分辨率与编码格式…"
                   : "USB 配件已连通，正在协商分辨率与编码格式…";
      view.badge = "协商中";
    } else if (s.work_mode == deskmate::protocol::WorkMode::KeyboardTrackpad &&
               s.state == "streaming") {
      view.title = "「" + s.device_name + "」处于键盘与触控板模式";
      view.guidance =
          "已暂停视频流，正在接收键鼠、触控板与语音输入。";
      view.badge = "键盘与触控板";
      view.video = "已暂停（键鼠）";
    } else if (s.work_mode == deskmate::protocol::WorkMode::DrawingTablet &&
               s.state == "streaming") {
      view.title = "「" + s.device_name + "」数位板模式运行中";
      view.guidance =
          "已暂停视频流并通过 Windows Ink 注入压感笔迹（操作管理员窗口需以管理员身份运行）。";
      view.badge = "数位板";
      view.video = "已暂停（数位板）";
    } else if (s.streaming) {
      if (target != nullptr &&
          target->dupl_not_available_hint_active.load(
              std::memory_order_acquire)) {
        view.title = "正在向「" + s.device_name + "」镜像主屏（GDI 回退）";
        view.guidance = kDxgiNotAvailableHint;
      } else if (view.mirroring_primary) {
        view.title = "正在向「" + s.device_name + "」镜像主屏";
        view.guidance =
            "未检测到 Parsec VDD / MttVDD 虚拟屏驱动，当前暂时镜像主屏；安装虚拟屏驱动后将自动创建独立扩展副屏。";
      } else {
        view.title = "正在向「" + s.device_name + "」发送画面";
        view.guidance =
            "正在向「" + s.device_name + "」传输扩展桌面画面与反向触控。";
      }
      view.badge = "会话已建立";
      view.video = (target != nullptr && target->capture != nullptr &&
                    target->capture->encoded_frame_count() == 0)
                       ? "等待首帧编码"
                       : "正在发送";
    } else {
      view.title = video_enabled_ ? "正在准备画面" : "画面发送已停止";
      view.guidance =
          video_enabled_ ? (s.is_lan ? "保持局域网连接。" : "保持 USB 数据线连接。")
                         : "需要继续时，开启画面发送。";
      view.badge = s.is_lan ? "局域网已连接" : "USB 已连接";
    }
  }

  if (!video_enabled_) {
    view.video = "已关闭";
  }

  std::vector<std::pair<std::uint64_t, std::uintptr_t>> dpi_queries;
  for (std::size_t i = 0; i < sorted.size(); ++i) {
    if (sorted[i]->monitor_handle != 0 &&
        sorted[i]->session->work_mode() ==
            deskmate::protocol::WorkMode::ExtendedDisplay) {
      dpi_queries.emplace_back(sorted[i]->link_id, sorted[i]->monitor_handle);
    }
  }

  view.is_elevated = is_elevated_;
  view.uipi_relaunch_in_progress = uipi_relaunch_in_progress_;
  view.elevated_restart_requested = elevated_restart_requested_;
  if (!uipi_relaunch_message_.empty() &&
      uipi_relaunch_message_until_.time_since_epoch().count() > 0 &&
      diag_now >= uipi_relaunch_message_until_ && !uipi_relaunch_in_progress_ &&
      !elevated_restart_requested_) {
    uipi_relaunch_message_.clear();
    uipi_relaunch_message_until_ = {};
  }
  view.uipi_relaunch_message = uipi_relaunch_message_;
  {
    const std::int64_t now_ms =
        std::chrono::duration_cast<std::chrono::milliseconds>(
            diag_now.time_since_epoch())
            .count();
    std::lock_guard ulock(uipi_mutex_);
    (void)uipi_guard_.tick(now_ms);
    const UipiPromptView uipi_view = uipi_guard_.view();
    view.uipi_prompt_visible = uipi_view.visible;
    view.uipi_prompt_title = uipi_view.title;
    view.uipi_prompt_detail = uipi_view.detail;
    view.uipi_target_name = uipi_view.target_name;
  }

  view.diagnostic = build_diagnostic_locked();

  {
    deskmate::platform::ConnectionDiagnosticSignals diag_signals;
    diag_signals.platform =
        deskmate::platform::DiagnosticHostPlatform::Windows;
    diag_signals.service_running = service_running_;
    diag_signals.dry_run = options_.dry_run;
    diag_signals.system_sleeping =
        system_sleeping_.load(std::memory_order_acquire);
    diag_signals.has_active_streaming_session = has_active_streaming;
    diag_signals.has_healthy_active_session = has_healthy_active;
    diag_signals.has_blocked_device = !view.blocked_device_names.empty();
    diag_signals.has_manually_disconnected_device =
        !view.manually_disconnected_device_ids.empty();
    diag_signals.in_awaiting_client_hello = in_awaiting_hello;
    diag_signals.awaiting_client_hello_ms = awaiting_hello_ms;
    if (waiting_since_.time_since_epoch().count() > 0) {
      diag_signals.waiting_elapsed_ms =
          std::chrono::duration_cast<std::chrono::milliseconds>(diag_now -
                                                                waiting_since_)
              .count();
    }
    diag_signals.has_enumerated_mobile_or_accessory =
        has_enumerated_mobile_or_accessory_;
    diag_signals.has_pnp_aoa_node = has_pnp_aoa_node_;
    diag_signals.windows_missing_winusb =
        view.driver_missing && !view.candidate_driver_missing;
    diag_signals.port_busy_error = port_busy_error_;
    for (const auto& c : usb_conflicts_) {
      if (!c.process_name.empty()) {
        diag_signals.occupying_processes.push_back(c.process_name);
      }
    }
    diag_signals.consecutive_aoa_protocol_failures =
        consecutive_aoa_protocol_failures_;
    diag_signals.suspected_device_label = suspected_non_aoa_label_;
    diag_signals.active_device_label = view.connected_device_name;
    diag_signals.last_usb_error = discovery_error_;

    const auto fault =
        deskmate::platform::classify_connection_fault(diag_signals);
    view.fault_kind = fault.kind_id;
    view.fault_title = fault.title;
    view.fault_message = fault.message;
    switch (fault.action) {
      case deskmate::platform::ConnectionFaultAction::None:
        view.fault_action = "none";
        break;
      case deskmate::platform::ConnectionFaultAction::RetryReconnect:
        view.fault_action = "retry_reconnect";
        break;
      case deskmate::platform::ConnectionFaultAction::CopyStopCommand:
        view.fault_action = "copy_stop_command";
        break;
      case deskmate::platform::ConnectionFaultAction::KillOccupiedProcess:
        view.fault_action = "kill_occupied_process";
        break;
      case deskmate::platform::ConnectionFaultAction::BindWinUsb:
        view.fault_action = "bind_winusb";
        break;
      case deskmate::platform::ConnectionFaultAction::CopyDiagnostic:
        view.fault_action = "copy_diagnostic";
        break;
    }
    view.fault_action_label = fault.action_label;
    view.fault_is_warning = fault.is_warning;
    view.fault_summary = fault.diagnostic_summary;
    if (fault.kind ==
            deskmate::platform::ConnectionFaultKind::PortOccupied ||
        fault.kind ==
            deskmate::platform::ConnectionFaultKind::DeviceAuthPending ||
        fault.kind ==
            deskmate::platform::ConnectionFaultKind::ChargingOnlyCable) {
      view.can_retry = true;
    }
    if (!view.fault_summary.empty()) {
      view.diagnostic = view.fault_summary + "\n" + view.diagnostic;
    }
  }

  view.update = updater_.snapshot();
  {
    std::lock_guard llock(log_mutex_);
    view.recent_logs.assign(logs_.begin(), logs_.end());
  }
  lock.unlock();
  for (const auto& [query_link_id, mon_handle] : dpi_queries) {
    for (auto& sess : view.active_sessions) {
      if (sess.link_id != query_link_id) {
        continue;
      }
      if (const auto info = vdd_.query_dpi_scale(mon_handle);
          info.has_value()) {
        sess.current_dpi_scale_percent = info->current_percent;
        sess.recommended_dpi_scale_percent = info->recommended_percent;
        sess.available_dpi_scale_percents = info->available_percents;
      }
      break;
    }
  }
  populate_lan_ui_state(view);
  return view;
}

std::string HostController::build_diagnostic_locked() const {
  std::ostringstream ss;
  ss << "版本：DeskMate Windows Host v" << kWindowsHostVersion
     << " | 系统：" << describe_windows_os_version() << "\n";
  ss << "服务：" << (service_running_ ? "运行中" : "已停止")
     << "（开机启动="
     << (startup_status_.launch_at_login_enabled ? "true" : "false")
     << "，自动启动=" << (auto_start_service_ ? "true" : "false")
     << "，插线自动连接="
     << (auto_connect_on_plug_.load(std::memory_order_acquire) ? "true"
                                                               : "false")
     << "，剪贴板同步="
     << (clipboard_sync_enabled_.load(std::memory_order_acquire) ? "true"
                                                                 : "false")
     << "，窗口归位=" << (window_snapback_enabled_ ? "true" : "false")
     << "，不活跃补帧=";
  if (!idle_fps_policy_enabled_.load(std::memory_order_acquire)) {
    ss << "关闭";
  } else if (idle_fps_.load(std::memory_order_acquire) == kIdleFpsModeAuto) {
    ss << "自动（1s→30 / 5s→10 / 30s→2 FPS）";
  } else if (idle_fps_.load(std::memory_order_acquire) < 0) {
    ss << "跟随目标";
  } else {
    ss << idle_fps_.load(std::memory_order_acquire) << " FPS";
  }
  ss << "）\n";
  ss << "在线连接数：" << channels_.size() << "（已记录 "
     << store_.prefs().paired_devices.size() << " 台，显示器数 "
     << monitors_.size() << "）\n";
  {
    std::lock_guard llock(lan_mutex_);
    const bool lan_up = (lan_server_ != nullptr && lan_server_->is_running());
    std::string usb_ips_str;
    for (std::size_t i = 0; i < lan_usb_ips_.size(); ++i) {
      if (i > 0) {
        usb_ips_str += ",";
      }
      usb_ips_str += lan_usb_ips_[i];
    }
    ss << "局域网服务端："
       << (lan_service_enabled_.load(std::memory_order_acquire) ? "已启用"
                                                                : "已关闭")
       << "（状态=" << (lan_up ? "监听中" : "未监听")
       << "，IP=" << (lan_local_ip_.empty() ? "none" : lan_local_ip_)
       << "，USB网卡=" << (usb_ips_str.empty() ? "none" : usb_ips_str)
       << "，端口=" << (lan_up ? lan_server_->local_tcp_port() : lan_tcp_port_)
       << "，公用网络防火墙="
       << (lan_firewall_public_ok_ ? "已放行" : "缺失(需放行)")
       << "，发现=" << lan_mdns_status_
       << "，已信任设备="
       << (lan_trust_store_ != nullptr
               ? lan_trust_store_->trusted_devices().size()
               : 0)
       << "）\n";
    if (!lan_firewall_fix_message_.empty()) {
      ss << "防火墙放行状态：" << lan_firewall_fix_message_ << "\n";
    }
  }
  ss << "编码器能力：HEVC=" << (hevc_available_ ? "true" : "false")
     << "，Main10/P010=" << (hevc_main10_available_ ? "true" : "false")
     << "，原生触控注入=" << (native_touch_available_ ? "true" : "false")
     << "，触控模式=" << touch_mode_id(touch_mode_)
     << "，多指手势=" << multi_finger_gesture_mode_id(multi_finger_gesture_mode_)
     << "，游戏模式多指手势=" << (game_touch_multi_finger_gestures_ ? "true" : "false")
     << "，USB 后端="
     << ((discovery_ != nullptr && discovery_->using_usbdk())
             ? "WinUSB+UsbDk兜底"
             : "WinUSB")
     << "（UsbDk=" << (is_usbdk_installed() ? "已安装" : "未安装") << "）"
     << "，帧率模式=由客户端设备控制\n";
  ss << "Elevated: " << (is_elevated_ ? "true" : "false");
  {
    std::lock_guard ulock(uipi_mutex_);
    const std::string blocked_target = uipi_guard_.blocked_target();
    if (!blocked_target.empty()) {
      ss << "，UipiBlockedTarget=" << blocked_target;
    }
  }
  ss << "\n";
  for (const auto& m : monitors_) {
    ss << "- monitor " << m.name << " (" << m.friendly_name << ") " << m.width
       << "x" << m.height << "@" << m.refresh_hz << "Hz rect=(" << m.left
       << "," << m.top << ")" << (m.primary ? " primary" : "")
       << (m.is_virtual ? " virtual" : "") << "\n";
  }
  if (discovery_ != nullptr && discovery_->usb_tether_device_present()) {
    ss << "USB共享网络设备：已检测到（Windows 原生免驱，已跳过 AOA 抢占）\n";
  }
  if (driver_missing_) {
    ss << "可选 AOA 驱动提示：" << driver_hint_ << "\n";
  }
  if (!winusb_bind_message_.empty()) {
    ss << "WinUSB 绑定状态：" << winusb_bind_message_ << "\n";
  }
  if (!usb_conflicts_.empty()) {
    ss << "疑似占用 USB 的进程：" << format_usb_conflict_names(usb_conflicts_)
       << "\n";
  }
  if (!discovery_error_.empty()) {
    ss << "发现状态：" << discovery_error_ << "\n";
  }
  if (!last_usb_scan_summary_.empty()) {
    ss << "USB 扫描：" << last_usb_scan_summary_ << "\n";
  }
  if (!last_pnp_aoa_summary_.empty()) {
    ss << "PnP 节点：" << last_pnp_aoa_summary_ << "\n";
  }
  for (const auto& [id, ch] : channels_) {
    const auto st = ch->session->stats();
    const auto lan = ch->session->lan_metrics();
    const auto diag_now_ns = static_cast<std::uint64_t>(
        std::chrono::duration_cast<std::chrono::nanoseconds>(
            std::chrono::steady_clock::now().time_since_epoch())
            .count());
    const auto capture_snapshot =
        deskmate::platform::make_performance_stage_snapshot(
            deskmate::platform::PerformanceStage::Capture,
            ch->capture_window.sample(diag_now_ns));
    const auto encode_snapshot =
        deskmate::platform::make_performance_stage_snapshot(
            deskmate::platform::PerformanceStage::Encode,
            ch->encode_window.sample(diag_now_ns));
    const auto send_snapshot =
        deskmate::platform::make_performance_stage_snapshot(
            deskmate::platform::PerformanceStage::HostSend,
            ch->send_window.sample(diag_now_ns));
    const auto udp_frames_snapshot = ch->udp_frames_window.sample(diag_now_ns);
    const auto tcp_written_snapshot =
        ch->tcp_frames_written_window.sample(diag_now_ns);
    const auto usb_accepted_snapshot =
        ch->usb_submit_accepted_window.sample(diag_now_ns);
    const auto sched_enqueued_snapshot =
        ch->scheduler_enqueued_window.sample(diag_now_ns);
    const auto keyframe_snapshot =
        ch->keyframe_window.sample(diag_now_ns);
    const auto idr_reject_snapshot =
        ch->idr_reject_window.sample(diag_now_ns);
    const auto mft_snapshot =
        ch->mft_congestion_window.sample(diag_now_ns);
    const auto usb_congestion_snapshot =
        ch->usb_congestion_window.sample(diag_now_ns);
    const auto backpressure_snapshot =
        ch->send_backpressure_window.sample(diag_now_ns);
    const auto udp_snapshot = ch->udp_bytes_window.sample(diag_now_ns);
    const auto tcp_snapshot = ch->tcp_bytes_window.sample(diag_now_ns);
    const auto fec_snapshot = ch->fec_window.sample(diag_now_ns);
    const auto unrec_snapshot =
        ch->unrecoverable_window.sample(diag_now_ns);
    const char* first_write_semantics =
        ch->is_lan ? "record_written" : "submit_accepted";
    char target_hz_buf[24]{};
    std::snprintf(target_hz_buf, sizeof(target_hz_buf), "%.2f",
                  ch->capture_refresh_hz);
    ss << "- link=" << id << " transport="
       << (ch->is_lan
               ? ((lan.udp_bound && !lan.fallback_tcp) ? "LAN_UDP_FEC"
                                                       : "LAN_TCP")
               : "USB")
       << " device=" << ch->device_name << " ("
       << ch->device_id << ") state="
       << deskmate::protocol::session_state_name(ch->session->state())
       << " pos=" << display_position_short_label(ch->position)
       << " stream=" << ch->session->negotiated_summary()
       << " pixFmt="
       << (ch->active_capture_pixel_format ==
                   deskmate::protocol::PixelFormat::P010
               ? "P010"
               : "NV12")
       << " dr="
       << static_cast<int>(ch->capture_effective_dynamic_range)
       << " fallback8=" << (ch->capture_fallback_8bit ? "true" : "false")
       << " color=\"" << ch->effective_color_space_label << "\""
       << " targetHz=" << target_hz_buf << " fps=" << ch->live_fps
       << " compatAccepted=" << st.frames_sent << "/" << st.frames_submitted
       << " dropped=" << st.frames_dropped
       << " idrReject=" << st.idr_wait_rejects
       << " usbTimeout=" << st.write_timeouts << " inputs=" << st.input_events
       << " rx=" << st.rx_bytes << " tx=" << st.tx_bytes;
    if (ch->is_lan) {
      ss << " udpCompleted=" << lan.udp_frames_sent
         << "(win=" << udp_frames_snapshot.window_delta
         << " last=" << udp_frames_snapshot.last_completed_window_delta << ")"
         << " tcpWritten=" << st.scheduler_video_frames_completed
         << "(win=" << tcp_written_snapshot.window_delta
         << " last=" << tcp_written_snapshot.last_completed_window_delta
         << " writtenB=" << st.tcp_video_bytes_written << ")"
         << " tcpSched[enq=" << st.scheduler_video_frames_enqueued
         << "(win=" << sched_enqueued_snapshot.window_delta
         << " last=" << sched_enqueued_snapshot.last_completed_window_delta
         << ") sub=" << st.scheduler_video_frames_submitted
         << " fail=" << st.scheduler_video_frames_failed
         << " drop=" << st.scheduler_video_frames_dropped
         << " partialB=" << st.scheduler_video_bytes_partial << "]";
    } else {
      ss << " usbSubmitAccepted=" << st.scheduler_video_frames_completed
         << "(win=" << usb_accepted_snapshot.window_delta
         << " last=" << usb_accepted_snapshot.last_completed_window_delta
         << " submitAcceptedB=" << st.usb_video_bytes_submit_accepted << ")"
         << " usbCompletion="
         << (st.usb_completion_available ? "available" : "unavailable")
         << " usbSched[enq=" << st.scheduler_video_frames_enqueued
         << "(win=" << sched_enqueued_snapshot.window_delta
         << " last=" << sched_enqueued_snapshot.last_completed_window_delta
         << ") sub=" << st.scheduler_video_frames_submitted
         << " fail=" << st.scheduler_video_frames_failed
         << " drop=" << st.scheduler_video_frames_dropped
         << " partialB=" << st.scheduler_video_bytes_partial << "]";
    }
    char usb_meta_buf[48]{};
    std::snprintf(usb_meta_buf, sizeof(usb_meta_buf),
                  " bcdUSB=0x%04x maxPkt=%u",
                  static_cast<unsigned>(ch->session->usb_bcd()),
                  static_cast<unsigned>(ch->session->bulk_out_max_packet()));
    ss << " bulkErr=" << st.bulk_errors
       << " usbSpeed=" << ch->session->usb_speed_label() << usb_meta_buf
       << " outSlots=" << ch->session->active_out_slots();
    ss << " phases["
       << deskmate::platform::format_performance_stage(capture_snapshot)
       << "; " << deskmate::platform::format_performance_stage(encode_snapshot)
       << "; compat_" << deskmate::platform::format_performance_stage(send_snapshot)
       << "]"
       << " kf=" << keyframe_snapshot.cumulative
       << "(win=" << keyframe_snapshot.window_delta
       << " last=" << keyframe_snapshot.last_completed_window_delta
       << " rollback=" << keyframe_snapshot.rollback_count << ")"
       << " idrReject=" << idr_reject_snapshot.cumulative
       << "(win=" << idr_reject_snapshot.window_delta
       << " last=" << idr_reject_snapshot.last_completed_window_delta
       << " rollback=" << idr_reject_snapshot.rollback_count << ")"
       << " unrec=" << unrec_snapshot.cumulative
       << "(win=" << unrec_snapshot.window_delta
       << " last=" << unrec_snapshot.last_completed_window_delta
       << " rollback=" << unrec_snapshot.rollback_count << ")"
       << " mftCong=" << mft_snapshot.cumulative
       << "(win=" << mft_snapshot.window_delta
       << " last=" << mft_snapshot.last_completed_window_delta
       << " rollback=" << mft_snapshot.rollback_count << ")"
       << " usbCong=" << usb_congestion_snapshot.cumulative
       << "(win=" << usb_congestion_snapshot.window_delta
       << " last=" << usb_congestion_snapshot.last_completed_window_delta
       << " rollback=" << usb_congestion_snapshot.rollback_count << ")"
       << " sendBackpressure=" << backpressure_snapshot.cumulative
       << "(win=" << backpressure_snapshot.window_delta
       << " last=" << backpressure_snapshot.last_completed_window_delta
       << " rollback=" << backpressure_snapshot.rollback_count << ")"
       << " targetBitrateKbps=" << lan.target_bitrate_kbps
       << " lan-bytes[udp=" << lan.udp_bytes_sent
       << " data=" << lan.udp_data_bytes_sent
       << " fec=" << lan.udp_fec_bytes_sent
       << " partial=" << lan.udp_partial_bytes_sent
       << " tcp=" << (ch->is_lan ? st.tx_bytes : 0U)
       << " udpWin=" << udp_snapshot.window_delta
       << " udpLast=" << udp_snapshot.last_completed_window_delta
       << " tcpWin=" << tcp_snapshot.window_delta
       << " tcpLast=" << tcp_snapshot.last_completed_window_delta
       << " fecWin=" << fec_snapshot.window_delta
       << " fecLast=" << fec_snapshot.last_completed_window_delta
       << " fallbackAttempts=" << lan.fallback_attempts
       << " fallbackQueued=" << lan.fallback_tcp_queued_frames
       << " fallbackRejected=" << lan.fallback_tcp_rejected_frames
       << " fallbackResolved=" << lan.fallback_resolved_attempts
       << " failed=" << lan.udp_frames_failed << "]"
       << " fallbackReasons[noBind=" << lan.fallback_no_bind_frames
       << " config=" << lan.fallback_config_frames
       << " frameTooLarge=" << lan.fallback_frame_too_large_frames
       << " sessionGate=" << lan.fallback_session_gate_frames
       << " streamMismatch=" << lan.fallback_stream_mismatch_frames
       << " sendError=" << lan.fallback_send_error_frames << "]"
       << " sessionGateSub[notStreaming="
       << lan.fallback_session_not_streaming
       << " pendingIdr=" << lan.fallback_session_pending_idr
       << " pendingTcpB=" << lan.fallback_session_pending_tcp_bytes << "]";
    if (ch->is_lan) {
      ss << " "
         << deskmate::platform::format_lan_udp_diagnostics(
                lan, ch->capture_diag.has_origin, ch->capture_diag.origin_ns);
      if (lan.prev_stream.valid) {
        const auto& ps = lan.prev_stream;
        ss << " prevLanStream[streamId=" << ps.stream_id
           << " udpFrames=" << ps.udp_sent_frames
           << " udpBytes=" << ps.udp_bytes
           << " fallbackTcpQueued=" << ps.fallback_tcp_queued
           << " frameTooLarge=" << ps.fallback_frame_too_large
           << " noBind=" << ps.fallback_no_bind
           << " sessionGate=" << ps.fallback_session_gate
           << " pendingTcpB=" << ps.fallback_session_pending_tcp_bytes
           << " cfgRx=" << ps.cfg_rx
           << " bindOk=" << ps.bind_ok
           << " firstCfgMs="
           << (ps.first_cfg_ms >= 0 ? std::to_string(ps.first_cfg_ms)
                                    : std::string("none"))
           << " bindMs="
           << (ps.bind_ms >= 0 ? std::to_string(ps.bind_ms)
                               : std::string("none"))
           << "]";
      }
    }
    const std::uint64_t live_last_frame_ns =
        ch->last_encoded_frame_ns.load(std::memory_order_acquire);
    ss << " "
       << format_capture_lifecycle_diagnostic(ch->capture_diag,
                                              live_last_frame_ns != 0U,
                                              live_last_frame_ns);
    ss << " recovery[gen=" << st.idr_recovery_generation
       << " requests=" << st.idr_recovery_requests
       << " peer=" << st.idr_recovery_peer_requests
       << " congestion=" << st.idr_recovery_congestion_requests
       << " localMode=" << st.idr_recovery_local_mode_requests
       << " firstWrite=" << st.idr_recovery_first_writes
       << "(" << first_write_semantics << ")"
       << " completed=" << st.idr_recovery_completed
       << " active=" << st.idr_recovery_active_records
       << " hasWait=" << (st.idr_recovery_has_last_wait ? "true" : "false")
       << " lastWaitMs="
       << static_cast<double>(st.idr_recovery_last_wait_ns) / 1'000'000.0
       << " maxWaitMs="
       << static_cast<double>(st.idr_recovery_max_wait_ns) / 1'000'000.0
       << " source=" << st.idr_recovery_last_source
       << " waitSource=" << st.idr_recovery_last_wait_source
       << " completedSource=" << st.idr_recovery_last_completed_source
       << " requestSource=" << st.idr_recovery_last_request_source
       << " localForcedKeyframes=" << st.local_forced_keyframe_requests
       << "(unconfirmable)"
       << " configFirstFrames=" << st.config_first_frame_requests << "]";
    if (ch->capture != nullptr) {
      ss << " captured=" << ch->capture->received_frame_count()
         << " encoded=" << ch->capture->encoded_frame_count()
         << " captureDropped=" << ch->capture->dropped_frame_count();
      const std::string enc = ch->capture->status_summary();
      if (!enc.empty()) {
        ss << " enc=\"" << enc << "\"";
      }
    }
    if (!ch->capture_error.empty()) {
      ss << " captureErr=" << ch->capture_error;
    }
    ss << "\n";
    if (ch->capture != nullptr) {
      char usb_buf[160]{};
      std::snprintf(
          usb_buf, sizeof(usb_buf),
          "usbUrbMax=%.1fms usbGapMax=%.1fms usbBlocked=%llu pendB=%zu",
          static_cast<double>(st.usb_urb_max_us) / 1000.0,
          static_cast<double>(st.usb_gap_max_us) / 1000.0,
          static_cast<unsigned long long>(st.usb_blocked_count),
          ch->session->pending_video_bytes());
      const std::string cap_jitter = ch->capture->jitter_summary();
      ss << "  jitter(5s): "
         << (cap_jitter.empty() ? std::string{} : (cap_jitter + " "))
         << usb_buf << "\n";
    }
  }
  {
    const auto last_disconnect =
        last_disconnect_.valid ? last_disconnect_ : deskmate::platform::RecentDisconnect{};
    ss << "- last-disconnect valid="
       << (last_disconnect.valid ? "true" : "false")
       << " reason=\"" << last_disconnect.reason
       << "\" generation=" << last_disconnect.generation
       << " linkId=" << last_disconnect.link_id
       << " atUnixMs=" << last_disconnect.at_unix_ms << "\n";
    const auto reconnect =
        reconnect_timing_.attempts != 0 ? reconnect_timing_
                                        : deskmate::platform::ReconnectTiming{};
    ss << "- reconnect attempts=" << reconnect.attempts
       << " completed=" << reconnect.completed
       << " lastMs=" << reconnect.last_duration_ms
       << " maxMs=" << reconnect.max_duration_ms
       << " lastSource=\"" << reconnect.last_source << "\"\n";
  }
  ss << "\n--- 最近日志 ---\n";
  std::lock_guard llock(log_mutex_);
  for (const auto& line : logs_) {
    ss << line << "\n";
  }
  return ss.str();
}

std::string HostController::diagnostic_text() {
  std::lock_guard lock(mutex_);
  return build_diagnostic_locked();
}

}  // namespace deskmate::windows
