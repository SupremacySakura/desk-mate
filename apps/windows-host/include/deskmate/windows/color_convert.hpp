#pragma once

#include "deskmate/protocol.hpp"
#include "deskmate/session.hpp"

#include <algorithm>
#include <array>
#include <cstdint>
#include <string>
#include <vector>

namespace deskmate::windows {

enum class VirtualDisplayBackend;

// Transfer / gamut interpretation for captured DXGI desktop surfaces before
// converting to 8-bit sRGB / Display P3 or 10-bit P010.
enum class CaptureTransferMode : std::uint8_t {
  SdrSrgb = 0,
  ScRgbLinear = 1,
  Pq2020 = 2,
  Sdr2020 = 3,
};

// Active output gamut encoded in SPS/VUI and mapped by the preprocess shader.
enum class EffectiveColorSpace : std::uint8_t {
  Bt709 = 1,
  DisplayP3 = 2,
  Bt2020Pq = 3,
};

// Resolves the client's requested ColorProfileMode against whether the
// captured Windows output is currently in wide-gamut / HDR mode.
[[nodiscard]] EffectiveColorSpace resolve_effective_color_space(
    deskmate::protocol::ColorProfileMode requested,
    bool source_is_wide_gamut) noexcept;

[[nodiscard]] const char* effective_color_space_label(
    EffectiveColorSpace space) noexcept;

[[nodiscard]] deskmate::protocol::ColorProfileMode
color_profile_mode_for_effective(EffectiveColorSpace space) noexcept;

// Complete resolved Windows 8-bit / 10-bit / HDR10 color configuration.
struct ResolvedWindowsColorConfig {
  deskmate::protocol::ColorProfileMode effective_color_mode{
      deskmate::protocol::ColorProfileMode::StandardSrgb};
  EffectiveColorSpace effective_color_space{EffectiveColorSpace::Bt709};
  deskmate::protocol::DynamicRangeMode effective_dynamic_range{
      deskmate::protocol::DynamicRangeMode::Sdr8Bit};
  deskmate::protocol::PixelFormat active_pixel_format{
      deskmate::protocol::PixelFormat::Nv12};
  bool fallback_8bit{false};
  bool unknown_dynamic_range{false};
  bool parsec_vdd_hdr_limited{false};
  bool source_hdr_inactive{false};
};

// Resolves the full Windows color & dynamic range configuration for a link.
[[nodiscard]] ResolvedWindowsColorConfig resolve_windows_color_config(
    deskmate::protocol::ColorProfileMode requested_color_mode,
    std::uint8_t requested_dynamic_range_raw, bool peer_supports_hdr10,
    bool hevc_active, deskmate::protocol::PixelFormat negotiated_pixel_format,
    bool hardware_main10_available, bool source_is_hdr,
    bool source_is_wide_gamut, bool is_virtual_display,
    VirtualDisplayBackend vdd_backend,
    bool force_fallback_8bit = false) noexcept;

// Human-readable UI / diagnostic label combining bit depth, dynamic range,
// color space, and Parsec VDD / 8-bit fallback state.
[[nodiscard]] std::string format_windows_color_diagnostic_label(
    EffectiveColorSpace space,
    deskmate::protocol::DynamicRangeMode dynamic_range,
    deskmate::protocol::PixelFormat pixel_format, bool fallback_8bit,
    bool parsec_vdd_hdr_limited);

// Race-free pixel format hot-reconfiguration planner (mirrors PR-2 Scenarios A-G).
enum class PixelFormatUpdateKind : std::uint8_t {
  ApplyImmediately = 0,
  Reconfigure = 1,
  Ignore = 2,
};

struct PixelFormatUpdateInput {
  deskmate::protocol::DynamicRangeMode requested_dynamic_range{
      deskmate::protocol::DynamicRangeMode::Sdr8Bit};
  bool unknown_dynamic_range{false};
  bool peer_supports_hdr10{false};
  bool hevc_active{false};
  bool hardware_main10_available{false};
  bool runtime_main10_fallback_latched{false};
  deskmate::protocol::PixelFormat negotiated_pixel_format{
      deskmate::protocol::PixelFormat::Nv12};
  bool is_reconfiguring{false};
};

struct PixelFormatUpdateAction {
  PixelFormatUpdateKind kind{PixelFormatUpdateKind::Ignore};
  deskmate::protocol::PixelFormat target_pixel_format{
      deskmate::protocol::PixelFormat::Nv12};
  bool fallback_8bit{false};
  bool clear_runtime_fallback_latch{false};
};

[[nodiscard]] PixelFormatUpdateAction plan_pixel_format_update(
    const PixelFormatUpdateInput& input) noexcept;

enum class PixelFormatSyncKind : std::uint8_t {
  KeepCurrent = 0,
  RestartCapture = 1,
  ReconfigureAndWait = 2,
};

struct PixelFormatSyncInput {
  deskmate::protocol::DynamicRangeMode requested_dynamic_range{
      deskmate::protocol::DynamicRangeMode::Sdr8Bit};
  bool unknown_dynamic_range{false};
  bool peer_supports_hdr10{false};
  bool hevc_active{false};
  bool hardware_main10_available{false};
  bool runtime_main10_fallback_latched{false};
  deskmate::protocol::PixelFormat negotiated_pixel_format{
      deskmate::protocol::PixelFormat::Nv12};
  deskmate::protocol::PixelFormat active_capture_pixel_format{
      deskmate::protocol::PixelFormat::Nv12};
  bool capture_running{false};
  bool is_reconfiguring{false};
  bool awaiting_first_idr{false};
  bool color_profile_received{false};
};

struct PixelFormatSyncAction {
  PixelFormatSyncKind kind{PixelFormatSyncKind::KeepCurrent};
  deskmate::protocol::PixelFormat target_pixel_format{
      deskmate::protocol::PixelFormat::Nv12};
  bool fallback_8bit{false};
};

[[nodiscard]] PixelFormatSyncAction plan_pixel_format_sync(
    const PixelFormatSyncInput& input) noexcept;

// Computes the effective dynamic-range request sent to CaptureEncoder::start().
// Before the client sends its first SetColorProfile (color_rev == 0), P010
// defaults to Sdr10Bit so start and LAN reuse equivalence share one decision.
struct CaptureColorRequest {
  deskmate::protocol::DynamicRangeMode dynamic_range_mode{
      deskmate::protocol::DynamicRangeMode::Sdr8Bit};
  std::uint8_t requested_dynamic_range_raw{0};
  bool unknown_dynamic_range{false};
  bool initial_p010_default_applied{false};
};

[[nodiscard]] CaptureColorRequest resolve_capture_color_request(
    std::uint64_t color_profile_revision,
    deskmate::protocol::PixelFormat target_pixel_format,
    deskmate::protocol::DynamicRangeMode requested_dynamic_range,
    std::uint8_t requested_dynamic_range_raw,
    bool unknown_dynamic_range) noexcept;

// Effective capture parameters saved ONLY after CaptureEncoder::start()
// succeeds, used to decide whether a LAN color-profile revision bump is
// semantically equivalent to the already-running capture.
struct EffectiveCaptureConfig {
  bool valid{false};
  bool is_lan{false};
  deskmate::protocol::WorkMode work_mode{
      deskmate::protocol::WorkMode::ExtendedDisplay};
  deskmate::protocol::StreamProfile profile{};
  double refresh_hz{0.0};
  deskmate::protocol::StreamQualityPreset quality_preset{
      deskmate::protocol::StreamQualityPreset::Standard};
  std::uint16_t max_bitrate_mbps{0};
  bool usb_high_speed_cap{false};
  std::uintptr_t monitor_handle{0};
  std::string monitor_device_name;
  std::uint32_t monitor_adapter_low{0};
  std::int32_t monitor_adapter_high{0};
  std::uint32_t monitor_target_id{0};
  bool is_virtual_display{false};
  VirtualDisplayBackend vdd_backend{};
  deskmate::protocol::ColorProfileMode requested_color_mode{
      deskmate::protocol::ColorProfileMode::Auto};
  deskmate::protocol::ColorProfileMode effective_color_mode{
      deskmate::protocol::ColorProfileMode::StandardSrgb};
  std::uint8_t requested_dynamic_range_raw{0};
  deskmate::protocol::DynamicRangeMode requested_dynamic_range{
      deskmate::protocol::DynamicRangeMode::Sdr8Bit};
  deskmate::protocol::DynamicRangeMode effective_dynamic_range{
      deskmate::protocol::DynamicRangeMode::Sdr8Bit};
  deskmate::protocol::PixelFormat pixel_format{
      deskmate::protocol::PixelFormat::Nv12};
  bool fallback_8bit{false};
  bool unknown_dynamic_range{false};
  bool peer_supports_hdr10{false};
  bool hardware_main10_available{false};
};

enum class CaptureRestartDecision : std::uint8_t {
  InitialStart = 0,
  ReuseSameConfig = 1,
  ReuseEquivalentLanColorProfile = 2,
  Restart = 3,
  WaitRetry = 4,
  HotUpdateQuality = 5,
};

enum class CaptureRestartReason : std::uint8_t {
  InitialStart = 0,
  SameConfig = 1,
  EquivalentLanColorRev = 2,
  ForceRestart = 3,
  CaptureNotRunning = 4,
  MirrorSourceChanged = 5,
  WorkModeChanged = 6,
  QualityChanged = 7,
  ProfileChanged = 8,
  RefreshRateChanged = 9,
  PixelFormatChanged = 10,
  DynamicRangeChanged = 11,
  ColorModeChanged = 12,
  FallbackStateChanged = 13,
  MonitorSourceChanged = 14,
  VddBackendChanged = 15,
  CapabilityChanged = 16,
  ColorProfileRevChanged = 17,
  RetryBackoff = 18,
  CaptureStopped = 19,
  CaptureStartFailed = 20,
  Unknown = 21,
  QualityHotUpdateFallback = 22,
};

[[nodiscard]] const char* capture_restart_decision_name(
    CaptureRestartDecision decision) noexcept;
[[nodiscard]] const char* capture_restart_reason_name(
    CaptureRestartReason reason) noexcept;

struct CaptureReuseEvalInput {
  bool is_lan{false};
  bool capture_running{false};
  bool has_effective_config{false};
  bool force_restart{false};
  bool stopping_or_failed{false};
  bool mirror_source_changed{false};
  bool within_retry_backoff{false};
  std::uint64_t prev_quality_revision{0};
  std::uint64_t cur_quality_revision{0};
  std::uint64_t prev_color_profile_revision{0};
  std::uint64_t cur_color_profile_revision{0};
  bool has_prev_profile{false};
  deskmate::protocol::WorkMode prev_work_mode{
      deskmate::protocol::WorkMode::ExtendedDisplay};
  deskmate::protocol::StreamProfile prev_profile{};
  double prev_refresh_hz{0.0};
  deskmate::protocol::PixelFormat prev_active_pixel_format{
      deskmate::protocol::PixelFormat::Nv12};
  EffectiveCaptureConfig active_config{};
  EffectiveCaptureConfig desired_config{};
};

struct CaptureReuseDecision {
  CaptureRestartDecision decision{CaptureRestartDecision::Restart};
  CaptureRestartReason reason{CaptureRestartReason::Unknown};
  bool send_color_profile_ack{false};
  bool update_color_profile_revision{false};
  bool update_quality_revision{false};
};

[[nodiscard]] CaptureReuseDecision evaluate_capture_reuse(
    const CaptureReuseEvalInput& input) noexcept;

inline constexpr std::size_t kMaxCaptureDiagEvents = 8U;

struct CaptureDiagEvent {
  std::uint64_t rel_ns{0};
  CaptureRestartDecision decision{CaptureRestartDecision::InitialStart};
  CaptureRestartReason reason{CaptureRestartReason::InitialStart};
  std::uint64_t color_rev{0};
  std::uint64_t duration_ns{0};
  bool ok{true};
  bool has_duration{false};
};

// Monotonic nanosecond breakdown of one capture+encoder startup sequence.
struct CaptureStartupTimings {
  bool valid{false};
  std::uint64_t stop_prev_ns{0};
  std::uint64_t vdd_topology_ns{0};
  std::uint64_t vdd_create_ns{0};
  std::uint64_t monitor_setup_ns{0};
  std::uint64_t mf_startup_ns{0};
  std::uint64_t d3d_duplication_ns{0};
  std::uint64_t p010_probe_ns{0};
  std::uint64_t encoder_create_ns{0};
  std::uint64_t mft_enum_ns{0};
  std::uint64_t mft_activate_ns{0};
  std::uint64_t mft_type_config_ns{0};
  std::uint64_t capture_start_total_ns{0};
  bool has_first_capture_frame{false};
  std::uint64_t first_capture_frame_ns{0};
  bool has_first_encoded_frame{false};
  std::uint64_t first_encoded_frame_from_start_ns{0};
  std::uint64_t first_encoded_frame_rel_ns{0};
};

[[nodiscard]] std::string format_capture_startup_timings(
    const CaptureStartupTimings& timings);

// Bounded per-connection capture lifecycle diagnostics measured in monotonic
// nanoseconds relative to the same connection origin.
struct CaptureLifecycleDiagnostics {
  bool has_origin{false};
  std::uint64_t origin_ns{0};
  std::uint64_t initial_starts{0};
  std::uint64_t start_succeeded{0};
  std::uint64_t start_failed{0};
  std::uint64_t reuse_same_config_count{0};
  std::uint64_t reuse_equiv_color_count{0};
  std::uint64_t restart_count{0};
  std::uint64_t wait_retry_count{0};
  std::uint64_t quality_hot_update_ok_count{0};
  std::uint64_t quality_hot_update_fail_count{0};
  bool has_last_decision{false};
  CaptureRestartDecision last_decision{CaptureRestartDecision::InitialStart};
  CaptureRestartReason last_reason{CaptureRestartReason::InitialStart};
  std::uint64_t last_decision_rel_ns{0};
  std::uint64_t last_color_rev{0};
  std::uint64_t last_quality_rev{0};
  bool has_last_start_begin{false};
  std::uint64_t last_start_begin_rel_ns{0};
  bool has_last_start_done{false};
  std::uint64_t last_start_done_rel_ns{0};
  std::uint64_t last_start_duration_ns{0};
  bool awaiting_first_frame_after_start{false};
  bool has_last_frame_before_restart{false};
  std::uint64_t last_frame_before_restart_rel_ns{0};
  bool has_last_first_frame_after_start{false};
  std::uint64_t last_first_frame_after_start_rel_ns{0};
  bool has_last_frame_gap{false};
  std::uint64_t last_frame_gap_ns{0};
  bool has_max_frame_gap{false};
  std::uint64_t max_frame_gap_ns{0};
  bool has_first_startup_timings{false};
  CaptureStartupTimings first_startup_timings{};
  bool has_last_startup_timings{false};
  CaptureStartupTimings last_startup_timings{};
  bool current_start_timings_recorded{false};
  bool current_start_first_encoded_early{false};
  std::uint64_t current_start_first_encoded_rel_ns{0};
  std::array<CaptureDiagEvent, kMaxCaptureDiagEvents> events{};
  std::size_t event_head{0};
  std::size_t event_count{0};

