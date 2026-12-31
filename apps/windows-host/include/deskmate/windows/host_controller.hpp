#pragma once

#include "deskmate/lan_policy.hpp"
#include "deskmate/platform/clipboard_sync.hpp"
#include "deskmate/platform/lan_host_service.hpp"
#include "deskmate/platform/performance_diagnostics.hpp"
#include "deskmate/windows/aoa_links.hpp"
#include "deskmate/windows/audio_capture.hpp"
#include "deskmate/windows/capture_encoder.hpp"
#include "deskmate/windows/capture_sync_worker.hpp"
#include "deskmate/windows/host_state.hpp"
#include "deskmate/windows/input_injector.hpp"
#include "deskmate/windows/libusb_aoa.hpp"
#include "deskmate/windows/touchbar_coordinator.hpp"
#include "deskmate/windows/uipi_guard.hpp"
#include "deskmate/windows/updater.hpp"
#include "deskmate/windows/virtual_display.hpp"
#include "deskmate/windows/virtual_mic.hpp"
#include "deskmate/windows/window_snapback.hpp"

#include <atomic>
#include <condition_variable>
#include <cstdint>
#include <deque>
#include <functional>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <string_view>
#include <thread>
#include <unordered_map>
#include <vector>

namespace deskmate::windows {

struct HostOptions {
  std::uint16_t width{1920};
  std::uint16_t height{1200};
  std::uint16_t refresh_hz{60};
  bool refresh_hz_explicit{false};
  bool hevc{true};
  bool codec_explicit{false};
  bool size_explicit{false};
  bool auto_match{true};
  bool list_monitors{false};
  bool dry_run{false};
  bool headless{false};
};

// Windows host lifecycle event distinguishing transient sleep/hibernate from
// terminal session shutdown (WM_ENDSESSION) that must tear down virtual displays.
enum class HostSystemEvent {
  WillSleep,
  SessionEnding,
};

struct HostSystemEventPolicy {
  bool destroy_virtual_displays{false};
  bool stop_captures{false};
  bool stop_audio_and_mic{false};
  bool forward_will_sleep{false};
  bool preserve_sleep_resume_state{false};
};

[[nodiscard]] constexpr HostSystemEventPolicy evaluate_host_system_event_policy(
    HostSystemEvent event) noexcept {
  if (event == HostSystemEvent::SessionEnding) {
    return {true, true, true, true, false};
  }
  return {false, false, true, true, true};
}

// Resolves screen_locked state when the system resumes from sleep.
// Power resume itself must never clear a previously latched lock: only an
// explicit WTS_SESSION_UNLOCK clears screen_locked_. If the host was not marked
// locked yet but the OS reports the session is locked on wake (for example
// "require sign-in on wakeup"), latch locked immediately.
[[nodiscard]] constexpr bool resolve_screen_locked_on_resume(
    bool was_locked, std::optional<bool> os_session_locked) noexcept {
  if (was_locked) {
    return true;
  }
  return os_session_locked.value_or(false);
}

// Queries the current Windows session lock state via WTSSessionInfoEx.
// Returns true if locked, false if unlocked, or std::nullopt if unavailable or
// indeterminate (including non-Windows builds).
[[nodiscard]] std::optional<bool> query_windows_session_locked() noexcept;

enum class ClipboardWriteResult : std::uint8_t {
  Written = 0,
  Skipped = 1,
  Failed = 2,
};

struct ClipboardWriteOps {
  std::function<bool(const std::string& utf8,
                     std::vector<std::uint16_t>& out_utf16)>
      convert_to_utf16;
  std::function<std::uintptr_t(const std::vector<std::uint16_t>& utf16)>
      prepare_global_mem;
  std::function<void(std::uintptr_t mem)> free_global_mem;
  std::function<std::uintptr_t()> create_owner_window;
  std::function<void(std::uintptr_t owner_hwnd)> destroy_owner_window;
  std::function<bool(std::uintptr_t owner_hwnd)> open_clipboard;
  // Optional: snapshots existing CF_UNICODETEXT content while the clipboard is
  // open and before EmptyClipboard() runs so a subsequent SetClipboardData()
  // failure can restore it.
  std::function<bool(std::vector<std::uint16_t>& out_utf16)>
      snapshot_existing_utf16;
  std::function<void()> before_empty_clipboard;
  // Optional: invoked when EmptyClipboard() or SetClipboardData() fails after
  // before_empty_clipboard() ran so the caller can roll back loop-guard
  // suppression for the failed remote write (and suppress echo of restored
  // backup text when backup_restored is true).
  std::function<void(bool backup_restored,
                     const std::vector<std::uint16_t>& backup_utf16)>
      on_write_failed;
  std::function<bool()> empty_clipboard;
  std::function<bool(std::uintptr_t mem)> set_clipboard_data;
  std::function<void()> close_clipboard;
};

struct ClipboardWriteOutcome {
  bool ok{false};
  const char* error_stage{nullptr};
  bool original_preserved{true};
  bool original_lost{false};
  bool backup_restored{false};
};

// Executes the safe clipboard write transaction:
// 1. Convert UTF-8 to UTF-16 and allocate/populate global memory before
//    opening or emptying the clipboard so failures never destroy existing
//    clipboard contents.
// 2. Require a valid non-null owner window handle for OpenClipboard so
//    EmptyClipboard assigns a real owner and SetClipboardData can succeed.
// 3. Free the allocated memory on any failure before SetClipboardData takes
//    ownership; never free it after SetClipboardData succeeds.
// 4. Close the clipboard if and only if OpenClipboard succeeded, and destroy
//    the temporary owner window afterwards.
[[nodiscard]] ClipboardWriteOutcome execute_clipboard_write_transaction(
    const std::string& utf8, const ClipboardWriteOps& ops);

struct UsbConflictPollInput {
  bool has_channels{false};
  bool port_busy_now{false};
  bool scanned_empty{true};
  bool manual_scan_active{false};
  bool conflict_scan_due{false};
};

struct UsbConflictPollDecision {
  bool clear_conflicts{false};
  bool clear_dismissed{false};
  bool clear_message{false};
  bool clear_manual_flag{false};
  bool trigger_scan{false};
};

[[nodiscard]] constexpr UsbConflictPollDecision evaluate_usb_conflict_poll(
    const UsbConflictPollInput& in) noexcept {
  if (in.has_channels) {
    return {true, true, true, true, false};
  }
  if (in.port_busy_now) {
    return {false, false, false, true, in.conflict_scan_due};
  }
  if (!in.manual_scan_active) {
    return {true, true, false, false, false};
  }
  return {false, false, false, false, false};
}

struct FirstFrameTimeoutDiagnosticInput {
  std::string fail_reason;
  std::string active_paths_summary;
  std::string capture_snapshot;
  std::string gpu_hint;
  VirtualDisplayFailureInfo vdd_failure;
};

[[nodiscard]] std::string format_first_frame_timeout_diagnostic(
    const FirstFrameTimeoutDiagnosticInput& input);

[[nodiscard]] std::string format_first_frame_timeout_error_summary(
    const std::string& base_error,
    const VirtualDisplayFailureInfo& vdd_failure);

class HostController {
 public:
  explicit HostController(HostOptions options = {},
                          std::string settings_path = {});
  ~HostController();

