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
  const double safe_w = static_cast<double>(std::max(1, width));
  const double safe_h = static_cast<double>(std::max(1, height));
  const double clamped_fps = static_cast<double>(std::clamp(fps, 1, 144));
  // Match macOS VideoEncoder sublinear FPS scaling and USB 2.0 headroom so
  // periodic keyframes stay well under the 64 x 12 KiB = 768 KiB cap.
  const double effective_fps =
      clamped_fps <= 60.0 ? clamped_fps : (60.0 + (clamped_fps - 60.0) * 0.5);
  const double bpp = hevc ? 0.065 : 0.09;
  const double raw = safe_w * safe_h * effective_fps * bpp;
  // Clamp to [8M, 24M] so high-refresh streams stay well inside the USB 2.0
  // AOA budget without bursty oversized IDR/P-frames saturating the scheduler.
  return static_cast<std::uint32_t>(
      std::clamp<std::int64_t>(std::llround(raw), 8'000'000LL, 24'000'000LL));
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
