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