  HostController(const HostController&) = delete;
  HostController& operator=(const HostController&) = delete;

  void start();
  void stop();

  // Actions invoked by the UI, System Tray Popover, or system notifications.
  void set_service_running(bool enabled);
  void set_video_enabled(bool enabled);
  void set_input_enabled(bool enabled);
  void set_link_video_enabled(std::uint64_t link_id, bool enabled);
  void set_link_input_enabled(std::uint64_t link_id, bool enabled);
  int switch_link_transport(std::uint64_t link_id,
                            const std::string& target_transport);
  void set_clipboard_sync_enabled(bool enabled);
  [[nodiscard]] bool should_capture_local_clipboard() const;
  void on_local_clipboard_text(const std::string& utf8);
  void notify_clipboard_too_large();
  ClipboardWriteResult handle_remote_clipboard_text(const std::string& utf8);
  void set_audio_device_enabled(const std::string& device_id, bool enabled);
  void set_audio_mute_host(bool muted);
  void set_auto_switch_default_input_for_virtual_mic(bool enabled);
  void toggle_link_mic(std::uint64_t link_id);
  void refresh_virtual_mic_driver();
  void set_touch_input_mode(TouchInputMode mode);
  void set_multi_finger_gesture_mode(MultiFingerGestureMode mode);
  void set_game_touch_multi_finger_gestures(bool enabled);
  void set_auto_virtual_display(bool enabled);
  void set_window_snapback_enabled(bool enabled);
  void set_idle_fps_policy(bool enabled, int idle_fps);
  void choose_monitor(std::uintptr_t handle);
  void set_default_position(DisplayPosition pos);
  void set_default_virtual_scale_percent(int scale_percent);
  void select_link(std::uint64_t link_id);
  void set_link_position(std::uint64_t link_id, DisplayPosition pos);
  void set_link_work_mode(std::uint64_t link_id,
                          deskmate::protocol::WorkMode mode);
  void set_link_scale_preset(std::uint64_t link_id, DisplayScalePreset preset);
  void set_link_scale_percent(std::uint64_t link_id, int scale_percent);
  void set_link_mirror_source(std::uint64_t link_id,
                              const std::string& monitor_device_name);
  void set_link_quality_preset(std::uint64_t link_id,
                               deskmate::protocol::StreamQualityPreset preset);
  bool set_global_performance_preset(const std::string& preset_id);
  bool set_device_performance_preset(
      const std::string& device_id, std::uint64_t link_id,
      const std::optional<std::string>& preset_id);
  bool set_device_priority_tier(const std::string& device_id,
                                std::uint64_t link_id,
                                const std::string& priority_id);
  void apply_display_layout(const std::vector<MonitorPlacement>& placements);
  void refresh_displays();
  void disconnect_link(std::uint64_t link_id);
  void reconnect_device(const std::string& device_id = {});
  void set_launch_at_login(bool enabled);
  void open_startup_settings();
  void set_auto_start_service(bool enabled);
  void set_auto_connect_on_plug(bool enabled);
  void refresh_devices();
  void set_device_allowed(const std::string& device_id, bool allowed);
  void set_device_manual_connect_only(const std::string& device_id,
                                      bool manual_only);
  void connect_pending_device(const std::string& device_id);
  void set_device_preferred_position(const std::string& device_id,
                                     std::optional<DisplayPosition> pos);
  void rename_device(const std::string& device_id, const std::string& name);
  void remove_device(const std::string& device_id);
  void retry();
  void notify_device_change();
  void handle_host_event(deskmate::protocol::HostEvent event);
  void handle_host_system_event(HostSystemEvent event);
  void handle_session_ending();
  void handle_screen_lock_changed(bool locked);
  void handle_system_resume();
  [[nodiscard]] bool is_screen_locked() const noexcept;
  [[nodiscard]] bool is_system_sleeping() const noexcept;
  void notify_system_resume();
  void notify_window_shown();

