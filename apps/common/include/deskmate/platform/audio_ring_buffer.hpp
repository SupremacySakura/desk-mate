#pragma once

#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <vector>

namespace deskmate::platform {

struct AudioRingDiagnostics {
  double fill_ms{0.0};
  double target_ms{0.0};
  double rate_ppm{0.0};
  std::uint64_t underrun_count{0};
  std::uint64_t trim_count{0};
  // Total bytes dropped by push() when incoming audio exceeded free capacity.
  std::uint64_t overflow_drop_count{0};
  bool is_lan{false};
};

// Lock-free single-producer single-consumer (SPSC) adaptive low-latency PCM
// ring buffer for native audio callbacks (OHAudio on HarmonyOS, AAudio on
// Android).
//
// Features:
// - Transport-aware baseline target fill: 12 ms USB / 18 ms LAN.
// - Adaptive target recovery: bumps +4 ms per underrun (capped at 40 ms), then
//   smoothly decays -2 ms every 2 s after 6 s of continuous underrun-free audio.
// - PI micro-resampling (±1.0% max, ±2 ms deadband) with linear interpolation
//   to absorb host/device clock drift imperceptibly.
// - Hard high-water backlog trim (target + 22 ms) with a 2.5 ms linear
//   crossfade to eliminate stale bursts without clicks.
// - Click-free underrun fade-out (~1.3-1.5 ms, up to 64 frames) and fast
//   resume prefill.
//
// Producer: DeviceEngine / ClientEngine worker thread pushing S16LE PCM.
// Consumer: Real-time audio render callback pulling PCM bytes (strictly
//           lock-free and allocation-free).
class AudioPcmRingBuffer {
 public:
  static constexpr std::uint32_t kDefaultSampleRateHz = 48000;
  static constexpr std::uint8_t kDefaultChannels = 2;
  static constexpr std::size_t kMaxChannels = 8;

  static constexpr double kUsbBaseTargetMs = 12.0;
  static constexpr double kUsbInitialPrefillMs = 8.0;
  static constexpr double kUsbResumePrefillMs = 6.0;

  static constexpr double kLanBaseTargetMs = 18.0;
  static constexpr double kLanInitialPrefillMs = 12.0;
  static constexpr double kLanResumePrefillMs = 8.0;

  static constexpr double kMaxAdaptiveTargetMs = 40.0;
  static constexpr double kUnderrunTargetBumpMs = 4.0;
  static constexpr double kDecayHoldSeconds = 6.0;
  static constexpr double kDecayIntervalSeconds = 2.0;
  static constexpr double kDecayStepMs = 2.0;

  static constexpr double kDeadbandMs = 2.0;
  static constexpr double kMaxRateAdjust = 0.010;
  static constexpr double kHighWaterOffsetMs = 22.0;
  static constexpr double kTrimGoalOffsetMs = 4.0;
  static constexpr double kMinHeadroomMs = 4.0;
  static constexpr double kCrossfadeMs = 2.5;
  static constexpr std::size_t kUnderrunFadeFrames = 64;

  // Default: 48 kHz * 2 ch * 2 bytes = 192 bytes/ms.
  // 128 ms capacity (24576 bytes) with active playout bounded by adaptive
  // target + 22 ms hard high-water trim.
  // Passing prefill_bytes == 0 uses transport-mode defaults (8 ms USB / 12 ms
  // LAN). Passing a non-zero prefill_bytes sets an explicit initial prefill
  // threshold until set_transport_mode() is called.
  explicit AudioPcmRingBuffer(std::size_t capacity_bytes = 24576,
                              std::size_t prefill_bytes = 0)
      : capacity_(std::max<std::size_t>(4096U, capacity_bytes)),
        buffer_(capacity_ + 1U, 0) {
    recompute_format_locked(kDefaultSampleRateHz, kDefaultChannels);
    if (prefill_bytes > 0) {
      const std::size_t max_prefill = capacity_ / 2U;
      const std::size_t clamped =
          std::max<std::size_t>(frame_bytes_, std::min(prefill_bytes, max_prefill));
      custom_prefill_frames_ = clamped / frame_bytes_;
      custom_prefill_ms_ =
          static_cast<double>(custom_prefill_frames_) / frames_per_ms_;
      has_custom_prefill_.store(true, std::memory_order_release);
    }
  }

