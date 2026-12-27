#pragma once

#include "deskmate/byte_io.hpp"
#include "deskmate/clock.hpp"
#include "deskmate/protocol.hpp"

#include <cstddef>
#include <cstdint>
#include <memory>
#include <optional>
#include <vector>

namespace deskmate::protocol {

inline constexpr std::size_t kDefaultMaxVideoUrbs = 2;
inline constexpr std::size_t kDefaultMaxPendingVideoBytes = 512U * 1024U;
inline constexpr std::size_t kDefaultMaxPendingAudioPackets = 6;
inline constexpr std::size_t kDefaultMaxPendingLowPriorityPackets = 36;
inline constexpr std::uint64_t kDefaultMaxUnsentFrameAgeNs = 18000000ULL;
inline constexpr std::uint64_t kDefaultRecoveryRetryNs = 150000000ULL;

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
  std::optional<std::uint32_t> recovery_id{};
  std::uint32_t video_stream_id{};
};

class HostSendScheduler {
 public:
  HostSendScheduler(ByteIo& io, MonotonicClock& clock, const SendSchedulerConfig& config = {})
      : handle_(dm_host_send_scheduler_new(
                    detail::make_byte_io_vtable(io), detail::make_clock_vtable(clock),
                    {config.max_video_urbs, config.max_pending_video_bytes,
                     config.max_pending_audio_packets, config.max_oldest_unsent_frame_age_ns,
                     config.recovery_retry_ns, config.max_pending_low_priority_packets}),
                dm_host_send_scheduler_free) {}

  SchedulerQueueStatus enqueue_video_frame(const VideoFrameToSend& frame,
                                           std::size_t max_fragment_payload) {
    return static_cast<SchedulerQueueStatus>(dm_host_send_scheduler_enqueue_video(
        handle_.get(), frame.session_nonce, frame.video_stream_id, frame.seq, frame.timestamp_us,
        frame.flags, frame.recovery_id.has_value(), frame.recovery_id.value_or(0),
        cabi_detail::to_slice(frame.payload), max_fragment_payload));
  }

  void pump() { dm_host_send_scheduler_pump(handle_.get()); }
  [[nodiscard]] bool idle() const { return dm_host_send_scheduler_idle(handle_.get()); }
  [[nodiscard]] std::optional<SchedulerIdrRequest> idr_request() const {
    DmSchedulerIdrRequest request{};
    if (!dm_host_send_scheduler_idr_request(handle_.get(), &request)) {
      return std::nullopt;
    }
    return SchedulerIdrRequest{request.recovery_id, static_cast<IdrRequestReason>(request.reason),
                               request.requested_at_ns};
  }

 private:
  std::unique_ptr<DmHostSendScheduler, decltype(&dm_host_send_scheduler_free)> handle_;
};

}  // namespace deskmate::protocol
