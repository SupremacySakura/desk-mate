#pragma once

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

namespace deskmate::windows {

enum class PcmSampleEncoding {
  Float32,
  Int16,
  Int24,
  Int32,
  Unsupported,
};

class AudioCapture {
 public:
  using PcmCallback = std::function<void(const uint8_t* pcm_data, size_t byte_count, uint64_t pts_us)>;
  using ErrorCallback = std::function<void(const std::string& error)>;

  static constexpr uint32_t kSampleRateHz = 48000;
  static constexpr uint8_t kChannels = 2;
  static constexpr size_t kFrameSamplesPerChannel = 240;  // 5 ms at 48 kHz
  static constexpr size_t kFrameBytes = kFrameSamplesPerChannel * kChannels * sizeof(int16_t);

  AudioCapture();
  ~AudioCapture();

  AudioCapture(const AudioCapture&) = delete;
  AudioCapture& operator=(const AudioCapture&) = delete;

  bool start(bool mute_host, PcmCallback on_pcm, ErrorCallback on_error = {});
  void stop();

  bool is_running() const { return running_.load(std::memory_order_acquire); }
  bool mute_host() const { return mute_host_.load(std::memory_order_acquire); }

 private:
#ifdef _WIN32
  void worker_loop();
#endif

  mutable std::mutex lifecycle_mutex_;
  mutable std::mutex callback_mutex_;
  std::atomic<bool> running_{false};
  std::atomic<bool> stop_requested_{false};
  std::atomic<bool> mute_host_{false};
  PcmCallback on_pcm_;
  ErrorCallback on_error_;
  std::thread worker_;
#ifdef _WIN32
  void* stop_event_ = nullptr;
#endif
};

class PcmConverterAndPacketizer {
 public:
  PcmConverterAndPacketizer() = default;

  void reset(uint32_t input_sample_rate, uint16_t input_channels,
             PcmSampleEncoding encoding, uint16_t bytes_per_sample);

  void push(const uint8_t* data, uint32_t num_frames, bool silent,
            const AudioCapture::PcmCallback& on_pcm);

  [[nodiscard]] size_t buffered_bytes() const { return packet_buffer_.size(); }

 private:
  void emit_stereo_sample(float l, float r,
                          const AudioCapture::PcmCallback& on_pcm);

  uint32_t input_rate_ = AudioCapture::kSampleRateHz;
  uint16_t input_channels_ = AudioCapture::kChannels;
  PcmSampleEncoding encoding_ = PcmSampleEncoding::Float32;
  uint16_t bytes_per_sample_ = 4;
  double resample_phase_ = 0.0;
  bool has_prev_sample_ = false;
  float prev_l_ = 0.0F;
  float prev_r_ = 0.0F;
  std::vector<float> stereo_scratch_;
  std::vector<uint8_t> packet_buffer_;
};

}  // namespace deskmate::windows
