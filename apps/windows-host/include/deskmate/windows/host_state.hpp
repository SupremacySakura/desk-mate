#pragma once

#include "deskmate/lan_policy.hpp"
#include "deskmate/platform/lan_host_service.hpp"
#include "deskmate/session.hpp"
#include "deskmate/windows/display_topology.hpp"
#include "deskmate/windows/input_injector.hpp"
#include "deskmate/windows/updater.hpp"
#include "deskmate/windows/usb_onboarding.hpp"
#include "deskmate/windows/virtual_display.hpp"

#include <cstdint>
#include <optional>
#include <set>
#include <string>
#include <vector>

namespace deskmate::windows {

enum class DisplayPosition {
  Right = 0,
  Left = 1,
  Top = 2,
  Bottom = 3,
};

[[nodiscard]] const char* display_position_id(DisplayPosition pos) noexcept;
[[nodiscard]] std::optional<DisplayPosition> display_position_from_id(
    const std::string& id) noexcept;
[[nodiscard]] std::string display_position_label(DisplayPosition pos);
[[nodiscard]] std::string display_position_short_label(DisplayPosition pos);

[[nodiscard]] deskmate::protocol::ClientPlatform client_platform_from_name(
    const std::string& name) noexcept;
[[nodiscard]] deskmate::protocol::ClientPlatform fallback_client_platform(
    const std::string& manufacturer, const std::string& device_name);

// Normalizes a performance preset wire id:
//   "smart_balanced" | "text_office" | "low_latency" | "high_quality" |
//   "power_saver" | "custom".
// Returns std::nullopt on unknown input.
[[nodiscard]] std::optional<std::string> normalize_performance_preset_id(
    const std::string& raw);

// Normalizes a device priority tier wire id:
//   "auto" | "prioritized" | "background".
// Returns std::nullopt on unknown input.
[[nodiscard]] std::optional<std::string> normalize_priority_tier_id(
    const std::string& raw);

// Relative bitrate weighting factor for active video sessions.
// Non-video sessions always consume 0 quota (handled at scheduling site).
[[nodiscard]] double priority_tier_weight(const std::string& tier) noexcept;

inline constexpr std::uint32_t kMinDynamicBitrateKbps = 4000U;
inline constexpr std::uint32_t kMaxDynamicBitrateKbps = 120000U;

// Resolves a session's hard single-device bitrate ceiling in kbps.
// Manual max_bitrate_mbps is clamped to [5, 120] Mbps; Auto (0) uses the
// existing quality-preset / USB-speed ceiling matching compute_target_bitrate_bps.
[[nodiscard]] std::uint32_t resolve_user_max_bitrate_kbps(
    deskmate::protocol::StreamQualityPreset preset,
    std::uint16_t max_bitrate_mbps,
    bool usb_high_speed_cap) noexcept;

struct BitrateConstraintInput {
  // Zero means "unconstrained by this bound".
  std::uint32_t user_max_bitrate_kbps{0};
  std::uint32_t link_abr_target_kbps{0};
  std::uint32_t multi_device_budget_kbps{0};
  std::uint32_t encoder_min_kbps{kMinDynamicBitrateKbps};
  std::uint32_t encoder_max_kbps{kMaxDynamicBitrateKbps};
};

// Unified hard ceiling formula applied before writing any bitrate to the encoder:
//   final_kbps = clamp(min(user_max, link_abr, multi_device_budget, encoder_max),
//                      encoder_min, encoder_max)
// Multi-device priority may only redistribute quota within bounds; it can never
// raise a device above its user ceiling or pull a weak-network ABR target back up.
[[nodiscard]] std::uint32_t compute_constrained_bitrate_kbps(
    const BitrateConstraintInput& input) noexcept;

struct PriorityBudgetEntry {
  std::uint32_t user_max_bitrate_kbps{0};
  std::uint32_t link_abr_target_kbps{0};
  std::uint32_t base_bitrate_kbps{0};
  double priority_weight{1.0};
  std::uint32_t encoder_min_kbps{kMinDynamicBitrateKbps};
  std::uint32_t encoder_max_kbps{kMaxDynamicBitrateKbps};
};

struct PriorityBudgetAllocation {
  double relative_share{1.0};
  std::uint32_t multi_device_budget_kbps{0};
  std::uint32_t final_bitrate_kbps{0};
};

[[nodiscard]] std::vector<PriorityBudgetAllocation>
allocate_priority_bitrate_budgets(
    const std::vector<PriorityBudgetEntry>& entries);

struct PerformancePresetSpec {
  deskmate::protocol::StreamQualityPreset quality_preset{
      deskmate::protocol::StreamQualityPreset::Standard};
  double bitrate_scale{1.0};
  bool updates_idle_policy{true};
  bool idle_fps_enabled{true};
  int idle_fps{-2};
};

// Returns tuning parameters for a canonical performance preset id.
// Returns std::nullopt for "custom" (preserve explicit user tuning).
[[nodiscard]] std::optional<PerformancePresetSpec>
performance_preset_spec(const std::string& preset_id) noexcept;

struct PairedDevice {
  std::string id;
  std::string default_name;
  std::string custom_name;
  std::string serial;
  std::string manufacturer;
  deskmate::protocol::ClientPlatform platform{
      deskmate::protocol::ClientPlatform::Unknown};
  bool allowed{true};
  bool manual_connect_only{false};
  std::int64_t last_connected_epoch_s{};
  std::int64_t first_paired_epoch_s{};
  std::string last_resolution;
  std::optional<DisplayPosition> preferred_position;
  std::optional<SavedDisplayPlacement> preferred_placement;
  DisplayScalePreset scale_preset{DisplayScalePreset::Standard};
  // 0 = Auto (Windows recommended scale); otherwise native % (100..500).
  int scale_percent{0};
  std::string mirror_source_device_name;
  std::optional<std::string> performance_preset;
  std::string priority_tier{"auto"};

