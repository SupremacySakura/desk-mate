#pragma once

#include "deskmate/platform/audio_ring_buffer.hpp"

#include <aaudio/AAudio.h>

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <string>

namespace deskmate::android {

struct AudioDiagnostics {
  deskmate::platform::AudioRingDiagnostics ring{};
  bool is_open{false};
  bool is_exclusive{false};
  bool is_low_latency{false};
  std::int32_t frames_per_burst{0};
  std::int32_t buffer_size_frames{0};
  std::int32_t buffer_capacity_frames{0};
  std::string mode{"未启用"};
};

class AudioPlayer {
 public:
  AudioPlayer() = default;
  ~AudioPlayer();

  AudioPlayer(const AudioPlayer&) = delete;
  AudioPlayer& operator=(const AudioPlayer&) = delete;

  bool open(std::uint32_t sample_rate_hz, std::uint8_t channels);
  void set_transport_mode(bool is_lan);
  void push(const std::uint8_t* pcm_data, std::size_t byte_count);
  void reset_buffer();
  void close();

  [[nodiscard]] bool is_open() const { return stream_ != nullptr; }
  [[nodiscard]] bool needs_reopen() const {
    return needs_reopen_.load(std::memory_order_acquire);
  }
  [[nodiscard]] std::uint32_t sample_rate_hz() const { return sample_rate_hz_; }
  [[nodiscard]] std::uint8_t channels() const { return channels_; }
  [[nodiscard]] AudioDiagnostics diagnostics() const;

 private:
  static aaudio_data_callback_result_t data_callback(AAudioStream* stream,
                                                     void* user_data,
                                                     void* audio_data,
                                                     std::int32_t num_frames);
  static void error_callback(AAudioStream* stream, void* user_data,
                             aaudio_result_t error);

  AAudioStream* stream_{nullptr};
  std::uint32_t sample_rate_hz_{0};
  std::uint8_t channels_{0};
  bool is_lan_{false};
  bool actual_exclusive_{false};
  bool actual_low_latency_{false};
  std::int32_t frames_per_burst_{0};
  std::int32_t buffer_size_frames_{0};
  std::int32_t buffer_capacity_frames_{0};
  std::string actual_mode_{"未启用"};
  std::atomic<bool> needs_reopen_{false};
  deskmate::platform::AudioPcmRingBuffer ring_buffer_;
};

}  // namespace deskmate::android