  void set_lan_service_enabled(bool enabled);
  void set_lan_preferred_ip(const std::string& ip);
  void refresh_lan_pairing();
  bool revoke_lan_device(const std::string& fingerprint);
  bool clear_lan_trusted_devices();
  void fix_lan_firewall_async();

  void bind_winusb_driver();
  void install_usbdk_driver();
  void resolve_usb_conflicts();
  void scan_usb_conflicts_now();
  void dismiss_usb_conflicts();

  void check_for_updates(bool manual = true);
  void skip_available_update();
  void clear_skipped_update();
  void mark_update_notified(const std::string& version);
  void install_available_update();
  void set_auto_check_updates(bool enabled);
  void set_update_mirror_prefix(const std::string& prefix);
  void set_update_state_changed_callback(std::function<void()> callback);
  void set_ui_theme_mode(const std::string& mode);
  void set_ui_accent_preset(const std::string& preset);
  void set_ui_accent_custom_hex(const std::string& hex);
  void set_ui_reduce_motion(bool enabled);
  void set_ui_sidebar_collapsed(bool collapsed);
  void set_perf_window_pinned(bool pinned);
  void set_perf_window_compact(bool compact);
  void set_perf_window_details_expanded(bool expanded);
  void set_perf_window_position(int x, int y);
  void cleanup_legacy_update_files();

  void dismiss_uipi_prompt();
  bool trigger_elevated_restart();
  bool request_elevated_restart(std::string& message);

  [[nodiscard]] HostUiState snapshot_ui_state();
  [[nodiscard]] std::string diagnostic_text();

 private:
  friend struct HostControllerDisplayTestAccess;

  struct DisplayOperations {
    std::function<std::vector<MonitorInfo>()> enumerate{enumerate_monitors};
    std::function<bool(const std::vector<MonitorPlacement>&,
                       MonitorLayoutApplyResult*)> apply_layout{apply_monitor_layout};
    std::function<std::unique_ptr<CaptureEncoder>()> make_capture{make_capture_encoder};
  };
  friend struct HostControllerTestAccess;
  struct LinkChannel {
    std::uint64_t link_id{};
    std::string key;
    deskmate::platform::AoaIdentity identity;
    std::string device_id;
    std::string device_name;
    bool is_lan{false};
    bool is_usb_ip{false};
    std::string lan_fingerprint;
    std::string lan_peer_ip;
    std::string arbiter_key;
    deskmate::protocol::ClientPlatform arbiter_peer_platform{
        deskmate::protocol::ClientPlatform::Unknown};
    DisplayPosition position{DisplayPosition::Right};
    std::optional<SavedDisplayPlacement> saved_placement;
    std::optional<std::pair<int, int>> last_applied_origin;
    DisplayScalePreset scale_preset{DisplayScalePreset::Standard};
    int scale_percent{0};
    std::string mirror_source_device_name;
    std::optional<deskmate::protocol::StreamQualityPreset> quality_override;
    std::optional<std::string> performance_preset_override;
    std::string priority_tier{"auto"};
    double last_applied_priority_weight{1.0};
    std::atomic<std::uint8_t> cached_readiness_stage{0};
    std::atomic<std::uint32_t> cached_surface_generation{0};
    std::atomic<std::uint16_t> cached_peer_protocol_caps{0};
    std::atomic<bool> cached_peer_is_legacy{false};