  void reset(std::uint64_t connection_origin_ns) noexcept;
  void record_decision(std::uint64_t now_ns, CaptureRestartDecision decision,
                       CaptureRestartReason reason, std::uint64_t color_rev,
                       std::uint64_t quality_rev) noexcept;
  void record_quality_hot_update(std::uint64_t now_ns, bool ok,
                                 std::uint64_t color_rev,
                                 std::uint64_t quality_rev) noexcept;
  void record_start_begin(std::uint64_t now_ns, CaptureRestartReason reason,
                          std::uint64_t color_rev,
                          bool has_last_frame_before,
                          std::uint64_t last_frame_before_ns) noexcept;
  void record_start_finish(std::uint64_t now_ns, bool ok,
                           CaptureRestartReason reason,
                           std::uint64_t color_rev) noexcept;
  void record_startup_timings(const CaptureStartupTimings& timings) noexcept;
  void record_first_capture_frame_delay(std::uint64_t delay_ns) noexcept;
  void record_first_frame_after_start(std::uint64_t frame_ns) noexcept;

 private:
  [[nodiscard]] std::uint64_t rel_from_origin(
      std::uint64_t now_ns) const noexcept;
  void push_event(const CaptureDiagEvent& event) noexcept;
};

[[nodiscard]] std::string format_capture_lifecycle_diagnostic(
    const CaptureLifecycleDiagnostics& diag, bool has_live_last_frame = false,
    std::uint64_t live_last_frame_ns = 0);

// Converts Windows DisplayConfig SDRWhiteLevel raw value (tenths of a percent
// of 80 nits, e.g. 1000 = 80 nits, 3000 = 240 nits) into nits, clamping invalid
// or extreme values to [80.0, 1000.0].
[[nodiscard]] float sdr_white_level_nits_from_raw(
    std::uint32_t raw_sdr_white_level) noexcept;

// Classifies the captured frame's transfer/gamut pipeline from raw DXGI_FORMAT
// and DXGI_COLOR_SPACE_TYPE numeric values (safe to call on non-Windows hosts).
[[nodiscard]] CaptureTransferMode classify_capture_transfer_mode(
    std::uint32_t dxgi_format, std::uint32_t dxgi_color_space) noexcept;

// Returns true when HDR shoulder tone mapping should compress >1.0 highlights
// instead of clipping (distinguishes true HDR output from Windows 11 ACM SDR).
[[nodiscard]] bool should_apply_hdr_tonemap(
    CaptureTransferMode mode, std::uint32_t dxgi_color_space,
    bool advanced_color_enabled, float sdr_white_nits) noexcept;

// IEC 61966-2-1 sRGB transfer helpers.
[[nodiscard]] float srgb_to_linear_channel(float srgb) noexcept;
[[nodiscard]] float linear_to_srgb_channel(float linear) noexcept;

// SMPTE ST.2084 (PQ) EOTF returning absolute luminance in nits [0, 10000].
[[nodiscard]] float pq_to_linear_nits(float pq) noexcept;

// SMPTE ST.2084 (PQ) OETF mapping absolute luminance in nits [0, 10000] into
// normalized PQ signal [0, 1]. Non-finite / negative values clamp to 0.0.
[[nodiscard]] float linear_nits_to_pq(float nits) noexcept;

// Converts linear BT.2020 RGB into linear BT.709 (sRGB primaries) RGB.
[[nodiscard]] std::array<float, 3> bt2020_to_bt709_linear(float r, float g,
                                                          float b) noexcept;

// Converts linear BT.709 / scRGB into linear BT.2020 RGB (D65 preserved).
[[nodiscard]] std::array<float, 3> bt709_to_bt2020_linear(float r, float g,
                                                          float b) noexcept;

// Converts linear BT.2020 RGB into linear Display P3 (D65) RGB.
[[nodiscard]] std::array<float, 3> bt2020_to_display_p3_linear(
    float r, float g, float b) noexcept;

// Converts linear BT.709 / scRGB into linear Display P3 (D65) RGB.
[[nodiscard]] std::array<float, 3> bt709_to_display_p3_linear(
    float r, float g, float b) noexcept;

// Hue-preserving MaxRGB shoulder tone mapper for linear RGB normalized
// to SDR white = 1.0. Keeps [0, 0.85] untouched when `apply_tonemap` is true
// and smoothly rolls highlights above 0.85 into [0.85, 1.0].
[[nodiscard]] std::array<float, 3> tonemap_hdr_linear_rgb(
    float r, float g, float b, bool apply_tonemap) noexcept;

// Decodes an IEEE 754 binary16 (FP16) value into float (non-finite -> 0.0f).
[[nodiscard]] float fp16_to_float(std::uint16_t half_bits) noexcept;

// Packs a 10-bit code [0, 1023] into a 16-bit P010 sample (MSB-aligned,
// lowest 6 bits guaranteed zero).
[[nodiscard]] constexpr std::uint16_t pack_p010_sample(int code10) noexcept {
  return static_cast<std::uint16_t>(std::clamp(code10, 0, 1023) << 6);
}

// Converts a BGRA (sRGB/P3, full-range 0-255) desktop frame into NV12 using the
// BT.709 limited-range ("studio") matrix that the Windows Host advertises in
// the encoded VUI: Y in [16, 235], U/V in [16, 240].
void convert_bgra_to_nv12_bt709_limited(const std::uint8_t* src,
                                        int src_pitch, int src_w, int src_h,
                                        int dst_w, int dst_h,
                                        std::vector<std::uint8_t>& dst);

// Converts an R16G16B16A16_FLOAT (scRGB linear, 1.0 = 80 nits) frame to BT.709
// limited-range NV12 with SDR white-level normalization and HDR->SDR tone map.
void convert_scrgb_fp16_to_nv12_bt709_limited(
    const std::uint8_t* src, int src_pitch, int src_w, int src_h, int dst_w,
    int dst_h, float sdr_white_nits, bool apply_tonemap,
    std::vector<std::uint8_t>& dst, bool target_display_p3 = false);

// Converts an R10G10B10A2_UNORM frame (PQ BT.2020, G22 BT.2020, or 10-bit SDR
// BT.709) to BT.709 limited-range NV12.
void convert_r10g10b10a2_to_nv12_bt709_limited(
    const std::uint8_t* src, int src_pitch, int src_w, int src_h, int dst_w,
    int dst_h, CaptureTransferMode mode, float sdr_white_nits,
    bool apply_tonemap, std::vector<std::uint8_t>& dst,
    bool target_display_p3 = false);

// Converts an R16G16B16A16_FLOAT (scRGB linear, 1.0 = 80 nits) frame directly
// to 10-bit BT.2020 PQ limited-range P010 (little-endian uint16_t,
// Y in [64, 940], Cb/Cr in [64, 960], output size = dst_w * dst_h * 3 bytes).
// Preserves absolute luminance without SDR darkening tonemap.
void convert_scrgb_fp16_to_p010_bt2020_pq(const std::uint8_t* src,
                                          int src_pitch, int src_w, int src_h,
                                          int dst_w, int dst_h,
                                          std::vector<std::uint8_t>& dst);

// Converts an R10G10B10A2_UNORM ST.2084 PQ BT.2020 frame directly to 10-bit
// BT.2020 PQ limited-range P010 (output size = dst_w * dst_h * 3 bytes).
void convert_r10g10b10a2_pq_to_p010_bt2020_pq(const std::uint8_t* src,
                                              int src_pitch, int src_w,
                                              int src_h, int dst_w, int dst_h,
                                              std::vector<std::uint8_t>& dst);

// Converts an R10G10B10A2_UNORM frame (SDR 10-bit BT.709, G22 BT.2020, scRGB,
// or PQ tone-mapped to SDR) to 10-bit SDR P010 (output size = dst_w * dst_h * 3
// bytes).
void convert_r10g10b10a2_to_p010_sdr10(const std::uint8_t* src, int src_pitch,
                                        int src_w, int src_h, int dst_w,
                                        int dst_h, CaptureTransferMode mode,
                                        float sdr_white_nits,
                                        bool apply_tonemap,
                                        bool target_display_p3,
                                        std::vector<std::uint8_t>& dst);

// Converts an R16G16B16A16_FLOAT (scRGB linear) frame to 10-bit SDR P010
// (BT.709 matrix; optionally targeting Display P3 primaries, output size =
// dst_w * dst_h * 3 bytes).
void convert_scrgb_fp16_to_p010_sdr10(const std::uint8_t* src, int src_pitch,
                                      int src_w, int src_h, int dst_w,
                                      int dst_h, float sdr_white_nits,
                                      bool apply_tonemap,
                                      bool target_display_p3,
                                      std::vector<std::uint8_t>& dst);

// Converts an 8-bit BGRA frame to 10-bit BT.709 limited-range P010
// (output size = dst_w * dst_h * 3 bytes).
void convert_bgra_to_p010_bt709_limited(const std::uint8_t* src, int src_pitch,
                                        int src_w, int src_h, int dst_w,
                                        int dst_h,
                                        std::vector<std::uint8_t>& dst);

}  // namespace deskmate::windows
