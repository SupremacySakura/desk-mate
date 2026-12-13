#pragma once

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <mutex>
#include <string>
#include <string_view>
#include <thread>
#include <vector>

namespace deskmate::windows {

/// Returns true if a Windows audio render endpoint friendly name corresponds
/// to VB-Audio Virtual Cable's playback input ("CABLE Input").
bool is_vbcable_input_name(std::string_view friendly_name) noexcept;

/// Thread-safe bounded ring buffer storing 48 kHz mono float32 uplink mic
/// samples for low-latency WASAPI playback into VB-Cable.
class VirtualMicRingBuffer {
 public:
  static constexpr std::uint32_t kSampleRateHz = 48000;
  static constexpr std::size_t kCapacityFrames = 16384;   // ~341 ms
  static constexpr std::size_t kMaxBufferedFrames = 5760;  // ~120 ms cap

  VirtualMicRingBuffer();

  /// Converts S16LE PCM (1 or 2 channels) to mono float32 and appends to the
  /// ring. Returns the frame RMS level in [0.0, 1.0] (0.0 when muted).
  float push_pcm_s16(const std::uint8_t* pcm_bytes, std::size_t byte_count,
                     std::uint8_t channels, bool muted) noexcept;

  /// Pops `frame_count` frames and writes interleaved float32 across
  /// `out_channels`. Pads with silence (0.0f) on underrun.
  std::size_t pop_frames(float* out, std::size_t frame_count,
                         std::uint16_t out_channels) noexcept;

  /// Clears all buffered audio immediately (next pop produces silence).
  void clear() noexcept;

  /// Number of mono frames currently buffered.
  std::size_t available_frames() const noexcept;

 private:
  mutable std::mutex mutex_;
  std::vector<float> buffer_;
  std::size_t read_pos_{0};
  std::size_t write_pos_{0};
  std::size_t count_{0};
};

struct VirtualMicStatus {
  bool installed{false};
  std::string device_name;
  std::string detail;
};

/// WASAPI shared-mode render bridge feeding mobile uplink microphone PCM into
/// VB-Cable ("CABLE Input") so Windows apps see it as "CABLE Output" mic.
class VirtualMicOutput {
 public:
  VirtualMicOutput();
  ~VirtualMicOutput();

  VirtualMicOutput(const VirtualMicOutput&) = delete;
  VirtualMicOutput& operator=(const VirtualMicOutput&) = delete;

  static VirtualMicStatus probe_vbcable();

  bool start(std::string* error_out = nullptr);
  void stop();
  bool running() const noexcept {
    return running_.load(std::memory_order_acquire);
  }

  float write_pcm_s16(const std::uint8_t* pcm_bytes, std::size_t byte_count,
                      std::uint8_t channels, bool muted) noexcept;
  void silence() noexcept;
  std::string active_device_name() const;

 private:
  void worker_loop();

  mutable std::mutex lifecycle_mutex_;
  std::atomic<bool> running_{false};
  std::atomic<bool> stop_requested_{false};
  std::thread worker_;
#ifdef _WIN32
  void* stop_event_{nullptr};  // HANDLE on Windows
#endif
  VirtualMicRingBuffer ring_;

  mutable std::mutex info_mutex_;
  std::string active_device_name_;
};

}  // namespace deskmate::windows