    std::shared_ptr<LinkSession> session;
    mutable std::mutex capture_mutex;
    std::unique_ptr<CaptureEncoder> capture;
    std::atomic<bool> capture_active{false};
    std::atomic<bool> capture_dirty{true};
    std::atomic<bool> capture_force_restart{false};
    CaptureSyncWorker capture_sync;
    mutable std::mutex injector_mutex;
    std::unique_ptr<InputInjector> injector;
    std::uintptr_t monitor_handle{};
    std::string monitor_device_name;
    std::uint32_t monitor_display_id{};
    // Stable DisplayConfig identity of the monitor this link captures.
    // HMONITOR and \\.\DISPLAYn are re-assigned by topology/mode changes, so
    // every re-resolve goes through these ids first.
    std::uint32_t monitor_adapter_low{};
    std::int32_t monitor_adapter_high{};
    std::uint32_t monitor_target_id{};
    bool display_binding_ready{false};
    // Protected by injector_mutex and compared with the session's live mode.
    std::optional<deskmate::protocol::WorkMode> input_target_mode;
    bool owns_virtual_display{false};
    bool dpi_scale_applied{false};
    bool snapback_restored_for_display{false};
    bool awaiting_client_hello_active{false};
    std::chrono::steady_clock::time_point awaiting_client_hello_since{};
    deskmate::protocol::WorkMode capture_work_mode{
        deskmate::protocol::WorkMode::ExtendedDisplay};
    std::uint64_t capture_quality_revision{0};
    std::uint64_t capture_color_profile_revision{0};
    std::uint64_t last_color_profile_rev{0};
    deskmate::protocol::ColorProfileMode requested_color_profile_mode{
        deskmate::protocol::ColorProfileMode::Auto};
    std::uint8_t requested_dynamic_range_raw{0};
    deskmate::protocol::DynamicRangeMode requested_dynamic_range_mode{
        deskmate::protocol::DynamicRangeMode::Sdr8Bit};
    bool unknown_dynamic_range_fallback{false};
    bool runtime_main10_fallback_latched{false};
    bool runtime_hevc_fallback_attempted{false};
    deskmate::protocol::PixelFormat active_capture_pixel_format{
        deskmate::protocol::PixelFormat::Nv12};
    deskmate::protocol::DynamicRangeMode capture_effective_dynamic_range{
        deskmate::protocol::DynamicRangeMode::Sdr8Bit};
    bool capture_fallback_8bit{false};
    bool capture_parsec_vdd_hdr_limited{false};
    bool pending_color_profile_ack{false};
    deskmate::protocol::ColorProfileMode pending_color_profile_mode{
        deskmate::protocol::ColorProfileMode::Auto};
    deskmate::protocol::DynamicRangeMode pending_color_profile_dynamic_range{
        deskmate::protocol::DynamicRangeMode::Sdr8Bit};
    bool pending_color_profile_fallback_8bit{false};
    std::string effective_color_space_label{"sRGB (BT.709)"};
    std::optional<deskmate::protocol::StreamProfile> capture_profile;
    EffectiveCaptureConfig capture_effective_config{};
    CaptureLifecycleDiagnostics capture_diag{};
    std::atomic<std::uint64_t> last_encoded_frame_ns{0};
    std::atomic<std::uint64_t> capture_start_gen{0};
    std::atomic<std::uint64_t> pending_first_frame_gen{0};
    std::uint64_t capture_startup_timings_gen{0};
    std::uint64_t early_first_frame_log_gen{0};
    StrictFirstFrameWatchdog strict_watchdog{};
    std::atomic<bool> strict_watchdog_recover_pending{false};
    std::uint64_t session_stall_last_captured{0};
    std::uint64_t session_stall_started_ns{0};
    std::uint64_t session_stall_last_restart_ns{0};
    int session_stall_restarts{0};
    std::atomic<bool> dupl_not_available_hint_active{false};
    std::string terminal_override_reason;
    std::uint16_t extended_native_width{0};
    std::uint16_t extended_native_height{0};
    std::uint16_t extended_native_refresh_hz{0};
    ResolutionReconfigureGuard resolution_reconfigure_guard;
    double capture_refresh_hz{0.0};
    std::string capture_error;
    VirtualDisplayFailureInfo last_vdd_failure;
    std::string last_error;
    std::chrono::steady_clock::time_point retry_after{};
    std::atomic<std::int64_t> retry_after_ns{0};

