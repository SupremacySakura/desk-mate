#pragma once

#include "deskmate/protocol.hpp"
#include "deskmate/windows/color_convert.hpp"
#include "deskmate/windows/display_path_planner.hpp"

#include <cstddef>
#include <cstdint>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <deque>
#include <functional>
#include <memory>
#include <mutex>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <type_traits>
#include <utility>
#include <vector>

namespace deskmate::windows {

inline constexpr std::string_view kStrictVirtualOutputUnavailable =
    "strict_virtual_output_unavailable";
inline constexpr std::string_view kStrictVirtualNoPresent =
    "strict_virtual_no_present";
inline constexpr std::string_view kEncoderStalled = "encoder_stalled";
inline constexpr const char* kStrictVirtualNoPresentHint =
    "虚拟屏未出画面，请在 Windows 显示设置中选择『扩展这些显示器』后重试";
inline constexpr const char* kDxgiNotAvailableHint =
    "请关闭录屏或远程桌面类软件";
inline constexpr const char* kOptimusHybridGpuHint =
    "请在 Windows 图形设置中将『桌伴副屏.exe』设为『节能（核显）』后重试";

// Formats a DXGI/HRESULT duplication failure with a concise reason label.
[[nodiscard]] std::string format_duplication_failure_reason(std::uint32_t hr);

// Formats the user-facing hint when a strict virtual display presents 0 frames.
// Appends the hybrid-GPU setting guidance only after repeated AcquireNextFrame
// failures on a non-primary DXGI adapter.
[[nodiscard]] std::string format_strict_no_present_hint(
    std::uint64_t dupl_lost_count, bool non_primary_adapter);

// Returns a concise Windows OS version string (e.g. "Windows 11 10.0.26300").
[[nodiscard]] std::string describe_windows_os_version();

// Active screen-capture backend identifier for diagnostics and escalation.
enum class CaptureBackend {
  Dxgi1 = 0,  // IDXGIOutput5::DuplicateOutput1
  Dxgi0 = 1,  // IDXGIOutput1::DuplicateOutput (classic BGRA)
  Wgc = 2,    // Windows.Graphics.Capture (CreateForMonitor)
  Gdi = 3,    // GDI BitBlt (non-strict fallback only)
};

[[nodiscard]] const char* capture_backend_name(CaptureBackend backend) noexcept;

// Breakdown of fatal AcquireNextFrame HRESULTs observed during capture.
struct AcquireFailureCounts {
  std::uint64_t access_lost{0};    // DXGI_ERROR_ACCESS_LOST (0x887A0026)
  std::uint64_t invalid_call{0};   // DXGI_ERROR_INVALID_CALL (0x887A0001)
  std::uint64_t access_denied{0};  // E_ACCESSDENIED (0x80070005)
  std::uint64_t other{0};

  void record(std::uint32_t hr) noexcept {
    switch (hr) {
      case 0x887A0026U:
        ++access_lost;
        break;
      case 0x887A0001U:
        ++invalid_call;
        break;
      case 0x80070005U:
        ++access_denied;
        break;
      default:
        ++other;
        break;
    }
  }

  void reset() noexcept {
    access_lost = 0;
    invalid_call = 0;
    access_denied = 0;
    other = 0;
  }
};

[[nodiscard]] std::string format_acquire_diagnostics(
    CaptureBackend backend, std::uint32_t last_acquire_hr,
    const AcquireFailureCounts& counts);

// Returns Proceed only when the encoder thread actually confirmed pause while
// still running. On timeout or concurrent stop (!running), abort rebind so
// outer teardown joins encoder_thread_ before destroying D3D/MFT resources.
enum class RebindPauseDecision {
  Proceed = 0,
  AbortAndTeardown = 1,
};

[[nodiscard]] constexpr RebindPauseDecision evaluate_rebind_pause_result(
    bool wait_satisfied, bool encoder_paused, bool running) noexcept {
  return (wait_satisfied && encoder_paused && running)
             ? RebindPauseDecision::Proceed
             : RebindPauseDecision::AbortAndTeardown;
}

// Observable queue-depth and abandonment counters for retired async MFTs.
struct MftReaperDiagnostics {
  std::size_t pending_count{0};
  std::size_t abandoned_count{0};
  std::uint64_t reaped_count{0};
};

[[nodiscard]] MftReaperDiagnostics mft_reaper_diagnostics();

// Monotonic escalation state machine for DXGI hybrid-GPU (Optimus) failures:
//   dxgi1 --(3 fatal AcquireNextFrame with cap=0)--> dxgi0 (recreate device)
//   dxgi0 --(3 fatal AcquireNextFrame with cap=0)--> wgc
// Non-strict mirror mode skips straight to wgc when initial DuplicateOutput
// fails, and falls back to gdi only if wgc is unavailable. Once any frame is
// received, the backend is locked for the rest of the capture lifetime.
enum class CaptureEscalationAction {
  None = 0,
  DowngradeToDxgi0AndRecreateDevice = 1,
  EscalateToWgc = 2,
  FallbackToGdi = 3,
};

struct DxgiCaptureEscalationPolicy {
  static constexpr std::uint32_t kFatalAcquireThreshold = 3;

  CaptureBackend backend{CaptureBackend::Dxgi1};
  bool strict_mode{false};
  bool locked{false};
  std::uint32_t consecutive_fatal_acquire_failures{0};

  void reset(bool is_strict,
             CaptureBackend initial = CaptureBackend::Dxgi1) noexcept {
    backend = initial;
    strict_mode = is_strict;
    locked = (initial == CaptureBackend::Gdi);
    consecutive_fatal_acquire_failures = 0;
  }

  void on_frame_received() noexcept {
    locked = true;
    consecutive_fatal_acquire_failures = 0;
  }

  [[nodiscard]] bool duplicate_output1_disabled() const noexcept {
    return backend != CaptureBackend::Dxgi1;
  }

  [[nodiscard]] CaptureEscalationAction on_acquire_fatal_failure(
      std::uint64_t received_frames) noexcept {
    if (received_frames > 0 || locked) {
      return CaptureEscalationAction::None;
    }
    ++consecutive_fatal_acquire_failures;
    if (consecutive_fatal_acquire_failures < kFatalAcquireThreshold) {
      return CaptureEscalationAction::None;
    }
    if (backend == CaptureBackend::Dxgi1) {
      backend = CaptureBackend::Dxgi0;
      consecutive_fatal_acquire_failures = 0;
      return CaptureEscalationAction::DowngradeToDxgi0AndRecreateDevice;
    }
    if (backend == CaptureBackend::Dxgi0) {
      backend = CaptureBackend::Wgc;
      consecutive_fatal_acquire_failures = 0;
      return CaptureEscalationAction::EscalateToWgc;
    }
    return CaptureEscalationAction::None;
  }