  [[nodiscard]] std::string display_name() const;
  [[nodiscard]] deskmate::protocol::ClientPlatform resolved_platform() const;
  [[nodiscard]] static bool is_generic_name(const std::string& name);
};

struct HostPreferences {
  bool auto_virtual_display{true};
  bool window_snapback_enabled{true};
  bool idle_fps_policy_enabled{true};
  int idle_fps{15};
  std::string performance_preset{"smart_balanced"};
  DisplayPosition default_position{DisplayPosition::Right};
  // 0 = Auto (Windows recommended scale); otherwise native % (100..500).
  int default_virtual_scale_percent{0};
  bool allow_input{true};
  bool clipboard_sync_enabled{true};
  TouchInputMode touch_input_mode{TouchInputMode::CompatibleGestures};
  MultiFingerGestureMode multi_finger_gesture_mode{
      MultiFingerGestureMode::ThreeOrFourFingers};
  bool game_touch_multi_finger_gestures{false};
  bool auto_start_service{true};
  bool auto_connect_on_plug{true};
  bool auto_check_updates{true};
  std::string update_mirror_prefix;
  std::string skipped_update_version;
  std::string last_notified_update_version;
  std::string preferred_monitor_name;
  std::set<std::string> audio_target_device_ids;
  bool audio_mute_host{false};
  bool auto_switch_default_input_for_virtual_mic{true};
  bool lan_service_enabled{true};
  std::uint16_t lan_tcp_port{deskmate::lan::kDefaultLanControlPort};
  std::string lan_transport_preference{"usb_first"};
  std::string ui_theme_mode{"system"};
  std::string ui_accent_preset{"amber"};
  std::string ui_accent_custom_hex{"#F5B82E"};
  bool ui_reduce_motion{false};
  bool ui_sidebar_collapsed{false};
  bool perf_window_pinned{true};
  bool perf_window_compact{false};
  bool perf_window_details_expanded{false};
  bool perf_window_has_pos{false};
  int perf_window_x{0};
  int perf_window_y{0};
  std::vector<PairedDevice> paired_devices;
};

class SettingsStore {
 public:
  explicit SettingsStore(std::string storage_path = {});

  [[nodiscard]] const std::string& path() const { return storage_path_; }
  [[nodiscard]] HostPreferences& prefs() { return prefs_; }
  [[nodiscard]] const HostPreferences& prefs() const { return prefs_; }

  bool load();
  bool save() const;