    // Telemetry state
    std::chrono::steady_clock::time_point last_metric_time{};
    std::uint64_t last_metric_frames{0};
    std::uint64_t last_metric_tx_bytes{0};
    std::uint64_t last_metric_captured{0};
    std::uint64_t last_metric_new_captured{0};
    std::uint64_t last_metric_idle_repeat{0};
    std::uint64_t last_metric_encoded{0};
    deskmate::platform::CounterWindow capture_window;
    deskmate::platform::CounterWindow encode_window;
    deskmate::platform::CounterWindow send_window;
    deskmate::platform::CounterWindow udp_frames_window;
    deskmate::platform::CounterWindow tcp_frames_written_window;
    deskmate::platform::CounterWindow usb_submit_accepted_window;
    deskmate::platform::CounterWindow scheduler_enqueued_window;
    deskmate::platform::CounterWindow udp_bytes_window;
    deskmate::platform::CounterWindow tcp_bytes_window;
    deskmate::platform::CounterWindow fec_window;
    deskmate::platform::CounterWindow unrecoverable_window;
    deskmate::platform::CounterWindow keyframe_window;
    deskmate::platform::CounterWindow idr_reject_window;
    deskmate::platform::CounterWindow mft_congestion_window;
    deskmate::platform::CounterWindow usb_congestion_window;
    deskmate::platform::CounterWindow send_backpressure_window;
    deskmate::platform::CounterWindow dropped_window;
    deskmate::platform::CounterWindow reconnect_window;
    deskmate::platform::RecentDisconnect last_disconnect{};
    deskmate::platform::ReconnectTiming reconnect_timing{};
    std::uint64_t session_generation{0};
    std::uint64_t previous_sent_frames{0};
    std::uint64_t previous_udp_bytes{0};
    std::uint64_t previous_tcp_bytes{0};
    std::uint64_t previous_keyframes{0};
    std::uint64_t previous_mft_congestion{0};
    std::uint64_t previous_send_backpressure{0};
    std::uint64_t previous_reconnects{0};
    bool send_backpressure_active{false};
    bool mft_congestion_active{false};
    std::uint64_t write_blocked_events{0};
    std::uint64_t last_write_blocked_count{0};
    std::chrono::steady_clock::time_point reconnect_started_at{};
    std::uint64_t last_mft_congestion{0};
    int live_fps{0};
    int live_capture_fps{0};
    int live_encode_fps{0};
    std::optional<double> live_capture_new_fps;
    std::optional<double> live_capture_idle_repeat_fps;
    std::optional<double> live_encode_fps_opt;
    std::optional<double> live_send_fps_opt;
    std::optional<double> live_encode_ms;
    std::optional<std::uint32_t> live_send_queue_depth;
    bool live_is_idle_paced{false};
    double live_bitrate_mbps{0.0};
    std::uint32_t last_applied_abr_bitrate_kbps{0};
    std::chrono::steady_clock::time_point last_device_touch{};
    std::atomic<std::int64_t> last_mouse_ns{0};

    // Per-link dedicated full-duplex worker
    std::thread worker;
    std::mutex wake_mutex;
    std::condition_variable wake_cv;
#ifdef _WIN32
    void* wake_event{nullptr};
#endif
    // Written under wake_mutex and also polled by the link worker; keeping it
    // atomic removes the unlocked store that used to swallow a fresh wake.
    std::atomic<bool> wakeup{false};
    std::atomic<bool> mic_enabled{false};
    std::atomic<bool> mic_muted{false};
    std::atomic<std::uint64_t> mic_owner_gen{0};
    std::atomic<bool> mic_permission_denied{false};
    std::atomic<bool> mic_stop_pending{false};
    std::atomic<float> mic_rms_level{0.0F};

    std::atomic<bool> video_enabled{true};
    std::atomic<bool> input_enabled{true};
    std::atomic<bool> stop_requested{false};
    std::atomic<bool> disconnect_requested{false};
    std::atomic<bool> reconnect_requested{false};
    std::atomic<bool> finished{false};

    void reset_capture_negotiation_state() {
      capture_profile.reset();
      capture_effective_config = {};
      last_encoded_frame_ns.store(0, std::memory_order_release);
      pending_first_frame_gen.store(0, std::memory_order_release);
      extended_native_width = 0;
      extended_native_height = 0;
      extended_native_refresh_hz = 0;
      resolution_reconfigure_guard.reset();
      last_color_profile_rev = 0;
      requested_color_profile_mode =
          deskmate::protocol::ColorProfileMode::Auto;
      requested_dynamic_range_raw = 0;
      requested_dynamic_range_mode =
          deskmate::protocol::DynamicRangeMode::Sdr8Bit;
      unknown_dynamic_range_fallback = false;
      runtime_main10_fallback_latched = false;
      active_capture_pixel_format = deskmate::protocol::PixelFormat::Nv12;
      capture_effective_dynamic_range =
          deskmate::protocol::DynamicRangeMode::Sdr8Bit;
      capture_fallback_8bit = false;
      capture_parsec_vdd_hdr_limited = false;
      pending_color_profile_ack = false;
    }
  };