  AudioPcmRingBuffer(const AudioPcmRingBuffer&) = delete;
  AudioPcmRingBuffer& operator=(const AudioPcmRingBuffer&) = delete;

  // Safe to call when the consumer audio callback is stopped or reopening.
  void configure_format(std::uint32_t sample_rate_hz, std::uint8_t channels) {
    recompute_format_locked(sample_rate_hz, channels);
    if (has_custom_prefill_.load(std::memory_order_acquire)) {
      const std::size_t max_prefill_frames = (capacity_ / 2U) / frame_bytes_;
      custom_prefill_frames_ = std::max<std::size_t>(
          1U, std::min(custom_prefill_frames_, max_prefill_frames));
      custom_prefill_ms_ =
          static_cast<double>(custom_prefill_frames_) / frames_per_ms_;
    }
    reset();
  }

  // Wait-free transport mode switch safe to call from any thread.
  // USB (!is_lan): 12 ms baseline target / 8 ms initial prefill / 6 ms resume.
  // LAN (is_lan):  18 ms baseline target / 12 ms initial prefill / 8 ms resume.
  void set_transport_mode(bool is_lan) noexcept {
    has_custom_prefill_.store(false, std::memory_order_release);
    const bool prev = is_lan_.exchange(is_lan, std::memory_order_acq_rel);
    if (prev != is_lan) {
      extra_target_us_.store(0, std::memory_order_release);
      mode_reset_pending_.store(true, std::memory_order_release);
    }
  }

  // Full reset when the consumer audio callback is stopped.
  void reset() noexcept {
    reset_requested_.store(false, std::memory_order_release);
    mode_reset_pending_.store(false, std::memory_order_release);
    read_pos_.store(0, std::memory_order_release);
    write_pos_.store(0, std::memory_order_release);
    extra_target_us_.store(0, std::memory_order_release);
    last_rate_ppm_milli_.store(0, std::memory_order_release);
    underrun_count_.store(0, std::memory_order_release);
    trim_count_.store(0, std::memory_order_release);
    overflow_drop_count_.store(0, std::memory_order_release);
    reset_consumer_state();
    has_underrun_once_ = false;
  }

  // Wait-free reset safe to call from any thread while the consumer audio
  // render callback is running concurrently.
  void request_reset() noexcept {
    reset_requested_.store(true, std::memory_order_release);
  }

  [[nodiscard]] std::size_t available_bytes() const noexcept {
    const std::size_t r = read_pos_.load(std::memory_order_acquire);
    const std::size_t w = write_pos_.load(std::memory_order_acquire);
    return (w >= r) ? (w - r) : (ring_size() - r + w);
  }

  [[nodiscard]] std::size_t capacity_bytes() const noexcept { return capacity_; }

  [[nodiscard]] std::uint32_t sample_rate_hz() const noexcept {
    return sample_rate_hz_;
  }

  [[nodiscard]] std::uint8_t channels() const noexcept { return channels_; }

  [[nodiscard]] AudioRingDiagnostics diagnostics() const noexcept {
    const bool is_lan = is_lan_.load(std::memory_order_acquire);
    const double base_target_ms = current_base_target_ms(is_lan);
    const double max_target_ms = max_target_ms_for(base_target_ms);
    const double extra_ms =
        static_cast<double>(extra_target_us_.load(std::memory_order_relaxed)) /
        1000.0;
    const std::size_t avail_frames = available_bytes() / frame_bytes_;

    AudioRingDiagnostics diag{};
    diag.fill_ms = static_cast<double>(avail_frames) / frames_per_ms_;
    diag.target_ms =
        std::clamp(base_target_ms + extra_ms, base_target_ms, max_target_ms);
    diag.rate_ppm =
        static_cast<double>(last_rate_ppm_milli_.load(std::memory_order_relaxed)) /
        1000.0;
    diag.underrun_count = underrun_count_.load(std::memory_order_relaxed);
    diag.trim_count = trim_count_.load(std::memory_order_relaxed);
    diag.overflow_drop_count =
        overflow_drop_count_.load(std::memory_order_relaxed);
    diag.is_lan = is_lan;
    return diag;
  }

