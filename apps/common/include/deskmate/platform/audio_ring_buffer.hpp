#pragma once

#include <algorithm>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <vector>

namespace deskmate::platform {

// Lock-free single-producer single-consumer (SPSC) PCM byte ring buffer for
// low-latency native audio callbacks (OHAudio on HarmonyOS, AAudio on Android).
//
// Producer: DeviceEngine / ClientEngine worker thread pushing decoded S16LE PCM.
// Consumer: Real-time audio render callback pulling PCM bytes (fills silence on
//           underrun and holds a short prefill jitter buffer before starting).
class AudioPcmRingBuffer {
 public:
  // Default: 48 kHz * 2 ch * 2 bytes = 192 bytes/ms.
  // 120 ms capacity (~23 KiB), 20 ms prefill target (~3840 bytes).
  explicit AudioPcmRingBuffer(std::size_t capacity_bytes = 24576,
                              std::size_t prefill_bytes = 3840)
      : capacity_(std::max<std::size_t>(4096U, capacity_bytes)),
        prefill_bytes_(std::min(prefill_bytes, capacity_ / 2U)),
        buffer_(capacity_ + 1U, 0) {}

  AudioPcmRingBuffer(const AudioPcmRingBuffer&) = delete;
  AudioPcmRingBuffer& operator=(const AudioPcmRingBuffer&) = delete;

  void reset() noexcept {
    read_pos_.store(0, std::memory_order_release);
    write_pos_.store(0, std::memory_order_release);
    primed_.store(false, std::memory_order_release);
  }

  [[nodiscard]] std::size_t available_bytes() const noexcept {
    const std::size_t r = read_pos_.load(std::memory_order_acquire);
    const std::size_t w = write_pos_.load(std::memory_order_acquire);
    return (w >= r) ? (w - r) : (ring_size() - r + w);
  }

  [[nodiscard]] std::size_t capacity_bytes() const noexcept { return capacity_; }

  // Called by the producer thread. If incoming audio exceeds free space, drops
  // the oldest buffered bytes (advancing read_pos_ is avoided from producer;
  // instead drops incoming excess or trims via reset on severe overflow) to
  // keep SPSC strict without locks.
  std::size_t push(const std::uint8_t* data, std::size_t len) noexcept {
    if (data == nullptr || len == 0) {
      return 0;
    }
    const std::size_t r = read_pos_.load(std::memory_order_acquire);
    const std::size_t w = write_pos_.load(std::memory_order_relaxed);
    const std::size_t used = (w >= r) ? (w - r) : (ring_size() - r + w);
    const std::size_t free_space = capacity_ - used;
    const std::size_t to_write = std::min(len, free_space);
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

    if (!primed_.load(std::memory_order_relaxed) &&
        (used + to_write) >= prefill_bytes_) {
      primed_.store(true, std::memory_order_release);
    }
    return to_write;
  }

  // Called by the real-time audio render callback thread. Always fills `len`
  // bytes (writing zeros for any missing tail or while waiting for prefill).
  // Returns the number of real PCM bytes copied (0 if silenced).
  std::size_t pop_or_silence(std::uint8_t* out, std::size_t len) noexcept {
    if (out == nullptr || len == 0) {
      return 0;
    }
    if (!primed_.load(std::memory_order_acquire)) {
      std::memset(out, 0, len);
      return 0;
    }

    const std::size_t r = read_pos_.load(std::memory_order_relaxed);
    const std::size_t w = write_pos_.load(std::memory_order_acquire);
    const std::size_t avail = (w >= r) ? (w - r) : (ring_size() - r + w);
    if (avail == 0) {
      primed_.store(false, std::memory_order_release);
      std::memset(out, 0, len);
      return 0;
    }

    const std::size_t to_read = std::min(len, avail);
    const std::size_t first = std::min(to_read, ring_size() - r);
    std::memcpy(out, buffer_.data() + r, first);
    if (to_read > first) {
      std::memcpy(out + first, buffer_.data(), to_read - first);
    }
    const std::size_t next_r = (r + to_read) % ring_size();
    read_pos_.store(next_r, std::memory_order_release);

    if (to_read < len) {
      std::memset(out + to_read, 0, len - to_read);
      primed_.store(false, std::memory_order_release);
    }
    return to_read;
  }

 private:
  [[nodiscard]] std::size_t ring_size() const noexcept { return buffer_.size(); }

  std::size_t capacity_;
  std::size_t prefill_bytes_;
  std::vector<std::uint8_t> buffer_;
  alignas(64) std::atomic<std::size_t> read_pos_{0};
  alignas(64) std::atomic<std::size_t> write_pos_{0};
  std::atomic<bool> primed_{false};
};

}  // namespace deskmate::platform