  void start_service_internal();
  void stop_service_internal();
  void start_lan_services();
  void stop_lan_services();
  void lan_worker_loop();
  void attach_lan_peer(deskmate::platform::AcceptedLanPeer peer);
  void register_win_mdns(std::uint16_t tcp_port, const std::string& host_name,
                         const std::string& host_fp);
  void unregister_win_mdns();
  void notify_arbiter_usb_connected(const std::shared_ptr<LinkChannel>& ch);
  void notify_arbiter_usb_disconnected(const std::shared_ptr<LinkChannel>& ch);
  void notify_arbiter_lan_disconnected(const std::shared_ptr<LinkChannel>& ch);
  void sync_lan_silence_states();
  void refresh_lan_local_ips_locked();
  void apply_lan_interfaces_locked(
      const platform::LocalLanInterfaces& ifaces);
  void refresh_lan_firewall_status_locked(bool force_query);
  void populate_lan_ui_state(HostUiState& view) const;
  void discovery_loop();
  void link_worker_loop(const std::shared_ptr<LinkChannel>& ch);
  void reap_finished_channels();
  void request_capture_sync(const std::shared_ptr<LinkChannel>& ch,
                            bool force_even_if_in_flight = true);
  void ensure_capture_for_channel(const std::shared_ptr<LinkChannel>& ch);
  void stop_capture_for_channel(const std::shared_ptr<LinkChannel>& ch);
  void stop_capture_for_channel_locked(const std::shared_ptr<LinkChannel>& ch);
  void sync_audio_capture();
  void stop_audio_capture();
  struct MicAcquireResult {
    bool acquired{false};
    bool send_failed{false};
    bool preempted_stop_deferred{false};
    std::uint64_t generation{0};
    bool auto_switch_default_input{true};
    bool skipped_silenced{false};
    std::string start_error;
    std::string active_device_name;
    std::shared_ptr<LinkChannel> preempted;
  };
  MicAcquireResult acquire_mic_ownership_for_link(
      const std::shared_ptr<LinkChannel>& ch,
      const deskmate::protocol::MicControlMessage& control_msg,
      bool skip_if_lan_silenced);
  void release_mic_ownership_for_link(const std::shared_ptr<LinkChannel>& ch);
  bool release_mic_ownership_and_send_stop(
      const std::shared_ptr<LinkChannel>& ch, bool* stop_deferred_out);
  bool flush_pending_mic_stop_for_channel(
      const std::shared_ptr<LinkChannel>& ch);
  void clear_all_mic_ownership(bool reset_channels);
  [[nodiscard]] bool is_mic_owner_current(std::uint64_t link_id,
                                          std::uint64_t generation) const;
  void start_spectrum_worker();
  void stop_spectrum_worker();
  void enqueue_spectrum_pcm(const std::uint8_t* pcm_data,
                            std::size_t byte_count);
  void restart_all_captures();
  void refresh_active_captures_after_resume(const char* source);
  struct PreparingDisplayLayout {
    std::uint64_t link_id;
    deskmate::protocol::WorkMode work_mode;
    MonitorInfo monitor;
  };
  void rearrange_monitors(const PreparingDisplayLayout* preparing = nullptr);
  void bind_display_input_locked(LinkChannel& ch, const MonitorInfo& monitor,
                                 deskmate::protocol::WorkMode work_mode);
  [[nodiscard]] const MonitorInfo* resolve_bound_extended_monitor_locked(
      const LinkChannel& channel) const;
  void refresh_monitors_locked();
  TopologyDisplayItem make_topology_item_locked(
      const MonitorInfo& m, bool include_deskmate_flag);
  void refresh_environment_if_stale(bool force = false);
  // probe_status() enumerates monitors and opens the VDD device interface, so
  // the 250 ms UI timer must not call it directly. Cache it and invalidate on
  // service start/stop, retry, display change and virtual-display mutations.
  [[nodiscard]] VirtualDisplayStatus vdd_status_cached(bool force_refresh);
  void invalidate_vdd_status();
  const MonitorInfo* pick_monitor_locked(
      const std::shared_ptr<LinkChannel>& target) const;
  const MonitorInfo* pick_physical_mirror_monitor_locked(
      const std::shared_ptr<LinkChannel>& target) const;
  [[nodiscard]] bool has_physical_monitor_locked() const;
  DisplayPosition default_position_for_new_channel_locked(
      const std::string& device_id, const std::string& serial = {}) const;
  void update_channel_metrics(const std::shared_ptr<LinkChannel>& ch);
  void apply_effective_performance_preset_locked(
      const std::shared_ptr<LinkChannel>& ch, bool trigger_sync);
  void rebalance_priority_bitrate_budgets();
  void update_power_assertion();
  void wake_channel(const std::shared_ptr<LinkChannel>& ch);
  static void signal_channel(const std::shared_ptr<LinkChannel>& ch);
  void release_virtual_display_for_channel(
      const std::shared_ptr<LinkChannel>& ch,
      std::string_view removed_message = {});
  void capture_snapback_before_destroy_unlocked(
      const std::shared_ptr<LinkChannel>& ch);
  void start_update_scheduler();
  void stop_update_scheduler();
  void update_scheduler_loop();
  void wake_update_scheduler(bool request_immediate_check = false);
  void notify_update_ui_changed();
  [[nodiscard]] std::optional<bool> query_session_locked_state() const;
  void show_clipboard_toast(std::string text, bool is_warning = false);
  [[nodiscard]] std::shared_ptr<LibusbAoaDiscovery> snapshot_discovery() const;
  void append_log(const std::string& line);
  std::string build_diagnostic_locked() const;

