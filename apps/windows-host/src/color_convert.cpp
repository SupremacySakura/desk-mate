#include "deskmate/windows/color_convert.hpp"

#include <algorithm>
#include <cstddef>

namespace deskmate::windows {
namespace {

// BT.709 limited-range integer matrix (scaled by 256):
//   Y = ( 47R + 157G +  16B) >> 8 +  16
//   U = (-26R -  86G + 112B) >> 8 + 128
//   V = (112R - 102G -  10B) >> 8 + 128
// The coefficients sum to 219 for Y and 0 for U/V, matching the 16-235 /
// 16-240 ranges that the encoder media types declare.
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

}  // namespace

void convert_bgra_to_nv12_bt709_limited(const std::uint8_t* src, int src_pitch,
                                        int src_w, int src_h, int dst_w,
                                        int dst_h,
                                        std::vector<std::uint8_t>& dst) {
  if (src == nullptr || src_w <= 0 || src_h <= 0 || dst_w <= 0 || dst_h <= 0) {
    dst.clear();
    return;
  }
  dst.assign(static_cast<std::size_t>(dst_w) * static_cast<std::size_t>(dst_h) *
                 3U / 2U,
             0U);
  std::uint8_t* y_plane = dst.data();
  std::uint8_t* uv_plane = dst.data() + static_cast<std::size_t>(dst_w) * dst_h;

  for (int y = 0; y < dst_h; ++y) {
    const int sy = (y * src_h) / dst_h;
    const std::uint8_t* row = src + static_cast<std::size_t>(sy) * src_pitch;
    std::uint8_t* y_row = y_plane + static_cast<std::size_t>(y) * dst_w;
    for (int x = 0; x < dst_w; ++x) {
      const int sx = (x * src_w) / dst_w;
      const std::uint8_t* px = row + static_cast<std::size_t>(sx) * 4U;
      const int b = px[0];
      const int g = px[1];
      const int r = px[2];
      const int luma =
          ((kLumaR * r + kLumaG * g + kLumaB * b + 128) >> 8) + 16;
      y_row[x] = static_cast<std::uint8_t>(clamp_limited_luma(luma));
    }
  }

  for (int y = 0; y < dst_h; y += 2) {
    const int sy = (y * src_h) / dst_h;
    const std::uint8_t* row = src + static_cast<std::size_t>(sy) * src_pitch;
    std::uint8_t* uv_row = uv_plane + static_cast<std::size_t>(y / 2) * dst_w;
    for (int x = 0; x < dst_w; x += 2) {
      const int sx = (x * src_w) / dst_w;
      const std::uint8_t* px = row + static_cast<std::size_t>(sx) * 4U;
      const int b = px[0];
      const int g = px[1];
      const int r = px[2];
      const int u =
          ((kChromaUR * r + kChromaUG * g + kChromaUB * b + 128) >> 8) + 128;
      const int v =
          ((kChromaVR * r + kChromaVG * g + kChromaVB * b + 128) >> 8) + 128;
      uv_row[x] = static_cast<std::uint8_t>(clamp_limited_chroma(u));
      uv_row[x + 1] = static_cast<std::uint8_t>(clamp_limited_chroma(v));
    }
  }
}

}  // namespace deskmate::windows