  [[nodiscard]] CaptureEscalationAction
  on_initial_duplication_failure() noexcept {
    if (strict_mode || locked) {
      return CaptureEscalationAction::None;
    }
    if (backend == CaptureBackend::Dxgi1 || backend == CaptureBackend::Dxgi0) {
      backend = CaptureBackend::Wgc;
      consecutive_fatal_acquire_failures = 0;
      return CaptureEscalationAction::EscalateToWgc;
    }
    return CaptureEscalationAction::None;
  }

  [[nodiscard]] CaptureEscalationAction on_wgc_unavailable() noexcept {
    if (strict_mode || locked) {
      return CaptureEscalationAction::None;
    }
    if (backend == CaptureBackend::Wgc) {
      backend = CaptureBackend::Gdi;
      consecutive_fatal_acquire_failures = 0;
      locked = true;
      return CaptureEscalationAction::FallbackToGdi;
    }
    return CaptureEscalationAction::None;
  }
};

// Pure P4 watchdog: after a strict virtual display starts capturing, wait 2.5s
// (giving dxgi1 -> dxgi0 -> wgc escalation room to run) for the first captured
// frame. Tracks valid duplication, repeated duplLost loops (duplNull=true), and
// active WGC capture. Triggers a single topology re-ensure + reopen; if still
// 0 frames after 2.5s more, reports strict_virtual_no_present.
enum class StrictWatchdogAction {
  None = 0,
  RecoverTopologyAndReopen = 1,
  FailNoPresent = 2,
};

struct StrictFirstFrameWatchdog {
  static constexpr std::int64_t kRecoveryDelayMs = 2500;
  static constexpr std::int64_t kPostRecoveryFailDelayMs = 2500;

  bool armed{false};
  bool recovery_attempted{false};
  bool failed{false};
  std::int64_t armed_at_ms{0};
  std::int64_t recovery_at_ms{0};

  void reset() noexcept {
    armed = false;
    recovery_attempted = false;
    failed = false;
    armed_at_ms = 0;
    recovery_at_ms = 0;
  }

  void arm(std::int64_t now_ms) noexcept {
    armed = true;
    recovery_attempted = false;
    failed = false;
    armed_at_ms = now_ms;
    recovery_at_ms = 0;
  }

  [[nodiscard]] StrictWatchdogAction evaluate(
      std::int64_t now_ms, bool strict_target, bool duplication_valid,
      std::uint64_t received_frames, std::uint64_t dupl_lost_count = 0,
      bool wgc_active = false) noexcept {
    if (!strict_target || !armed || failed) {
      return StrictWatchdogAction::None;
    }
    if (received_frames > 0) {
      reset();
      return StrictWatchdogAction::None;
    }
    if (!duplication_valid && dupl_lost_count == 0 && !wgc_active) {
      return StrictWatchdogAction::None;
    }
    if (!recovery_attempted) {
      if (now_ms >= armed_at_ms && (now_ms - armed_at_ms) >= kRecoveryDelayMs) {
        recovery_attempted = true;
        recovery_at_ms = now_ms;
        return StrictWatchdogAction::RecoverTopologyAndReopen;
      }
      return StrictWatchdogAction::None;
    }
    if (now_ms >= recovery_at_ms &&
        (now_ms - recovery_at_ms) >= kPostRecoveryFailDelayMs) {
      failed = true;
      return StrictWatchdogAction::FailNoPresent;
    }
    return StrictWatchdogAction::None;
  }
};

// Pure P5 watchdog for mid-stream async MFT stalls (no longer limited to
// encoded_frames == 0). Advances monotonically through three bounded recovery
// tiers without infinite rebuild loops:
//   1. Force keyframe + recreate same MFT
//   2. Fall back to sync MFT
//   3. Switch to software encoder
//   4. Emit encoder_stalled so the host/client can reconnect cleanly
enum class AsyncMftStallAction {
  None = 0,
  ForceKeyframeAndRecreate = 1,
  FallbackToSyncMft = 2,
  FallbackToSoftwareEncoder = 3,
  FailEncoderStalled = 4,
};

struct AsyncMftStallWatchdog {
  static constexpr std::int64_t kStallThresholdMs = 2000;

  int recovery_stage{0};
  std::int64_t last_progress_ms{0};
  std::uint64_t last_encoded_frames{0};
  bool initialized{false};

  void reset(std::int64_t now_ms, std::uint64_t encoded_frames) noexcept {
    recovery_stage = 0;
    last_progress_ms = now_ms;
    last_encoded_frames = encoded_frames;
    initialized = true;
  }

  void on_output(std::int64_t now_ms, std::uint64_t encoded_frames) noexcept {
    if (!initialized || encoded_frames > last_encoded_frames) {
      last_encoded_frames = encoded_frames;
      last_progress_ms = now_ms;
      initialized = true;
    }
  }

  void reset_timer(std::int64_t now_ms, std::uint64_t encoded_frames) noexcept {
    last_progress_ms = now_ms;
    last_encoded_frames = encoded_frames;
    initialized = true;
  }

  [[nodiscard]] AsyncMftStallAction evaluate(
      std::int64_t now_ms, bool has_pending_or_inflight,
      std::uint64_t encoded_frames) noexcept {
    if (!initialized) {
      reset(now_ms, encoded_frames);
      return AsyncMftStallAction::None;
    }
    if (encoded_frames > last_encoded_frames) {
      last_encoded_frames = encoded_frames;
      last_progress_ms = now_ms;
      return AsyncMftStallAction::None;
    }
    if (recovery_stage >= 4 || !has_pending_or_inflight) {
      return AsyncMftStallAction::None;
    }
    if (now_ms < last_progress_ms ||
        (now_ms - last_progress_ms) < kStallThresholdMs) {
      return AsyncMftStallAction::None;
    }
    last_progress_ms = now_ms;
    ++recovery_stage;
    switch (recovery_stage) {
      case 1:
        return AsyncMftStallAction::ForceKeyframeAndRecreate;
      case 2:
        return AsyncMftStallAction::FallbackToSyncMft;
      case 3:
        return AsyncMftStallAction::FallbackToSoftwareEncoder;
      default:
        recovery_stage = 4;
        return AsyncMftStallAction::FailEncoderStalled;
    }
  }
};

// Tracks dynamic bitrate requests separately from what the encoder has actually
// accepted via ICodecAPI::SetValue(CODECAPI_AVEncCommonMeanBitRate). On failure,
// applies bounded exponential backoff before retrying and escalates to a
// controlled keyframe-boundary encoder recreate after kMaxConsecutiveFailures.
enum class DynamicBitrateAction {
  None = 0,
  ApplyNow = 1,
  RecreateEncoder = 2,
};

struct DynamicBitratePolicy {
  static constexpr std::uint32_t kMinDeltaKbps = 250U;
  static constexpr std::uint32_t kMaxConsecutiveFailures = 3U;
  static constexpr std::int64_t kBaseBackoffMs = 250;
  static constexpr std::int64_t kMaxBackoffMs = 2000;

