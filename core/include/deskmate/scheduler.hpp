#pragma once

#include "deskmate/byte_io.hpp"
#include "deskmate/clock.hpp"
#include "deskmate/protocol.hpp"

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <deque>
#include <memory>
#include <mutex>
#include <optional>
#include <unordered_map>
#include <vector>

namespace deskmate::protocol {

inline constexpr std::size_t kDefaultMaxVideoUrbs = 2;
inline constexpr std::size_t kDefaultMaxPendingVideoBytes = 512U * 1024U;
inline constexpr std::size_t kDefaultMaxPendingAudioPackets = 6;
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
  LocalModeRecovery,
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
  std::uint64_t first_write_at_ns{};
  std::uint64_t completed_at_ns{};
  std::uint64_t generation{1};
  std::uint64_t sequence_id{};
  bool has_first_write{false};
  bool has_completed{false};
};

struct SchedulerRecoveryRecord {
  std::uint32_t recovery_id{};
  IdrRequestReason reason{IdrRequestReason::Congestion};
  std::uint64_t requested_at_ns{};
  std::uint64_t first_write_at_ns{};
  bool in_flight{false};
  std::uint64_t generation{1};
  std::uint64_t sequence_id{};
  bool has_first_write{false};
};

struct SchedulerRecoveryStats {
  std::uint64_t generation{1};
  std::uint64_t requests{};
  std::uint64_t peer_requests{};
  std::uint64_t congestion_requests{};
  std::uint64_t local_mode_requests{};
  std::uint64_t first_writes{};
  std::uint64_t completed{};
  std::uint64_t active_records{};
  bool has_last_wait{false};
  std::uint64_t last_wait_ns{};
  std::uint64_t max_wait_ns{};
  IdrRequestReason last_wait_source{IdrRequestReason::Congestion};
  std::uint32_t last_wait_recovery_id{};
  std::uint64_t last_wait_sequence_id{};
  bool has_last_completion{false};
  std::uint64_t last_completed_wait_ns{};
  std::uint64_t last_completed_at_ns{};
  IdrRequestReason last_completed_source{IdrRequestReason::Congestion};
  std::uint32_t last_completed_recovery_id{};
  std::uint64_t last_completed_sequence_id{};
  bool has_last_request{false};
  IdrRequestReason last_request_source{IdrRequestReason::Congestion};
  std::uint32_t last_request_recovery_id{};
  std::uint64_t last_request_sequence_id{};
};

struct SchedulerOutputStats {
  std::uint64_t video_frames_enqueued{};
  std::uint64_t video_frames_submitted{};
  std::uint64_t video_frames_completed{};
  std::uint64_t video_frames_failed{};
  std::uint64_t video_frames_dropped{};
  std::uint64_t video_bytes_enqueued{};
  std::uint64_t video_bytes_submitted{};
  std::uint64_t video_bytes_completed{};
  std::uint64_t video_bytes_partial{};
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
  ~HostSendScheduler();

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
  void request_idr_local_mode_recovery();
  void request_idr_local_mode_recovery(std::uint32_t recovery_id);
  // Marks a pending recovery IDR as satisfied by an authenticated out-of-band
  // transport (e.g. LAN UDP+FEC recovery IDR).
  [[nodiscard]] bool acknowledge_external_idr(std::uint32_t recovery_id);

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
  last_recovery_completion() const;
  [[nodiscard]] SchedulerRecoveryStats recovery_stats() const;
  [[nodiscard]] SchedulerOutputStats output_stats() const noexcept;
  [[nodiscard]] std::size_t pending_recovery_count() const;
  [[nodiscard]] std::vector<SchedulerRecoveryRecord> recovery_records() const;

 private:
  struct ObservationState;
  struct RecoveryRecord;
  struct RecoveryDiagState;
  struct FrameWriteState;

  struct VideoFrame {
    std::vector<std::vector<std::uint8_t>> fragments;
    std::size_t next_fragment{};
    std::uint64_t enqueue_ns{};
    bool keyframe{};
    std::optional<std::uint32_t> recovery_id;
    std::uint32_t video_stream_id{};
    std::shared_ptr<FrameWriteState> observation;
  };

  [[nodiscard]] bool has_pending_output() const noexcept;
  [[nodiscard]] SchedulerQueueStatus admit_video_frame(
      bool keyframe, std::size_t incoming_bytes);
  void queue_video_frame(ScheduledVideoFrame frame);
  [[nodiscard]] std::optional<std::vector<std::uint8_t>> next_video_fragment(
      std::shared_ptr<FrameWriteState>& observation);
  void drop_unstarted_video_frames();
  void mark_queued_recovery_keyframe();
  void check_oldest_unsent_frame_age();
  void request_idr_with_id(std::uint32_t recovery_id, IdrRequestReason reason);
  void request_recovery(IdrRequestReason reason);
  void write_active();
  [[nodiscard]] std::shared_ptr<RecoveryRecord> create_recovery_record(
      IdrRequestReason reason, std::uint64_t requested_at_ns);
  void invalidate_recovery_records(bool advance_generation,
                                   bool clear_last_completion) noexcept;
  void sync_pending_request_state() noexcept;
  void attach_recovery_record(const std::shared_ptr<FrameWriteState>& frame,
                              std::optional<std::uint32_t> recovery_id);
  void rebind_recovery_record(const std::shared_ptr<FrameWriteState>& frame,
                              std::optional<std::uint32_t> recovery_id);
  void settle_queued_frame(const std::shared_ptr<FrameWriteState>& frame,
                           bool started) noexcept;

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
  std::shared_ptr<FrameWriteState> active_observation_;
  std::size_t active_offset_{};
  std::optional<SchedulerIdrRequest> idr_request_;
  std::shared_ptr<ObservationState> observation_state_;
  std::shared_ptr<RecoveryDiagState> recovery_diag_;
  mutable std::optional<SchedulerRecoveryCompletion>
      last_recovery_completion_cache_;
  std::uint32_t last_recovery_id_{};
  std::vector<std::uint32_t> started_video_streams_;
  bool stopping_{};
};

}  // namespace deskmate::protocol