  HostOptions options_;
  SettingsStore store_;
  StartupManager startup_manager_;
  StartupStatus startup_status_;
  bool hevc_available_{true};
  bool hevc_main10_available_{false};
  bool native_touch_available_{false};

  mutable std::mutex log_mutex_;
  std::deque<std::string> logs_;

  std::shared_ptr<LibusbAoaDiscovery> discovery_;
  DisplayOperations display_operations_;
  std::mutex display_layout_mutex_;
  VirtualDisplayManager vdd_;
  WindowSnapbackManager window_snapback_;
  UpdateManager updater_;
  std::mutex update_sched_mutex_;
  std::condition_variable update_sched_cv_;
  std::thread update_sched_thread_;
  bool update_sched_stop_{false};
  bool update_sched_wakeup_{false};
  bool update_sched_immediate_{false};
  UpdateCheckScheduler update_scheduler_;
  std::mutex update_ui_cb_mutex_;
  std::function<void()> update_ui_cb_;
  std::thread discovery_thread_;
  std::mutex discovery_mutex_;
  std::condition_variable discovery_cv_;
  bool discovery_wakeup_{false};
  std::atomic<bool> discovery_stop_{false};

  mutable std::mutex mutex_;
  bool started_{false};
  bool service_running_{false};
  std::atomic<bool> video_enabled_{true};
  std::atomic<bool> allow_input_{true};
  std::atomic<bool> clipboard_sync_enabled_{true};
  deskmate::platform::ClipboardLoopGuard clipboard_guard_;
  std::string clipboard_toast_text_;
  bool clipboard_toast_warning_{false};
  std::uint64_t clipboard_toast_seq_{0};
  std::atomic<bool> screen_locked_{false};
  std::atomic<bool> system_sleeping_{false};
  std::function<std::optional<bool>()> session_lock_query_;
  std::chrono::steady_clock::time_point sleep_started_at_{};
  std::set<std::string> audio_target_device_ids_;
  bool audio_mute_host_{false};
  bool audio_active_{false};
  std::string audio_error_;
  std::unique_ptr<AudioCapture> audio_capture_;
  std::mutex spectrum_lifecycle_mutex_;
  std::mutex spectrum_mutex_;
  std::condition_variable spectrum_cv_;
  std::thread spectrum_thread_;
  bool spectrum_stop_{false};
  bool spectrum_has_data_{false};
  std::vector<std::uint8_t> spectrum_pending_pcm_;
  VirtualMicOutput virtual_mic_;
  // Lock ordering: mic_owner_mutex_ -> mutex_ (never acquire mic_owner_mutex_
  // while holding mutex_, wake_mutex, or any session lock).
  mutable std::mutex mic_owner_mutex_;
  std::uint64_t mic_owner_gen_{0};
  std::atomic<std::uint64_t> active_mic_link_id_{0};
  bool vbcable_installed_{false};
  std::string vbcable_device_name_;
  std::string vbcable_status_detail_;
  bool auto_switch_default_input_for_virtual_mic_{true};
  TouchBarCoordinator touch_bar_;
  TouchInputMode touch_mode_{TouchInputMode::CompatibleGestures};
  std::atomic<TouchInputMode> touch_mode_atomic_{
      TouchInputMode::CompatibleGestures};
  MultiFingerGestureMode multi_finger_gesture_mode_{
      MultiFingerGestureMode::ThreeOrFourFingers};
  bool game_touch_multi_finger_gestures_{false};
  bool auto_virtual_display_{true};
  bool window_snapback_enabled_{true};
  std::atomic<bool> idle_fps_policy_enabled_{true};
  std::atomic<int> idle_fps_{15};
  std::string global_performance_preset_{"smart_balanced"};
  DisplayPosition default_position_{DisplayPosition::Right};
  int default_virtual_scale_percent_{0};
  bool auto_start_service_{true};
  std::atomic<bool> auto_connect_on_plug_{true};
  std::string ui_theme_mode_{"system"};
  std::string ui_accent_preset_{"amber"};
  std::string ui_accent_custom_hex_{"#F5B82E"};
  bool ui_reduce_motion_{false};
  bool ui_sidebar_collapsed_{false};
  bool perf_window_pinned_{true};
  bool perf_window_compact_{false};
  bool perf_window_details_expanded_{false};
  bool perf_window_has_pos_{false};
  int perf_window_x_{0};
  int perf_window_y_{0};
  std::uintptr_t selected_monitor_{0};
  MonitorInfo manual_monitor_selection_;
  std::uint64_t selected_link_id_{0};
  std::uint64_t next_link_id_{1};

  VirtualDisplayStatus cached_vdd_status_;
  mutable std::mutex vdd_status_mutex_;
  bool vdd_status_valid_{false};
  std::chrono::steady_clock::time_point vdd_status_fetched_at_{};
  std::chrono::steady_clock::time_point last_env_refresh_{};
  std::chrono::steady_clock::time_point suppress_layout_capture_until_{};
  std::chrono::steady_clock::time_point layout_verify_until_{};
  bool layout_reapply_attempted_{false};
  std::vector<MonitorInfo> monitors_;
  std::unordered_map<std::uint64_t, std::shared_ptr<LinkChannel>> channels_;
  std::vector<std::shared_ptr<LinkChannel>> standby_channels_;
  std::vector<std::shared_ptr<LinkChannel>> finished_channels_;

