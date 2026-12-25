#pragma once

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <mutex>
#include <string>
#include <thread>

namespace deskmate::windows {

class AudioCapture {
 public:
  using PcmCallback = std::function<void(const uint8_t* pcm_data, size_t byte_count, uint64_t pts_us)>;
  using ErrorCallback = std::function<void(const std::string& error)>;

  static constexpr uint32_t kSampleRateHz = 48000;
  static constexpr uint8_t kChannels = 2;
  static constexpr size_t kFrameSamplesPerChannel = 480;  // 10 ms at 48 kHz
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

}  // namespace deskmate::windows
