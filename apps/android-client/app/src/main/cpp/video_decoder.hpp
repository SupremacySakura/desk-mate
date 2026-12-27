#pragma once

#include <algorithm>
#include <atomic>
#include <cmath>
#include <condition_variable>
#include <cstdint>
#include <deque>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

#include <android/native_window.h>
#include <media/NdkMediaCodec.h>

#include "deskmate/protocol.hpp"

namespace deskmate::android {

inline constexpr std::int64_t kDefaultDecoderJitterWindowNs = 5'000'000'000LL;

struct DecoderJitterSnapshot {
  double target_frame_rate = 60.0;
  double fps_5s = 0.0;
  double push_max_gap_ms = 0.0;
  double push_avg_gap_ms = 0.0;
  double out_min_gap_ms = 0.0;
  double out_avg_gap_ms = 0.0;
  double out_max_gap_ms = 0.0;
  std::uint64_t frames_5s = 0;
  std::uint64_t push_jitter_2x_frames = 0;
  std::uint64_t push_jitter_3x_frames = 0;
  std::uint64_t out_jitter_2x_frames = 0;
  std::uint64_t out_jitter_3x_frames = 0;
  double win_push_max_gap_ms = 0.0;
  double win_out_min_gap_ms = 0.0;
  double win_out_avg_gap_ms = 0.0;
  double win_out_max_gap_ms = 0.0;
  std::uint64_t win_frames = 0;
  std::uint64_t win_push_jitter_2x_frames = 0;
  std::uint64_t win_push_jitter_3x_frames = 0;
  std::uint64_t win_out_jitter_2x_frames = 0;
  std::uint64_t win_out_jitter_3x_frames = 0;
};

// Pure observation tracker for decoder push/output frame-interval jitter
// (5s completed window + current active window), aligned 1:1 with HarmonyOS
// `DecoderJitterTracker`.
class DecoderJitterTracker {
 public:
  explicit DecoderJitterTracker(
      std::int64_t window_ns = kDefaultDecoderJitterWindowNs) noexcept
      : window_ns_(window_ns > 0 ? window_ns : kDefaultDecoderJitterWindowNs) {}