  bool record_seen_device(
      const std::string& id, const std::string& name,
      const std::string& manufacturer, const std::string& serial,
      const std::string& resolution = {}, bool mark_connected = true,
      deskmate::protocol::ClientPlatform platform =
          deskmate::protocol::ClientPlatform::Unknown);
  void set_allowed(const std::string& id, bool allowed);
  void set_manual_connect_only(const std::string& id, bool manual_only);
  void rename(const std::string& id, const std::string& custom_name);
  void remove(const std::string& id);
  [[nodiscard]] bool is_allowed(const std::string& id) const;
  [[nodiscard]] bool is_manual_connect_only(
      const std::string& id, const std::string& serial = {}) const;
  [[nodiscard]] std::vector<std::string> blocked_device_ids() const;
  [[nodiscard]] std::string display_name_for(
      const std::string& id, const std::string& serial = {}) const;
  [[nodiscard]] std::optional<DisplayPosition> preferred_position_for(
      const std::string& id, const std::string& serial = {}) const;
  void set_preferred_position(const std::string& id,
                              std::optional<DisplayPosition> pos,
                              const std::string& serial = {});
  [[nodiscard]] std::optional<SavedDisplayPlacement> preferred_placement_for(
      const std::string& id, const std::string& serial = {}) const;
  void set_preferred_placement(const std::string& id,
                               std::optional<SavedDisplayPlacement> placement,
                               const std::string& serial = {});
  [[nodiscard]] DisplayScalePreset scale_preset_for(
      const std::string& id, const std::string& serial = {}) const;
  void set_scale_preset(const std::string& id, DisplayScalePreset preset,
                        const std::string& serial = {});
  [[nodiscard]] int scale_percent_for(const std::string& id,
                                      const std::string& serial = {}) const;
  void set_scale_percent(const std::string& id, int percent,
                         const std::string& serial = {});
  [[nodiscard]] std::string mirror_source_for(
      const std::string& id, const std::string& serial = {}) const;
  void set_mirror_source(const std::string& id,
                         const std::string& device_name,
                         const std::string& serial = {});
  [[nodiscard]] std::optional<std::string> performance_preset_for(
      const std::string& id, const std::string& serial = {}) const;
  void set_performance_preset(const std::string& id,
                              const std::optional<std::string>& preset_id,
                              const std::string& serial = {});
  [[nodiscard]] std::string priority_tier_for(
      const std::string& id, const std::string& serial = {}) const;
  void set_priority_tier(const std::string& id, const std::string& tier,
                         const std::string& serial = {});

  [[nodiscard]] static std::string relative_time_text(
      std::int64_t epoch_s, std::int64_t now_epoch_s = 0);
  [[nodiscard]] static std::int64_t now_epoch_seconds();

 private:
  [[nodiscard]] std::optional<std::size_t> find_device_index(
      const std::string& id, const std::string& serial = {}) const;
  void deduplicate_loaded_devices();
  void sort_devices();

  std::string storage_path_;
  HostPreferences prefs_;
};

struct StartupStatus {
  bool launch_at_login_enabled{false};
  std::string status_description{
      "未开启。开启后登录 Windows 时将自动运行 DeskMate。"};
  std::string error_message;
};

class StartupManager {
 public:
  [[nodiscard]] StartupStatus current_status() const;
  StartupStatus set_launch_at_login(bool enabled);
  void open_startup_settings() const;

