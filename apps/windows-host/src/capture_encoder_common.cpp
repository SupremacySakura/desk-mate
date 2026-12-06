#include "deskmate/windows/capture_encoder.hpp"
#include "deskmate/platform/annex_b.hpp"

#include <algorithm>
#include <cmath>

namespace deskmate::windows {

double resolve_effective_refresh_hz(double negotiated_hz,
                                    double fallback_hz) noexcept {
  if (negotiated_hz > 0.0) {
    return std::clamp(negotiated_hz, 1.0, 240.0);
  }
  return fallback_hz > 0.0 ? std::clamp(fallback_hz, 1.0, 240.0) : 60.0;
}

int resolve_advertised_refresh_hz(bool explicit_fallback,
                                  int fallback_hz) noexcept {
  if (explicit_fallback) {
    return fallback_hz > 0 ? fallback_hz : 60;
  }
  return 144;
}

double resolve_idle_keepalive_hz(double effective_hz) noexcept {
  return std::clamp(effective_hz, 1.0, 240.0);
}

std::uint32_t compute_idle_acquire_wait_ms(std::int64_t now_us,
                                           std::int64_t next_idle_deadline_us,
                                           bool urgent_retry) noexcept {
  if (urgent_retry) {
    return 4U;
  }
  if (next_idle_deadline_us <= 0) {
    return 8U;
  }
  const std::int64_t remaining_us = next_idle_deadline_us - now_us;
  // Once inside the final ~4.5 ms before the deadline, let capture_loop()
  // finish the sleep on CREATE_WAITABLE_TIMER_HIGH_RESOLUTION and call
  // AcquireNextFrame(0), avoiding Windows 11 15.6 ms background coalescing.
  constexpr std::int64_t kHighResTailUs = 4'500;
  if (remaining_us <= kHighResTailUs) {
    return 0U;
  }
  return static_cast<std::uint32_t>(
      std::clamp<std::int64_t>((remaining_us - 3'500) / 1000, 1, 8));
}

FramePacer::FramePacer(double fps)
    : period_us_(std::llround(1'000'000.0 / std::clamp(fps, 1.0, 240.0))) {}

std::int64_t FramePacer::next_deadline_us(
    std::int64_t submitted_at_us) noexcept {
  if (next_deadline_us_ < 0 ||
      submitted_at_us - next_deadline_us_ >= period_us_) {
    next_deadline_us_ = submitted_at_us;
  }
  next_deadline_us_ += period_us_;
  return next_deadline_us_;
}

std::uint32_t compute_target_bitrate_bps(int width, int height, int fps,
                                         bool hevc) noexcept {
  return compute_target_bitrate_bps(
      width, height, fps, hevc,
      deskmate::protocol::StreamQualityPreset::Standard, 0);
}

std::uint32_t compute_target_bitrate_bps(
    int width, int height, int fps, bool hevc,
    deskmate::protocol::StreamQualityPreset preset,
    std::uint16_t max_bitrate_mbps) noexcept {
  if (max_bitrate_mbps > 0) {
    const std::int64_t manual_bps =
        static_cast<std::int64_t>(std::clamp<int>(max_bitrate_mbps, 5, 120)) *
        1'000'000LL;
    return static_cast<std::uint32_t>(manual_bps);
  }
  const double safe_w = static_cast<double>(std::max(1, width));
  const double safe_h = static_cast<double>(std::max(1, height));
  const double clamped_fps = static_cast<double>(std::clamp(fps, 1, 144));
  const double effective_fps =
      clamped_fps <= 60.0 ? clamped_fps : (60.0 + (clamped_fps - 60.0) * 0.5);
  const bool text_sharp =
      preset == deskmate::protocol::StreamQualityPreset::TextSharp;
  const double bpp =
      text_sharp ? (hevc ? 0.125 : 0.165) : (hevc ? 0.065 : 0.09);
  const double raw = safe_w * safe_h * effective_fps * bpp;
  const std::int64_t ceiling_bps = text_sharp ? 60'000'000LL : 24'000'000LL;
  const std::int64_t floor_bps = std::min<std::int64_t>(8'000'000LL, ceiling_bps);
  return static_cast<std::uint32_t>(
      std::clamp<std::int64_t>(std::llround(raw), floor_bps, ceiling_bps));
}

std::uint32_t compute_vbv_buffer_bytes(
    std::uint32_t target_bitrate_bps) noexcept {
  // Keep single-frame burst safely below 64 * 12 KiB = 768 KiB (~600 KiB cap).
  constexpr std::uint32_t kMaxFrameBurstBytes = 600'000U;
  const std::uint32_t proportional =
      static_cast<std::uint32_t>(static_cast<std::uint64_t>(target_bitrate_bps) /
                                 32ULL);
  return std::clamp(proportional, 128'000U, kMaxFrameBurstBytes);
}

std::pair<std::uint16_t, std::uint16_t> compute_mirror_output_size(
    int source_w, int source_h, int max_w, int max_h) noexcept {
  if (source_w < 2 || source_h < 2) {
    return {1920, 1080};
  }
  const int box_w = max_w >= 2 ? max_w : source_w;
  const int box_h = max_h >= 2 ? max_h : source_h;
  const double scale =
      std::min({1.0, static_cast<double>(box_w) / static_cast<double>(source_w),
                static_cast<double>(box_h) / static_cast<double>(source_h)});
  int out_w = std::max(2, static_cast<int>(std::floor(source_w * scale)) & ~1);
  int out_h = std::max(2, static_cast<int>(std::floor(source_h * scale)) & ~1);
  if (out_w > box_w) out_w = std::max(2, box_w & ~1);
  if (out_h > box_h) out_h = std::max(2, box_h & ~1);
  return {static_cast<std::uint16_t>(out_w),
          static_cast<std::uint16_t>(out_h)};
}

bool annex_b_has_vcl_nal(std::span<const std::uint8_t> annex_b,
                         bool hevc) noexcept {
  for (const auto& unit : deskmate::platform::split_annex_b(annex_b)) {
    if (unit.size == 0) {
      continue;
    }
    const std::uint8_t header = annex_b[unit.offset];
    if (hevc) {
      const std::uint8_t type =
          static_cast<std::uint8_t>((header >> 1U) & 0x3FU);
      if (type <= 31U) {
        return true;
      }
    } else {
      const std::uint8_t type = static_cast<std::uint8_t>(header & 0x1FU);
      if (type >= 1U && type <= 5U) {
        return true;
      }
    }
  }
  return false;
}

}  // namespace deskmate::windows
