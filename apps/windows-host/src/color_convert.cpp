#include "deskmate/windows/color_convert.hpp"
#include "deskmate/windows/virtual_display.hpp"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdio>
#include <cstring>
#include <sstream>

namespace deskmate::windows {
namespace {

// Numeric DXGI constants so this translation unit stays header-independent
// across macOS/Linux contract tests and Windows builds.
constexpr std::uint32_t kDxgiFormatR16G16B16A16Float = 10U;
constexpr std::uint32_t kDxgiFormatR10G10B10A2Unorm = 24U;
constexpr std::uint32_t kDxgiColorSpaceRgbFullG10NoneP709 = 1U;
constexpr std::uint32_t kDxgiColorSpaceRgbFullG2084NoneP2020 = 12U;
constexpr std::uint32_t kDxgiColorSpaceRgbFullG22NoneP2020 = 17U;

// BT.709 limited-range integer matrix (scaled by 256):
//   Y = ( 47R + 157G +  16B) >> 8 +  16
//   U = (-26R -  86G + 112B) >> 8 + 128
//   V = (112R - 102G -  10B) >> 8 + 128
constexpr int kLumaR = 47;
constexpr int kLumaG = 157;
constexpr int kLumaB = 16;
constexpr int kChromaUR = -26;
constexpr int kChromaUG = -86;
constexpr int kChromaUB = 112;
constexpr int kChromaVR = 112;
constexpr int kChromaVG = -102;
constexpr int kChromaVB = -10;

int clamp_limited_luma(int value) { return std::clamp(value, 16, 235); }
int clamp_limited_chroma(int value) { return std::clamp(value, 16, 240); }

int clamp_limited_luma10(int value) { return std::clamp(value, 64, 940); }
int clamp_limited_chroma10(int value) { return std::clamp(value, 64, 960); }

std::uint8_t linear_to_srgb_u8(float linear) noexcept {
  const float encoded = linear_to_srgb_channel(linear);
  const int q = static_cast<int>(std::lround(encoded * 255.0F));
  return static_cast<std::uint8_t>(std::clamp(q, 0, 255));
}

void write_u16_le(std::uint8_t* dst, std::uint16_t value) noexcept {
  dst[0] = static_cast<std::uint8_t>(value & 0xFFU);
  dst[1] = static_cast<std::uint8_t>((value >> 8U) & 0xFFU);
}

struct Ycbcr10 {
  std::uint16_t y{};
  std::uint16_t cb{};
  std::uint16_t cr{};
};

Ycbcr10 rgb_to_ycbcr10_limited(float r, float g, float b,
                               bool bt2020_matrix) noexcept {
  const float cr_f = std::isfinite(r) ? std::clamp(r, 0.0F, 1.0F) : 0.0F;
  const float cg_f = std::isfinite(g) ? std::clamp(g, 0.0F, 1.0F) : 0.0F;
  const float cb_f = std::isfinite(b) ? std::clamp(b, 0.0F, 1.0F) : 0.0F;
  const double kr = bt2020_matrix ? 0.2627 : 0.2126;
  const double kg = bt2020_matrix ? 0.6780 : 0.7152;
  const double kb = bt2020_matrix ? 0.0593 : 0.0722;

  const double y = kr * cr_f + kg * cg_f + kb * cb_f;
  const double cb = (static_cast<double>(cb_f) - y) / (2.0 * (1.0 - kb));
  const double cr = (static_cast<double>(cr_f) - y) / (2.0 * (1.0 - kr));

  const int y10 = clamp_limited_luma10(static_cast<int>(std::lround(64.0 + 876.0 * y)));
  const int cb10 = clamp_limited_chroma10(static_cast<int>(std::lround(512.0 + 896.0 * cb)));
  const int cr10 = clamp_limited_chroma10(static_cast<int>(std::lround(512.0 + 896.0 * cr)));
  return {pack_p010_sample(y10), pack_p010_sample(cb10), pack_p010_sample(cr10)};
}

std::array<float, 3> sample_rgb_bilinear(const std::vector<std::array<float, 3>>& img,
                                         int src_w, int src_h, int dst_x,
                                         int dst_y, int dst_w,
                                         int dst_h) noexcept {
  if (src_w == dst_w && src_h == dst_h) {
    return img[static_cast<std::size_t>(dst_y) * static_cast<std::size_t>(src_w) +
               static_cast<std::size_t>(dst_x)];
  }
  if (src_w == 1 && src_h == 1) {
    return img[0];
  }
  const double sx =
      ((static_cast<double>(dst_x) + 0.5) * static_cast<double>(src_w) /
       static_cast<double>(dst_w)) -
      0.5;
  const double sy =
      ((static_cast<double>(dst_y) + 0.5) * static_cast<double>(src_h) /
       static_cast<double>(dst_h)) -
      0.5;
  const double cx = std::clamp(sx, 0.0, static_cast<double>(src_w - 1));
  const double cy = std::clamp(sy, 0.0, static_cast<double>(src_h - 1));
  const int x0 = static_cast<int>(std::floor(cx));
  const int y0 = static_cast<int>(std::floor(cy));
  const int x1 = std::min(x0 + 1, src_w - 1);
  const int y1 = std::min(y0 + 1, src_h - 1);
  const double fx = cx - x0;
  const double fy = cy - y0;
  const double w00 = (1.0 - fx) * (1.0 - fy);
  const double w10 = fx * (1.0 - fy);
  const double w01 = (1.0 - fx) * fy;
  const double w11 = fx * fy;

  const auto& p00 = img[static_cast<std::size_t>(y0) * src_w + x0];
  const auto& p10 = img[static_cast<std::size_t>(y0) * src_w + x1];
  const auto& p01 = img[static_cast<std::size_t>(y1) * src_w + x0];
  const auto& p11 = img[static_cast<std::size_t>(y1) * src_w + x1];

  return {
      static_cast<float>(p00[0] * w00 + p10[0] * w10 + p01[0] * w01 + p11[0] * w11),
      static_cast<float>(p00[1] * w00 + p10[1] * w10 + p01[1] * w01 + p11[1] * w11),
      static_cast<float>(p00[2] * w00 + p10[2] * w10 + p01[2] * w01 + p11[2] * w11),
  };
}

template <typename DecodeRgbFn>
void convert_rgb_surface_to_p010(int src_w, int src_h, int dst_w, int dst_h,
                                 bool bt2020_matrix, DecodeRgbFn&& decode_rgb,
                                 std::vector<std::uint8_t>& dst) {
  if (src_w <= 0 || src_h <= 0 || dst_w <= 0 || dst_h <= 0 ||
      (dst_w % 2) != 0 || (dst_h % 2) != 0) {
    dst.clear();
    return;
  }
  std::vector<std::array<float, 3>> src_rgb(static_cast<std::size_t>(src_w) *
                                            static_cast<std::size_t>(src_h));
  for (int y = 0; y < src_h; ++y) {
    for (int x = 0; x < src_w; ++x) {
      src_rgb[static_cast<std::size_t>(y) * src_w + x] = decode_rgb(x, y);
    }
  }

  std::vector<std::array<float, 3>> dst_rgb(static_cast<std::size_t>(dst_w) *
                                            static_cast<std::size_t>(dst_h));
  for (int y = 0; y < dst_h; ++y) {
    for (int x = 0; x < dst_w; ++x) {
      dst_rgb[static_cast<std::size_t>(y) * dst_w + x] =
          sample_rgb_bilinear(src_rgb, src_w, src_h, x, y, dst_w, dst_h);
    }
  }

  const std::size_t y_bytes =
      static_cast<std::size_t>(dst_w) * static_cast<std::size_t>(dst_h) * 2U;
  const std::size_t uv_bytes = y_bytes / 2U;
  dst.assign(y_bytes + uv_bytes, 0U);
  std::uint8_t* y_plane = dst.data();
  std::uint8_t* uv_plane = dst.data() + y_bytes;

  for (int y = 0; y < dst_h; ++y) {
    std::uint8_t* y_row = y_plane + static_cast<std::size_t>(y) * dst_w * 2U;
    for (int x = 0; x < dst_w; ++x) {
      const auto& rgb = dst_rgb[static_cast<std::size_t>(y) * dst_w + x];
      const auto yuv = rgb_to_ycbcr10_limited(rgb[0], rgb[1], rgb[2], bt2020_matrix);
      write_u16_le(y_row + static_cast<std::size_t>(x) * 2U, yuv.y);
    }
  }

  for (int y = 0; y < dst_h; y += 2) {
    std::uint8_t* uv_row =
        uv_plane + static_cast<std::size_t>(y / 2) * dst_w * 2U;
    for (int x = 0; x < dst_w; x += 2) {
      const auto& p00 = dst_rgb[static_cast<std::size_t>(y) * dst_w + x];
      const auto& p10 = dst_rgb[static_cast<std::size_t>(y) * dst_w + x + 1];
      const auto& p01 = dst_rgb[static_cast<std::size_t>(y + 1) * dst_w + x];
      const auto& p11 = dst_rgb[static_cast<std::size_t>(y + 1) * dst_w + x + 1];
      const float avg_r = 0.25F * (p00[0] + p10[0] + p01[0] + p11[0]);
      const float avg_g = 0.25F * (p00[1] + p10[1] + p01[1] + p11[1]);
      const float avg_b = 0.25F * (p00[2] + p10[2] + p01[2] + p11[2]);
      const auto yuv =
          rgb_to_ycbcr10_limited(avg_r, avg_g, avg_b, bt2020_matrix);
      write_u16_le(uv_row + static_cast<std::size_t>(x) * 2U, yuv.cb);
      write_u16_le(uv_row + static_cast<std::size_t>(x + 1) * 2U, yuv.cr);
    }
  }
}

void sample_bgra_bilinear(const std::uint8_t* src, int src_pitch, int src_w,
                          int src_h, int dst_x, int dst_y, int dst_w, int dst_h,
                          int& b_out, int& g_out, int& r_out) noexcept {
  if (src_w == dst_w && src_h == dst_h) {
    const std::uint8_t* px = src +
                             static_cast<std::size_t>(dst_y) * src_pitch +
                             static_cast<std::size_t>(dst_x) * 4U;
    b_out = px[0];
    g_out = px[1];
    r_out = px[2];
    return;
  }
  if (src_w == 1 && src_h == 1) {
    b_out = src[0];
    g_out = src[1];
    r_out = src[2];
    return;
  }
  const double sx =
      ((static_cast<double>(dst_x) + 0.5) * static_cast<double>(src_w) /
       static_cast<double>(dst_w)) -
      0.5;
  const double sy =
      ((static_cast<double>(dst_y) + 0.5) * static_cast<double>(src_h) /
       static_cast<double>(dst_h)) -
      0.5;
  const double clamped_x = std::clamp(sx, 0.0, static_cast<double>(src_w - 1));
  const double clamped_y = std::clamp(sy, 0.0, static_cast<double>(src_h - 1));
  const int x0 = static_cast<int>(std::floor(clamped_x));
  const int y0 = static_cast<int>(std::floor(clamped_y));
  const int x1 = std::min(x0 + 1, src_w - 1);
  const int y1 = std::min(y0 + 1, src_h - 1);
  const double fx = clamped_x - x0;
  const double fy = clamped_y - y0;

  const std::uint8_t* row0 = src + static_cast<std::size_t>(y0) * src_pitch;
  const std::uint8_t* row1 = src + static_cast<std::size_t>(y1) * src_pitch;
  const std::uint8_t* p00 = row0 + static_cast<std::size_t>(x0) * 4U;
  const std::uint8_t* p10 = row0 + static_cast<std::size_t>(x1) * 4U;
  const std::uint8_t* p01 = row1 + static_cast<std::size_t>(x0) * 4U;
  const std::uint8_t* p11 = row1 + static_cast<std::size_t>(x1) * 4U;

  const double w00 = (1.0 - fx) * (1.0 - fy);
  const double w10 = fx * (1.0 - fy);
  const double w01 = (1.0 - fx) * fy;
  const double w11 = fx * fy;

  b_out = std::clamp(
      static_cast<int>(std::lround(p00[0] * w00 + p10[0] * w10 +
                                   p01[0] * w01 + p11[0] * w11)),
      0, 255);
  g_out = std::clamp(
      static_cast<int>(std::lround(p00[1] * w00 + p10[1] * w10 +
                                   p01[1] * w01 + p11[1] * w11)),
      0, 255);
  r_out = std::clamp(
      static_cast<int>(std::lround(p00[2] * w00 + p10[2] * w10 +
                                   p01[2] * w01 + p11[2] * w11)),
      0, 255);
}

template <typename PixelToBgraFn>
void convert_hdr_surface_via_bgra(int src_w, int src_h, int dst_w, int dst_h,
                                  PixelToBgraFn&& decode_pixel,
                                  std::vector<std::uint8_t>& dst) {
  if (src_w <= 0 || src_h <= 0 || dst_w <= 0 || dst_h <= 0) {
    dst.clear();
    return;
  }
  const int pitch = src_w * 4;
  std::vector<std::uint8_t> bgra(static_cast<std::size_t>(pitch) * src_h);
  for (int y = 0; y < src_h; ++y) {
    std::uint8_t* out_row = bgra.data() + static_cast<std::size_t>(y) * pitch;
    for (int x = 0; x < src_w; ++x) {
      const auto px = decode_pixel(x, y);
      const std::size_t off = static_cast<std::size_t>(x) * 4U;
      out_row[off + 0] = px[0];
      out_row[off + 1] = px[1];
      out_row[off + 2] = px[2];
      out_row[off + 3] = px[3];
    }
  }
  convert_bgra_to_nv12_bt709_limited(bgra.data(), pitch, src_w, src_h, dst_w,
                                     dst_h, dst);
}

}  // namespace

EffectiveColorSpace resolve_effective_color_space(
    deskmate::protocol::ColorProfileMode requested,
    bool source_is_wide_gamut) noexcept {
  switch (requested) {
    case deskmate::protocol::ColorProfileMode::StandardSrgb:
      return EffectiveColorSpace::Bt709;
    case deskmate::protocol::ColorProfileMode::DisplayP3:
      return EffectiveColorSpace::DisplayP3;
    case deskmate::protocol::ColorProfileMode::Auto:
    default:
      return source_is_wide_gamut ? EffectiveColorSpace::DisplayP3
                                  : EffectiveColorSpace::Bt709;
  }
}

const char* effective_color_space_label(EffectiveColorSpace space) noexcept {
  switch (space) {
    case EffectiveColorSpace::DisplayP3:
      return "Display P3";
    case EffectiveColorSpace::Bt2020Pq:
      return "HDR10 (BT.2020 PQ)";
    case EffectiveColorSpace::Bt709:
    default:
      return "sRGB / BT.709";
  }
}

deskmate::protocol::ColorProfileMode color_profile_mode_for_effective(
    EffectiveColorSpace space) noexcept {
  if (space == EffectiveColorSpace::DisplayP3 ||
      space == EffectiveColorSpace::Bt2020Pq) {
    return deskmate::protocol::ColorProfileMode::DisplayP3;
  }
  return deskmate::protocol::ColorProfileMode::StandardSrgb;
}

ResolvedWindowsColorConfig resolve_windows_color_config(
    deskmate::protocol::ColorProfileMode requested_color_mode,
    std::uint8_t requested_dynamic_range_raw, bool peer_supports_hdr10,
    bool hevc_active, deskmate::protocol::PixelFormat negotiated_pixel_format,
    bool hardware_main10_available, bool source_is_hdr,
    bool source_is_wide_gamut, bool is_virtual_display,
    VirtualDisplayBackend vdd_backend, bool force_fallback_8bit) noexcept {
  using deskmate::protocol::DynamicRangeMode;
  using deskmate::protocol::PixelFormat;

  ResolvedWindowsColorConfig cfg{};
  const auto requested_dr =
      static_cast<DynamicRangeMode>(requested_dynamic_range_raw);
  const EffectiveColorSpace base_space = resolve_effective_color_space(
      requested_color_mode, source_is_wide_gamut);

  if (!deskmate::protocol::is_known_dynamic_range_mode(requested_dr)) {
    cfg.unknown_dynamic_range = true;
    cfg.fallback_8bit = true;
    cfg.effective_dynamic_range = DynamicRangeMode::Sdr8Bit;
    cfg.active_pixel_format = PixelFormat::Nv12;
    cfg.effective_color_space = base_space;
    cfg.effective_color_mode = color_profile_mode_for_effective(base_space);
    return cfg;
  }

  if (requested_dr == DynamicRangeMode::Sdr8Bit) {
    cfg.effective_dynamic_range = DynamicRangeMode::Sdr8Bit;
    cfg.active_pixel_format = PixelFormat::Nv12;
    cfg.fallback_8bit = false;
    cfg.effective_color_space = base_space;
    cfg.effective_color_mode = color_profile_mode_for_effective(base_space);
    return cfg;
  }

  const bool can_use_10bit =
      peer_supports_hdr10 && hevc_active &&
      negotiated_pixel_format == PixelFormat::P010 &&
      hardware_main10_available && !force_fallback_8bit;
  if (!can_use_10bit) {
    cfg.effective_dynamic_range = DynamicRangeMode::Sdr8Bit;
    cfg.active_pixel_format = PixelFormat::Nv12;
    cfg.fallback_8bit = true;
    cfg.effective_color_space = base_space;
    cfg.effective_color_mode = color_profile_mode_for_effective(base_space);
    return cfg;
  }

  cfg.active_pixel_format = PixelFormat::P010;
  cfg.fallback_8bit = false;

  if (requested_dr == DynamicRangeMode::Hdr10Pq) {
    const bool parsec_vdd_blocked =
        is_virtual_display && vdd_backend == VirtualDisplayBackend::ParsecVdd;
    if (source_is_hdr && !parsec_vdd_blocked) {
      cfg.effective_dynamic_range = DynamicRangeMode::Hdr10Pq;
      cfg.effective_color_space = EffectiveColorSpace::Bt2020Pq;
      cfg.effective_color_mode = color_profile_mode_for_effective(
          EffectiveColorSpace::Bt2020Pq);
    } else {
      // Smoothly downgrade to 10-bit SDR while keeping P010 active so the
      // client does not misinterpret SDR desktop frames as PQ HDR.
      cfg.effective_dynamic_range = DynamicRangeMode::Sdr10Bit;
      cfg.effective_color_space = base_space;
      cfg.effective_color_mode = color_profile_mode_for_effective(base_space);
      if (parsec_vdd_blocked) {
        cfg.parsec_vdd_hdr_limited = true;
      } else {
        cfg.source_hdr_inactive = true;
      }
    }
    return cfg;
  }

  // DynamicRangeMode::Sdr10Bit
  cfg.effective_dynamic_range = DynamicRangeMode::Sdr10Bit;
  cfg.effective_color_space = base_space;
  cfg.effective_color_mode = color_profile_mode_for_effective(base_space);
  return cfg;
}

std::string format_windows_color_diagnostic_label(
    EffectiveColorSpace space,
    deskmate::protocol::DynamicRangeMode dynamic_range,
    deskmate::protocol::PixelFormat pixel_format, bool fallback_8bit,
    bool parsec_vdd_hdr_limited) {
  using deskmate::protocol::DynamicRangeMode;
  using deskmate::protocol::PixelFormat;

  if (pixel_format == PixelFormat::P010 &&
      dynamic_range == DynamicRangeMode::Hdr10Pq) {
    return "10-bit HDR10 (BT.2020 PQ)";
  }
  if (pixel_format == PixelFormat::P010 &&
      dynamic_range == DynamicRangeMode::Sdr10Bit) {
    std::string out = std::string("10-bit SDR (") +
                      effective_color_space_label(space) + ")";
    if (parsec_vdd_hdr_limited) {
      out += " · Parsec VDD 不支持 HDR";
    }
    return out;
  }
  std::string out = effective_color_space_label(space);
  if (fallback_8bit) {
    out += " (8-bit 回退)";
  }
  return out;
}

PixelFormatUpdateAction plan_pixel_format_update(
    const PixelFormatUpdateInput& input) noexcept {
  using deskmate::protocol::DynamicRangeMode;
  using deskmate::protocol::PixelFormat;

  PixelFormatUpdateAction action{};
  const bool explicit_sdr8 =
      !input.unknown_dynamic_range &&
      input.requested_dynamic_range == DynamicRangeMode::Sdr8Bit;
  action.clear_runtime_fallback_latch = explicit_sdr8;
  const bool effective_latched =
      input.runtime_main10_fallback_latched && !explicit_sdr8;

  PixelFormat desired = PixelFormat::Nv12;
  bool fallback_8bit = false;
  if (input.unknown_dynamic_range) {
    desired = PixelFormat::Nv12;
    fallback_8bit = true;
  } else if (explicit_sdr8) {
    desired = PixelFormat::Nv12;
    fallback_8bit = false;
  } else {
    const bool can_10bit = input.peer_supports_hdr10 && input.hevc_active &&
                           input.hardware_main10_available &&
                           !effective_latched;
    if (can_10bit) {
      desired = PixelFormat::P010;
      fallback_8bit = false;
    } else {
      desired = PixelFormat::Nv12;
      fallback_8bit = true;
    }
  }

  action.target_pixel_format = desired;
  action.fallback_8bit = fallback_8bit;

  if (input.is_reconfiguring) {
    action.kind = PixelFormatUpdateKind::Ignore;
    return action;
  }
  if (desired != input.negotiated_pixel_format) {
    action.kind = PixelFormatUpdateKind::Reconfigure;
    return action;
  }
  action.kind = PixelFormatUpdateKind::ApplyImmediately;
  return action;
}

PixelFormatSyncAction plan_pixel_format_sync(
    const PixelFormatSyncInput& input) noexcept {
  using deskmate::protocol::DynamicRangeMode;
  using deskmate::protocol::PixelFormat;

  PixelFormatSyncAction action{};
  PixelFormat desired = PixelFormat::Nv12;
  bool fallback_8bit = false;

  if (input.unknown_dynamic_range) {
    desired = PixelFormat::Nv12;
    fallback_8bit = true;
  } else if (!input.color_profile_received &&
             input.negotiated_pixel_format == PixelFormat::P010) {
    const bool can_10bit = input.peer_supports_hdr10 && input.hevc_active &&
                           input.hardware_main10_available &&
                           !input.runtime_main10_fallback_latched;
    if (can_10bit) {
      desired = PixelFormat::P010;
      fallback_8bit = false;
    } else {
      desired = PixelFormat::Nv12;
      fallback_8bit = true;
    }
  } else if (input.requested_dynamic_range == DynamicRangeMode::Sdr8Bit) {
    desired = PixelFormat::Nv12;
    fallback_8bit = false;
  } else {
    const bool can_10bit = input.peer_supports_hdr10 && input.hevc_active &&
                           input.hardware_main10_available &&
                           !input.runtime_main10_fallback_latched;
    if (can_10bit) {
      desired = PixelFormat::P010;
      fallback_8bit = false;
    } else {
      desired = PixelFormat::Nv12;
      fallback_8bit = true;
    }
  }

  action.fallback_8bit = fallback_8bit;

  if (input.is_reconfiguring) {
    if (!input.awaiting_first_idr) {
      action.kind = PixelFormatSyncKind::KeepCurrent;
      action.target_pixel_format = input.active_capture_pixel_format;
      return action;
    }
    // ReconfigurationPhase::AwaitingFirstIdr: device already committed the
    // new stream (active_video_stream() carries the new pixel_format). Never
    // initiate another reconfigure here; start/restart capture immediately on
    // negotiated_pixel_format so Host emits the first IDR to finish commit.
    action.target_pixel_format = input.negotiated_pixel_format;
    action.kind = (!input.capture_running ||
                   input.active_capture_pixel_format !=
                       input.negotiated_pixel_format)
                      ? PixelFormatSyncKind::RestartCapture
                      : PixelFormatSyncKind::KeepCurrent;
    return action;
  }
  if (desired != input.negotiated_pixel_format) {
    action.kind = PixelFormatSyncKind::ReconfigureAndWait;
    action.target_pixel_format = desired;
    return action;
  }
  if (!input.capture_running ||
      input.active_capture_pixel_format != input.negotiated_pixel_format) {
    action.kind = PixelFormatSyncKind::RestartCapture;
    action.target_pixel_format = input.negotiated_pixel_format;
    return action;
  }
  action.kind = PixelFormatSyncKind::KeepCurrent;
  action.target_pixel_format = input.negotiated_pixel_format;
  return action;
}

CaptureColorRequest resolve_capture_color_request(
    std::uint64_t color_profile_revision,
    deskmate::protocol::PixelFormat target_pixel_format,
    deskmate::protocol::DynamicRangeMode requested_dynamic_range,
    std::uint8_t requested_dynamic_range_raw,
    bool unknown_dynamic_range) noexcept {
  CaptureColorRequest req{};
  const bool initial_p010_default =
      (color_profile_revision == 0U &&
       target_pixel_format == deskmate::protocol::PixelFormat::P010);
  if (initial_p010_default) {
    req.dynamic_range_mode = deskmate::protocol::DynamicRangeMode::Sdr10Bit;
    req.requested_dynamic_range_raw = static_cast<std::uint8_t>(
        deskmate::protocol::DynamicRangeMode::Sdr10Bit);
    req.unknown_dynamic_range = false;
    req.initial_p010_default_applied = true;
    return req;
  }
  req.dynamic_range_mode = requested_dynamic_range;
  req.requested_dynamic_range_raw = requested_dynamic_range_raw;
  req.unknown_dynamic_range = unknown_dynamic_range;
  req.initial_p010_default_applied = false;
  return req;
}

const char* capture_restart_decision_name(
    CaptureRestartDecision decision) noexcept {
  switch (decision) {
    case CaptureRestartDecision::InitialStart:
      return "initial_start";
    case CaptureRestartDecision::ReuseSameConfig:
      return "reuse_same_config";
    case CaptureRestartDecision::ReuseEquivalentLanColorProfile:
      return "reuse_equiv_lan_color";
    case CaptureRestartDecision::Restart:
      return "restart";
    case CaptureRestartDecision::WaitRetry:
      return "wait_retry";
    case CaptureRestartDecision::HotUpdateQuality:
      return "hot_update_quality";
  }
  return "unknown";
}

const char* capture_restart_reason_name(CaptureRestartReason reason) noexcept {
  switch (reason) {
    case CaptureRestartReason::InitialStart:
      return "initial_start";
    case CaptureRestartReason::SameConfig:
      return "same_config";
    case CaptureRestartReason::EquivalentLanColorRev:
      return "equiv_lan_color_rev";
    case CaptureRestartReason::ForceRestart:
      return "force_restart";
    case CaptureRestartReason::CaptureNotRunning:
      return "capture_not_running";
    case CaptureRestartReason::MirrorSourceChanged:
      return "mirror_source_changed";
    case CaptureRestartReason::WorkModeChanged:
      return "work_mode_changed";
    case CaptureRestartReason::QualityChanged:
      return "quality_changed";
    case CaptureRestartReason::ProfileChanged:
      return "profile_changed";
    case CaptureRestartReason::RefreshRateChanged:
      return "refresh_rate_changed";
    case CaptureRestartReason::PixelFormatChanged:
      return "pixel_format_changed";
    case CaptureRestartReason::DynamicRangeChanged:
      return "dynamic_range_changed";
    case CaptureRestartReason::ColorModeChanged:
      return "color_mode_changed";
    case CaptureRestartReason::FallbackStateChanged:
      return "fallback_state_changed";
    case CaptureRestartReason::MonitorSourceChanged:
      return "monitor_source_changed";
    case CaptureRestartReason::VddBackendChanged:
      return "vdd_backend_changed";
    case CaptureRestartReason::CapabilityChanged:
      return "capability_changed";
    case CaptureRestartReason::ColorProfileRevChanged:
      return "color_profile_rev_changed";
    case CaptureRestartReason::RetryBackoff:
      return "retry_backoff";
    case CaptureRestartReason::CaptureStopped:
      return "capture_stopped";
    case CaptureRestartReason::CaptureStartFailed:
      return "capture_start_failed";
    case CaptureRestartReason::QualityHotUpdateFallback:
      return "quality_hot_update_fallback";
    case CaptureRestartReason::Unknown:
    default:
      return "unknown";
  }
}

CaptureReuseDecision evaluate_capture_reuse(
    const CaptureReuseEvalInput& input) noexcept {
  if (input.stopping_or_failed) {
    if (!input.capture_running && input.within_retry_backoff) {
      return {CaptureRestartDecision::WaitRetry,
              CaptureRestartReason::RetryBackoff, false, false, false};
    }
    return {CaptureRestartDecision::Restart,
            input.capture_running ? CaptureRestartReason::CaptureStartFailed
                                  : CaptureRestartReason::CaptureStopped,
            false, false, false};
  }
  if (input.force_restart) {
    return {CaptureRestartDecision::Restart,
            CaptureRestartReason::ForceRestart, false, false, false};
  }

  const bool quality_rev_changed =
      (input.prev_quality_revision != input.cur_quality_revision);
  const bool color_rev_changed =
      (input.prev_color_profile_revision != input.cur_color_profile_revision);
  const bool same_structural_prev =
      !input.mirror_source_changed &&
      input.prev_work_mode == input.desired_config.work_mode &&
      input.has_prev_profile &&
      input.prev_profile == input.desired_config.profile &&
      input.prev_active_pixel_format == input.desired_config.pixel_format &&
      std::abs(input.prev_refresh_hz - input.desired_config.refresh_hz) < 0.02;
  const bool same_config =
      same_structural_prev && !quality_rev_changed && !color_rev_changed;

  if (input.capture_running && same_config) {
    return {CaptureRestartDecision::ReuseSameConfig,
            CaptureRestartReason::SameConfig, false, false, false};
  }
  if (!input.capture_running && same_config && input.within_retry_backoff) {
    return {CaptureRestartDecision::WaitRetry,
            CaptureRestartReason::RetryBackoff, false, false, false};
  }
  if (!input.capture_running) {
    if (!input.has_prev_profile) {
      return {CaptureRestartDecision::InitialStart,
              CaptureRestartReason::InitialStart, false, false, false};
    }
    return {CaptureRestartDecision::Restart,
            CaptureRestartReason::CaptureNotRunning, false, false, false};
  }
  if (input.mirror_source_changed) {
    return {CaptureRestartDecision::Restart,
            CaptureRestartReason::MirrorSourceChanged, false, false, false};
  }
  if (input.prev_work_mode != input.desired_config.work_mode) {
    return {CaptureRestartDecision::Restart,
            CaptureRestartReason::WorkModeChanged, false, false, false};
  }
  if (!input.has_prev_profile ||
      input.prev_profile != input.desired_config.profile) {
    return {CaptureRestartDecision::Restart,
            CaptureRestartReason::ProfileChanged, false, false, false};
  }
  if (std::abs(input.prev_refresh_hz - input.desired_config.refresh_hz) >=
      0.02) {
    return {CaptureRestartDecision::Restart,
            CaptureRestartReason::RefreshRateChanged, false, false, false};
  }
  if (input.prev_active_pixel_format != input.desired_config.pixel_format) {
    return {CaptureRestartDecision::Restart,
            CaptureRestartReason::PixelFormatChanged, false, false, false};
  }

  // Color-profile revision bumps on USB or without an active config snapshot
  // keep legacy restart behavior.
  if (color_rev_changed &&
      (!input.is_lan || !input.has_effective_config ||
       !input.active_config.valid || !input.active_config.is_lan)) {
    return {CaptureRestartDecision::Restart,
            CaptureRestartReason::ColorProfileRevChanged, false, false, false};
  }
  if (!input.has_effective_config || !input.active_config.valid) {
    return {CaptureRestartDecision::Restart,
            CaptureRestartReason::QualityChanged, false, false, false};
  }

  const auto& act = input.active_config;
  const auto& des = input.desired_config;
  if (act.work_mode != des.work_mode) {
    return {CaptureRestartDecision::Restart,
            CaptureRestartReason::WorkModeChanged, false, false, false};
  }
  if (act.profile != des.profile) {
    return {CaptureRestartDecision::Restart,
            CaptureRestartReason::ProfileChanged, false, false, false};
  }
  if (std::abs(act.refresh_hz - des.refresh_hz) >= 0.02) {
    return {CaptureRestartDecision::Restart,
            CaptureRestartReason::RefreshRateChanged, false, false, false};
  }
  if (act.usb_high_speed_cap != des.usb_high_speed_cap ||
      act.peer_supports_hdr10 != des.peer_supports_hdr10 ||
      act.hardware_main10_available != des.hardware_main10_available) {
    return {CaptureRestartDecision::Restart,
            CaptureRestartReason::CapabilityChanged, false, false, false};
  }
  if (act.monitor_handle != des.monitor_handle ||
      act.monitor_device_name != des.monitor_device_name ||
      act.monitor_adapter_low != des.monitor_adapter_low ||
      act.monitor_adapter_high != des.monitor_adapter_high ||
      act.monitor_target_id != des.monitor_target_id ||
      act.is_virtual_display != des.is_virtual_display) {
    return {CaptureRestartDecision::Restart,
            CaptureRestartReason::MonitorSourceChanged, false, false, false};
  }
  if (act.vdd_backend != des.vdd_backend) {
    return {CaptureRestartDecision::Restart,
            CaptureRestartReason::VddBackendChanged, false, false, false};
  }
  if (act.pixel_format != des.pixel_format) {
    return {CaptureRestartDecision::Restart,
            CaptureRestartReason::PixelFormatChanged, false, false, false};
  }
  if (act.fallback_8bit != des.fallback_8bit ||
      act.unknown_dynamic_range != des.unknown_dynamic_range) {
    return {CaptureRestartDecision::Restart,
            CaptureRestartReason::FallbackStateChanged, false, false, false};
  }
  if (act.requested_dynamic_range != des.requested_dynamic_range ||
      act.requested_dynamic_range_raw != des.requested_dynamic_range_raw ||
      act.effective_dynamic_range != des.effective_dynamic_range) {
    return {CaptureRestartDecision::Restart,
            CaptureRestartReason::DynamicRangeChanged, false, false, false};
  }
  if (act.requested_color_mode != des.requested_color_mode ||
      act.effective_color_mode != des.effective_color_mode) {
    return {CaptureRestartDecision::Restart,
            CaptureRestartReason::ColorModeChanged, false, false, false};
  }

  const bool quality_params_changed =
      (act.quality_preset != des.quality_preset ||
       act.max_bitrate_mbps != des.max_bitrate_mbps);
  if (quality_params_changed) {
    return {CaptureRestartDecision::HotUpdateQuality,
            CaptureRestartReason::QualityChanged, color_rev_changed,
            color_rev_changed, quality_rev_changed};
  }
  if (color_rev_changed) {
    return {CaptureRestartDecision::ReuseEquivalentLanColorProfile,
            CaptureRestartReason::EquivalentLanColorRev, true, true,
            quality_rev_changed};
  }
  return {CaptureRestartDecision::ReuseSameConfig,
          CaptureRestartReason::SameConfig, false, false, quality_rev_changed};
}

void CaptureLifecycleDiagnostics::reset(
    std::uint64_t connection_origin_ns) noexcept {
  *this = CaptureLifecycleDiagnostics{};
  has_origin = true;
  origin_ns = connection_origin_ns;
}

std::uint64_t CaptureLifecycleDiagnostics::rel_from_origin(
    std::uint64_t now_ns) const noexcept {
  if (!has_origin) {
    return 0U;
  }
  return now_ns >= origin_ns ? (now_ns - origin_ns) : 0U;
}

void CaptureLifecycleDiagnostics::push_event(
    const CaptureDiagEvent& event) noexcept {
  events[event_head] = event;
  event_head = (event_head + 1U) % kMaxCaptureDiagEvents;
  if (event_count < kMaxCaptureDiagEvents) {
    ++event_count;
  }
}

void CaptureLifecycleDiagnostics::record_decision(
    std::uint64_t now_ns, CaptureRestartDecision decision,
    CaptureRestartReason reason, std::uint64_t color_rev,
    std::uint64_t quality_rev) noexcept {
  if (!has_origin) {
    has_origin = true;
    origin_ns = now_ns;
  }
  const std::uint64_t rel = rel_from_origin(now_ns);
  has_last_decision = true;
  last_decision = decision;
  last_reason = reason;
  last_decision_rel_ns = rel;
  last_color_rev = color_rev;
  last_quality_rev = quality_rev;
  switch (decision) {
    case CaptureRestartDecision::ReuseSameConfig:
      ++reuse_same_config_count;
      break;
    case CaptureRestartDecision::ReuseEquivalentLanColorProfile: {
      ++reuse_equiv_color_count;
      CaptureDiagEvent ev{};
      ev.rel_ns = rel;
      ev.decision = decision;
      ev.reason = reason;
      ev.color_rev = color_rev;
      ev.ok = true;
      push_event(ev);
      break;
    }
    case CaptureRestartDecision::WaitRetry:
      ++wait_retry_count;
      break;
    case CaptureRestartDecision::InitialStart:
    case CaptureRestartDecision::Restart:
    case CaptureRestartDecision::HotUpdateQuality:
      // Counted and appended to event ring in record_start_begin/finish or
      // record_quality_hot_update so aborted attempts do not double-count.
      break;
  }
}

void CaptureLifecycleDiagnostics::record_quality_hot_update(
    std::uint64_t now_ns, bool ok, std::uint64_t color_rev,
    std::uint64_t quality_rev) noexcept {
  if (!has_origin) {
    has_origin = true;
    origin_ns = now_ns;
  }
  const std::uint64_t rel = rel_from_origin(now_ns);
  has_last_decision = true;
  last_decision = CaptureRestartDecision::HotUpdateQuality;
  last_reason = ok ? CaptureRestartReason::QualityChanged
                   : CaptureRestartReason::QualityHotUpdateFallback;
  last_decision_rel_ns = rel;
  last_color_rev = color_rev;
  last_quality_rev = quality_rev;
  if (ok) {
    ++quality_hot_update_ok_count;
  } else {
    ++quality_hot_update_fail_count;
  }
  CaptureDiagEvent ev{};
  ev.rel_ns = rel;
  ev.decision = CaptureRestartDecision::HotUpdateQuality;
  ev.reason = last_reason;
  ev.color_rev = color_rev;
  ev.ok = ok;
  push_event(ev);
}

void CaptureLifecycleDiagnostics::record_start_begin(
    std::uint64_t now_ns, CaptureRestartReason reason, std::uint64_t color_rev,
    bool has_last_frame_before, std::uint64_t last_frame_before_ns) noexcept {
  if (!has_origin) {
    has_origin = true;
    origin_ns = now_ns;
  }
  const std::uint64_t rel = rel_from_origin(now_ns);
  const bool is_initial = (initial_starts == 0U && start_succeeded == 0U &&
                           start_failed == 0U);
  if (is_initial) {
    ++initial_starts;
    last_decision = CaptureRestartDecision::InitialStart;
  } else {
    ++restart_count;
    last_decision = CaptureRestartDecision::Restart;
  }
  has_last_decision = true;
  last_reason = reason;
  last_decision_rel_ns = rel;
  last_color_rev = color_rev;
  has_last_start_begin = true;
  last_start_begin_rel_ns = rel;
  has_last_start_done = false;
  last_start_done_rel_ns = 0U;
  last_start_duration_ns = 0U;
  has_last_first_frame_after_start = false;
  last_first_frame_after_start_rel_ns = 0U;
  has_last_frame_gap = false;
  last_frame_gap_ns = 0U;
  has_last_frame_before_restart = has_last_frame_before;
  last_frame_before_restart_rel_ns =
      has_last_frame_before ? rel_from_origin(last_frame_before_ns) : 0U;
  current_start_timings_recorded = false;
  current_start_first_encoded_early = false;
  current_start_first_encoded_rel_ns = 0U;
  awaiting_first_frame_after_start = true;
}

void CaptureLifecycleDiagnostics::record_start_finish(
    std::uint64_t now_ns, bool ok, CaptureRestartReason reason,
    std::uint64_t color_rev) noexcept {
  if (!has_origin) {
    has_origin = true;
    origin_ns = now_ns;
  }
  const std::uint64_t rel = rel_from_origin(now_ns);
  has_last_start_done = true;
  last_start_done_rel_ns = rel;
  last_start_duration_ns =
      (has_last_start_begin && rel >= last_start_begin_rel_ns)
          ? (rel - last_start_begin_rel_ns)
          : 0U;
  if (ok) {
    ++start_succeeded;
  } else {
    ++start_failed;
    awaiting_first_frame_after_start = false;
  }
  CaptureDiagEvent ev{};
  ev.rel_ns = rel;
  ev.decision = last_decision;
  ev.reason = reason;
  ev.color_rev = color_rev;
  ev.duration_ns = last_start_duration_ns;
  ev.ok = ok;
  ev.has_duration = true;
  push_event(ev);
}

void CaptureLifecycleDiagnostics::record_startup_timings(
    const CaptureStartupTimings& timings) noexcept {
  if (!timings.valid) {
    return;
  }
  CaptureStartupTimings merged = timings;
  if (current_start_first_encoded_early) {
    const std::uint64_t rel = current_start_first_encoded_rel_ns;
    const std::uint64_t from_start_ns =
        (has_last_start_done && rel >= last_start_done_rel_ns)
            ? (rel - last_start_done_rel_ns)
            : 0U;
    merged.has_first_encoded_frame = true;
    merged.first_encoded_frame_from_start_ns = from_start_ns;
    merged.first_encoded_frame_rel_ns = rel;
    current_start_first_encoded_early = false;
  }
  last_startup_timings = merged;
  has_last_startup_timings = true;
  current_start_timings_recorded = true;
  if (!has_first_startup_timings) {
    first_startup_timings = merged;
    has_first_startup_timings = true;
  }
}

void CaptureLifecycleDiagnostics::record_first_capture_frame_delay(
    std::uint64_t delay_ns) noexcept {
  if (!current_start_timings_recorded) {
    return;
  }
  if (has_last_startup_timings &&
      !last_startup_timings.has_first_capture_frame) {
    last_startup_timings.has_first_capture_frame = true;
    last_startup_timings.first_capture_frame_ns = delay_ns;
  }
  if (has_first_startup_timings &&
      !first_startup_timings.has_first_capture_frame && initial_starts == 1U &&
      restart_count == 0U) {
    first_startup_timings.has_first_capture_frame = true;
    first_startup_timings.first_capture_frame_ns = delay_ns;
  }
}

void CaptureLifecycleDiagnostics::record_first_frame_after_start(
    std::uint64_t frame_ns) noexcept {
  if (!has_origin || !awaiting_first_frame_after_start) {
    return;
  }
  awaiting_first_frame_after_start = false;
  const std::uint64_t rel = rel_from_origin(frame_ns);
  has_last_first_frame_after_start = true;
  last_first_frame_after_start_rel_ns = rel;
  if (current_start_timings_recorded) {
    const std::uint64_t from_start_ns =
        (has_last_start_done && rel >= last_start_done_rel_ns)
            ? (rel - last_start_done_rel_ns)
            : 0U;
    if (has_last_startup_timings) {
      last_startup_timings.has_first_encoded_frame = true;
      last_startup_timings.first_encoded_frame_from_start_ns = from_start_ns;
      last_startup_timings.first_encoded_frame_rel_ns = rel;
    }
    if (has_first_startup_timings &&
        !first_startup_timings.has_first_encoded_frame &&
        initial_starts == 1U && restart_count == 0U) {
      first_startup_timings.has_first_encoded_frame = true;
      first_startup_timings.first_encoded_frame_from_start_ns = from_start_ns;
      first_startup_timings.first_encoded_frame_rel_ns = rel;
    }
  } else {
    current_start_first_encoded_early = true;
    current_start_first_encoded_rel_ns = rel;
  }
  if (has_last_frame_before_restart &&
      rel >= last_frame_before_restart_rel_ns) {
    const std::uint64_t gap = rel - last_frame_before_restart_rel_ns;
    has_last_frame_gap = true;
    last_frame_gap_ns = gap;
    has_max_frame_gap = true;
    max_frame_gap_ns = std::max(max_frame_gap_ns, gap);
  }
}

namespace {

std::string fmt_rel_ms(bool valid, std::uint64_t rel_ns) {
  if (!valid) {
    return "none";
  }
  char buf[32]{};
  std::snprintf(buf, sizeof(buf), "%.1f",
                static_cast<double>(rel_ns) / 1'000'000.0);
  return std::string(buf);
}

}  // namespace

std::string format_capture_startup_timings(
    const CaptureStartupTimings& timings) {
  if (!timings.valid) {
    return "none";
  }
  std::ostringstream ss;
  ss << "stopPrevMs=" << fmt_rel_ms(true, timings.stop_prev_ns)
     << " vddTopoMs=" << fmt_rel_ms(true, timings.vdd_topology_ns)
     << " vddCreateMs=" << fmt_rel_ms(true, timings.vdd_create_ns)
     << " monSetupMs=" << fmt_rel_ms(true, timings.monitor_setup_ns)
     << " mfStartMs=" << fmt_rel_ms(true, timings.mf_startup_ns)
     << " d3dDuplMs=" << fmt_rel_ms(true, timings.d3d_duplication_ns)
     << " p010ProbeMs=" << fmt_rel_ms(true, timings.p010_probe_ns)
     << " encCreateMs=" << fmt_rel_ms(true, timings.encoder_create_ns)
     << " mftEnumMs=" << fmt_rel_ms(true, timings.mft_enum_ns)
     << " mftActMs=" << fmt_rel_ms(true, timings.mft_activate_ns)
     << " mftTypeMs=" << fmt_rel_ms(true, timings.mft_type_config_ns)
     << " capStartMs=" << fmt_rel_ms(true, timings.capture_start_total_ns)
     << " firstCapMs="
     << fmt_rel_ms(timings.has_first_capture_frame,
                   timings.first_capture_frame_ns)
     << " firstEncMs="
     << fmt_rel_ms(timings.has_first_encoded_frame,
                   timings.first_encoded_frame_from_start_ns)
     << " firstEncRelMs="
     << fmt_rel_ms(timings.has_first_encoded_frame,
                   timings.first_encoded_frame_rel_ns);
  return ss.str();
}

std::string format_capture_lifecycle_diagnostic(
    const CaptureLifecycleDiagnostics& diag, bool has_live_last_frame,
    std::uint64_t live_last_frame_ns) {
  std::ostringstream ss;
  const std::uint64_t live_rel =
      (has_live_last_frame && diag.has_origin &&
       live_last_frame_ns >= diag.origin_ns)
          ? (live_last_frame_ns - diag.origin_ns)
          : 0U;
  ss << "captureDiag[starts=" << diag.initial_starts
     << " ok=" << diag.start_succeeded
     << " fail=" << diag.start_failed
     << " reuseSame=" << diag.reuse_same_config_count
     << " reuseEquiv=" << diag.reuse_equiv_color_count
     << " restarts=" << diag.restart_count
     << " retry=" << diag.wait_retry_count
     << " hotOk=" << diag.quality_hot_update_ok_count
     << " hotFail=" << diag.quality_hot_update_fail_count
     << " lastDec="
     << (diag.has_last_decision
             ? capture_restart_decision_name(diag.last_decision)
             : "none")
     << " lastReason="
     << (diag.has_last_decision
             ? capture_restart_reason_name(diag.last_reason)
             : "none")
     << " lastColorRev=" << diag.last_color_rev
     << " lastQualRev=" << diag.last_quality_rev
     << " lastDecMs="
     << fmt_rel_ms(diag.has_last_decision, diag.last_decision_rel_ns)
     << " startBeginMs="
     << fmt_rel_ms(diag.has_last_start_begin, diag.last_start_begin_rel_ns)
     << " startDoneMs="
     << fmt_rel_ms(diag.has_last_start_done, diag.last_start_done_rel_ns)
     << " startDurMs="
     << fmt_rel_ms(diag.has_last_start_done, diag.last_start_duration_ns)
     << " lastFrameBeforeMs="
     << fmt_rel_ms(diag.has_last_frame_before_restart,
                   diag.last_frame_before_restart_rel_ns)
     << " firstFrameAfterMs="
     << fmt_rel_ms(diag.has_last_first_frame_after_start,
                   diag.last_first_frame_after_start_rel_ns)
     << " frameGapMs="
     << fmt_rel_ms(diag.has_last_frame_gap, diag.last_frame_gap_ns)
     << " maxFrameGapMs="
     << fmt_rel_ms(diag.has_max_frame_gap, diag.max_frame_gap_ns)
     << " lastFrameMs=" << fmt_rel_ms(has_live_last_frame && diag.has_origin,
                                      live_rel);
  if (diag.has_first_startup_timings) {
    ss << " firstStartup={"
       << format_capture_startup_timings(diag.first_startup_timings) << "}";
  }
  if (diag.has_last_startup_timings) {
    ss << " lastStartup={"
       << format_capture_startup_timings(diag.last_startup_timings) << "}";
  }
  if (diag.event_count > 0U) {
    ss << " events=[";
    const std::size_t start_idx =
        (diag.event_head + kMaxCaptureDiagEvents - diag.event_count) %
        kMaxCaptureDiagEvents;
    for (std::size_t i = 0; i < diag.event_count; ++i) {
      if (i > 0U) {
        ss << ",";
      }
      const auto& ev = diag.events[(start_idx + i) % kMaxCaptureDiagEvents];
      ss << fmt_rel_ms(true, ev.rel_ns) << "ms:"
         << capture_restart_decision_name(ev.decision) << "/"
         << capture_restart_reason_name(ev.reason) << "(cr=" << ev.color_rev
         << ",ok=" << (ev.ok ? "1" : "0");
      if (ev.has_duration) {
        ss << ",dur=" << fmt_rel_ms(true, ev.duration_ns) << "ms";
      }
      ss << ")";
    }
    ss << "]";
  }
  ss << "]";
  return ss.str();
}

float sdr_white_level_nits_from_raw(std::uint32_t raw_sdr_white_level) noexcept {
  if (raw_sdr_white_level == 0U) {
    return 80.0F;
  }
  const double nits = static_cast<double>(raw_sdr_white_level) * 80.0 / 1000.0;
  return static_cast<float>(std::clamp(nits, 80.0, 1000.0));
}

CaptureTransferMode classify_capture_transfer_mode(
    std::uint32_t dxgi_format, std::uint32_t dxgi_color_space) noexcept {
  if (dxgi_format == kDxgiFormatR16G16B16A16Float) {
    return CaptureTransferMode::ScRgbLinear;
  }
  if (dxgi_color_space == kDxgiColorSpaceRgbFullG2084NoneP2020) {
    return CaptureTransferMode::Pq2020;
  }
  if (dxgi_color_space == kDxgiColorSpaceRgbFullG22NoneP2020) {
    return CaptureTransferMode::Sdr2020;
  }
  if (dxgi_color_space == kDxgiColorSpaceRgbFullG10NoneP709) {
    return CaptureTransferMode::ScRgbLinear;
  }
  (void)kDxgiFormatR10G10B10A2Unorm;
  return CaptureTransferMode::SdrSrgb;
}

bool should_apply_hdr_tonemap(CaptureTransferMode mode,
                              std::uint32_t dxgi_color_space,
                              bool advanced_color_enabled,
                              float sdr_white_nits) noexcept {
  if (mode == CaptureTransferMode::Pq2020) {
    return true;
  }
  if (mode == CaptureTransferMode::ScRgbLinear) {
    if (dxgi_color_space == kDxgiColorSpaceRgbFullG2084NoneP2020 ||
        sdr_white_nits > 85.0F) {
      return true;
    }
    (void)advanced_color_enabled;
  }
  return false;
}

float srgb_to_linear_channel(float srgb) noexcept {
  const float c = std::clamp(srgb, 0.0F, 1.0F);
  if (c <= 0.04045F) {
    return c / 12.92F;
  }
  return std::pow((c + 0.055F) / 1.055F, 2.4F);
}

float linear_to_srgb_channel(float linear) noexcept {
  const float c = std::clamp(linear, 0.0F, 1.0F);
  if (c <= 0.0031308F) {
    return 12.92F * c;
  }
  return 1.055F * std::pow(c, 1.0F / 2.4F) - 0.055F;
}

float pq_to_linear_nits(float pq) noexcept {
  constexpr float kM1 = 2610.0F / 16384.0F;
  constexpr float kM2 = (2523.0F / 4096.0F) * 128.0F;
  constexpr float kC1 = 3424.0F / 4096.0F;
  constexpr float kC2 = (2413.0F / 4096.0F) * 32.0F;
  constexpr float kC3 = (2392.0F / 4096.0F) * 32.0F;
  const float v = std::clamp(pq, 0.0F, 1.0F);
  if (v <= 0.0F) {
    return 0.0F;
  }
  const float p = std::pow(v, 1.0F / kM2);
  const float num = std::max(p - kC1, 0.0F);
  if (num <= 0.0F) {
    return 0.0F;
  }
  const float den = std::max(kC2 - kC3 * p, 1e-6F);
  return std::pow(num / den, 1.0F / kM1) * 10000.0F;
}

float linear_nits_to_pq(float nits) noexcept {
  if (!std::isfinite(nits) || nits <= 0.0F) {
    return 0.0F;
  }
  constexpr double kM1 = 2610.0 / 16384.0;
  constexpr double kM2 = (2523.0 / 4096.0) * 128.0;
  constexpr double kC1 = 3424.0 / 4096.0;
  constexpr double kC2 = (2413.0 / 4096.0) * 32.0;
  constexpr double kC3 = (2392.0 / 4096.0) * 32.0;
  const double y = std::clamp(static_cast<double>(nits) / 10000.0, 0.0, 1.0);
  if (y <= 0.0) {
    return 0.0F;
  }
  const double ym1 = std::pow(y, kM1);
  const double num = kC1 + kC2 * ym1;
  const double den = 1.0 + kC3 * ym1;
  return static_cast<float>(std::clamp(std::pow(num / den, kM2), 0.0, 1.0));
}

std::array<float, 3> bt2020_to_bt709_linear(float r, float g,
                                            float b) noexcept {
  return {
      1.6604910F * r - 0.5876411F * g - 0.0728499F * b,
      -0.1245505F * r + 1.1328999F * g - 0.0083494F * b,
      -0.0181508F * r - 0.1005789F * g + 1.1187297F * b,
  };
}

std::array<float, 3> bt709_to_bt2020_linear(float r, float g,
                                            float b) noexcept {
  return {
      0.6274039F * r + 0.3292830F * g + 0.0433131F * b,
      0.0690973F * r + 0.9195404F * g + 0.0113623F * b,
      0.0163914F * r + 0.0880133F * g + 0.8955953F * b,
  };
}

std::array<float, 3> bt2020_to_display_p3_linear(float r, float g,
                                                 float b) noexcept {
  return {
      1.34357825F * r - 0.28217967F * g - 0.06139858F * b,
      -0.06529745F * r + 1.07578792F * g - 0.01049046F * b,
      0.00282179F * r - 0.01959849F * g + 1.01677671F * b,
  };
}

std::array<float, 3> bt709_to_display_p3_linear(float r, float g,
                                                float b) noexcept {
  return {
      0.82246197F * r + 0.17753803F * g,
      0.03319420F * r + 0.96680580F * g,
      0.01708263F * r + 0.07239744F * g + 0.91051993F * b,
  };
}

std::array<float, 3> tonemap_hdr_linear_rgb(float r, float g, float b,
                                            bool apply_tonemap) noexcept {
  const float cr = std::isfinite(r) ? std::max(r, 0.0F) : 0.0F;
  const float cg = std::isfinite(g) ? std::max(g, 0.0F) : 0.0F;
  const float cb = std::isfinite(b) ? std::max(b, 0.0F) : 0.0F;
  if (!apply_tonemap) {
    return {
        std::min(cr, 1.0F),
        std::min(cg, 1.0F),
        std::min(cb, 1.0F),
    };
  }
  const float peak = std::max({cr, cg, cb});
  if (peak <= 1e-6F) {
    return {0.0F, 0.0F, 0.0F};
  }
  constexpr float kKnee = 0.85F;
  constexpr float kHeadroom = 1.0F - kKnee;
  if (peak <= kKnee) {
    return {cr, cg, cb};
  }
  const float t = peak - kKnee;
  const float mapped_peak = kKnee + kHeadroom * (t / (t + kHeadroom));
  const float scale = mapped_peak / peak;
  return {
      std::clamp(cr * scale, 0.0F, 1.0F),
      std::clamp(cg * scale, 0.0F, 1.0F),
      std::clamp(cb * scale, 0.0F, 1.0F),
  };
}

float fp16_to_float(std::uint16_t half_bits) noexcept {
  const std::uint32_t sign = static_cast<std::uint32_t>(half_bits & 0x8000U)
                             << 16U;
  const std::uint32_t exp = (half_bits >> 10U) & 0x1FU;
  const std::uint32_t mant = half_bits & 0x03FFU;
  std::uint32_t bits = 0U;
  if (exp == 0U) {
    if (mant == 0U) {
      bits = sign;
    } else {
      std::uint32_t m = mant;
      int shift = -1;
      while ((m & 0x0400U) == 0U) {
        m <<= 1U;
        --shift;
      }
      m &= 0x03FFU;
      const std::uint32_t f_exp = static_cast<std::uint32_t>(127 - 14 + shift);
      bits = sign | (f_exp << 23U) | (m << 13U);
    }
  } else if (exp == 31U) {
    return 0.0F;
  } else {
    const std::uint32_t f_exp = exp + (127U - 15U);
    bits = sign | (f_exp << 23U) | (mant << 13U);
  }
  float out = 0.0F;
  std::memcpy(&out, &bits, sizeof(out));
  return out;
}

void convert_bgra_to_nv12_bt709_limited(const std::uint8_t* src, int src_pitch,
                                        int src_w, int src_h, int dst_w,
                                        int dst_h,
                                        std::vector<std::uint8_t>& dst) {
  if (src == nullptr || src_pitch < src_w * 4 || src_w <= 0 || src_h <= 0 ||
      dst_w <= 0 || dst_h <= 0 || (dst_w % 2) != 0 || (dst_h % 2) != 0) {
    dst.clear();
    return;
  }
  dst.assign(static_cast<std::size_t>(dst_w) * static_cast<std::size_t>(dst_h) *
                 3U / 2U,
             0U);
  std::uint8_t* y_plane = dst.data();
  std::uint8_t* uv_plane = dst.data() + static_cast<std::size_t>(dst_w) * dst_h;

  for (int y = 0; y < dst_h; ++y) {
    std::uint8_t* y_row = y_plane + static_cast<std::size_t>(y) * dst_w;
    for (int x = 0; x < dst_w; ++x) {
      int b = 0;
      int g = 0;
      int r = 0;
      sample_bgra_bilinear(src, src_pitch, src_w, src_h, x, y, dst_w, dst_h, b,
                           g, r);
      const int luma =
          ((kLumaR * r + kLumaG * g + kLumaB * b + 128) >> 8) + 16;
      y_row[x] = static_cast<std::uint8_t>(clamp_limited_luma(luma));
    }
  }

  for (int y = 0; y < dst_h; y += 2) {
    std::uint8_t* uv_row = uv_plane + static_cast<std::size_t>(y / 2) * dst_w;
    for (int x = 0; x < dst_w; x += 2) {
      int b = 0;
      int g = 0;
      int r = 0;
      sample_bgra_bilinear(src, src_pitch, src_w, src_h, x, y, dst_w, dst_h, b,
                           g, r);
      const int u =
          ((kChromaUR * r + kChromaUG * g + kChromaUB * b + 128) >> 8) + 128;
      const int v =
          ((kChromaVR * r + kChromaVG * g + kChromaVB * b + 128) >> 8) + 128;
      uv_row[x] = static_cast<std::uint8_t>(clamp_limited_chroma(u));
      uv_row[x + 1] = static_cast<std::uint8_t>(clamp_limited_chroma(v));
    }
  }
}

void convert_scrgb_fp16_to_nv12_bt709_limited(
    const std::uint8_t* src, int src_pitch, int src_w, int src_h, int dst_w,
    int dst_h, float sdr_white_nits, bool apply_tonemap,
    std::vector<std::uint8_t>& dst, bool target_display_p3) {
  if (src == nullptr || src_pitch < src_w * 8 || src_w <= 0 || src_h <= 0 ||
      dst_w <= 0 || dst_h <= 0) {
    dst.clear();
    return;
  }
  const float safe_nits = std::clamp(sdr_white_nits, 80.0F, 1000.0F);
  const float sdr_scale = 80.0F / safe_nits;
  convert_hdr_surface_via_bgra(
      src_w, src_h, dst_w, dst_h,
      [&](int x, int y) -> std::array<std::uint8_t, 4> {
        const std::uint8_t* px = src + static_cast<std::size_t>(y) * src_pitch +
                                 static_cast<std::size_t>(x) * 8U;
        std::uint16_t rgba[4]{};
        std::memcpy(rgba, px, sizeof(rgba));
        float r = fp16_to_float(rgba[0]) * sdr_scale;
        float g = fp16_to_float(rgba[1]) * sdr_scale;
        float b = fp16_to_float(rgba[2]) * sdr_scale;
        if (target_display_p3) {
          const auto p3 = bt709_to_display_p3_linear(r, g, b);
          r = p3[0];
          g = p3[1];
          b = p3[2];
        }
        const auto mapped = tonemap_hdr_linear_rgb(r, g, b, apply_tonemap);
        return {linear_to_srgb_u8(mapped[2]), linear_to_srgb_u8(mapped[1]),
                linear_to_srgb_u8(mapped[0]), 255U};
      },
      dst);
}

void convert_r10g10b10a2_to_nv12_bt709_limited(
    const std::uint8_t* src, int src_pitch, int src_w, int src_h, int dst_w,
    int dst_h, CaptureTransferMode mode, float sdr_white_nits,
    bool apply_tonemap, std::vector<std::uint8_t>& dst,
    bool target_display_p3) {
  if (src == nullptr || src_pitch < src_w * 4 || src_w <= 0 || src_h <= 0 ||
      dst_w <= 0 || dst_h <= 0) {
    dst.clear();
    return;
  }
  const float safe_nits = std::clamp(sdr_white_nits, 80.0F, 1000.0F);
  const float inv_sdr_nits = 1.0F / safe_nits;
  convert_hdr_surface_via_bgra(
      src_w, src_h, dst_w, dst_h,
      [&](int x, int y) -> std::array<std::uint8_t, 4> {
        const std::uint8_t* px = src + static_cast<std::size_t>(y) * src_pitch +
                                 static_cast<std::size_t>(x) * 4U;
        std::uint32_t packed = 0U;
        std::memcpy(&packed, px, sizeof(packed));
        const float r_raw = static_cast<float>(packed & 0x3FFU) / 1023.0F;
        const float g_raw =
            static_cast<float>((packed >> 10U) & 0x3FFU) / 1023.0F;
        const float b_raw =
            static_cast<float>((packed >> 20U) & 0x3FFU) / 1023.0F;

        if (mode == CaptureTransferMode::Pq2020) {
          const float r_nits = pq_to_linear_nits(r_raw) * inv_sdr_nits;
          const float g_nits = pq_to_linear_nits(g_raw) * inv_sdr_nits;
          const float b_nits = pq_to_linear_nits(b_raw) * inv_sdr_nits;
          const auto gamut = target_display_p3
                                 ? bt2020_to_display_p3_linear(r_nits, g_nits, b_nits)
                                 : bt2020_to_bt709_linear(r_nits, g_nits, b_nits);
          const auto mapped = tonemap_hdr_linear_rgb(
              gamut[0], gamut[1], gamut[2], apply_tonemap);
          return {linear_to_srgb_u8(mapped[2]), linear_to_srgb_u8(mapped[1]),
                  linear_to_srgb_u8(mapped[0]), 255U};
        }
        if (mode == CaptureTransferMode::Sdr2020) {
          const float r_lin = std::pow(r_raw, 2.2F);
          const float g_lin = std::pow(g_raw, 2.2F);
          const float b_lin = std::pow(b_raw, 2.2F);
          const auto gamut = target_display_p3
                                 ? bt2020_to_display_p3_linear(r_lin, g_lin, b_lin)
                                 : bt2020_to_bt709_linear(r_lin, g_lin, b_lin);
          const auto mapped = tonemap_hdr_linear_rgb(gamut[0], gamut[1],
                                                     gamut[2], false);
          return {linear_to_srgb_u8(mapped[2]), linear_to_srgb_u8(mapped[1]),
                  linear_to_srgb_u8(mapped[0]), 255U};
        }
        if (mode == CaptureTransferMode::ScRgbLinear) {
          const float sdr_scale = 80.0F * inv_sdr_nits;
          float r = r_raw * sdr_scale;
          float g = g_raw * sdr_scale;
          float b = b_raw * sdr_scale;
          if (target_display_p3) {
            const auto p3 = bt709_to_display_p3_linear(r, g, b);
            r = p3[0];
            g = p3[1];
            b = p3[2];
          }
          const auto mapped = tonemap_hdr_linear_rgb(r, g, b, apply_tonemap);
          return {linear_to_srgb_u8(mapped[2]), linear_to_srgb_u8(mapped[1]),
                  linear_to_srgb_u8(mapped[0]), 255U};
        }
        if (target_display_p3) {
          const auto p3 = bt709_to_display_p3_linear(
              srgb_to_linear_channel(r_raw), srgb_to_linear_channel(g_raw),
              srgb_to_linear_channel(b_raw));
          return {linear_to_srgb_u8(p3[2]), linear_to_srgb_u8(p3[1]),
                  linear_to_srgb_u8(p3[0]), 255U};
        }
        return {
            static_cast<std::uint8_t>(std::clamp(
                static_cast<int>(std::lround(b_raw * 255.0F)), 0, 255)),
            static_cast<std::uint8_t>(std::clamp(
                static_cast<int>(std::lround(g_raw * 255.0F)), 0, 255)),
            static_cast<std::uint8_t>(std::clamp(
                static_cast<int>(std::lround(r_raw * 255.0F)), 0, 255)),
            255U};
      },
      dst);
}

void convert_scrgb_fp16_to_p010_bt2020_pq(const std::uint8_t* src,
                                          int src_pitch, int src_w, int src_h,
                                          int dst_w, int dst_h,
                                          std::vector<std::uint8_t>& dst) {
  if (src == nullptr || src_pitch < src_w * 8 || src_w <= 0 || src_h <= 0 ||
      dst_w <= 0 || dst_h <= 0) {
    dst.clear();
    return;
  }
  convert_rgb_surface_to_p010(
      src_w, src_h, dst_w, dst_h, true,
      [&](int x, int y) -> std::array<float, 3> {
        const std::uint8_t* px = src + static_cast<std::size_t>(y) * src_pitch +
                                 static_cast<std::size_t>(x) * 8U;
        std::uint16_t rgba[4]{};
        std::memcpy(rgba, px, sizeof(rgba));
        // scRGB: 1.0 == 80 nits, BT.709 primaries. Convert directly to BT.2020
        // absolute nits and ST.2084 PQ without SDR darkening tone-mapping.
        const float r_nits = std::max(fp16_to_float(rgba[0]) * 80.0F, 0.0F);
        const float g_nits = std::max(fp16_to_float(rgba[1]) * 80.0F, 0.0F);
        const float b_nits = std::max(fp16_to_float(rgba[2]) * 80.0F, 0.0F);
        const auto bt2020_nits = bt709_to_bt2020_linear(r_nits, g_nits, b_nits);
        return {
            linear_nits_to_pq(std::max(bt2020_nits[0], 0.0F)),
            linear_nits_to_pq(std::max(bt2020_nits[1], 0.0F)),
            linear_nits_to_pq(std::max(bt2020_nits[2], 0.0F)),
        };
      },
      dst);
}

void convert_r10g10b10a2_pq_to_p010_bt2020_pq(const std::uint8_t* src,
                                              int src_pitch, int src_w,
                                              int src_h, int dst_w, int dst_h,
                                              std::vector<std::uint8_t>& dst) {
  if (src == nullptr || src_pitch < src_w * 4 || src_w <= 0 || src_h <= 0 ||
      dst_w <= 0 || dst_h <= 0) {
    dst.clear();
    return;
  }
  convert_rgb_surface_to_p010(
      src_w, src_h, dst_w, dst_h, true,
      [&](int x, int y) -> std::array<float, 3> {
        const std::uint8_t* px = src + static_cast<std::size_t>(y) * src_pitch +
                                 static_cast<std::size_t>(x) * 4U;
        std::uint32_t packed = 0U;
        std::memcpy(&packed, px, sizeof(packed));
        return {
            static_cast<float>(packed & 0x3FFU) / 1023.0F,
            static_cast<float>((packed >> 10U) & 0x3FFU) / 1023.0F,
            static_cast<float>((packed >> 20U) & 0x3FFU) / 1023.0F,
        };
      },
      dst);
}

void convert_r10g10b10a2_to_p010_sdr10(const std::uint8_t* src, int src_pitch,
                                        int src_w, int src_h, int dst_w,
                                        int dst_h, CaptureTransferMode mode,
                                        float sdr_white_nits,
                                        bool apply_tonemap,
                                        bool target_display_p3,
                                        std::vector<std::uint8_t>& dst) {
  if (src == nullptr || src_pitch < src_w * 4 || src_w <= 0 || src_h <= 0 ||
      dst_w <= 0 || dst_h <= 0) {
    dst.clear();
    return;
  }
  const float safe_nits = std::clamp(sdr_white_nits, 80.0F, 1000.0F);
  const float inv_sdr_nits = 1.0F / safe_nits;
  convert_rgb_surface_to_p010(
      src_w, src_h, dst_w, dst_h, false,
      [&](int x, int y) -> std::array<float, 3> {
        const std::uint8_t* px = src + static_cast<std::size_t>(y) * src_pitch +
                                 static_cast<std::size_t>(x) * 4U;
        std::uint32_t packed = 0U;
        std::memcpy(&packed, px, sizeof(packed));
        const float r_raw = static_cast<float>(packed & 0x3FFU) / 1023.0F;
        const float g_raw =
            static_cast<float>((packed >> 10U) & 0x3FFU) / 1023.0F;
        const float b_raw =
            static_cast<float>((packed >> 20U) & 0x3FFU) / 1023.0F;

        if (mode == CaptureTransferMode::Pq2020) {
          const float r_nits = pq_to_linear_nits(r_raw) * inv_sdr_nits;
          const float g_nits = pq_to_linear_nits(g_raw) * inv_sdr_nits;
          const float b_nits = pq_to_linear_nits(b_raw) * inv_sdr_nits;
          const auto gamut = target_display_p3
                                 ? bt2020_to_display_p3_linear(r_nits, g_nits, b_nits)
                                 : bt2020_to_bt709_linear(r_nits, g_nits, b_nits);
          const auto mapped = tonemap_hdr_linear_rgb(
              gamut[0], gamut[1], gamut[2], apply_tonemap);
          return {
              linear_to_srgb_channel(mapped[0]),
              linear_to_srgb_channel(mapped[1]),
              linear_to_srgb_channel(mapped[2]),
          };
        }
        if (mode == CaptureTransferMode::Sdr2020) {
          const float r_lin = std::pow(r_raw, 2.2F);
          const float g_lin = std::pow(g_raw, 2.2F);
          const float b_lin = std::pow(b_raw, 2.2F);
          const auto gamut = target_display_p3
                                 ? bt2020_to_display_p3_linear(r_lin, g_lin, b_lin)
                                 : bt2020_to_bt709_linear(r_lin, g_lin, b_lin);
          const auto mapped = tonemap_hdr_linear_rgb(gamut[0], gamut[1],
                                                     gamut[2], false);
          return {
              linear_to_srgb_channel(mapped[0]),
              linear_to_srgb_channel(mapped[1]),
              linear_to_srgb_channel(mapped[2]),
          };
        }
        if (mode == CaptureTransferMode::ScRgbLinear) {
          const float sdr_scale = 80.0F * inv_sdr_nits;
          float r = r_raw * sdr_scale;
          float g = g_raw * sdr_scale;
          float b = b_raw * sdr_scale;
          if (target_display_p3) {
            const auto p3 = bt709_to_display_p3_linear(r, g, b);
            r = p3[0];
            g = p3[1];
            b = p3[2];
          }
          const auto mapped = tonemap_hdr_linear_rgb(r, g, b, apply_tonemap);
          return {
              linear_to_srgb_channel(mapped[0]),
              linear_to_srgb_channel(mapped[1]),
              linear_to_srgb_channel(mapped[2]),
          };
        }
        if (target_display_p3) {
          const auto p3 = bt709_to_display_p3_linear(
              srgb_to_linear_channel(r_raw), srgb_to_linear_channel(g_raw),
              srgb_to_linear_channel(b_raw));
          return {
              linear_to_srgb_channel(p3[0]),
              linear_to_srgb_channel(p3[1]),
              linear_to_srgb_channel(p3[2]),
          };
        }
        return {r_raw, g_raw, b_raw};
      },
      dst);
}

void convert_scrgb_fp16_to_p010_sdr10(const std::uint8_t* src, int src_pitch,
                                      int src_w, int src_h, int dst_w,
                                      int dst_h, float sdr_white_nits,
                                      bool apply_tonemap,
                                      bool target_display_p3,
                                      std::vector<std::uint8_t>& dst) {
  if (src == nullptr || src_pitch < src_w * 8 || src_w <= 0 || src_h <= 0 ||
      dst_w <= 0 || dst_h <= 0) {
    dst.clear();
    return;
  }
  const float safe_nits = std::clamp(sdr_white_nits, 80.0F, 1000.0F);
  const float sdr_scale = 80.0F / safe_nits;
  convert_rgb_surface_to_p010(
      src_w, src_h, dst_w, dst_h, false,
      [&](int x, int y) -> std::array<float, 3> {
        const std::uint8_t* px = src + static_cast<std::size_t>(y) * src_pitch +
                                 static_cast<std::size_t>(x) * 8U;
        std::uint16_t rgba[4]{};
        std::memcpy(rgba, px, sizeof(rgba));
        float r = fp16_to_float(rgba[0]) * sdr_scale;
        float g = fp16_to_float(rgba[1]) * sdr_scale;
        float b = fp16_to_float(rgba[2]) * sdr_scale;
        if (target_display_p3) {
          const auto p3 = bt709_to_display_p3_linear(r, g, b);
          r = p3[0];
          g = p3[1];
          b = p3[2];
        }
        const auto mapped = tonemap_hdr_linear_rgb(r, g, b, apply_tonemap);
        return {
            linear_to_srgb_channel(mapped[0]),
            linear_to_srgb_channel(mapped[1]),
            linear_to_srgb_channel(mapped[2]),
        };
      },
      dst);
}

void convert_bgra_to_p010_bt709_limited(const std::uint8_t* src, int src_pitch,
                                        int src_w, int src_h, int dst_w,
                                        int dst_h,
                                        std::vector<std::uint8_t>& dst) {
  if (src == nullptr || src_pitch < src_w * 4 || src_w <= 0 || src_h <= 0 ||
      dst_w <= 0 || dst_h <= 0) {
    dst.clear();
    return;
  }
  convert_rgb_surface_to_p010(
      src_w, src_h, dst_w, dst_h, false,
      [&](int x, int y) -> std::array<float, 3> {
        const std::uint8_t* px = src + static_cast<std::size_t>(y) * src_pitch +
                                 static_cast<std::size_t>(x) * 4U;
        return {
            static_cast<float>(px[2]) / 255.0F,
            static_cast<float>(px[1]) / 255.0F,
            static_cast<float>(px[0]) / 255.0F,
        };
      },
      dst);
}

}  // namespace deskmate::windows