 private:
  std::string last_error_;
};

struct DisplayChoice {
  std::uintptr_t handle{};
  std::uint32_t display_id{};
  std::string name;
  std::string title;
  int width{};
  int height{};
  int refresh_hz{};
  bool primary{};
};

struct AvailableTransportOption {
  std::string kind;
  std::string label;
  std::uint64_t link_id{0};
  bool active{false};
};

struct ActiveSessionView {
  std::uint64_t link_id{};
  std::string device_id;
  std::string device_name;
  deskmate::protocol::ClientPlatform platform{
      deskmate::protocol::ClientPlatform::Unknown};
  std::string state;
  std::string badge;
  bool linked{};
  bool streaming{};
  std::string stream_summary;
  DisplayPosition position{DisplayPosition::Right};
  deskmate::protocol::WorkMode work_mode{
      deskmate::protocol::WorkMode::ExtendedDisplay};
  DisplayScalePreset scale_preset{DisplayScalePreset::Standard};
  int scale_percent{0};
  int current_dpi_scale_percent{100};
  int recommended_dpi_scale_percent{100};
  std::vector<int> available_dpi_scale_percents;
  std::string mirror_source_device_name;
  deskmate::protocol::StreamQualityPreset quality_preset{
      deskmate::protocol::StreamQualityPreset::Standard};
  std::uint16_t max_bitrate_mbps{0};
  std::string effective_color_space_label{"sRGB (BT.709)"};
  std::string pixel_format_label{"NV12 (8-bit)"};
  bool hdr10_active{false};
  bool fallback_8bit{false};
  bool parsec_vdd_hdr_limited{false};
  int live_fps{};
  int live_capture_fps{};
  int live_encode_fps{};
  int target_refresh_hz{};
  double live_bitrate_mbps{};
  std::uint64_t session_generation{0};
  std::uint32_t lan_video_stream_id{0};
  std::uint8_t lan_key_epoch{0};
  std::string lan_active_fallback_reason{"none"};
  std::uint64_t mft_congestion_window_delta{0};
  std::uint64_t idr_reject_window_delta{0};
  std::uint64_t lan_unrecoverable_window_delta{0};
  std::uint64_t frames_dropped_backlog_delta{0};
  bool is_idle_static{false};
  bool has_active_anomaly{false};
  std::string codec_label;
  std::uint64_t input_event_count{};
  std::uint32_t display_id{};
  bool mic_enabled{false};
  bool mic_muted{false};
  float mic_rms_level{0.0F};
  bool is_lan{false};
  bool lan_silenced{false};
  std::string transport_label{"USB"};
  std::string transport_kind{"usb_aoa"};
  std::vector<AvailableTransportOption> available_transports;
  bool video_enabled{true};
  bool input_enabled{true};
  std::uint32_t lan_rtt_us{0};
  std::uint32_t lan_loss_ppm{0};
  std::uint64_t lan_fec_recovered{0};
  std::uint32_t lan_target_bitrate_kbps{0};
  std::string performance_preset{"smart_balanced"};
  std::string priority_tier{"auto"};
  std::optional<double> capture_new_fps;
  std::optional<double> capture_idle_repeat_fps;
  std::optional<double> encode_fps;
  std::optional<double> send_fps;
  std::optional<double> encode_ms;
  std::optional<std::uint32_t> send_queue_depth;
  bool is_idle_paced{false};
  std::uint16_t peer_protocol_caps{0};
  bool peer_is_legacy{false};
  std::uint8_t readiness_stage{0};
  std::uint32_t surface_generation{0};
  std::string error;
};

struct PendingConnectDeviceView {
  std::string id;
  std::string name;
  std::string manufacturer;
  std::string serial;
  deskmate::protocol::ClientPlatform platform{
      deskmate::protocol::ClientPlatform::Unknown};
  bool in_accessory_mode{false};
  bool manual_only{false};
};

[[nodiscard]] constexpr bool should_hold_device_pending(
    bool auto_connect_on_plug, bool device_manual_only,
    bool has_active_grant) noexcept {
  if (has_active_grant) {
    return false;
  }
  return !auto_connect_on_plug || device_manual_only;
}

[[nodiscard]] inline std::optional<deskmate::protocol::DisplayResolution>
resolve_extended_native_reconfigure_target(
    std::uint16_t extended_native_w, std::uint16_t extended_native_h,
    std::uint16_t extended_native_refresh_hz, std::uint16_t peer_max_w,
    std::uint16_t peer_max_h, std::uint16_t current_w,
    std::uint16_t current_h, std::uint16_t current_refresh_hz,
    bool is_reconfiguring) noexcept {
  if (is_reconfiguring) {
    return std::nullopt;
  }
  // Never override the initial negotiated resolution with peer_max_resolution
  // on first extended entry; only restore a previously recorded extended
  // baseline (e.g., returning from MirrorDisplay).
  if (extended_native_w == 0 || extended_native_h == 0) {
    return std::nullopt;
  }
  (void)peer_max_w;
  (void)peer_max_h;
  const std::uint16_t target_w = extended_native_w;
  const std::uint16_t target_h = extended_native_h;
  const std::uint16_t target_hz =
      extended_native_refresh_hz != 0 ? extended_native_refresh_hz
                                      : current_refresh_hz;
  if (target_w == current_w && target_h == current_h) {
    return std::nullopt;
  }
  deskmate::protocol::DisplayResolution res{};
  res.width = target_w;
  res.height = target_h;
  res.refresh_hz = target_hz;
  return res;
}

struct ResolutionReconfigureGuard {
  static constexpr std::uint8_t kMaxAttempts = 2;