  std::uint32_t requested_kbps{0};
  std::uint32_t last_applied_kbps{0};
  std::uint32_t consecutive_failures{0};
  std::int64_t next_retry_after_ms{0};
  bool pending{false};
  bool recreate_needed{false};

  [[nodiscard]] bool needs_apply(std::uint32_t kbps) const noexcept {
    if (kbps == 0U) {
      return false;
    }
    if (last_applied_kbps == 0U) {
      return true;
    }
    const std::uint32_t diff =
        kbps > last_applied_kbps ? (kbps - last_applied_kbps)
                                 : (last_applied_kbps - kbps);
    return diff >= kMinDeltaKbps;
  }

  void request(std::uint32_t kbps) noexcept {
    requested_kbps = kbps;
    if (!needs_apply(kbps)) {
      pending = false;
      recreate_needed = false;
      consecutive_failures = 0U;
      next_retry_after_ms = 0;
      return;
    }
    pending = true;
  }

  void sync_applied(std::uint32_t kbps) noexcept {
    last_applied_kbps = kbps;
    requested_kbps = kbps;
    pending = false;
    recreate_needed = false;
    consecutive_failures = 0U;
    next_retry_after_ms = 0;
  }

  void reset_applied() noexcept {
    last_applied_kbps = 0U;
    recreate_needed = false;
    consecutive_failures = 0U;
    next_retry_after_ms = 0;
    if (requested_kbps > 0U) {
      pending = true;
    }
  }

  [[nodiscard]] DynamicBitrateAction evaluate(std::int64_t now_ms) noexcept {
    if (!pending || requested_kbps == 0U) {
      return DynamicBitrateAction::None;
    }
    if (!needs_apply(requested_kbps)) {
      pending = false;
      recreate_needed = false;
      consecutive_failures = 0U;
      next_retry_after_ms = 0;
      return DynamicBitrateAction::None;
    }
    if (next_retry_after_ms > 0 && now_ms < next_retry_after_ms) {
      return DynamicBitrateAction::None;
    }
    return recreate_needed ? DynamicBitrateAction::RecreateEncoder
                           : DynamicBitrateAction::ApplyNow;
  }

  void record_success(std::uint32_t applied_kbps) noexcept {
    last_applied_kbps = applied_kbps;
    consecutive_failures = 0U;
    next_retry_after_ms = 0;
    recreate_needed = false;
    if (requested_kbps == applied_kbps || !needs_apply(requested_kbps)) {
      pending = false;
    }
  }

  // Returns true once consecutive failures reach kMaxConsecutiveFailures and
  // an encoder recreate should be triggered on the next keyframe boundary.
  bool record_failure(std::int64_t now_ms) noexcept {
    ++consecutive_failures;
    if (consecutive_failures >= kMaxConsecutiveFailures) {
      recreate_needed = true;
      next_retry_after_ms = 0;
      return true;
    }
    const std::uint32_t shift =
        consecutive_failures > 1U ? std::min<std::uint32_t>(consecutive_failures - 1U, 3U) : 0U;
    const std::int64_t backoff_ms =
        std::min<std::int64_t>(kMaxBackoffMs, kBaseBackoffMs << shift);
    next_retry_after_ms = now_ms + backoff_ms;
    return false;
  }

  void record_recreate_result(bool ok, std::uint32_t applied_kbps,
                              std::int64_t now_ms) noexcept {
    if (ok) {
      last_applied_kbps = applied_kbps;
      consecutive_failures = 0U;
      next_retry_after_ms = 0;
      recreate_needed = false;
      pending = needs_apply(requested_kbps);
    } else {
      recreate_needed = true;
      next_retry_after_ms = now_ms + kMaxBackoffMs;
    }
  }
};

// Tracks whether the most recently captured desktop frame is still waiting to
// be encoded on either the GPU VideoProcessor input texture or the CPU staging
// texture. Guarantees that a skipped CPU-readback frame is flushed before
// cursor-only or static repeat frames if the desktop goes permanently idle.
enum class IdleCaptureRetryAction {
  None = 0,
  SubmitPendingVpFrame = 1,
  SubmitPendingCpuFrame = 2,
  SubmitCursorOnlyFrame = 3,
  SubmitCachedFrameIfDue = 4,
};

struct PendingCaptureFrameState {
  bool vp_frame_unencoded{false};
  bool has_valid_vp_input{false};
  bool cpu_frame_unencoded{false};
  bool has_valid_cpu_staging{false};

  void on_vp_frame_copied() noexcept {
    vp_frame_unencoded = true;
    has_valid_vp_input = true;
    cpu_frame_unencoded = false;
  }

  void on_cpu_frame_copied() noexcept {
    cpu_frame_unencoded = true;
    has_valid_cpu_staging = true;
    vp_frame_unencoded = false;
  }

  void on_encode_submitted(bool used_gpu_vp, bool submitted) noexcept {
    if (used_gpu_vp) {
      vp_frame_unencoded = !submitted;
    } else {
      cpu_frame_unencoded = !submitted;
    }
  }

  void reset() noexcept {
    vp_frame_unencoded = false;
    has_valid_vp_input = false;
    cpu_frame_unencoded = false;
    has_valid_cpu_staging = false;
  }

  void reset_vp() noexcept {
    vp_frame_unencoded = false;
    has_valid_vp_input = false;
  }

  void reset_cpu() noexcept {
    cpu_frame_unencoded = false;
    has_valid_cpu_staging = false;
  }

