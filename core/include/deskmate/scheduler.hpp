#pragma once

#include "deskmate/byte_io.hpp"
#include "deskmate/clock.hpp"
#include "deskmate/protocol.hpp"

#include <cstddef>
#include <cstdint>
#include <deque>
#include <optional>
#include <unordered_map>
#include <vector>

namespace deskmate::protocol {

inline constexpr std::size_t kDefaultMaxVideoUrbs = 2;
inline constexpr std::size_t kDefaultMaxPendingVideoBytes = 512U * 1024U;
inline constexpr std::size_t kDefaultMaxPendingAudioPackets = 8;
inline constexpr std::size_t kDefaultMaxPendingLowPriorityPackets = 36;
inline constexpr std::uint64_t kDefaultMaxUnsentFrameAgeNs = 18'000'000ULL;
inline constexpr std::uint64_t kDefaultRecoveryRetryNs = 150'000'000ULL;

struct SendSchedulerConfig {
  std::size_t max_video_urbs{kDefaultMaxVideoUrbs};
  std::size_t max_pending_video_bytes{kDefaultMaxPendingVideoBytes};
  std::size_t max_pending_audio_packets{kDefaultMaxPendingAudioPackets};
  std::uint64_t max_oldest_unsent_frame_age_ns{kDefaultMaxUnsentFrameAgeNs};
  std::uint64_t recovery_retry_ns{kDefaultRecoveryRetryNs};
  std::size_t max_pending_low_priority_packets{
      kDefaultMaxPendingLowPriorityPackets};
};

enum class SchedulerQueueStatus {
  Queued,
  IdrRequired,
  InvalidArgument,
  Stopped,
};

enum class IdrRequestReason {
  Congestion,
  PeerRequest,
};

struct SchedulerIdrRequest {
  std::uint32_t recovery_id{};
  IdrRequestReason reason{IdrRequestReason::Congestion};
  std::uint64_t requested_at_ns{};
};

struct SchedulerRecoveryCompletion {
  std::uint32_t recovery_id{};
  IdrRequestReason reason{IdrRequestReason::Congestion};
  std::uint64_t requested_at_ns{};
  std::uint64_t completed_at_ns{};
};

struct ScheduledVideoFrame {
  std::vector<std::vector<std::uint8_t>> fragments;
  bool keyframe{};
  // Default-initialized so a designated initializer that omits it stays
  // warning-free under -Wmissing-designated-field-initializers while keeping
  // the previous "no recovery id" semantics.
  std::optional<std::uint32_t> recovery_id{};
  std::uint32_t video_stream_id{};
};

class HostSendScheduler {
 public:
  HostSendScheduler(ByteIo& io, MonotonicClock& clock,
                    SendSchedulerConfig config = {});

  HostSendScheduler(const HostSendScheduler&) = delete;
  HostSendScheduler& operator=(const HostSendScheduler&) = delete;
  ~HostSendScheduler() = default;

  void enqueue_priority(std::vector<std::uint8_t> packet);
  void enqueue_audio_packet(std::vector<std::uint8_t> packet);
  void enqueue_low_priority(std::vector<std::uint8_t> packet);
  [[nodiscard]] SchedulerQueueStatus enqueue_video_frame(
      std::vector<std::vector<std::uint8_t>> fragments);
  [[nodiscard]] SchedulerQueueStatus enqueue_video_frame(
      ScheduledVideoFrame frame);
  [[nodiscard]] SchedulerQueueStatus enqueue_video_frame(
      VideoFrameToSend frame, std::size_t fragment_payload);
  void request_idr_from_peer(std::uint32_t recovery_id);

  void pump();
  void pump_priority();
  void discard_pending_video_frames() noexcept;
  void discard_pending_audio_packets() noexcept;
  void discard_pending_low_priority_packets() noexcept;
  void discard_unstarted_video_frames() noexcept;
  void clear_started_video_streams() noexcept;
  void begin_stopping() noexcept;

  [[nodiscard]] bool stopping() const noexcept { return stopping_; }
  [[nodiscard]] bool has_started_video_stream(
      std::uint32_t video_stream_id) const noexcept;
  [[nodiscard]] bool idle() const noexcept;
  [[nodiscard]] std::size_t pending_video_bytes() const noexcept;
  [[nodiscard]] std::size_t pending_audio_packets() const noexcept {
    return audio_.size();
  }
  [[nodiscard]] std::size_t pending_low_priority_packets() const noexcept {
    return low_priority_.size();
  }
  [[nodiscard]] const std::optional<SchedulerIdrRequest>& idr_request() const {
    return idr_request_;
  }
  [[nodiscard]] const std::optional<SchedulerRecoveryCompletion>&
  last_recovery_completion() const noexcept {
    return last_recovery_completion_;
  }

 private:
  struct VideoFrame {
    std::vector<std::vector<std::uint8_t>> fragments;
    std::size_t next_fragment{};
    std::uint64_t enqueue_ns{};
    bool keyframe{};
    std::optional<std::uint32_t> recovery_id;
    std::uint32_t video_stream_id{};
  };

  [[nodiscard]] bool has_pending_output() const noexcept;
  [[nodiscard]] SchedulerQueueStatus admit_video_frame(
      bool keyframe, std::size_t incoming_bytes);
  void queue_video_frame(ScheduledVideoFrame frame);
  [[nodiscard]] std::optional<std::vector<std::uint8_t>> next_video_fragment();
  void drop_unstarted_video_frames();
  void mark_queued_recovery_keyframe();
  void check_oldest_unsent_frame_age();
  void request_recovery(IdrRequestReason reason);
  void record_recovery_started(std::uint32_t recovery_id);
  void write_active();

  struct PendingRecovery {
    IdrRequestReason reason{IdrRequestReason::Congestion};
    std::uint64_t requested_at_ns{};
  };

  ByteIo& io_;
  MonotonicClock& clock_;
  SendSchedulerConfig config_;
  std::deque<std::vector<std::uint8_t>> priority_;
  std::deque<std::vector<std::uint8_t>> audio_;
  std::deque<VideoFrame> video_;
  std::deque<std::vector<std::uint8_t>> low_priority_;
  std::optional<std::vector<std::uint8_t>> active_;
  bool active_is_video_{false};
  std::optional<std::uint32_t> active_recovery_id_;
  std::size_t active_offset_{};
  std::optional<SchedulerIdrRequest> idr_request_;
  std::unordered_map<std::uint32_t, PendingRecovery>
      pending_recovery_completions_;
  std::optional<SchedulerRecoveryCompletion> last_recovery_completion_;
  std::uint32_t last_recovery_id_{};
  std::vector<std::uint32_t> started_video_streams_;
  bool stopping_{};
};

}  // namespace deskmate::protocol