  // Dry-run state
  std::unique_ptr<CaptureEncoder> dry_run_capture_;
  std::string dry_run_error_;

  // Discovery diagnostics
  std::set<std::string> online_device_ids_;
  std::vector<std::string> blocked_device_names_;
  std::vector<PendingConnectDeviceView> pending_connect_devices_;
  std::unordered_map<std::string, std::chrono::steady_clock::time_point>
      manual_connect_allow_until_;
  std::set<std::string> manually_disconnected_ids_;
  std::unordered_map<std::string, std::string> manually_disconnected_names_;
  std::unordered_map<std::string, std::string> passively_disconnected_reasons_;
  deskmate::platform::RecentDisconnect last_disconnect_{};
  deskmate::platform::ReconnectTiming reconnect_timing_{};
  std::uint64_t last_reconnect_attempts_{0};
  std::string discovery_error_;
  std::string last_usb_scan_summary_;
  std::string last_pnp_aoa_summary_;
  bool driver_missing_{false};
  bool candidate_driver_missing_{false};
  std::string driver_hint_;
  bool winusb_binding_{false};
  std::string winusb_bind_message_;
  bool usbdk_installing_{false};
  std::string usbdk_install_message_;
  std::atomic<bool> discovery_reload_requested_{false};
  std::vector<UsbConflictInfo> usb_conflicts_;
  bool usb_conflicts_resolving_{false};
  bool usb_conflicts_dismissed_{false};
  bool usb_conflicts_manual_scan_{false};
  std::string usb_conflicts_message_;
  std::chrono::steady_clock::time_point last_conflict_scan_at_{};
  std::chrono::steady_clock::time_point waiting_since_{};
  bool has_enumerated_mobile_or_accessory_{false};
  bool has_pnp_aoa_node_{false};
  bool port_busy_error_{false};
  std::uint32_t consecutive_aoa_protocol_failures_{0};
  std::string suspected_non_aoa_label_;
  [[maybe_unused]] bool power_boost_active_{false};

  struct RelaunchLifecycle {
    std::mutex mutex;
    bool alive{true};
    HostController* owner{nullptr};
  };

  bool is_elevated_{false};
  mutable std::mutex uipi_mutex_;
  UipiPromptState uipi_guard_;
  bool uipi_relaunch_in_progress_{false};
  std::string uipi_relaunch_message_;
  std::chrono::steady_clock::time_point uipi_relaunch_message_until_{};
  bool elevated_restart_requested_{false};
  std::atomic<bool> uipi_relaunch_active_{false};
  std::shared_ptr<RelaunchLifecycle> relaunch_lifecycle_;

  // LAN TCP/UDP-FEC host transport, discovery, pairing & USB-first arbitration
  std::atomic<bool> lan_service_enabled_{true};
  std::uint16_t lan_tcp_port_{deskmate::lan::kDefaultLanControlPort};
  [[maybe_unused]] std::string lan_transport_preference_{"usb_first"};
  mutable std::mutex lan_mutex_;
  deskmate::protocol::SteadyClock lan_clock_;
  std::unique_ptr<deskmate::platform::LanIdentityStore> lan_trust_store_;
  std::unique_ptr<deskmate::platform::LanPairingSessionManager> lan_pairing_;
  std::unique_ptr<deskmate::platform::LanHostServer> lan_server_;
  std::unique_ptr<deskmate::platform::LanDiscoveryResponder> lan_discovery_;
  enum class ManualTransportPreference : std::uint8_t {
    Auto = 0,
    UsbAoa = 1,
    UsbIp = 2,
    Lan = 3,
  };
  deskmate::lan::DeviceTransportArbiter lan_arbiter_;
  std::unordered_map<std::string, ManualTransportPreference>
      manual_transport_prefs_;
  std::thread lan_worker_;
  std::atomic<bool> lan_stop_{false};
  std::string lan_local_ip_;
  std::vector<std::string> lan_local_ips_;
  deskmate::platform::LocalLanInterfaces lan_local_interfaces_;
  std::vector<std::string> lan_usb_ips_;
  std::string lan_selected_ip_;
  std::string lan_mdns_status_{"未启动"};
  std::string lan_error_;
  std::string lan_firewall_hint_;
  bool lan_firewall_public_ok_{true};
  bool lan_firewall_fixing_{false};
  bool lan_firewall_auto_fix_attempted_{false};
  std::string lan_firewall_fix_message_;
  std::vector<std::string> lan_last_usb_ips_for_fw_;
#ifdef _WIN32
  void* lan_mdns_handle_{nullptr};
#endif
};

}  // namespace deskmate::windows