  [[nodiscard]] IdleCaptureRetryAction choose_idle_action(
      bool congested, bool allow_submit, bool cursor_dirty) const noexcept {
    if (congested || !allow_submit) {
      return IdleCaptureRetryAction::None;
    }
    if (vp_frame_unencoded && has_valid_vp_input) {
      return IdleCaptureRetryAction::SubmitPendingVpFrame;
    }
    if (cpu_frame_unencoded && has_valid_cpu_staging) {
      return IdleCaptureRetryAction::SubmitPendingCpuFrame;
    }
    if (cursor_dirty) {
      return IdleCaptureRetryAction::SubmitCursorOnlyFrame;
    }
    return IdleCaptureRetryAction::SubmitCachedFrameIfDue;
  }
};

struct CaptureOptions {
  std::uint16_t width{1920};
  std::uint16_t height{1200};
  double refresh_hz{60.0};
  bool hevc{true};
  deskmate::protocol::StreamQualityPreset quality_preset{
      deskmate::protocol::StreamQualityPreset::Standard};
  std::uint16_t max_bitrate_mbps{0};
  deskmate::protocol::ColorProfileMode color_profile_mode{
      deskmate::protocol::ColorProfileMode::Auto};
  deskmate::protocol::PixelFormat pixel_format{
      deskmate::protocol::PixelFormat::Nv12};
  deskmate::protocol::DynamicRangeMode dynamic_range_mode{
      deskmate::protocol::DynamicRangeMode::Sdr8Bit};
  bool is_virtual_display{false};
  VirtualDisplayBackend vdd_backend{};
  bool force_fallback_8bit{false};
  bool peer_supports_hdr10{false};
  bool hardware_main10_available{false};
  std::uint8_t requested_dynamic_range_raw{0};
  bool usb_high_speed_cap{false};
  // Empty selects the primary monitor. A monitor handle from the Win32
  // enumeration is used when the host needs a dedicated virtual display.
  std::uintptr_t monitor_handle{};
  std::string monitor_device_name;
  // Stable DisplayConfig identity of the target, captured from MonitorInfo.
  // HMONITOR and \\.\DISPLAYn are both re-assigned when the topology or a
  // display mode changes, so DXGI output matching prefers this identity.
  std::uint32_t monitor_adapter_low{};
  std::int32_t monitor_adapter_high{};
  std::uint32_t monitor_target_id{};
  // Automatic extended displays require a fresh, unambiguous DisplayConfig
  // mapping at each duplication attempt.
  std::optional<DisplayPathAddress> strict_virtual_target;
  // Probe/test flag: start directly on Windows.Graphics.Capture.
  bool prefer_wgc_for_test{false};
  bool idle_fps_policy_enabled{true};
  int idle_fps{15};
};

struct EncodedAccessUnit {
  std::vector<std::uint8_t> annex_b;
  std::uint64_t timestamp_us{};
  bool keyframe{};
};

// Physical monitor bounds. Input injection needs the desktop rectangle of the
// display a link is showing, not just its size.
struct MonitorInfo {
  std::uintptr_t handle{};
  std::uint32_t display_id{};
  std::string name;
  std::string friendly_name;
  int left{};
  int top{};
  int width{};
  int height{};
  int refresh_hz{};
  bool primary{};
  bool is_virtual{false};
  // DisplayConfig (adapterId, targetId); survives HMONITOR / \\.\DISPLAYn
  // churn caused by topology transitions. All zero when the display is not
  // reported by DisplayConfig.
  std::uint32_t adapter_low{};
  std::int32_t adapter_high{};
  std::uint32_t target_id{};
  bool independent_virtual_source{false};
};

// Returns the current independent desktop source of the required target.
[[nodiscard]] const MonitorInfo* resolve_strict_virtual_capture_source(
    const std::vector<MonitorInfo>& monitors, const DisplayPathAddress& target);

// Validates that a strict WGC capture session is still bound to the unique,
// independent virtual HMONITOR for `strict_target` and has not closed/drifted.
[[nodiscard]] bool validate_strict_wgc_target(
    const std::vector<MonitorInfo>& monitors,
    const std::optional<DisplayPathAddress>& strict_target,
    std::uintptr_t active_monitor_handle, std::string_view active_device_name,
    bool item_closed) noexcept;

// One capture+encoder instance per virtual display/device link. The callback is
// invoked on the encoder's worker thread; implementations must not block there.
class CaptureEncoder {
 public:
  using FrameCallback = std::function<void(EncodedAccessUnit)>;
  using FailureCallback = std::function<void(std::string)>;

  virtual ~CaptureEncoder() = default;

  virtual bool start(const CaptureOptions& options, FrameCallback on_frame,
                     FailureCallback on_failure, std::string& error) = 0;
  virtual void request_keyframe() = 0;
  virtual void notify_activity() {}
  virtual void set_idle_fps_policy(bool enabled, int idle_fps) {
    (void)enabled;
    (void)idle_fps;
  }
  virtual void set_dynamic_bitrate_kbps(std::uint32_t kbps) { (void)kbps; }
  [[nodiscard]] virtual std::uint32_t last_applied_dynamic_bitrate_kbps()
      const {
    return 0U;
  }
  virtual bool apply_quality_live(
      deskmate::protocol::StreamQualityPreset preset,
      std::uint16_t max_bitrate_mbps) {
    (void)preset;
    (void)max_bitrate_mbps;
    return false;
  }
  virtual void notify_desktop_resumed() { request_keyframe(); }
  virtual void stop() = 0;
  virtual void set_congestion_probe(std::function<bool()> is_congested) {
    (void)is_congested;
  }
  virtual void set_cursor_fallback_probe(std::function<bool()> probe) {
    (void)probe;
  }
  [[nodiscard]] virtual bool running() const = 0;
  [[nodiscard]] virtual std::uint64_t encoded_frame_count() const { return 0; }
  [[nodiscard]] virtual std::uint64_t received_frame_count() const { return 0; }
  [[nodiscard]] virtual std::uint64_t new_captured_frame_count() const {
    return received_frame_count();
  }
  [[nodiscard]] virtual std::uint64_t idle_repeat_frame_count() const {
    return 0;
  }
  [[nodiscard]] virtual double last_encode_duration_ms() const { return -1.0; }
  [[nodiscard]] virtual bool is_idle_paced() const { return false; }
  [[nodiscard]] virtual std::uint64_t duplication_attempt_count() const { return 0; }
  [[nodiscard]] virtual std::uint64_t duplication_lost_count() const { return 0; }
  [[nodiscard]] virtual bool duplication_null() const { return false; }
  [[nodiscard]] virtual bool gdi_fallback_active() const { return false; }
  [[nodiscard]] virtual bool wgc_active() const { return false; }
  [[nodiscard]] virtual std::string capture_backend_label() const { return {}; }
  [[nodiscard]] virtual std::uint32_t last_acquire_hr() const { return 0; }
  [[nodiscard]] virtual AcquireFailureCounts acquire_fail_counts() const {
    return {};
  }
  [[nodiscard]] virtual std::string wgc_adapter_name() const { return {}; }
  [[nodiscard]] virtual bool capture_on_non_primary_adapter() const {
    return false;
  }
  [[nodiscard]] virtual bool dupl_not_currently_available() const { return false; }
  [[nodiscard]] virtual std::uint64_t acquire_timeout_count() const { return 0; }
  [[nodiscard]] virtual std::uint64_t pointer_only_count() const { return 0; }
  [[nodiscard]] virtual std::string last_duplication_error() const { return {}; }
  [[nodiscard]] virtual std::string diagnostic_snapshot() const { return {}; }
  virtual std::vector<std::string> drain_diagnostic_logs() { return {}; }
  virtual void request_reopen_duplication() {}
  [[nodiscard]] virtual std::uint64_t dropped_frame_count() const { return 0; }
  [[nodiscard]] virtual std::uint64_t keyframe_count() const { return 0; }
  [[nodiscard]] virtual std::uint64_t mft_congestion_skips() const { return 0; }
  [[nodiscard]] virtual std::uint64_t usb_congestion_skips() const { return 0; }
  [[nodiscard]] virtual std::string status_summary() const { return {}; }
  [[nodiscard]] virtual std::string jitter_summary() const { return {}; }
  [[nodiscard]] virtual CaptureStartupTimings startup_timings() const {
    return {};
  }
  [[nodiscard]] virtual EffectiveColorSpace effective_color_space() const {
    return EffectiveColorSpace::Bt709;
  }
  [[nodiscard]] virtual deskmate::protocol::PixelFormat active_pixel_format()
      const {
    return deskmate::protocol::PixelFormat::Nv12;
  }
  [[nodiscard]] virtual deskmate::protocol::DynamicRangeMode
  effective_dynamic_range() const {
    return deskmate::protocol::DynamicRangeMode::Sdr8Bit;
  }
  [[nodiscard]] virtual bool fallback_8bit() const { return false; }
  [[nodiscard]] virtual bool runtime_main10_fallback() const { return false; }
  [[nodiscard]] virtual bool runtime_hevc_fallback() const { return false; }
  [[nodiscard]] virtual bool parsec_vdd_hdr_limited() const { return false; }
  [[nodiscard]] virtual std::string color_diagnostic_label() const {
    return format_windows_color_diagnostic_label(
        effective_color_space(), effective_dynamic_range(),
        active_pixel_format(), fallback_8bit(), parsec_vdd_hdr_limited());
  }
};

struct CaptureMetricSnapshot {
  bool active{false};
  std::uint64_t received_frames{0};
  std::uint64_t new_captured_frames{0};
  std::uint64_t idle_repeat_frames{0};
  std::uint64_t encoded_frames{0};
  std::uint64_t keyframes{0};
  std::uint64_t mft_congestion_skips{0};
  std::uint64_t usb_congestion_skips{0};
  double last_encode_ms{-1.0};
  bool is_idle_paced{false};
};

// Reads a consistent metric snapshot; caller MUST hold the mutex that guards
// `capture` publishing and detachment (e.g., HostController::mutex_).
[[nodiscard]] inline CaptureMetricSnapshot read_capture_metrics_guarded(
    const CaptureEncoder* capture) {
  if (capture == nullptr) {
    return {};
  }
  return CaptureMetricSnapshot{
      true,
      capture->received_frame_count(),
      capture->new_captured_frame_count(),
      capture->idle_repeat_frame_count(),
      capture->encoded_frame_count(),
      capture->keyframe_count(),
      capture->mft_congestion_skips(),
      capture->usb_congestion_skips(),
      capture->last_encode_duration_ms(),
      capture->is_idle_paced(),
  };
}

// Acquires `mutex` and returns a consistent snapshot of `capture` metrics so
// detach/publish cannot race with dereferencing the unique_ptr.
[[nodiscard]] inline CaptureMetricSnapshot snapshot_capture_metrics_locked(
    const std::unique_ptr<CaptureEncoder>& capture, std::mutex& mutex) {
  std::lock_guard lock(mutex);
  return read_capture_metrics_guarded(capture.get());
}

// Cross-platform lifecycle state machine for an asynchronous MFT event
// subscription. It deliberately never stores or owns an IMFAsyncResult:
// MftEventCallback::Invoke() calls EndGetEvent() on the callback thread and
// only then asks this state machine whether to re-arm BeginGetEvent().
//
// A pending request is counted from immediately before BeginGetEvent() until
// EndGetEvent() and the callback's event handling have completed. Closing is
// serialized against BeginGetEvent() so a callback cannot re-arm after close.
// Once active work has drained, shutdown can complete an idle request.
class MftEventLifecycle {
 public:
  enum class BeginResult {
    Started,
    AlreadyPending,
    Closed,
    BeginFailed,
  };

