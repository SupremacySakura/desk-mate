#pragma once

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <fcntl.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

namespace deskmate::macos_mic {

inline constexpr const char* kMicShmPath = "/tmp/deskmate_virtual_mic_v1.shm";
inline constexpr std::uint32_t kMicShmMagic = 0x444D4D43U;  // "DMMC"
inline constexpr std::uint32_t kMicShmVersion = 1U;
inline constexpr std::uint32_t kMicDefaultSampleRate = 48000U;
inline constexpr std::uint32_t kMicRingCapacityFrames = 16384U;  // power of 2 (~341ms @ 48kHz)
inline constexpr std::uint32_t kMicMaxQueuedFrames = 4800U;      // cap backlog at 100ms
inline constexpr std::uint64_t kMicStaleTimeoutNs = 200'000'000ULL;  // 200ms

struct alignas(64) DeskMateMicShmLayout {
  std::uint32_t magic;
  std::uint32_t version;
  std::uint32_t sample_rate;
  std::uint32_t channels;
  std::atomic<std::uint32_t> active;
  std::atomic<std::uint32_t> muted;
  std::atomic<std::uint64_t> write_frames;
  std::atomic<std::uint64_t> read_frames;
  std::atomic<std::uint64_t> last_write_ns;
  float samples[kMicRingCapacityFrames];
};

inline std::uint64_t monotonic_now_ns() noexcept {
#if defined(__APPLE__)
  return clock_gettime_nsec_np(CLOCK_MONOTONIC_RAW);
#else
  struct timespec ts {};
  clock_gettime(CLOCK_MONOTONIC, &ts);
  return static_cast<std::uint64_t>(ts.tv_sec) * 1'000'000'000ULL +
         static_cast<std::uint64_t>(ts.tv_nsec);
#endif
}

class SharedMicRing {
 public:
  SharedMicRing() = default;
  ~SharedMicRing() { close(); }

  SharedMicRing(const SharedMicRing&) = delete;
  SharedMicRing& operator=(const SharedMicRing&) = delete;