  void Reset(double target_frame_rate = 60.0) noexcept {
    target_frame_rate_ = target_frame_rate > 1.0 ? target_frame_rate : 60.0;
    target_interval_ns_ = static_cast<std::int64_t>(
        std::llround(1'000'000'000.0 / target_frame_rate_));
    last_push_ns_ = 0;
    last_out_ns_ = 0;
    win_start_ns_ = 0;
    ResetWindowAccumulators();
    completed_ = DecoderJitterSnapshot{};
    completed_.target_frame_rate = target_frame_rate_;
  }

  void OnPush(std::int64_t now_ns) noexcept {
    if (last_push_ns_ > 0 && now_ns > last_push_ns_) {
      const std::int64_t gap = now_ns - last_push_ns_;
      win_push_sum_ns_ += gap;
      ++win_push_gap_count_;
      if (gap > win_push_max_ns_) {
        win_push_max_ns_ = gap;
      }
      if (target_interval_ns_ > 0) {
        if (gap >= target_interval_ns_ * 3) {
          ++win_push_jitter_3x_;
          ++win_push_jitter_2x_;
        } else if (gap >= target_interval_ns_ * 2) {
          ++win_push_jitter_2x_;
        }
      }
    }
    last_push_ns_ = now_ns;
  }

  [[nodiscard]] bool OnOutput(std::int64_t now_ns) noexcept {
    if (win_start_ns_ == 0) {
      win_start_ns_ = now_ns;
    }
    if (last_out_ns_ > 0 && now_ns > last_out_ns_) {
      const std::int64_t gap = now_ns - last_out_ns_;
      win_out_sum_ns_ += gap;
      ++win_out_gap_count_;
      if (win_out_min_ns_ == 0 || gap < win_out_min_ns_) {
        win_out_min_ns_ = gap;
      }
      if (gap > win_out_max_ns_) {
        win_out_max_ns_ = gap;
      }
      if (target_interval_ns_ > 0) {
        if (gap >= target_interval_ns_ * 3) {
          ++win_out_jitter_3x_;
          ++win_out_jitter_2x_;
        } else if (gap >= target_interval_ns_ * 2) {
          ++win_out_jitter_2x_;
        }
      }
    }
    last_out_ns_ = now_ns;
    ++win_frames_;
    const std::int64_t elapsed_ns = now_ns - win_start_ns_;
    if (elapsed_ns < window_ns_) {
      return false;
    }
    completed_.target_frame_rate = target_frame_rate_;
    completed_.fps_5s =
        elapsed_ns > 0
            ? (static_cast<double>(win_frames_) * 1'000'000'000.0 /
               static_cast<double>(elapsed_ns))
            : 0.0;
    completed_.push_max_gap_ms = NsToMs(win_push_max_ns_);
    completed_.push_avg_gap_ms =
        win_push_gap_count_ > 0
            ? (NsToMs(win_push_sum_ns_) /
               static_cast<double>(win_push_gap_count_))
            : 0.0;
    completed_.out_min_gap_ms = NsToMs(win_out_min_ns_);
    completed_.out_avg_gap_ms =
        win_out_gap_count_ > 0
            ? (NsToMs(win_out_sum_ns_) /
               static_cast<double>(win_out_gap_count_))
            : 0.0;
    completed_.out_max_gap_ms = NsToMs(win_out_max_ns_);
    completed_.frames_5s = win_frames_;
    completed_.push_jitter_2x_frames = win_push_jitter_2x_;
    completed_.push_jitter_3x_frames = win_push_jitter_3x_;
    completed_.out_jitter_2x_frames = win_out_jitter_2x_;
    completed_.out_jitter_3x_frames = win_out_jitter_3x_;
    win_start_ns_ = now_ns;
    ResetWindowAccumulators();
    return true;
  }

  [[nodiscard]] DecoderJitterSnapshot snapshot() const noexcept {
    DecoderJitterSnapshot out = completed_;
    out.win_push_max_gap_ms = NsToMs(win_push_max_ns_);
    out.win_out_min_gap_ms = NsToMs(win_out_min_ns_);
    out.win_out_avg_gap_ms =
        win_out_gap_count_ > 0
            ? (NsToMs(win_out_sum_ns_) /
               static_cast<double>(win_out_gap_count_))
            : 0.0;
    out.win_out_max_gap_ms = NsToMs(win_out_max_ns_);
    out.win_frames = win_frames_;
    out.win_push_jitter_2x_frames = win_push_jitter_2x_;
    out.win_push_jitter_3x_frames = win_push_jitter_3x_;
    out.win_out_jitter_2x_frames = win_out_jitter_2x_;
    out.win_out_jitter_3x_frames = win_out_jitter_3x_;
    return out;
  }

 private:
  static double NsToMs(std::int64_t ns) noexcept {
    return static_cast<double>(ns) / 1'000'000.0;
  }

  void ResetWindowAccumulators() noexcept {
    win_frames_ = 0;
    win_push_sum_ns_ = 0;
    win_push_gap_count_ = 0;
    win_push_max_ns_ = 0;
    win_push_jitter_2x_ = 0;
    win_push_jitter_3x_ = 0;
    win_out_min_ns_ = 0;
    win_out_max_ns_ = 0;
    win_out_sum_ns_ = 0;
    win_out_gap_count_ = 0;
    win_out_jitter_2x_ = 0;
    win_out_jitter_3x_ = 0;
  }

  std::int64_t window_ns_ = kDefaultDecoderJitterWindowNs;
  double target_frame_rate_ = 60.0;
  std::int64_t target_interval_ns_ = 16'666'667LL;
  std::int64_t last_push_ns_ = 0;
  std::int64_t last_out_ns_ = 0;
  std::int64_t win_start_ns_ = 0;
  std::uint64_t win_frames_ = 0;
  std::int64_t win_push_sum_ns_ = 0;
  std::uint64_t win_push_gap_count_ = 0;
  std::int64_t win_push_max_ns_ = 0;
  std::uint64_t win_push_jitter_2x_ = 0;
  std::uint64_t win_push_jitter_3x_ = 0;
  std::int64_t win_out_min_ns_ = 0;
  std::int64_t win_out_max_ns_ = 0;
  std::int64_t win_out_sum_ns_ = 0;
  std::uint64_t win_out_gap_count_ = 0;
  std::uint64_t win_out_jitter_2x_ = 0;
  std::uint64_t win_out_jitter_3x_ = 0;
  DecoderJitterSnapshot completed_{};
};

// Lightweight jitter-aware frame pacer for AMediaCodec_releaseOutputBufferAtTime,
// aligned 1:1 with HarmonyOS `LanFramePacer`:
// - USB mode (!lan_mode): preserves exact 30% anti-collapse spacing.
// - LAN/Wireless mode (lan_mode): absorbs 3-10 ms Wi-Fi burst deliveries
//   smoothly without adding latency when frames arrive evenly.
//   * queued_depth <= 2: smooth step = 75% * period, capped <= 1.0 * period ahead.
//   * queued_depth >= 3: catch-up step = 45% * period, capped <= 0.5 * period ahead.
//   * stale target (> 4 * period elapsed) resets cleanly to now_ns.
class LanFramePacer {
 public:
  void Reset() noexcept { last_render_target_ns_ = 0; }

  std::int64_t NextRenderTargetNs(std::int64_t now_ns, double frame_rate_hz,
                                  bool lan_mode,
                                  std::size_t queued_depth = 0) noexcept {
    const std::int64_t period_ns = static_cast<std::int64_t>(
        std::llround(1'000'000'000.0 / std::max(30.0, frame_rate_hz)));

    if (!lan_mode) {
      const std::int64_t min_step_ns = (period_ns * 30) / 100;
      std::int64_t target_ns = now_ns;
      if (last_render_target_ns_ > 0 &&
          target_ns < last_render_target_ns_ + min_step_ns) {
        target_ns = std::min(last_render_target_ns_ + min_step_ns,
                             now_ns + period_ns / 2);
      }
      last_render_target_ns_ = target_ns;
      return target_ns;
    }

    if (last_render_target_ns_ <= 0 ||
        now_ns - last_render_target_ns_ > 4 * period_ns) {
      last_render_target_ns_ = now_ns;
      return now_ns;
    }

    const bool catch_up = queued_depth >= 3;
    const std::int64_t step_ns =
        catch_up ? ((period_ns * 45) / 100) : ((period_ns * 75) / 100);
    const std::int64_t max_ahead_ns =
        catch_up ? (period_ns / 2) : period_ns;

    std::int64_t target_ns = now_ns;
    if (now_ns < last_render_target_ns_ + step_ns) {
      target_ns =
          std::min(last_render_target_ns_ + step_ns, now_ns + max_ahead_ns);
    }
    if (target_ns < now_ns) {
      target_ns = now_ns;
    }
    last_render_target_ns_ = target_ns;
    return target_ns;
  }

  [[nodiscard]] std::int64_t last_render_target_ns() const noexcept {
    return last_render_target_ns_;
  }

 private:
  std::int64_t last_render_target_ns_{0};
};

struct DecoderConfig {
  std::string mime{"video/avc"};
  std::int32_t width{};
  std::int32_t height{};
  double frame_rate{60.0};
  int color_mode{0};
  bool is_10bit{false};
  int dynamic_range_mode{0};
  std::string preferred_codec_name{};
  bool lan_mode{false};
};

// MediaCodec Surface decoder with dedicated input/output threads and lock-free
// atomic telemetry counters that remain readable across worker stalls.
class VideoDecoder {
 public:
  enum class KeyframeRequestReason : int {
    None = 0,
    FirstFrame = 1,
    QueueOverflow = 2,
    InputFailure = 3,
    DecoderError = 4,
  };

  struct Counters {
    std::atomic<std::uint64_t> submitted{0};
    std::atomic<std::uint64_t> decoded{0};
    std::atomic<std::uint64_t> rendered{0};
    std::atomic<std::uint64_t> keyframes_rendered{0};
    std::atomic<std::uint64_t> dropped{0};
    std::atomic<std::uint64_t> errors{0};
    std::atomic<std::uint64_t> idr_cooldown_rejects{0};
    std::atomic<std::uint64_t> push_max_gap_us{0};
    std::atomic<std::uint64_t> out_min_gap_us{0};
    std::atomic<std::uint64_t> out_avg_gap_us{0};
    std::atomic<std::uint64_t> out_max_gap_us{0};
    std::atomic<std::uint64_t> frames_5s{0};
    std::atomic<std::uint64_t> push_jitter_2x{0};
    std::atomic<std::uint64_t> push_jitter_3x{0};
    std::atomic<std::uint64_t> out_jitter_2x{0};
    std::atomic<std::uint64_t> out_jitter_3x{0};
    std::atomic<std::uint64_t> win_push_jitter_2x{0};
    std::atomic<std::uint64_t> win_push_jitter_3x{0};
    std::atomic<std::uint64_t> win_out_jitter_2x{0};
    std::atomic<std::uint64_t> win_out_jitter_3x{0};
    std::atomic<std::int64_t> decode_avg_us{-1};
  };

  explicit VideoDecoder(int wake_fd = -1);
  ~VideoDecoder();

  VideoDecoder(const VideoDecoder&) = delete;
  VideoDecoder& operator=(const VideoDecoder&) = delete;

  bool open(const DecoderConfig& config, ANativeWindow* window,
            std::string& error,
            std::shared_ptr<Counters> external_counters = nullptr);
  void close();
  bool push(std::vector<std::uint8_t> access_unit, std::int64_t pts_us,
            bool keyframe);
  [[nodiscard]] bool consume_keyframe_request() {
    KeyframeRequestReason ignored{};
    return consume_keyframe_request_with_reason(ignored);
  }
  [[nodiscard]] bool consume_keyframe_request_with_reason(
      KeyframeRequestReason& reason) {
    if (!needs_keyframe_request_.exchange(false, std::memory_order_acq_rel)) {
      return false;
    }
    reason = static_cast<KeyframeRequestReason>(
        pending_keyframe_reason_.load(std::memory_order_acquire));
    return true;
  }

  struct Stats {
    std::uint64_t submitted{};
    std::uint64_t decoded{};
    std::uint64_t rendered{};
    std::uint64_t keyframes_rendered{};
    std::uint64_t dropped{};
    std::uint64_t errors{};
    std::uint64_t idr_cooldown_rejects{};
    std::int32_t width{};
    std::int32_t height{};
    double push_max_gap_ms{};
    double out_min_gap_ms{};
    double out_avg_gap_ms{};
    double out_max_gap_ms{};
    std::uint64_t frames_5s{};
    std::uint64_t push_jitter_2x{};
    std::uint64_t push_jitter_3x{};
    std::uint64_t out_jitter_2x{};
    std::uint64_t out_jitter_3x{};
    std::uint64_t win_push_jitter_2x{};
    std::uint64_t win_push_jitter_3x{};
    std::uint64_t win_out_jitter_2x{};
    std::uint64_t win_out_jitter_3x{};
    double decode_avg_ms{-1.0};
  };
  [[nodiscard]] Stats stats() const;
  [[nodiscard]] std::string last_error() const;
  [[nodiscard]] bool open() const {
    return open_.load(std::memory_order_acquire);
  }

 private:
  struct Pending {
    std::vector<std::uint8_t> bytes;
    std::int64_t pts_us{};
    bool keyframe{};
  };

  bool configure(const DecoderConfig& config, ANativeWindow* window,
                 std::string& error);
  void input_loop();
  void output_loop();
  void request_keyframe_if_cooled(std::int64_t now_ns,
                                  KeyframeRequestReason reason);
  void set_error(std::string message);

  int wake_fd_{-1};
  mutable std::mutex mutex_;
  std::condition_variable cv_;
  std::thread input_thread_;
  std::thread output_thread_;
  std::atomic<bool> stop_{false};
  std::atomic<bool> open_{false};
  std::deque<Pending> queued_;
  std::atomic<std::size_t> queued_depth_{0};
  AMediaCodec* codec_{};
  ANativeWindow* window_{};
  DecoderConfig config_{};
  LanFramePacer frame_pacer_{};
  std::atomic<std::int64_t> last_push_ns_{0};
  std::atomic<std::int64_t> win_push_max_ns_{0};
  std::mutex jitter_mutex_;
  DecoderJitterTracker jitter_tracker_{};
  std::mutex timing_mutex_;
  std::deque<std::pair<std::int64_t, std::int64_t>> inflight_pts_ns_;
  std::deque<std::int64_t> pending_keyframe_pts_us_;
  // MediaCodec emits nothing until it sees an IDR after configure/flush.
  std::atomic<bool> awaiting_keyframe_{true};
  std::atomic<bool> needs_keyframe_request_{false};
  std::atomic<int> pending_keyframe_reason_{0};
  std::atomic<std::int64_t> last_idr_request_ns_{0};
  std::shared_ptr<Counters> counters_;
  std::atomic<std::int32_t> width_{0};
  std::atomic<std::int32_t> height_{0};
  mutable std::mutex error_mutex_;
  std::string error_;
};

}  // namespace deskmate::android
