#pragma once

#include "deskmate/platform/audio_ring_buffer.hpp"

#include <aaudio/AAudio.h>

#include <atomic>
#include <cstddef>
#include <cstdint>

namespace deskmate::android {

class AudioPlayer {
 public:
  AudioPlayer() = default;
  ~AudioPlayer();

  AudioPlayer(const AudioPlayer&) = delete;
  AudioPlayer& operator=(const AudioPlayer&) = delete;

  bool open(std::uint32_t sample_rate_hz, std::uint8_t channels);
  void push(const std::uint8_t* pcm_data, std::size_t byte_count);
  void reset_buffer();
  void close();

  [[nodiscard]] bool is_open() const { return stream_ != nullptr; }
  [[nodiscard]] bool needs_reopen() const {
    return needs_reopen_.load(std::memory_order_acquire);
  }
  [[nodiscard]] std::uint32_t sample_rate_hz() const { return sample_rate_hz_; }
  [[nodiscard]] std::uint8_t channels() const { return channels_; }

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
  std::atomic<bool> needs_reopen_{false};
  deskmate::platform::AudioPcmRingBuffer ring_buffer_;
};

}  // namespace deskmate::android