  bool open(bool create_if_missing = true) noexcept {
    if (layout_ != nullptr) {
      return true;
    }
    const int flags = create_if_missing ? (O_CREAT | O_RDWR) : O_RDWR;
    const int fd = ::open(kMicShmPath, flags, 0666);
    if (fd < 0) {
      return false;
    }
    if (create_if_missing) {
      (void)::fchmod(fd, 0666);
    }
    struct stat st {};
    if (::fstat(fd, &st) != 0) {
      ::close(fd);
      return false;
    }
    const off_t target_size = static_cast<off_t>(sizeof(DeskMateMicShmLayout));
    if (st.st_size < target_size) {
      if (::ftruncate(fd, target_size) != 0) {
        ::close(fd);
        return false;
      }
    }
    void* mem = ::mmap(nullptr, sizeof(DeskMateMicShmLayout),
                       PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
    ::close(fd);
    if (mem == MAP_FAILED) {
      return false;
    }
    layout_ = static_cast<DeskMateMicShmLayout*>(mem);
    if (layout_->magic != kMicShmMagic || layout_->version != kMicShmVersion) {
      layout_->magic = kMicShmMagic;
      layout_->version = kMicShmVersion;
      layout_->sample_rate = kMicDefaultSampleRate;
      layout_->channels = 1U;
      layout_->active.store(0U, std::memory_order_relaxed);
      layout_->muted.store(0U, std::memory_order_relaxed);
      layout_->write_frames.store(0ULL, std::memory_order_relaxed);
      layout_->read_frames.store(0ULL, std::memory_order_relaxed);
      layout_->last_write_ns.store(0ULL, std::memory_order_relaxed);
      std::memset(layout_->samples, 0, sizeof(layout_->samples));
    }
    return true;
  }

  void close() noexcept {
    if (layout_ != nullptr) {
      ::munmap(layout_, sizeof(DeskMateMicShmLayout));
      layout_ = nullptr;
    }
  }

  [[nodiscard]] bool is_open() const noexcept { return layout_ != nullptr; }

  void set_active(bool active) noexcept {
    if (layout_ == nullptr) {
      return;
    }
    layout_->active.store(active ? 1U : 0U, std::memory_order_release);
    if (!active) {
      reset_silence();
    }
  }

  void set_muted(bool muted) noexcept {
    if (layout_ == nullptr) {
      return;
    }
    layout_->muted.store(muted ? 1U : 0U, std::memory_order_release);
  }

  void reset_silence() noexcept {
    if (layout_ == nullptr) {
      return;
    }
    layout_->active.store(0U, std::memory_order_release);
    layout_->last_write_ns.store(0ULL, std::memory_order_release);
    const std::uint64_t w = layout_->write_frames.load(std::memory_order_acquire);
    layout_->read_frames.store(w, std::memory_order_release);
  }

  // Writes S16LE PCM (1 or 2 channels) and returns normalized RMS level [0, 1].
  float write_pcm_s16le(const std::uint8_t* pcm_bytes, std::size_t byte_count,
                        std::uint32_t sample_rate_hz,
                        std::uint8_t channels) noexcept {
    if (layout_ == nullptr || pcm_bytes == nullptr || byte_count < 2U) {
      return 0.0F;
    }
    const std::size_t ch = (channels == 2U) ? 2U : 1U;
    const std::size_t frame_bytes = ch * sizeof(std::int16_t);
    const std::size_t frame_count = byte_count / frame_bytes;
    if (frame_count == 0U) {
      return 0.0F;
    }
    if (sample_rate_hz > 0U) {
      layout_->sample_rate = sample_rate_hz;
    }

    std::uint64_t w = layout_->write_frames.load(std::memory_order_relaxed);
    const std::uint64_t r = layout_->read_frames.load(std::memory_order_acquire);
    if (w >= r && (w - r) > kMicMaxQueuedFrames) {
      // Keep audio latency tight by advancing consumer cursor when backed up.
      layout_->read_frames.store(w - (kMicMaxQueuedFrames / 2U),
                                 std::memory_order_release);
    }

    double sum_sq = 0.0;
    const std::uint32_t mask = kMicRingCapacityFrames - 1U;
    for (std::size_t i = 0; i < frame_count; ++i) {
      float sample = 0.0F;
      if (ch == 1U) {
        std::int16_t s = 0;
        std::memcpy(&s, pcm_bytes + i * 2U, sizeof(s));
        sample = static_cast<float>(s) / 32768.0F;
      } else {
        std::int16_t l = 0;
        std::int16_t r_ch = 0;
        std::memcpy(&l, pcm_bytes + i * 4U, sizeof(l));
        std::memcpy(&r_ch, pcm_bytes + i * 4U + 2U, sizeof(r_ch));
        sample = (static_cast<float>(l) + static_cast<float>(r_ch)) / 65536.0F;
      }
      sample = std::clamp(sample, -1.0F, 1.0F);
      sum_sq += static_cast<double>(sample) * static_cast<double>(sample);
      layout_->samples[static_cast<std::size_t>((w + i) & mask)] = sample;
    }

    layout_->write_frames.store(w + frame_count, std::memory_order_release);
    layout_->last_write_ns.store(monotonic_now_ns(), std::memory_order_release);
    layout_->active.store(1U, std::memory_order_release);

    const float rms = static_cast<float>(
        std::sqrt(sum_sq / static_cast<double>(frame_count)));
    return std::clamp(rms, 0.0F, 1.0F);
  }

  void read_float_frames(float* out_interleaved, std::uint32_t frame_count,
                         std::uint32_t out_channels) noexcept {
    if (out_interleaved == nullptr || frame_count == 0U || out_channels == 0U) {
      return;
    }
    const std::size_t total_samples =
        static_cast<std::size_t>(frame_count) * out_channels;
    if (layout_ == nullptr || layout_->magic != kMicShmMagic) {
      std::memset(out_interleaved, 0, total_samples * sizeof(float));
      return;
    }
    const bool active = layout_->active.load(std::memory_order_acquire) != 0U;
    const bool muted = layout_->muted.load(std::memory_order_acquire) != 0U;
    const std::uint64_t last_ns =
        layout_->last_write_ns.load(std::memory_order_acquire);
    const std::uint64_t now_ns = monotonic_now_ns();
    if (!active || muted || last_ns == 0ULL ||
        (now_ns > last_ns && (now_ns - last_ns) > kMicStaleTimeoutNs)) {
      std::memset(out_interleaved, 0, total_samples * sizeof(float));
      return;
    }

    std::uint64_t r = layout_->read_frames.load(std::memory_order_relaxed);
    const std::uint64_t w = layout_->write_frames.load(std::memory_order_acquire);
    if (w <= r) {
      std::memset(out_interleaved, 0, total_samples * sizeof(float));
      return;
    }
    std::uint64_t avail = w - r;
    if (avail > kMicRingCapacityFrames) {
      r = w - kMicMaxQueuedFrames;
      avail = kMicMaxQueuedFrames;
    }
    const std::uint32_t to_read = static_cast<std::uint32_t>(
        std::min<std::uint64_t>(avail, frame_count));
    const std::uint32_t mask = kMicRingCapacityFrames - 1U;
    for (std::uint32_t i = 0; i < to_read; ++i) {
      const float s = layout_->samples[static_cast<std::size_t>((r + i) & mask)];
      for (std::uint32_t c = 0; c < out_channels; ++c) {
        out_interleaved[static_cast<std::size_t>(i) * out_channels + c] = s;
      }
    }
    if (to_read < frame_count) {
      std::memset(
          out_interleaved + static_cast<std::size_t>(to_read) * out_channels,
          0,
          static_cast<std::size_t>(frame_count - to_read) * out_channels *
              sizeof(float));
    }
    layout_->read_frames.store(r + to_read, std::memory_order_release);
  }

 private:
  DeskMateMicShmLayout* layout_{nullptr};
};

}  // namespace deskmate::macos_mic