  enum class RearmResult {
    Rearmed,
    Deferred,
    Stopped,
    BeginFailed,
  };

  enum class CallbackEntry {
    Claimed,
    Duplicate,
    Unowned,
  };

  template <typename BeginFn>
  BeginResult begin(BeginFn&& begin_fn) {
    BeginResult result;
    std::function<void()> drained_cb;
    {
      std::unique_lock lock(mutex_);
      if (!accepting_ || closing_) {
        return BeginResult::Closed;
      }
      if (pending_ != 0 || begin_running_) {
        return BeginResult::AlreadyPending;
      }
      result = run_begin_locked(lock, std::forward<BeginFn>(begin_fn));
      drained_cb = take_drained_callback_locked();
    }
    if (drained_cb) {
      drained_cb();
    }
    return result;
  }

  // Claims the outstanding BeginGetEvent request. Every invocation is counted
  // as active until exit_callback(), including duplicates and late callbacks,
  // so the shutdown barrier cannot destroy callback state while Invoke() is
  // still on the stack.
  [[nodiscard]] CallbackEntry enter_callback() {
    std::lock_guard lock(mutex_);
    ++active_callbacks_;
    if (pending_ == 0) {
      return CallbackEntry::Unowned;
    }
    if (pending_claimed_) {
      return CallbackEntry::Duplicate;
    }
    pending_claimed_ = true;
    return CallbackEntry::Claimed;
  }

  template <typename BeginFn>
  RearmResult finish_callback(bool had_pending, bool event_ok, bool allow_rearm,
                              BeginFn&& begin_fn) {
    std::unique_lock lock(mutex_);
    if (!event_ok || !allow_rearm) {
      accepting_ = false;
    }
    const bool should_rearm =
        had_pending && event_ok && allow_rearm && accepting_ && !closing_ &&
        pending_ != 0 && pending_claimed_;
    if (had_pending) {
      pending_claimed_ = false;
      pending_ = 0;
    }
    if (!should_rearm) {
      cv_.notify_all();
      auto drained_cb = take_drained_callback_locked();
      lock.unlock();
      if (drained_cb) {
        drained_cb();
      }
      return RearmResult::Stopped;
    }
    if (begin_running_) {
      // A synchronous callback can run inside BeginGetEvent(). Defer the
      // next arm until the outer call returns; never issue overlapping
      // BeginGetEvent requests.
      deferred_rearm_ = true;
      cv_.notify_all();
      return RearmResult::Deferred;
    }
    begin_running_ = true;
    lock.unlock();
    const BeginResult result =
        run_begin_after_unlock(std::forward<BeginFn>(begin_fn));
    switch (result) {
      case BeginResult::Started:
        return RearmResult::Rearmed;
      case BeginResult::AlreadyPending:
        return RearmResult::Deferred;
      case BeginResult::Closed:
        return RearmResult::Stopped;
      case BeginResult::BeginFailed:
        return RearmResult::BeginFailed;
    }
    return RearmResult::Stopped;
  }

  void exit_callback() {
    std::function<void()> drained_cb;
    {
      std::lock_guard lock(mutex_);
      if (active_callbacks_ > 0) {
        --active_callbacks_;
      }
      cv_.notify_all();
      drained_cb = take_drained_callback_locked();
    }
    if (drained_cb) {
      drained_cb();
    }
  }