  deskmate::protocol::WorkMode last_mode{
      deskmate::protocol::WorkMode::ExtendedDisplay};
  std::uint16_t target_width{0};
  std::uint16_t target_height{0};
  std::uint8_t attempts{0};

  void reset() noexcept {
    last_mode = deskmate::protocol::WorkMode::ExtendedDisplay;
    target_width = 0;
    target_height = 0;
    attempts = 0;
  }

  void on_mode_changed(deskmate::protocol::WorkMode mode) noexcept {
    if (attempts > 0 && last_mode != mode) {
      reset();
    }
    last_mode = mode;
  }

  void on_current_resolution(deskmate::protocol::WorkMode mode,
                             std::uint16_t current_w,
                             std::uint16_t current_h) noexcept {
    if (attempts == 0) {
      last_mode = mode;
      return;
    }
    if (last_mode != mode ||
        (target_width == current_w && target_height == current_h)) {
      reset();
      last_mode = mode;
    }
  }

  [[nodiscard]] bool can_attempt(deskmate::protocol::WorkMode mode,
                                 std::uint16_t desired_w,
                                 std::uint16_t desired_h) const noexcept {
    if (desired_w < 2 || desired_h < 2) {
      return false;
    }
    if (attempts == 0 || last_mode != mode || target_width != desired_w ||
        target_height != desired_h) {
      return true;
    }
    return attempts < kMaxAttempts;
  }

  void record_attempt(deskmate::protocol::WorkMode mode,
                      std::uint16_t desired_w,
                      std::uint16_t desired_h) noexcept {
    if (attempts == 0 || last_mode != mode || target_width != desired_w ||
        target_height != desired_h) {
      last_mode = mode;
      target_width = desired_w;
      target_height = desired_h;
      attempts = 1;
    } else if (attempts < kMaxAttempts) {
      ++attempts;
    }
  }
};

[[nodiscard]] inline bool should_accept_capture_frame(
    deskmate::protocol::WorkMode session_work_mode,
    deskmate::protocol::WorkMode expected_work_mode, bool is_reconfiguring,
    bool is_awaiting_first_idr,
    const std::optional<deskmate::protocol::StreamProfile>& negotiated_profile,
    deskmate::protocol::PixelFormat expected_pf, std::uint16_t expected_w,
    std::uint16_t expected_h) noexcept {
  if (session_work_mode != expected_work_mode) {
    return false;
  }
  if (is_reconfiguring) {
    if (!is_awaiting_first_idr) {
      return false;
    }
    if (!negotiated_profile.has_value() ||
        negotiated_profile->pixel_format != expected_pf ||
        negotiated_profile->resolution.width != expected_w ||
        negotiated_profile->resolution.height != expected_h) {
      return false;
    }
  }
  return true;
}

struct HostUiState {
  std::string host_name{"Windows"};
  std::string title{"等待设备连接"};
  std::string guidance{"打开设备上的 DeskMate，再接上 USB 数据线。"};
  std::string badge{"未连接"};
  bool linked{false};
  bool service_running{true};
  bool auto_start_service{true};
  bool auto_connect_on_plug{true};
  bool launch_at_login{false};
  std::string startup_summary;
  std::string startup_error;

  std::vector<PairedDevice> paired_devices;
  std::vector<ActiveSessionView> active_sessions;
  std::vector<PendingConnectDeviceView> pending_connect_devices;
  std::vector<TopologyDisplayItem> topology_displays;
  std::uint64_t selected_link_id{0};
  std::set<std::string> connected_device_ids;
  std::string connected_device_id;
  std::set<std::string> online_device_ids;
  std::string connected_device_name;
  std::vector<std::string> blocked_device_names;
  std::string blocked_device_name;
  std::set<std::string> manually_disconnected_device_ids;
  std::vector<std::string> manually_disconnected_device_names;
  std::set<std::string> passively_disconnected_device_ids;
  std::vector<std::string> passively_disconnected_device_names;
  std::string last_passive_disconnect_error;

  std::string source{"自动匹配扩展显示器"};
  std::string stream_summary;
  std::string video{"等待连接"};
  std::string input{"未开启"};

