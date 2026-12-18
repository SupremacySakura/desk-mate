#pragma once

#include "deskmate/protocol.hpp"

#include <array>
#include <cstddef>
#include <cstdint>
#include <mutex>
#include <optional>

namespace deskmate::windows::touchbar_detail {

std::uint64_t steady_now_us();
std::uint64_t epoch_now_ms();

// Portable 512-point radix-2 FFT 16-band logarithmic audio spectrum analyzer.
class AudioSpectrumAnalyzer {
 public:
  static constexpr std::size_t kFftSize = 512;
  static constexpr std::size_t kNumBands = 16;

  AudioSpectrumAnalyzer();

  void ingest_pcm_s16le(const std::uint8_t* data, std::size_t byte_count);

  // Returns nullopt if already silent and silent frame was already emitted.
  std::optional<deskmate::protocol::TouchBarSpectrumMessage> compute_frame(
      std::uint8_t band_count, std::uint32_t track_id, bool is_playing);

  // Graceful multi-band musical groove used ONLY when WASAPI loopback returns
  // silence/unavailable while SMTC confirms active music playback.
  deskmate::protocol::TouchBarSpectrumMessage synthesize_fallback(
      std::uint64_t now_us, std::size_t out_bands, std::uint32_t track_id);

 private:
  static void fft_in_place(std::array<float, kFftSize * 2>& interleaved_ri);

  std::mutex mutex_;
  std::array<float, kFftSize> hann_{};
  std::array<std::size_t, kNumBands + 1> band_edges_{};
  std::array<float, kFftSize> ring_{};
  std::array<float, kNumBands> smoothed_{};
  std::size_t write_pos_{0};
  std::uint64_t last_ingest_us_{0};
  std::uint64_t last_non_silent_us_{0};
  bool has_samples_{false};
  bool sent_silent_{true};
  std::uint32_t frame_seq_{0};
};

}  // namespace deskmate::windows::touchbar_detail