  // Registers a one-shot callback invoked outside mutex_ once the lifecycle
  // reaches the drained state. If already drained, invokes cb immediately.
  void set_on_drained(std::function<void()> cb) {
    std::function<void()> drained_cb;
    {
      std::lock_guard lock(mutex_);
      on_drained_ = std::move(cb);
      drained_cb = take_drained_callback_locked();
    }
    if (drained_cb) {
      drained_cb();
    }
  }

  // Stops new BeginGetEvent calls. Any already-running BeginGetEvent or
  // callback is allowed to finish and is tracked by wait_drained().
  void request_close() {
    std::function<void()> drained_cb;
    {
      std::lock_guard lock(mutex_);
      accepting_ = false;
      closing_ = true;
      deferred_rearm_ = false;
      cv_.notify_all();
      drained_cb = take_drained_callback_locked();
    }
    if (drained_cb) {
      drained_cb();
    }
  }

  [[nodiscard]] bool wait_drained(std::chrono::milliseconds timeout,
                                  const std::atomic<bool>* stopping = nullptr) {
    std::unique_lock lock(mutex_);
    const auto stop_requested = [stopping] {
      return stopping != nullptr && stopping->load();
    };
    return cv_.wait_for(lock, timeout, [&] {
      return is_drained_locked() || stop_requested();
    }) && !stop_requested();
  }

  void wake_drain_waiters() {
    // Synchronize with the wait predicate after the reaper has set its stop flag.
    std::lock_guard lock(mutex_);
    cv_.notify_all();
  }

  void wait_drained_forever() {
    std::unique_lock lock(mutex_);
    cv_.wait(lock, [this] { return is_drained_locked(); });
  }

  [[nodiscard]] bool close_and_wait(std::chrono::milliseconds timeout) {
    request_close();
    return wait_drained(timeout);
  }

  [[nodiscard]] bool alive() const {
    std::lock_guard lock(mutex_);
    return accepting_ && !closing_;
  }

  [[nodiscard]] bool closing() const {
    std::lock_guard lock(mutex_);
    return closing_;
  }

  [[nodiscard]] bool has_pending_request() const {
    std::lock_guard lock(mutex_);
    return pending_ != 0;
  }

  [[nodiscard]] std::size_t pending_count() const {
    std::lock_guard lock(mutex_);
    return static_cast<std::size_t>(pending_);
  }

  [[nodiscard]] int active_callbacks() const {
    std::lock_guard lock(mutex_);
    return active_callbacks_;
  }

  [[nodiscard]] bool drained() const {
    std::lock_guard lock(mutex_);
    return is_drained_locked();
  }

 private:
  [[nodiscard]] bool is_drained_locked() const {
    return (closing_ || pending_ == 0) &&
           active_callbacks_ == 0 && !begin_running_ &&
           !pending_claimed_ && !deferred_rearm_;
  }

  template <typename BeginFn>
  BeginResult run_begin_locked(std::unique_lock<std::mutex>& lock,
                               BeginFn&& begin_fn) {
    for (;;) {
      if (!accepting_ || closing_) {
        pending_ = 0;
        pending_claimed_ = false;
        deferred_rearm_ = false;
        begin_running_ = false;
        cv_.notify_all();
        return BeginResult::Closed;
      }
      pending_ = 1;
      pending_claimed_ = false;
      deferred_rearm_ = false;
      begin_running_ = true;
      lock.unlock();
      const bool ok = begin_fn();
      lock.lock();
      begin_running_ = false;
      if (!ok) {
        accepting_ = false;
        pending_ = 0;
        pending_claimed_ = false;
        deferred_rearm_ = false;
        cv_.notify_all();
        return BeginResult::BeginFailed;
      }
      if (deferred_rearm_) {
        deferred_rearm_ = false;
        if (accepting_ && !closing_) {
          pending_ = 1;
          pending_claimed_ = false;
          continue;
        }
        pending_ = 0;
        pending_claimed_ = false;
        cv_.notify_all();
        return BeginResult::Closed;
      }
      if (!accepting_ || closing_) {
        // Keep an idle request claimable through Shutdown. The callback owns
        // its COM state and can acknowledge the request even after the barrier.
        cv_.notify_all();
        return BeginResult::Closed;
      }
      cv_.notify_all();
      return BeginResult::Started;
    }
  }

  [[nodiscard]] std::function<void()> take_drained_callback_locked() {
    if (on_drained_ && is_drained_locked()) {
      return std::move(on_drained_);
    }
    return {};
  }

  template <typename BeginFn>
  BeginResult run_begin_after_unlock(BeginFn&& begin_fn) {
    BeginResult result;
    std::function<void()> drained_cb;
    {
      std::unique_lock lock(mutex_);
      result = run_begin_locked(lock, std::forward<BeginFn>(begin_fn));
      drained_cb = take_drained_callback_locked();
    }
    if (drained_cb) {
      drained_cb();
    }
    return result;
  }