  bool video_enabled{true};
  bool input_enabled{true};
  bool clipboard_sync_enabled{true};
  std::string clipboard_toast_text;
  bool clipboard_toast_warning{false};
  std::uint64_t clipboard_toast_seq{0};
  std::set<std::string> audio_target_device_ids;
  bool audio_mute_host{false};
  bool audio_active{false};
  std::string audio_error;
  TouchInputMode touch_input_mode{TouchInputMode::CompatibleGestures};
  MultiFingerGestureMode multi_finger_gesture_mode{
      MultiFingerGestureMode::ThreeOrFourFingers};
  bool game_touch_multi_finger_gestures{false};
  TouchCapabilityStatus touch_capability;

  bool auto_virtual_display{true};
  bool window_snapback_enabled{true};
  bool idle_fps_policy_enabled{true};
  int idle_fps{15};
  std::string performance_preset{"smart_balanced"};
  std::optional<std::uint8_t> battery_percent;
  std::optional<bool> is_charging;
  std::string thermal_pressure{"unknown"};
  DisplayPosition position{DisplayPosition::Right};
  int default_virtual_scale_percent{0};
  int negotiated_refresh_hz{0};
  std::string negotiated_refresh_label;
  int live_fps{0};
  double live_bitrate_mbps{0.0};
  std::uint64_t input_event_count{0};

  std::vector<DisplayChoice> choices;
  std::vector<DisplayChoice> physical_displays;
  std::uintptr_t selected_monitor{0};
  bool hevc_available{true};
  bool hevc_main10_available{false};
  bool native_touch_available{false};
  bool driver_missing{false};
  bool candidate_driver_missing{false};
  std::string driver_hint;
  bool has_wdi_bind_helper{false};
  bool winusb_binding{false};
  std::string winusb_bind_message;
  bool usbdk_installed{false};
  bool usbdk_active{false};
  bool has_bundled_usbdk{false};
  bool usbdk_installing{false};
  std::string usbdk_install_message;
  std::vector<UsbConflictInfo> usb_conflicts;
  bool usb_conflicts_resolving{false};
  std::string usb_conflicts_message;
  bool vdd_installed{false};
  bool vdd_active{false};
  bool mirroring_primary{false};
  std::string vdd_backend_name;
  std::string vdd_status_detail;
  bool vbcable_installed{false};
  std::string vbcable_device_name;
  std::string vbcable_status_detail;
  bool auto_switch_default_input_for_virtual_mic{true};
  bool can_retry{false};
  std::string fault_kind{"none"};
  std::string fault_title;
  std::string fault_message;
  std::string fault_action{"none"};
  std::string fault_action_label;
  bool fault_is_warning{false};
  std::string fault_summary;
  UpdateUiState update;
  bool is_elevated{false};
  bool uipi_prompt_visible{false};
  std::string uipi_prompt_title;
  std::string uipi_prompt_detail;
  std::string uipi_target_name;
  bool uipi_relaunch_in_progress{false};
  std::string uipi_relaunch_message;
  bool elevated_restart_requested{false};
  bool lan_enabled{true};
  bool lan_running{false};
  std::string lan_local_ip;
  std::vector<std::string> lan_local_ips;
  std::vector<std::string> lan_usb_ips;
  std::uint16_t lan_tcp_port{deskmate::lan::kDefaultLanControlPort};
  std::string lan_host_fingerprint;
  std::string lan_pin;
  bool lan_pin_locked{false};
  std::uint64_t lan_qr_remaining_seconds{0};
  std::string lan_qr_uri;
  std::size_t lan_trusted_count{0};
  std::vector<deskmate::platform::TrustedLanDevice> lan_trusted_devices;
  std::string lan_mdns_status;
  std::string lan_error;
  std::string lan_firewall_hint;
  bool lan_firewall_public_missing{false};
  bool lan_firewall_fixing{false};
  std::string lan_firewall_fix_message;
  std::string ui_theme_mode{"system"};
  std::string ui_accent_preset{"amber"};
  std::string ui_accent_custom_hex{"#F5B82E"};
  bool ui_reduce_motion{false};
  bool ui_sidebar_collapsed{false};
  bool perf_window_pinned{true};
  bool perf_window_compact{false};
  bool perf_window_details_expanded{false};
  bool perf_window_has_pos{false};
  int perf_window_x{0};
  int perf_window_y{0};
  std::string diagnostic;
  std::vector<std::string> recent_logs;
};

}  // namespace deskmate::windows
