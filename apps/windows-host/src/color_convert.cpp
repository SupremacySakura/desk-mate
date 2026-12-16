#include "deskmate/windows/color_convert.hpp"
#include "deskmate/windows/virtual_display.hpp"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstring>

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
      dst_w <= 0 || dst_h <= 0) {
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