  mutable std::mutex mutex_;
  mutable std::condition_variable cv_;
  std::function<void()> on_drained_;
  bool accepting_{true};
  bool closing_{false};
  bool deferred_rearm_{false};
  bool pending_claimed_{false};
  bool begin_running_{false};
  int pending_{0};
  int active_callbacks_{0};
};

// Runs one IMFAsyncCallback invocation. The callback must obtain the event via
// EndGetEvent() synchronously before handle_event() and only then let the
// lifecycle decide whether BeginGetEvent() may be re-issued. Any EndGetEvent()
// failure (including MF_E_SHUTDOWN) clears the pending request and never
// re-arms.
template <typename Event, typename EndGetEventFn, typename HandleEventFn,
          typename RearmFn, typename WakeFn = void (*)()>
bool invoke_mft_event_callback(MftEventLifecycle& lifecycle,
                               EndGetEventFn&& end_get_event,
                               HandleEventFn&& handle_event,
                               RearmFn&& rearm_fn,
                               WakeFn&& wake = +[] {}) {
  const auto entry = lifecycle.enter_callback();
  struct CallbackExitGuard {
    MftEventLifecycle* lifecycle;
    ~CallbackExitGuard() { lifecycle->exit_callback(); }
  } exit_guard{&lifecycle};

  if (entry != MftEventLifecycle::CallbackEntry::Claimed) {
    // Every callback must complete EndGetEvent on this thread. Duplicate or
    // late invocations must never process an event or re-arm.
    (void)end_get_event();
    return false;
  }
  std::optional<Event> event = end_get_event();
  const bool event_ok = event.has_value();
  bool allow_rearm = false;
  if (event_ok && !lifecycle.closing()) {
    allow_rearm = handle_event(*event);
    wake();
  }
  (void)lifecycle.finish_callback(true, event_ok, allow_rearm, rearm_fn);
  return event_ok;
}

[[nodiscard]] std::unique_ptr<CaptureEncoder> make_capture_encoder();

[[nodiscard]] std::vector<MonitorInfo> enumerate_monitors();

// Enumerates monitors as "index|name|widthxheight@hz" strings for CLI/logging.
[[nodiscard]] std::vector<std::string> list_monitors();

// Probes whether a hardware (or software fallback) HEVC encoder is usable.
[[nodiscard]] bool probe_hevc_encoder_available();

// Probes whether a hardware-accelerated HEVC Main10 (P010) encoder with
// BT.2020/ST.2084 VUI support is usable. Strictly hardware MFTs only.
[[nodiscard]] bool probe_hevc_main10_hardware_available();

struct MftCandidateInfo {
  std::string friendly_name;
  std::string vendor_id_attr;  // e.g. "VEN_8086", "VEN_10DE", "VEN_1002"
  bool has_adapter_luid{false};
  std::uint64_t adapter_luid{0};
};

struct MftActivationAttempt {
  bool attach_d3d_manager{true};
  bool apply_pre_type_codec_api{true};
  const char* label{"d3d11+pre-codecapi"};
};

// Extracts a PCI vendor ID (0x8086 Intel, 0x10DE NVIDIA, 0x1002 AMD, etc.)
// from MFT_ENUM_HARDWARE_VENDOR_ID_Attribute ("VEN_XXXX") or friendly name.
[[nodiscard]] std::uint32_t infer_mft_vendor_id(
    const MftCandidateInfo& info) noexcept;

// Returns true when both the capture DXGI adapter and the MFT advertise a
// known GPU vendor (Intel/NVIDIA/AMD) and they differ.
[[nodiscard]] bool is_mft_cross_vendor_mismatch(
    std::uint32_t adapter_vendor_id, const MftCandidateInfo& mft) noexcept;

// Stable-orders hardware MFT candidate indices so MFTs matching the capture
// DXGI adapter (exact LUID, then vendor match, then unknown/generic, then
// explicit cross-vendor last) are attempted first.
[[nodiscard]] std::vector<std::size_t> order_mft_candidate_indices(
    std::uint32_t adapter_vendor_id, bool has_adapter_luid,
    std::uint64_t adapter_luid, const std::vector<MftCandidateInfo>& candidates);

// Plans the ordered fresh-instance activation attempts for an encoder MFT.
[[nodiscard]] std::vector<MftActivationAttempt> plan_mft_activation_attempts(
    bool d3d_manager_available, bool p010_input, bool cross_vendor_mismatch);

// Arranges non-primary monitors relative to the primary display without
// overlap. `position_code` uses DisplayPosition order:
// 0 = Right, 1 = Left, 2 = Top, 3 = Bottom.
bool arrange_extended_monitors(
    const std::vector<std::pair<std::uintptr_t, int>>& monitor_positions);

struct MonitorPlacement {
  std::uintptr_t handle{};
  std::string device_name;
  int left{};
  int top{};
  bool primary{false};
  std::optional<DisplayPathAddress> strict_virtual_target{};
};

enum class MonitorPlacementStageStatus {
  Unchanged = 0,
  Staged = 1,
  ResolveFailed = 2,
  QuerySettingsFailed = 3,
  StageFailed = 4,
};

struct MonitorPlacementItemResult {
  std::string device_name;
  std::uintptr_t handle{};
  int left{};
  int top{};
  MonitorPlacementStageStatus status{MonitorPlacementStageStatus::Unchanged};
  std::int32_t win32_code{0};
};

struct MonitorLayoutApplyResult {
  bool ok{false};
  std::size_t unchanged_count{0};
  std::size_t staged_count{0};
  std::size_t failed_count{0};
  bool global_apply_attempted{false};
  std::int32_t global_apply_code{0};
  std::vector<std::string> errors;
  std::string summary;
};

// Pure result aggregator for apply_monitor_layout().
// Succeeds only when failed_count == 0 and either no display required staging
// (no-op / all unchanged) or the final global apply succeeded
// (global_apply_code == 0, i.e., DISP_CHANGE_SUCCESSFUL).
[[nodiscard]] MonitorLayoutApplyResult summarize_monitor_layout_apply(
    const std::vector<MonitorPlacementItemResult>& item_results,
    bool global_apply_attempted, std::int32_t global_apply_code);

// Translates all placements so the first primary display sits at (0, 0) while
// preserving relative monitor geometry. Returns placements unchanged if no
// entry has primary == true.
[[nodiscard]] std::vector<MonitorPlacement>
normalize_monitor_placements_primary_origin(
    std::vector<MonitorPlacement> placements);

// Atomically applies custom multi-monitor desktop positions normalized to the
// primary display at (0, 0). When `out_result` is non-null, populates counts
// and a human-readable error summary (device name, coordinates, Win32 code).
bool apply_monitor_layout(const std::vector<MonitorPlacement>& placements,
                          MonitorLayoutApplyResult* out_result = nullptr);

// Resolves the active capture refresh rate directly from the client's
// negotiated refresh rate (with fractional Hz support), falling back to
// `fallback_hz` when no rate is negotiated yet.
[[nodiscard]] double resolve_effective_refresh_hz(
    double negotiated_hz, double fallback_hz = 60.0) noexcept;

// Handshake advertisement always offers up to 144 Hz (144/120/90/60) unless an
// explicit CLI --fps fallback was supplied.
[[nodiscard]] int resolve_advertised_refresh_hz(bool explicit_fallback,
                                                int fallback_hz) noexcept;

inline constexpr int kIdleFpsModeOff = 0;
inline constexpr int kIdleFpsModeMatchTarget = -1;
inline constexpr int kIdleFpsModeAuto = -2;

// Normalizes an idle FPS policy value:
//   disabled -> 0 ("off")
//   -2       -> -2 ("auto", PRD 7.2 tiered repeat-frame cap)
//   -1       -> -1 ("match_target")
//   1..120   -> clamped fixed repeat-frame cap ("fixed")
[[nodiscard]] int normalize_idle_fps_value(bool enabled, int idle_fps) noexcept;

// Wire mode identifier for snapshot JSON: "off" | "auto" | "match_target" | "fixed".
[[nodiscard]] const char* idle_fps_policy_mode_id(bool enabled,
                                                  int idle_fps) noexcept;

// Smart idle repeat-frame cap schedule (PRD 7.2):
//   < 1s idle: target Hz
//   1..5s idle: min(target, 30)
//   5..30s idle: min(target, 10)
//   >= 30s idle: min(target, 2)
[[nodiscard]] double resolve_smart_idle_keepalive_hz(
    double effective_hz, bool enabled, int idle_fps,
    std::int64_t idle_elapsed_us) noexcept;

// Steady-state idle keepalive matches the active target refresh rate so static
// desktops maintain the same cadence as active windows without 60 Hz dips.
[[nodiscard]] double resolve_idle_keepalive_hz(double effective_hz,
                                               bool enabled,
                                               int idle_fps) noexcept;

// Two-phase idle AcquireNextFrame timeout: uses short (1..8 ms) DXGI waits
// until within ~4.5 ms of the deadline, then returns 0 so capture_loop()
// finishes the tail on the high-resolution waitable timer (~0.3 ms accuracy).
[[nodiscard]] std::uint32_t compute_idle_acquire_wait_ms(
    std::int64_t now_us, std::int64_t next_idle_deadline_us,
    bool urgent_retry) noexcept;

class FramePacer {
 public:
  explicit FramePacer(double fps);
  [[nodiscard]] std::int64_t period_us() const noexcept { return period_us_; }
  [[nodiscard]] std::int64_t next_deadline_us(
      std::int64_t submitted_at_us) noexcept;