  // Called by the producer thread. If incoming audio exceeds free space, drops
  // incoming excess and records it in overflow_drop_count to keep SPSC strict
  // without locks. Never mutates consumer priming state (`primed_`).
  std::size_t push(const std::uint8_t* data, std::size_t len) noexcept {
    if (data == nullptr || len == 0) {
      return 0;
    }
    const std::size_t r = read_pos_.load(std::memory_order_acquire);
    const std::size_t w = write_pos_.load(std::memory_order_relaxed);
    const std::size_t used = (w >= r) ? (w - r) : (ring_size() - r + w);
    const std::size_t free_space = capacity_ - used;
    const std::size_t to_write = std::min(len, free_space);
    if (len > to_write) {
      overflow_drop_count_.fetch_add(len - to_write, std::memory_order_relaxed);
    }
    if (to_write == 0) {
      return 0;
    }

    const std::size_t first = std::min(to_write, ring_size() - w);
    std::memcpy(buffer_.data() + w, data, first);
    if (to_write > first) {
      std::memcpy(buffer_.data(), data + first, to_write - first);
    }
    const std::size_t next_w = (w + to_write) % ring_size();
    write_pos_.store(next_w, std::memory_order_release);
    return to_write;
  }

  // Called by the real-time audio render callback thread. Always fills `len`
  // bytes (applying smooth fade-out on underrun and silence while waiting for
  // prefill). Returns the number of real PCM bytes emitted (0 if silenced).
  std::size_t pop_or_silence(std::uint8_t* out, std::size_t len) noexcept {
    if (out == nullptr || len == 0) {
      return 0;
    }
    if (reset_requested_.exchange(false, std::memory_order_acq_rel)) {
      const std::size_t w = write_pos_.load(std::memory_order_acquire);
      read_pos_.store(w, std::memory_order_release);
      reset_consumer_state();
      has_underrun_once_ = false;
      std::memset(out, 0, len);
      return 0;
    }
    if (mode_reset_pending_.exchange(false, std::memory_order_acq_rel)) {
      smoothed_fill_initialized_ = false;
      rate_integral_ = 0.0;
      last_rate_ppm_milli_.store(0, std::memory_order_relaxed);
      clean_playback_frames_ = 0;
    }

    std::size_t r = read_pos_.load(std::memory_order_relaxed);
    const std::size_t w = write_pos_.load(std::memory_order_acquire);
    const std::size_t avail_bytes = (w >= r) ? (w - r) : (ring_size() - r + w);
    std::size_t avail_frames = avail_bytes / frame_bytes_;
    const std::size_t out_frames = len / frame_bytes_;
    const std::size_t trailing_bytes = len - out_frames * frame_bytes_;

    const bool is_lan = is_lan_.load(std::memory_order_acquire);
    const bool use_custom = has_custom_prefill_.load(std::memory_order_acquire);
    const double base_target_ms = current_base_target_ms(is_lan);
    const double max_target_ms = max_target_ms_for(base_target_ms);
    const double extra_ms =
        static_cast<double>(extra_target_us_.load(std::memory_order_relaxed)) /
        1000.0;
    const double target_ms =
        std::clamp(base_target_ms + extra_ms, base_target_ms, max_target_ms);
    const std::size_t target_frames =
        std::max<std::size_t>(1U, static_cast<std::size_t>(std::llround(
                                      target_ms * frames_per_ms_)));

    if (!primed_) {
      const std::size_t prefill_frames = compute_prefill_frames(
          is_lan, use_custom, has_underrun_once_, target_frames);
      if (avail_frames < prefill_frames) {
        emit_fade_or_silence(out, out_frames, trailing_bytes);
        return 0;
      }
      primed_ = true;
      smoothed_fill_frames_ = static_cast<double>(avail_frames);
      smoothed_fill_initialized_ = true;
      frac_phase_ = 0.0;
      xfade_pos_ = 0;
      xfade_len_ = 0;
      fade_remaining_frames_ = 0;
      rate_integral_ = 0.0;
    }

    if (out_frames == 0) {
      std::memset(out, 0, len);
      return 0;
    }

    if (avail_frames == 0) {
      on_underrun(base_target_ms, max_target_ms);
      emit_fade_or_silence(out, out_frames, trailing_bytes);
      return 0;
    }

    // Hard high-water backlog trim with short linear crossfade.
    const std::size_t capacity_frames = capacity_ / frame_bytes_;
    const std::size_t headroom_frames = std::max<std::size_t>(
        1U, static_cast<std::size_t>(std::llround(kMinHeadroomMs * frames_per_ms_)));
    const std::size_t cap_limit_frames =
        (capacity_frames > headroom_frames) ? (capacity_frames - headroom_frames)
                                            : capacity_frames;
    const std::size_t target_high_water = target_frames +
        static_cast<std::size_t>(std::llround(kHighWaterOffsetMs * frames_per_ms_));
    const std::size_t hard_high_water_frames = std::min(cap_limit_frames, target_high_water);

    if (avail_frames > hard_high_water_frames) {
      const std::size_t goal_offset_frames =
          static_cast<std::size_t>(std::llround(kTrimGoalOffsetMs * frames_per_ms_));
      const std::size_t trim_goal_frames = std::min(
          hard_high_water_frames > 1U ? hard_high_water_frames - 1U : 1U,
          target_frames + goal_offset_frames);
      const std::size_t skip_frames = avail_frames - trim_goal_frames;
      if (skip_frames > 0) {
        const std::size_t xfade_len = std::min(
            {max_xfade_frames_, avail_frames, trim_goal_frames});
        save_crossfade_head(r, xfade_len);
        r = advance_ring(r, skip_frames * frame_bytes_);
        avail_frames -= skip_frames;
        xfade_pos_ = 0;
        xfade_len_ = xfade_len;
        frac_phase_ = 0.0;
        smoothed_fill_frames_ = static_cast<double>(avail_frames);
        smoothed_fill_initialized_ = true;
        rate_integral_ = 0.0;
        last_rate_ppm_milli_.store(0, std::memory_order_relaxed);
        trim_count_.fetch_add(1, std::memory_order_relaxed);
      }
    }

    // Update exponentially smoothed fill level (tau ~ 50 ms).
    const double dt_sec =
        static_cast<double>(out_frames) / static_cast<double>(sample_rate_hz_);
    if (!smoothed_fill_initialized_) {
      smoothed_fill_frames_ = static_cast<double>(avail_frames);
      smoothed_fill_initialized_ = true;
    } else {
      const double alpha = dt_sec / (0.050 + dt_sec);
      smoothed_fill_frames_ +=
          alpha * (static_cast<double>(avail_frames) - smoothed_fill_frames_);
    }

    // Compute PI micro-resampling rate adjustment with ±2 ms deadband.
    const double error_ms =
        (smoothed_fill_frames_ - static_cast<double>(target_frames)) /
        frames_per_ms_;
    double rate_adjust = 0.0;
    if (error_ms > kDeadbandMs) {
      const double excess_ms = error_ms - kDeadbandMs;
      if (rate_integral_ < 0.0) {
        rate_integral_ *= 0.85;
      }
      rate_integral_ = std::clamp(rate_integral_ + kKi * excess_ms * dt_sec,
                                  -kMaxIntegral, kMaxIntegral);
      rate_adjust =
          std::clamp(kKp * excess_ms + rate_integral_, -kMaxRateAdjust, kMaxRateAdjust);
    } else if (error_ms < -kDeadbandMs) {
      const double excess_ms = error_ms + kDeadbandMs;
      if (rate_integral_ > 0.0) {
        rate_integral_ *= 0.85;
      }
      rate_integral_ = std::clamp(rate_integral_ + kKi * excess_ms * dt_sec,
                                  -kMaxIntegral, kMaxIntegral);
      rate_adjust =
          std::clamp(kKp * excess_ms + rate_integral_, -kMaxRateAdjust, kMaxRateAdjust);
    } else if (std::fabs(rate_integral_) >= kIntegralHoldThreshold) {
      // Hold learned drift compensation steady inside deadband to avoid
      // limit-cycle bouncing while staying exact 1.0x when zero-drift.
      rate_adjust = std::clamp(rate_integral_, -kMaxRateAdjust, kMaxRateAdjust);
    }

    const double step = 1.0 + rate_adjust;
    last_rate_ppm_milli_.store(
        static_cast<std::int64_t>(std::llround(rate_adjust * 1'000'000'000.0)),
        std::memory_order_relaxed);

    // Fast path: exact 1.0x with no active crossfade or fractional phase.
    if (rate_adjust == 0.0 && frac_phase_ == 0.0 && xfade_pos_ >= xfade_len_) {
      const std::size_t frames_to_copy = std::min(out_frames, avail_frames);
      const std::size_t bytes_to_copy = frames_to_copy * frame_bytes_;
      const std::size_t first = std::min(bytes_to_copy, ring_size() - r);
      std::memcpy(out, buffer_.data() + r, first);
      if (bytes_to_copy > first) {
        std::memcpy(out + first, buffer_.data(), bytes_to_copy - first);
      }
      if (frames_to_copy > 0) {
        read_samples_from_ptr(out + (frames_to_copy - 1U) * frame_bytes_,
                              last_emitted_sample_.data());
      }
      r = advance_ring(r, bytes_to_copy);
      read_pos_.store(r, std::memory_order_release);

      if (frames_to_copy < out_frames) {
        on_underrun(base_target_ms, max_target_ms);
        emit_fade_or_silence(out + bytes_to_copy, out_frames - frames_to_copy,
                             trailing_bytes);
      } else {
        if (trailing_bytes > 0) {
          std::memset(out + bytes_to_copy, 0, trailing_bytes);
        }
        on_clean_playback(frames_to_copy, extra_ms);
      }
      return bytes_to_copy;
    }

    // Resampling / crossfade path (strictly allocation-free).
    std::array<std::int16_t, kMaxChannels> s0{};
    std::array<std::int16_t, kMaxChannels> s1{};
    std::array<std::int16_t, kMaxChannels> out_sample{};
    std::size_t produced_frames = 0;

    for (; produced_frames < out_frames; ++produced_frames) {
      if (avail_frames == 0) {
        break;
      }
      read_frame_from_ring(r, s0.data());
      const bool interpolate = (frac_phase_ > 0.0) && (avail_frames >= 2U);
      if (interpolate) {
        const std::size_t next_r = advance_ring(r, frame_bytes_);
        read_frame_from_ring(next_r, s1.data());
      }

      const bool do_xfade = (xfade_pos_ < xfade_len_);
      const double xfade_alpha =
          do_xfade ? (static_cast<double>(xfade_pos_ + 1U) /
                      static_cast<double>(xfade_len_ + 1U))
                   : 1.0;

      for (std::uint8_t c = 0; c < channels_; ++c) {
        double v = static_cast<double>(s0[c]);
        if (interpolate) {
          v = v * (1.0 - frac_phase_) + static_cast<double>(s1[c]) * frac_phase_;
        }
        if (do_xfade) {
          const double old_v = static_cast<double>(
              xfade_buf_[xfade_pos_ * channels_ + c]);
          v = old_v * (1.0 - xfade_alpha) + v * xfade_alpha;
        }
        out_sample[c] = clamp_s16(v);
        last_emitted_sample_[c] = out_sample[c];
      }

      if (do_xfade) {
        ++xfade_pos_;
      }

      std::memcpy(out + produced_frames * frame_bytes_, out_sample.data(),
                  frame_bytes_);

      frac_phase_ += step;
      const std::size_t advance = static_cast<std::size_t>(frac_phase_);
      frac_phase_ -= static_cast<double>(advance);
      if (advance > 0) {
        if (advance >= avail_frames) {
          r = advance_ring(r, avail_frames * frame_bytes_);
          avail_frames = 0;
        } else {
          r = advance_ring(r, advance * frame_bytes_);
          avail_frames -= advance;
        }
      }
    }

    read_pos_.store(r, std::memory_order_release);
    const std::size_t produced_bytes = produced_frames * frame_bytes_;

    if (produced_frames < out_frames) {
      on_underrun(base_target_ms, max_target_ms);
      emit_fade_or_silence(out + produced_bytes, out_frames - produced_frames,
                           trailing_bytes);
    } else {
      if (trailing_bytes > 0) {
        std::memset(out + produced_bytes, 0, trailing_bytes);
      }
      on_clean_playback(produced_frames, extra_ms);
    }
    return produced_bytes;
  }

 private:
  static constexpr double kKp = 0.0008;
  static constexpr double kKi = 0.0002;
  static constexpr double kMaxIntegral = 0.008;
  static constexpr double kIntegralHoldThreshold = 0.0001;

  [[nodiscard]] std::size_t ring_size() const noexcept { return buffer_.size(); }

  [[nodiscard]] std::size_t advance_ring(std::size_t pos,
                                         std::size_t delta) const noexcept {
    pos += delta;
    const std::size_t sz = ring_size();
    while (pos >= sz) {
      pos -= sz;
    }
    return pos;
  }

  void recompute_format_locked(std::uint32_t sample_rate_hz,
                               std::uint8_t channels) {
    sample_rate_hz_ = (sample_rate_hz == 0)
                          ? kDefaultSampleRateHz
                          : std::clamp<std::uint32_t>(sample_rate_hz, 8000U, 192000U);
    channels_ = (channels == 0)
                    ? kDefaultChannels
                    : std::clamp<std::uint8_t>(channels, 1U,
                                               static_cast<std::uint8_t>(kMaxChannels));
    frame_bytes_ = static_cast<std::size_t>(channels_) * sizeof(std::int16_t);
    frames_per_ms_ = static_cast<double>(sample_rate_hz_) / 1000.0;
    max_xfade_frames_ = std::max<std::size_t>(
        16U, static_cast<std::size_t>(std::llround(kCrossfadeMs * frames_per_ms_)));
    fade_total_frames_ = std::max<std::size_t>(
        16U, std::min<std::size_t>(
                 kUnderrunFadeFrames,
                 static_cast<std::size_t>(std::llround(1.5 * frames_per_ms_))));
    xfade_buf_.assign(max_xfade_frames_ * channels_, 0);
  }

  [[nodiscard]] double current_base_target_ms(bool is_lan) const noexcept {
    if (has_custom_prefill_.load(std::memory_order_acquire)) {
      return custom_prefill_ms_;
    }
    return is_lan ? kLanBaseTargetMs : kUsbBaseTargetMs;
  }

  [[nodiscard]] double max_target_ms_for(double base_target_ms) const noexcept {
    const double capacity_ms =
        static_cast<double>(capacity_ / frame_bytes_) / frames_per_ms_;
    return std::min(kMaxAdaptiveTargetMs,
                    std::max(base_target_ms, capacity_ms - kMinHeadroomMs));
  }

  [[nodiscard]] std::size_t compute_prefill_frames(
      bool is_lan, bool use_custom, bool is_resume,
      std::size_t target_frames) const noexcept {
    const std::size_t max_prefill_frames = (capacity_ / 2U) / frame_bytes_;
    if (use_custom) {
      return std::max<std::size_t>(
          1U, std::min(custom_prefill_frames_, max_prefill_frames));
    }
    const double prefill_ms =
        is_resume ? (is_lan ? kLanResumePrefillMs : kUsbResumePrefillMs)
                  : (is_lan ? kLanInitialPrefillMs : kUsbInitialPrefillMs);
    const std::size_t frames = std::max<std::size_t>(
        1U, static_cast<std::size_t>(std::llround(prefill_ms * frames_per_ms_)));
    return std::min({frames, target_frames, max_prefill_frames});
  }

  void reset_consumer_state() noexcept {
    primed_ = false;
    smoothed_fill_frames_ = 0.0;
    smoothed_fill_initialized_ = false;
    rate_integral_ = 0.0;
    frac_phase_ = 0.0;
    xfade_pos_ = 0;
    xfade_len_ = 0;
    fade_remaining_frames_ = 0;
    clean_playback_frames_ = 0;
    last_emitted_sample_.fill(0);
    fade_start_sample_.fill(0);
  }

  void on_underrun(double base_target_ms, double max_target_ms) noexcept {
    primed_ = false;
    has_underrun_once_ = true;
    frac_phase_ = 0.0;
    rate_integral_ = 0.0;
    xfade_pos_ = 0;
    xfade_len_ = 0;
    clean_playback_frames_ = 0;
    last_rate_ppm_milli_.store(0, std::memory_order_relaxed);
    underrun_count_.fetch_add(1, std::memory_order_relaxed);

    const std::int64_t max_extra_us = static_cast<std::int64_t>(
        std::llround(std::max(0.0, max_target_ms - base_target_ms) * 1000.0));
    const std::int64_t cur_extra_us =
        extra_target_us_.load(std::memory_order_relaxed);
    const std::int64_t bump_us =
        static_cast<std::int64_t>(std::llround(kUnderrunTargetBumpMs * 1000.0));
    extra_target_us_.store(std::min(max_extra_us, cur_extra_us + bump_us),
                           std::memory_order_relaxed);

    fade_start_sample_ = last_emitted_sample_;
    fade_remaining_frames_ = fade_total_frames_;
    last_emitted_sample_.fill(0);
  }

  void on_clean_playback(std::size_t frames_played,
                         double current_extra_ms) noexcept {
    if (current_extra_ms <= 0.0) {
      clean_playback_frames_ = 0;
      return;
    }
    clean_playback_frames_ += frames_played;
    const std::uint64_t hold_frames = static_cast<std::uint64_t>(
        std::llround(kDecayHoldSeconds * static_cast<double>(sample_rate_hz_)));
    if (clean_playback_frames_ < hold_frames) {
      return;
    }
    const std::uint64_t interval_frames = static_cast<std::uint64_t>(
        std::llround(kDecayIntervalSeconds * static_cast<double>(sample_rate_hz_)));
    clean_playback_frames_ =
        (hold_frames > interval_frames) ? (hold_frames - interval_frames) : 0;

    const std::int64_t cur_extra_us =
        extra_target_us_.load(std::memory_order_relaxed);
    const std::int64_t step_us =
        static_cast<std::int64_t>(std::llround(kDecayStepMs * 1000.0));
    extra_target_us_.store(std::max<std::int64_t>(0, cur_extra_us - step_us),
                           std::memory_order_relaxed);
  }

  void emit_fade_or_silence(std::uint8_t* out, std::size_t frames,
                            std::size_t trailing_bytes) noexcept {
    std::size_t idx = 0;
    if (fade_remaining_frames_ > 0 && fade_total_frames_ > 0) {
      std::array<std::int16_t, kMaxChannels> sample{};
      while (idx < frames && fade_remaining_frames_ > 0) {
        const double gain = static_cast<double>(fade_remaining_frames_ - 1U) /
                            static_cast<double>(fade_total_frames_);
        for (std::uint8_t c = 0; c < channels_; ++c) {
          sample[c] = clamp_s16(static_cast<double>(fade_start_sample_[c]) * gain);
        }
        std::memcpy(out + idx * frame_bytes_, sample.data(), frame_bytes_);
        --fade_remaining_frames_;
        ++idx;
      }
      if (fade_remaining_frames_ == 0) {
        fade_start_sample_.fill(0);
      }
    }
    if (idx < frames) {
      std::memset(out + idx * frame_bytes_, 0, (frames - idx) * frame_bytes_);
    }
    if (trailing_bytes > 0) {
      std::memset(out + frames * frame_bytes_, 0, trailing_bytes);
    }
  }

  void save_crossfade_head(std::size_t r, std::size_t xfade_frames) noexcept {
    for (std::size_t i = 0; i < xfade_frames; ++i) {
      read_frame_from_ring(r, xfade_buf_.data() + i * channels_);
      r = advance_ring(r, frame_bytes_);
    }
  }

  void read_frame_from_ring(std::size_t pos,
                            std::int16_t* dst) const noexcept {
    const std::size_t sz = ring_size();
    const std::size_t first = std::min(frame_bytes_, sz - pos);
    std::uint8_t tmp[kMaxChannels * sizeof(std::int16_t)];
    std::memcpy(tmp, buffer_.data() + pos, first);
    if (frame_bytes_ > first) {
      std::memcpy(tmp + first, buffer_.data(), frame_bytes_ - first);
    }
    std::memcpy(dst, tmp, frame_bytes_);
  }

  void read_samples_from_ptr(const std::uint8_t* src,
                             std::int16_t* dst) const noexcept {
    std::memcpy(dst, src, frame_bytes_);
  }

  [[nodiscard]] static std::int16_t clamp_s16(double value) noexcept {
    const long rounded = std::lround(value);
    return static_cast<std::int16_t>(std::clamp(rounded, -32768L, 32767L));
  }

  std::size_t capacity_{24576};
  std::uint32_t sample_rate_hz_{kDefaultSampleRateHz};
  std::uint8_t channels_{kDefaultChannels};
  std::size_t frame_bytes_{kDefaultChannels * sizeof(std::int16_t)};
  double frames_per_ms_{48.0};
  std::size_t max_xfade_frames_{120};
  std::size_t fade_total_frames_{64};
  std::size_t custom_prefill_frames_{0};
  double custom_prefill_ms_{0.0};

  std::vector<std::uint8_t> buffer_;
  std::vector<std::int16_t> xfade_buf_;

  alignas(64) std::atomic<std::size_t> read_pos_{0};
  alignas(64) std::atomic<std::size_t> write_pos_{0};
  std::atomic<bool> reset_requested_{false};
  std::atomic<bool> mode_reset_pending_{false};
  std::atomic<bool> is_lan_{false};
  std::atomic<bool> has_custom_prefill_{false};

  std::atomic<std::int64_t> extra_target_us_{0};
  std::atomic<std::int64_t> last_rate_ppm_milli_{0};
  std::atomic<std::uint64_t> underrun_count_{0};
  std::atomic<std::uint64_t> trim_count_{0};
  std::atomic<std::uint64_t> overflow_drop_count_{0};

  // Consumer-only state (real-time audio callback thread).
  bool primed_{false};
  bool has_underrun_once_{false};
  double smoothed_fill_frames_{0.0};
  bool smoothed_fill_initialized_{false};
  double rate_integral_{0.0};
  double frac_phase_{0.0};
  std::size_t xfade_pos_{0};
  std::size_t xfade_len_{0};
  std::size_t fade_remaining_frames_{0};
  std::uint64_t clean_playback_frames_{0};
  std::array<std::int16_t, kMaxChannels> last_emitted_sample_{};
  std::array<std::int16_t, kMaxChannels> fade_start_sample_{};
};

}  // namespace deskmate::platform
