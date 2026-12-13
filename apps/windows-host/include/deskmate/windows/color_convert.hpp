#pragma once

#include "deskmate/protocol.hpp"

#include <array>
#include <cstdint>
#include <string>
#include <vector>

namespace deskmate::windows {

// Transfer / gamut interpretation for captured DXGI desktop surfaces before
// converting to 8-bit sRGB / Display P3 for the VideoProcessor.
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

// Converts linear BT.2020 RGB into linear BT.709 (sRGB primaries) RGB.
[[nodiscard]] std::array<float, 3> bt2020_to_bt709_linear(float r, float g,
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

// Converts a BGRA (sRGB/P3, full-range 0-255) desktop frame into NV12 using the
// BT.709 limited-range ("studio") matrix that the Windows Host advertises in
// the encoded VUI: Y in [16, 235], U/V in [16, 240]. The CPU fallback path and
// the D3D11 VideoProcessor path must produce identical colour, otherwise a
// capture that drops from GPU to CPU shifts brightness/contrast.
void convert_bgra_to_nv12_bt709_limited(const std::uint8_t* src,
                                        int src_pitch, int src_w, int src_h,
                                        int dst_w, int dst_h,
                                        std::vector<std::uint8_t>& dst);

// Converts an R16G16B16A16_FLOAT (scRGB linear, 1.0 = 80 nits) frame to BT.709
// limited-range NV12 with SDR white-level normalization and HDR->SDR tone map.
// When `target_display_p3` is true, linear BT.709/scRGB primaries are mapped
// into Display P3 primaries before sRGB transfer encoding.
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

}  // namespace deskmate::windows