 private:
  std::int64_t period_us_;
  std::int64_t next_deadline_us_{-1};
};

// Computes the 92% minimum inter-submission interval for the paced refresh
// rate (`(round(1e6 / clamp(fps, 1, 240)) * 92) / 100`) to prevent bursts.
[[nodiscard]] std::int64_t compute_min_frame_interval_us(double fps) noexcept;

struct CapturePacingWaitDecision {
  std::int64_t wait_deadline_us{0};
  bool extended_for_min_interval{false};
};

// Coordinates the planned FramePacer tick with the 92% minimum submission
// interval before capture so a slight late wake-up waits only the small delta
// needed to stay eligible instead of skipping the next whole frame. Preserves
// the urgent path when there is no prior submit, on the first frame, or when
// an IDR is forced.
[[nodiscard]] CapturePacingWaitDecision resolve_capture_wait_deadline_us(
    std::int64_t next_tick_us, std::int64_t last_submit_us,
    std::int64_t min_frame_interval_us, bool need_immediate) noexcept;

// Returns whether `now_us` satisfies the 92% minimum interval since
// `last_submit_us` (always true when no prior successful submit exists).
[[nodiscard]] bool is_capture_min_interval_satisfied(
    std::int64_t now_us, std::int64_t last_submit_us,
    std::int64_t min_frame_interval_us) noexcept;

// Advances `last_submit_us` to `attempt_us` only when the frame submission
// actually succeeded (sample accepted by `pending_frames_`), preserving the
// previous pacing baseline on failure.
[[nodiscard]] bool record_capture_submit_result(
    std::int64_t& last_submit_us, std::int64_t attempt_us,
    bool submitted) noexcept;

// A transient not-ready result leaves the newest sample queued. Only replacing
// an unsubmitted sample counts as a capture-side drop.
template <typename Sample, std::size_t Capacity = 1>
class LatestFrameQueue {
 public:
  static_assert(!std::is_reference_v<Sample>);
  static_assert(Capacity >= 1);

  bool push(Sample sample) {
    std::lock_guard lock(mutex_);
    bool replaced = false;
    if (queue_.size() >= Capacity) {
      queue_.pop_front();
      replaced = true;
    }
    queue_.push_back(std::move(sample));
    return replaced;
  }

  // Push and hand the evicted sample back to the caller so it can release any
  // resource (GPU texture slot, sample) the replaced frame was holding.
  std::optional<Sample> replace(Sample sample) {
    std::lock_guard lock(mutex_);
    std::optional<Sample> evicted;
    if (queue_.size() >= Capacity) {
      evicted = std::move(queue_.front());
      queue_.pop_front();
    }
    queue_.push_back(std::move(sample));
    return evicted;
  }

  [[nodiscard]] std::optional<Sample> peek() const
    requires std::copy_constructible<Sample>
  {
    std::lock_guard lock(mutex_);
    if (queue_.empty()) {
      return std::nullopt;
    }
    return queue_.front();
  }

  [[nodiscard]] bool empty() const {
    std::lock_guard lock(mutex_);
    return queue_.empty();
  }

  [[nodiscard]] std::optional<Sample> take() {
    std::lock_guard lock(mutex_);
    if (queue_.empty()) {
      return std::nullopt;
    }
    Sample front = std::move(queue_.front());
    queue_.pop_front();
    return front;
  }

  bool restore_if_empty(Sample sample) {
    std::lock_guard lock(mutex_);
    if (!queue_.empty()) {
      return false;
    }
    queue_.push_front(std::move(sample));
    return true;
  }

  bool restore_front(Sample sample) {
    std::lock_guard lock(mutex_);
    if (queue_.size() >= Capacity) {
      return false;
    }
    queue_.push_front(std::move(sample));
    return true;
  }

  void discard() {
    std::lock_guard lock(mutex_);
    queue_.clear();
  }

 private:
  mutable std::mutex mutex_;
  std::deque<Sample> queue_;
};

// Computes a target H.264/HEVC bitrate sized to avoid overflowing the 12 KiB
// x 64 fragment USB keyframe budget while preserving clarity at high FPS.
[[nodiscard]] std::uint32_t compute_target_bitrate_bps(int width, int height,
                                                       int fps,
                                                       bool hevc) noexcept;

// Extended bitrate computation honoring client-side quality preset, max
// bitrate cap (0 = Auto: 24 Mbps for Standard, 60 Mbps for TextSharp on
// SuperSpeed/Unknown or 36 Mbps when usb_high_speed_cap is true).
[[nodiscard]] std::uint32_t compute_target_bitrate_bps(
    int width, int height, int fps, bool hevc,
    deskmate::protocol::StreamQualityPreset preset,
    std::uint16_t max_bitrate_mbps,
    bool usb_high_speed_cap = false) noexcept;

// Computes Media Foundation VBV buffer size capped safely below the
// 64 x 12 KiB = 768 KiB single-frame USB fragmentation limit (300 KB cap
// when usb_high_speed_cap is true, 600 KB otherwise).
[[nodiscard]] std::uint32_t compute_vbv_buffer_bytes(
    std::uint32_t target_bitrate_bps,
    bool usb_high_speed_cap = false) noexcept;

// Scales a physical display's pixel dimensions proportionally into the client's
// max allowed box without upscaling, aligned to even dimensions.
[[nodiscard]] std::pair<std::uint16_t, std::uint16_t>
compute_mirror_output_size(int source_w, int source_h, int max_w,
                           int max_h) noexcept;

// Computes cursor draw dimensions and hotspot scaled from the process's system
// DPI to the target monitor's effective DPI, clamped within `max_patch_size`.
struct ScaledCursorMetrics {
  int draw_width{32};
  int draw_height{32};
  int hotspot_x{0};
  int hotspot_y{0};
};

[[nodiscard]] ScaledCursorMetrics compute_scaled_cursor_metrics(
    int icon_width, int icon_height, int hotspot_x, int hotspot_y,
    int system_dpi, int monitor_dpi, int max_patch_size) noexcept;

// Returns true when an Annex-B access unit contains at least one coded slice
// (VCL NAL unit), distinguishing real frames from parameter-set-only packets.
[[nodiscard]] bool annex_b_has_vcl_nal(std::span<const std::uint8_t> annex_b,
                                       bool hevc) noexcept;

}  // namespace deskmate::windows
