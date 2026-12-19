#pragma once

#include <atomic>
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

struct DecoderConfig {
  std::string mime{"video/avc"};
  std::int32_t width{};
  std::int32_t height{};
  double frame_rate{60.0};
  int color_mode{0};
  bool is_10bit{false};
  int dynamic_range_mode{0};
  std::string preferred_codec_name{};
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
  AMediaCodec* codec_{};
  ANativeWindow* window_{};
  DecoderConfig config_{};
  std::int64_t last_render_target_ns_{0};
  std::atomic<std::int64_t> last_push_ns_{0};
  std::atomic<std::int64_t> win_push_max_ns_{0};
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
