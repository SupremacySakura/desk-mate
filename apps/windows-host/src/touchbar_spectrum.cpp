#include "touchbar_spectrum.hpp"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <complex>

namespace deskmate::windows::touchbar_detail {
namespace {

constexpr double kPi = 3.14159265358979323846;

}  // namespace

std::uint64_t steady_now_us() {
  return static_cast<std::uint64_t>(
      std::chrono::duration_cast<std::chrono::microseconds>(
          std::chrono::steady_clock::now().time_since_epoch())
          .count());
}

std::uint64_t epoch_now_ms() {
  return static_cast<std::uint64_t>(
      std::chrono::duration_cast<std::chrono::milliseconds>(
          std::chrono::system_clock::now().time_since_epoch())
          .count());
}

AudioSpectrumAnalyzer::AudioSpectrumAnalyzer() {
  for (std::size_t i = 0; i < kFftSize; ++i) {
    hann_[i] = 0.5f *
               (1.0f - std::cos(static_cast<float>(2.0 * kPi * i) /
                                static_cast<float>(kFftSize - 1)));
  }
  // Logarithmic band edges from ~47Hz (bin 1) to ~16kHz (bin 170) at 48kHz.
  constexpr double kMinHz = 50.0;
  constexpr double kMaxHz = 16000.0;
  constexpr double kBinHz = 48000.0 / static_cast<double>(kFftSize);
  for (std::size_t b = 0; b <= kNumBands; ++b) {
    const double ratio =
        static_cast<double>(b) / static_cast<double>(kNumBands);
    const double freq = kMinHz * std::pow(kMaxHz / kMinHz, ratio);
    std::size_t bin = static_cast<std::size_t>(std::round(freq / kBinHz));
    bin = std::clamp<std::size_t>(bin, 1, kFftSize / 2 - 1);
    band_edges_[b] = bin;
  }
  for (std::size_t b = 1; b <= kNumBands; ++b) {
    if (band_edges_[b] <= band_edges_[b - 1]) {
      band_edges_[b] =
          std::min<std::size_t>(band_edges_[b - 1] + 1, kFftSize / 2 - 1);
    }
  }
}

void AudioSpectrumAnalyzer::ingest_pcm_s16le(const std::uint8_t* data,
                                             std::size_t byte_count) {
  if (data == nullptr || byte_count < 4) {
    return;
  }
  const std::size_t frames = byte_count / 4;  // 2ch * 16-bit
  std::lock_guard lock(mutex_);
  for (std::size_t i = 0; i < frames; ++i) {
    const std::int16_t left = static_cast<std::int16_t>(
        static_cast<std::uint16_t>(data[i * 4]) |
        (static_cast<std::uint16_t>(data[i * 4 + 1]) << 8U));
    const std::int16_t right = static_cast<std::int16_t>(
        static_cast<std::uint16_t>(data[i * 4 + 2]) |
        (static_cast<std::uint16_t>(data[i * 4 + 3]) << 8U));
    const float mono =
        (static_cast<float>(left) + static_cast<float>(right)) *
        (0.5f / 32768.0f);
    ring_[write_pos_] = mono;
    write_pos_ = (write_pos_ + 1) % kFftSize;
  }
  last_ingest_us_ = steady_now_us();
  has_samples_ = true;
}

std::optional<deskmate::protocol::TouchBarSpectrumMessage>
AudioSpectrumAnalyzer::compute_frame(std::uint8_t band_count,
                                     std::uint32_t track_id,
                                     bool is_playing) {
  using deskmate::protocol::TouchBarSpectrumMessage;
  const std::size_t out_bands =
      std::clamp<std::size_t>(band_count == 0 ? kNumBands : band_count, 4,
                              deskmate::protocol::kTbMaxSpectrumBands);
  const std::uint64_t now_us = steady_now_us();
  std::array<float, kFftSize> samples{};
  bool stale = false;
  {
    std::lock_guard lock(mutex_);
    stale = !has_samples_ || (now_us > last_ingest_us_ &&
                              (now_us - last_ingest_us_) > 400'000ULL);
    if (!stale) {
      for (std::size_t i = 0; i < kFftSize; ++i) {
        samples[i] = ring_[(write_pos_ + i) % kFftSize];
      }
    }
  }

  auto emit_silent_or_fallback = [&]() -> std::optional<TouchBarSpectrumMessage> {
    std::lock_guard lock(mutex_);
    const bool no_recent_real_audio =
        last_non_silent_us_ == 0ULL ||
        (now_us > last_non_silent_us_ &&
         (now_us - last_non_silent_us_) > 450'000ULL);
    if (is_playing && no_recent_real_audio) {
      return synthesize_fallback(now_us, out_bands, track_id);
    }
    if (sent_silent_) {
      return std::nullopt;
    }
    sent_silent_ = true;
    smoothed_.fill(0.0f);
    TouchBarSpectrumMessage msg;
    msg.bands.assign(out_bands, 0);
    msg.peak_level = 0;
    msg.flags = deskmate::protocol::kTbSpectrumFlagSilent;
    msg.frame_seq = ++frame_seq_;
    return msg;
  };

  if (stale) {
    return emit_silent_or_fallback();
  }

  float rms_acc = 0.0f;
  std::array<float, kFftSize * 2> buf{};
  for (std::size_t i = 0; i < kFftSize; ++i) {
    rms_acc += samples[i] * samples[i];
    buf[i * 2] = samples[i] * hann_[i];
    buf[i * 2 + 1] = 0.0f;
  }
  const float rms = std::sqrt(rms_acc / static_cast<float>(kFftSize));
  if (rms < 0.0003f) {
    return emit_silent_or_fallback();
  }

  fft_in_place(buf);

  std::lock_guard lock(mutex_);
  sent_silent_ = false;
  last_non_silent_us_ = now_us;

  TouchBarSpectrumMessage msg;
  msg.bands.assign(out_bands, 0);
  std::uint8_t peak = 0;
  for (std::size_t b = 0; b < kNumBands; ++b) {
    const std::size_t start_bin = band_edges_[b];
    const std::size_t end_bin =
        std::max<std::size_t>(start_bin + 1, band_edges_[b + 1]);
    float sum_mag = 0.0f;
    for (std::size_t k = start_bin; k < end_bin; ++k) {
      const float re = buf[k * 2];
      const float im = buf[k * 2 + 1];
      sum_mag += std::hypot(re, im);
    }
    const float avg_mag =
        sum_mag / static_cast<float>(end_bin - start_bin) /
        (static_cast<float>(kFftSize) * 0.25f);
    const float db = 20.0f * std::log10(std::max(avg_mag, 1e-6f));
    // Map [-58 dB, -4 dB] -> [0, 1] with slight high-frequency lift.
    const float tilt = 1.0f + 0.03f * static_cast<float>(b);
    const float norm = std::clamp((db + 58.0f) / 54.0f * tilt, 0.0f, 1.0f);
    // Fast attack, smooth decay.
    if (norm > smoothed_[b]) {
      smoothed_[b] = 0.65f * norm + 0.35f * smoothed_[b];
    } else {
      smoothed_[b] = 0.28f * norm + 0.72f * smoothed_[b];
    }
  }

  for (std::size_t i = 0; i < out_bands; ++i) {
    const std::size_t src =
        std::min<std::size_t>(kNumBands - 1, (i * kNumBands) / out_bands);
    const auto val = static_cast<std::uint8_t>(
        std::clamp(std::lround(smoothed_[src] * 255.0f), 0L, 255L));
    msg.bands[i] = val;
    peak = std::max(peak, val);
  }
  msg.peak_level = peak;
  msg.flags = 0;
  msg.frame_seq = ++frame_seq_;
  return msg;
}

deskmate::protocol::TouchBarSpectrumMessage
AudioSpectrumAnalyzer::synthesize_fallback(std::uint64_t now_us,
                                           std::size_t out_bands,
                                           std::uint32_t track_id) {
  sent_silent_ = false;
  const double now_sec = static_cast<double>(now_us) / 1'000'000.0;
  const double seed_phase = static_cast<double>(track_id % 997U) * 0.013;
  const double t = now_sec + seed_phase;
  const double beat_raw = 0.5 + 0.5 * std::sin(t * 7.8);
  const double kick = std::pow(beat_raw, 2.4);
  const double snare = std::pow(0.5 + 0.5 * std::sin(t * 3.9 + 1.57), 3.0);

  for (std::size_t b = 0; b < kNumBands; ++b) {
    const double bf =
        static_cast<double>(b) / static_cast<double>(kNumBands - 1);
    const double wave1 =
        0.5 + 0.5 * std::sin(t * (5.2 + bf * 6.4) + static_cast<double>(b) * 0.72);
    const double wave2 =
        0.5 + 0.5 * std::cos(t * (8.9 - bf * 3.1) + static_cast<double>(b) * 1.19);
    const double bass_w = std::max(0.0, 1.0 - bf * 1.8);
    const double mid_w = std::max(0.0, 1.0 - std::abs(bf - 0.45) * 2.2);
    const double high_w = std::max(0.0, (bf - 0.4) * 1.4);
    const double raw_level = 0.14 + 0.46 * kick * bass_w +
                             0.34 * wave1 * (0.45 + 0.55 * mid_w) +
                             0.24 * snare * mid_w +
                             0.26 * wave2 * (0.35 + 0.65 * high_w);
    const float target = static_cast<float>(std::clamp(raw_level, 0.08, 0.94));
    const float prev = smoothed_[b];
    smoothed_[b] = target > prev ? (prev + (target - prev) * 0.62f)
                                 : (prev + (target - prev) * 0.30f);
  }

  deskmate::protocol::TouchBarSpectrumMessage msg;
  msg.bands.assign(out_bands, 0);
  std::uint8_t peak = 0;
  for (std::size_t i = 0; i < out_bands; ++i) {
    const std::size_t src =
        std::min<std::size_t>(kNumBands - 1, (i * kNumBands) / out_bands);
    const auto val = static_cast<std::uint8_t>(
        std::clamp(std::lround(smoothed_[src] * 255.0f), 12L, 245L));
    msg.bands[i] = val;
    peak = std::max(peak, val);
  }
  msg.peak_level = peak;
  msg.flags = 0;
  msg.frame_seq = ++frame_seq_;
  return msg;
}

void AudioSpectrumAnalyzer::fft_in_place(
    std::array<float, kFftSize * 2>& interleaved_ri) {
  auto c = [&](std::size_t idx) -> std::complex<float> {
    return {interleaved_ri[idx * 2], interleaved_ri[idx * 2 + 1]};
  };
  auto set_c = [&](std::size_t idx, std::complex<float> v) {
    interleaved_ri[idx * 2] = v.real();
    interleaved_ri[idx * 2 + 1] = v.imag();
  };

  // Bit-reversal permutation.
  std::size_t j = 0;
  for (std::size_t i = 1; i < kFftSize; ++i) {
    std::size_t bit = kFftSize >> 1U;
    while ((j & bit) != 0U) {
      j ^= bit;
      bit >>= 1U;
    }
    j ^= bit;
    if (i < j) {
      const auto a = c(i);
      set_c(i, c(j));
      set_c(j, a);
    }
  }
  for (std::size_t len = 2; len <= kFftSize; len <<= 1U) {
    const float ang = static_cast<float>(-2.0 * kPi / static_cast<double>(len));
    const std::complex<float> wlen(std::cos(ang), std::sin(ang));
    for (std::size_t i = 0; i < kFftSize; i += len) {
      std::complex<float> w(1.0f, 0.0f);
      for (std::size_t k = 0; k < len / 2; ++k) {
        const auto u = c(i + k);
        const auto v = c(i + k + len / 2) * w;
        set_c(i + k, u + v);
        set_c(i + k + len / 2, u - v);
        w *= wlen;
      }
    }
  }
}

}  // namespace deskmate::windows::touchbar_detail
