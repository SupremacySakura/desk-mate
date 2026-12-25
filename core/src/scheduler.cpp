#include "deskmate/scheduler.hpp"

#include <algorithm>
#include <array>
#include <atomic>
#include <cstdio>
#include <cstdlib>
#include <limits>
#include <mutex>
#include <utility>

namespace deskmate::protocol {
namespace {

void trace_recovery(const char* trigger, std::uint64_t now_ns,
                    std::size_t pending_bytes, std::size_t incoming_bytes,
                    std::uint64_t age_ns, std::uint32_t peer_id) {
  static const bool enabled = std::getenv("DESKMATE_PERF_TRACE") != nullptr;
  if (!enabled) {
    return;
  }
  std::fprintf(stderr,
               "[DEBUG-dm-fps-recovery] mono_ns=%llu trigger=%s "
               "pending=%zu incoming=%zu age_ns=%llu peer_id=%u\n",
               static_cast<unsigned long long>(now_ns), trigger,
               pending_bytes, incoming_bytes,
               static_cast<unsigned long long>(age_ns),
               static_cast<unsigned>(peer_id));
}

std::size_t fragment_bytes(
    const std::vector<std::vector<std::uint8_t>>& fragments,
    std::size_t start) {
  std::size_t bytes = 0;
  for (std::size_t index = start; index < fragments.size(); ++index) {
    bytes += fragments[index].size();
  }
  return bytes;
}

std::size_t encoded_video_bytes(std::size_t payload_bytes,
                                std::size_t fragment_payload) {
  const std::size_t fragment_count =
      (payload_bytes + fragment_payload - 1) / fragment_payload;
  return payload_bytes + fragment_count * kWireHeaderSize;
}

bool mark_recovery_fragments(ScheduledVideoFrame& frame,
                             std::uint32_t recovery_id) {
  if (frame.fragments.empty()) {
    return false;
  }

  bool prefix_already_present = false;
  for (std::size_t index = 0; index < frame.fragments.size(); ++index) {
    auto& fragment = frame.fragments[index];
    const auto decoded = decode_header(fragment);
    if (!decoded) {
      return false;
    }
    Header header = decoded.value();
    if (header.type != static_cast<std::uint8_t>(MessageType::Video) ||
        header.fragment_index != index ||
        header.fragment_total != frame.fragments.size() ||
        fragment.size() != kWireHeaderSize + header.payload_len) {
      return false;
    }
    if (index == 0) {
      if ((header.flags & kFlagRecoveryIdr) != 0) {
        if (header.payload_len < 4) {
          return false;
        }
        std::uint32_t encoded_id = 0;
        for (std::size_t byte = 0; byte < 4; ++byte) {
          encoded_id |=
              static_cast<std::uint32_t>(fragment[kWireHeaderSize + byte])
              << (byte * 8U);
        }
        if (encoded_id != recovery_id) {
          return false;
        }
        prefix_already_present = true;
      }
      if (!prefix_already_present) {
        if (header.payload_len > kMaxPacketPayload - 4U) {
          return false;
        }
        header.payload_len += 4;
      }
    } else if ((header.flags & kFlagRecoveryIdr) == 0) {
      if (prefix_already_present) {
        return false;
      }
    } else if (!prefix_already_present) {
      return false;
    }
    header.flags |= kFlagRecoveryIdr;
    const auto encoded_header = encode_header(header);
    std::copy(encoded_header.begin(), encoded_header.end(), fragment.begin());
  }

  if (!prefix_already_present) {
    auto& first = frame.fragments.front();
    const std::array<std::uint8_t, 4> prefix{
        static_cast<std::uint8_t>(recovery_id & 0xFFU),
        static_cast<std::uint8_t>((recovery_id >> 8U) & 0xFFU),
        static_cast<std::uint8_t>((recovery_id >> 16U) & 0xFFU),
        static_cast<std::uint8_t>((recovery_id >> 24U) & 0xFFU)};
    first.insert(first.begin() + static_cast<std::ptrdiff_t>(kWireHeaderSize),
                 prefix.begin(), prefix.end());
  }
  return true;
}

}  // namespace

struct HostSendScheduler::ObservationState {
  mutable std::mutex clock_mutex;
  MonotonicClock* clock{nullptr};
  std::atomic<bool> active{true};
  std::atomic<std::uint64_t> video_frames_enqueued{0};
  std::atomic<std::uint64_t> video_frames_submitted{0};
  std::atomic<std::uint64_t> video_frames_completed{0};
  std::atomic<std::uint64_t> video_frames_failed{0};
  std::atomic<std::uint64_t> video_frames_dropped{0};
  std::atomic<std::uint64_t> video_bytes_enqueued{0};
  std::atomic<std::uint64_t> video_bytes_submitted{0};
  std::atomic<std::uint64_t> video_bytes_completed{0};
  std::atomic<std::uint64_t> video_bytes_partial{0};
};

struct HostSendScheduler::RecoveryRecord {
  std::uint64_t generation{1};
  std::uint64_t invalidation_epoch{1};
  std::uint64_t sequence_id{};
  std::uint32_t recovery_id{};
  IdrRequestReason reason{IdrRequestReason::Congestion};
  std::uint64_t requested_at_ns{};
  std::uint64_t first_write_at_ns{};
  std::uint64_t completed_at_ns{};
  std::uint32_t frame_refs{};
  bool has_first_write{false};
  bool has_completed{false};
  bool in_flight{false};
  bool invalidated{false};
  bool counted_active{false};
};

struct HostSendScheduler::RecoveryDiagState {
  static constexpr std::size_t kMaxActiveRecords = 64;

  mutable std::mutex mutex;
  std::uint64_t generation{1};
  std::uint64_t invalidation_epoch{1};
  std::uint64_t next_sequence_id{1};
  bool pending_request_active{false};
  std::uint32_t pending_recovery_id{};
  std::size_t live_active_records{0};
  std::shared_ptr<RecoveryRecord> current_record;
  std::vector<std::shared_ptr<RecoveryRecord>> active_records;
  std::optional<SchedulerRecoveryCompletion> last_completion;
  SchedulerRecoveryStats stats{};

  [[nodiscard]] bool is_record_valid_locked(
      const RecoveryRecord& record) const noexcept {
    return !record.invalidated && record.generation == generation &&
           record.invalidation_epoch == invalidation_epoch;
  }

  void update_record_active_locked(RecoveryRecord& record) noexcept {
    if (record.generation != generation ||
        record.invalidation_epoch != invalidation_epoch) {
      record.counted_active = false;
      return;
    }
    const bool is_pending_current =
        pending_request_active && current_record.get() == &record &&
        record.recovery_id == pending_recovery_id;
    const bool should_be_active =
        !record.invalidated && !record.has_completed &&
        (is_pending_current || record.frame_refs != 0);
    if (record.counted_active && !should_be_active) {
      record.counted_active = false;
      if (live_active_records > 0) {
        live_active_records -= 1;
      }
    } else if (!record.counted_active && should_be_active) {
      record.counted_active = true;
      live_active_records += 1;
    }
  }

  [[nodiscard]] std::shared_ptr<RecoveryRecord> find_attachable_record_locked(
      std::uint32_t recovery_id) const noexcept {
    if (current_record != nullptr &&
        current_record->recovery_id == recovery_id &&
        is_record_valid_locked(*current_record) &&
        !current_record->has_completed) {
      return current_record;
    }
    for (auto it = active_records.rbegin(); it != active_records.rend(); ++it) {
      const auto& rec = *it;
      if (rec->recovery_id == recovery_id && is_record_valid_locked(*rec) &&
          !rec->has_completed) {
        return rec;
      }
    }
    return nullptr;
  }

  std::shared_ptr<RecoveryRecord> record_request(
      std::uint32_t recovery_id, IdrRequestReason reason,
      std::uint64_t requested_at_ns) {
    auto record = std::make_shared<RecoveryRecord>();
    std::lock_guard lock(mutex);
    record->generation = generation;
    record->invalidation_epoch = invalidation_epoch;
    record->sequence_id = next_sequence_id++;
    record->recovery_id = recovery_id;
    record->reason = reason;
    record->requested_at_ns = requested_at_ns;

    stats.generation = generation;
    stats.requests += 1;
    switch (reason) {
      case IdrRequestReason::PeerRequest:
        stats.peer_requests += 1;
        break;
      case IdrRequestReason::Congestion:
        stats.congestion_requests += 1;
        break;
      case IdrRequestReason::LocalModeRecovery:
        stats.local_mode_requests += 1;
        break;
    }
    stats.has_last_request = true;
    stats.last_request_source = reason;
    stats.last_request_recovery_id = recovery_id;
    stats.last_request_sequence_id = record->sequence_id;

    auto previous_current = current_record;
    pending_request_active = true;
    pending_recovery_id = recovery_id;
    current_record = record;
    update_record_active_locked(*record);
    if (previous_current != nullptr) {
      update_record_active_locked(*previous_current);
    }
    active_records.push_back(record);
    prune_locked();
    return record;
  }

  std::shared_ptr<RecoveryRecord> attach_record(
      std::optional<std::uint32_t> recovery_id) {
    if (!recovery_id.has_value()) {
      return nullptr;
    }
    std::lock_guard lock(mutex);
    auto selected = find_attachable_record_locked(*recovery_id);
    if (selected != nullptr) {
      selected->frame_refs += 1;
      update_record_active_locked(*selected);
      stats.active_records = live_active_records;
    }
    return selected;
  }

  void rebind_record(std::shared_ptr<RecoveryRecord>& bound_record,
                     std::optional<std::uint32_t> recovery_id) noexcept {
    if (!recovery_id.has_value()) {
      return;
    }
    std::lock_guard lock(mutex);
    auto selected = find_attachable_record_locked(*recovery_id);
    if (selected == nullptr || selected == bound_record) {
      return;
    }
    if (bound_record != nullptr) {
      if (bound_record->frame_refs > 0) {
        bound_record->frame_refs -= 1;
      }
      update_record_active_locked(*bound_record);
    }
    selected->frame_refs += 1;
    update_record_active_locked(*selected);
    bound_record = std::move(selected);
    prune_locked();
  }

  void on_frame_started(const std::shared_ptr<RecoveryRecord>& record) noexcept {
    if (record == nullptr) {
      return;
    }
    std::lock_guard lock(mutex);
    if (is_record_valid_locked(*record)) {
      record->in_flight = true;
    }
  }

  void record_first_write_locked(const std::shared_ptr<RecoveryRecord>& record,
                                 std::uint64_t now_ns) noexcept {
    if (record == nullptr || !is_record_valid_locked(*record) ||
        record->has_first_write) {
      return;
    }
    record->has_first_write = true;
    record->first_write_at_ns = now_ns;
    const std::uint64_t wait_ns =
        now_ns >= record->requested_at_ns ? now_ns - record->requested_at_ns
                                          : 0;
    stats.first_writes += 1;
    stats.has_last_wait = true;
    stats.last_wait_ns = wait_ns;
    if (wait_ns > stats.max_wait_ns) {
      stats.max_wait_ns = wait_ns;
    }
    stats.last_wait_source = record->reason;
    stats.last_wait_recovery_id = record->recovery_id;
    stats.last_wait_sequence_id = record->sequence_id;
  }

  void on_first_write(const std::shared_ptr<RecoveryRecord>& record,
                      std::uint64_t now_ns) noexcept {
    if (record == nullptr) {
      return;
    }
    std::lock_guard lock(mutex);
    record_first_write_locked(record, now_ns);
  }

  void on_frame_completed_and_release(
      const std::shared_ptr<RecoveryRecord>& record,
      std::uint64_t completed_at_ns, bool has_frame_first_write,
      std::uint64_t frame_first_write_at_ns) noexcept {
    if (record == nullptr) {
      return;
    }
    std::lock_guard lock(mutex);
    if (is_record_valid_locked(*record)) {
      if (!record->has_first_write && has_frame_first_write) {
        record_first_write_locked(record, frame_first_write_at_ns);
      }
      if (!record->has_completed) {
        record->has_completed = true;
        record->completed_at_ns = completed_at_ns;
        const std::uint64_t wait_ns =
            (record->has_first_write &&
             record->first_write_at_ns >= record->requested_at_ns)
                ? record->first_write_at_ns - record->requested_at_ns
                : 0;
        stats.completed += 1;
        stats.has_last_completion = true;
        stats.last_completed_wait_ns = wait_ns;
        stats.last_completed_at_ns = completed_at_ns;
        stats.last_completed_source = record->reason;
        stats.last_completed_recovery_id = record->recovery_id;
        stats.last_completed_sequence_id = record->sequence_id;
        last_completion = SchedulerRecoveryCompletion{
            record->recovery_id,
            record->reason,
            record->requested_at_ns,
            record->first_write_at_ns,
            completed_at_ns,
            record->generation,
            record->sequence_id,
            record->has_first_write,
            true,
        };
      }
    }
    if (record->frame_refs > 0) {
      record->frame_refs -= 1;
    }
    update_record_active_locked(*record);
    prune_locked();
  }

  void release_frame_ref(
      const std::shared_ptr<RecoveryRecord>& record) noexcept {
    if (record == nullptr) {
      return;
    }
    std::lock_guard lock(mutex);
    if (record->frame_refs > 0) {
      record->frame_refs -= 1;
    }
    update_record_active_locked(*record);
    prune_locked();
  }

  void complete_external(std::uint32_t recovery_id,
                         std::uint64_t completed_at_ns) noexcept {
    std::lock_guard lock(mutex);
    if (current_record != nullptr &&
        current_record->recovery_id == recovery_id &&
        is_record_valid_locked(*current_record)) {
      if (!current_record->has_first_write) {
        record_first_write_locked(current_record, completed_at_ns);
      }
      if (!current_record->has_completed) {
        current_record->has_completed = true;
        current_record->completed_at_ns = completed_at_ns;
        const std::uint64_t wait_ns =
            (current_record->has_first_write &&
             current_record->first_write_at_ns >=
                 current_record->requested_at_ns)
                ? current_record->first_write_at_ns -
                      current_record->requested_at_ns
                : 0;
        stats.completed += 1;
        stats.has_last_completion = true;
        stats.last_completed_wait_ns = wait_ns;
        stats.last_completed_at_ns = completed_at_ns;
        stats.last_completed_source = current_record->reason;
        stats.last_completed_recovery_id = current_record->recovery_id;
        stats.last_completed_sequence_id = current_record->sequence_id;
        last_completion = SchedulerRecoveryCompletion{
            current_record->recovery_id,
            current_record->reason,
            current_record->requested_at_ns,
            current_record->first_write_at_ns,
            completed_at_ns,
            current_record->generation,
            current_record->sequence_id,
            current_record->has_first_write,
            true,
        };
      }
    }
    pending_request_active = false;
    pending_recovery_id = 0;
    if (current_record != nullptr) {
      update_record_active_locked(*current_record);
    }
    prune_locked();
  }

  void sync_pending(bool has_pending, std::uint32_t pending_id) noexcept {
    std::lock_guard lock(mutex);
    pending_request_active = has_pending;
    pending_recovery_id = pending_id;
    if (current_record != nullptr) {
      update_record_active_locked(*current_record);
    }
    prune_locked();
  }

  void invalidate(bool advance_generation,
                  bool clear_last_completion) noexcept {
    std::lock_guard lock(mutex);
    invalidation_epoch += 1;
    for (auto& record : active_records) {
      record->invalidated = true;
      record->counted_active = false;
    }
    if (current_record != nullptr) {
      current_record->invalidated = true;
      current_record->counted_active = false;
    }
    active_records.clear();
    current_record.reset();
    pending_request_active = false;
    pending_recovery_id = 0;
    live_active_records = 0;
    if (clear_last_completion) {
      last_completion.reset();
    }
    if (advance_generation) {
      generation += 1;
      stats = SchedulerRecoveryStats{};
      stats.generation = generation;
    } else {
      stats.active_records = 0;
    }
  }

  void prune_locked() noexcept {
    for (auto it = active_records.begin(); it != active_records.end();) {
      const auto& record = *it;
      update_record_active_locked(*record);
      if (record->counted_active) {
        ++it;
      } else {
        it = active_records.erase(it);
      }
    }
    while (active_records.size() > kMaxActiveRecords) {
      auto victim = active_records.begin();
      if (pending_request_active && *victim == current_record &&
          active_records.size() > 1) {
        ++victim;
      }
      active_records.erase(victim);
    }
    if (current_record != nullptr &&
        (!pending_request_active || !is_record_valid_locked(*current_record) ||
         current_record->has_completed) &&
        current_record->frame_refs == 0) {
      update_record_active_locked(*current_record);
      current_record.reset();
    }
    stats.active_records = live_active_records;
  }

  [[nodiscard]] SchedulerRecoveryStats snapshot_stats() const {
    std::lock_guard lock(mutex);
    return stats;
  }

  [[nodiscard]] std::optional<SchedulerRecoveryCompletion>
  snapshot_last_completion() const {
    std::lock_guard lock(mutex);
    return last_completion;
  }

  [[nodiscard]] std::size_t active_record_count() const {
    std::lock_guard lock(mutex);
    return live_active_records;
  }

  [[nodiscard]] std::vector<SchedulerRecoveryRecord> snapshot_records() const {
    std::vector<SchedulerRecoveryRecord> out;
    std::lock_guard lock(mutex);
    out.reserve(active_records.size());
    for (const auto& record : active_records) {
      out.push_back(SchedulerRecoveryRecord{
          record->recovery_id,
          record->reason,
          record->requested_at_ns,
          record->first_write_at_ns,
          record->in_flight,
          record->generation,
          record->sequence_id,
          record->has_first_write,
      });
    }
    return out;
  }
};

struct HostSendScheduler::FrameWriteState {
  std::shared_ptr<ObservationState> observation;
  std::shared_ptr<RecoveryDiagState> diag;
  std::shared_ptr<RecoveryRecord> recovery;
  std::uint64_t total_bytes{0};
  std::atomic<std::uint64_t> submitted_bytes{0};
  std::atomic<std::uint64_t> completed_bytes{0};
  std::atomic<std::uint64_t> first_write_at_ns{0};
  std::atomic<bool> has_first_write{false};
  std::atomic<std::uint64_t> last_completion_at_ns{0};
  std::atomic<bool> has_last_completion{false};
  std::atomic<bool> started{false};
  std::atomic<bool> submission_finished{false};
  std::atomic<bool> failed{false};
  std::atomic<bool> settled{false};
  std::atomic<bool> recovery_ref_released{false};

  ~FrameWriteState() { release_recovery_ref(); }

  [[nodiscard]] std::uint64_t current_time_ns() const noexcept {
    if (observation == nullptr) {
      return 0;
    }
    std::lock_guard lock(observation->clock_mutex);
    if (!observation->active.load(std::memory_order_acquire) ||
        observation->clock == nullptr) {
      return 0;
    }
    return observation->clock->now_ns();
  }

  void release_recovery_ref() noexcept {
    if (recovery != nullptr && diag != nullptr &&
        !recovery_ref_released.exchange(true, std::memory_order_acq_rel)) {
      diag->release_frame_ref(recovery);
    }
  }

  void complete_recovery_ref(std::uint64_t completed_at_ns) noexcept {
    if (recovery != nullptr && diag != nullptr &&
        !recovery_ref_released.exchange(true, std::memory_order_acq_rel)) {
      diag->on_frame_completed_and_release(
          recovery, completed_at_ns,
          has_first_write.load(std::memory_order_acquire),
          first_write_at_ns.load(std::memory_order_acquire));
    }
  }

  void settle_failed() noexcept {
    failed.store(true, std::memory_order_release);
    if (!settled.exchange(true, std::memory_order_acq_rel)) {
      observation->video_frames_failed.fetch_add(
          1, std::memory_order_relaxed);
    }
    release_recovery_ref();
  }

  void settle_dropped() noexcept {
    if (!settled.exchange(true, std::memory_order_acq_rel)) {
      observation->video_frames_dropped.fetch_add(
          1, std::memory_order_relaxed);
    }
    release_recovery_ref();
  }

  void maybe_complete(std::uint64_t now_ns) noexcept {
    if (total_bytes == 0 ||
        !submission_finished.load(std::memory_order_acquire) ||
        failed.load(std::memory_order_acquire) ||
        completed_bytes.load(std::memory_order_acquire) != total_bytes) {
      return;
    }
    if (settled.exchange(true, std::memory_order_acq_rel)) {
      return;
    }
    observation->video_frames_completed.fetch_add(
        1, std::memory_order_relaxed);
    observation->video_bytes_completed.fetch_add(
        total_bytes, std::memory_order_relaxed);
    const std::uint64_t completed_at =
        has_last_completion.load(std::memory_order_acquire)
            ? last_completion_at_ns.load(std::memory_order_acquire)
            : now_ns;
    complete_recovery_ref(completed_at);
  }

  void on_submitted(std::size_t bytes) noexcept {
    if (bytes == 0) {
      return;
    }
    observation->video_bytes_submitted.fetch_add(
        bytes, std::memory_order_relaxed);
    const std::uint64_t previous =
        submitted_bytes.fetch_add(bytes, std::memory_order_acq_rel);
    if (!started.exchange(true, std::memory_order_acq_rel)) {
      observation->video_frames_submitted.fetch_add(
          1, std::memory_order_relaxed);
      if (diag != nullptr && recovery != nullptr) {
        diag->on_frame_started(recovery);
      }
    }
    if (previous + bytes >= total_bytes) {
      submission_finished.store(true, std::memory_order_release);
      maybe_complete(current_time_ns());
    }
  }

  void on_completion(WriteCompletion completion,
                     std::uint64_t now_ns) noexcept {
    const std::uint64_t remaining =
        total_bytes > completed_bytes.load(std::memory_order_acquire)
            ? total_bytes - completed_bytes.load(std::memory_order_acquire)
            : 0;
    const std::uint64_t bytes =
        std::min<std::uint64_t>(completion.completed_bytes, remaining);
    if (bytes != 0) {
      std::uint64_t current = completed_bytes.load(std::memory_order_acquire);
      for (;;) {
        const std::uint64_t available =
            total_bytes > current ? total_bytes - current : 0;
        const std::uint64_t add = std::min(bytes, available);
        if (add == 0 ||
            completed_bytes.compare_exchange_weak(
                current, current + add, std::memory_order_acq_rel)) {
          break;
        }
      }
    }
    const bool complete_write =
        completion.status == IoStatus::Ok &&
        completion.requested_bytes == completion.completed_bytes;
    if (complete_write && bytes != 0) {
      if (!has_first_write.exchange(true, std::memory_order_acq_rel)) {
        first_write_at_ns.store(now_ns, std::memory_order_release);
      }
      if (diag != nullptr && recovery != nullptr) {
        diag->on_first_write(recovery, now_ns);
      }
      if (!has_last_completion.exchange(true, std::memory_order_acq_rel)) {
        last_completion_at_ns.store(now_ns, std::memory_order_release);
      } else {
        std::uint64_t previous =
            last_completion_at_ns.load(std::memory_order_acquire);
        while (now_ns > previous) {
          if (last_completion_at_ns.compare_exchange_weak(
                  previous, now_ns, std::memory_order_acq_rel)) {
            break;
          }
        }
      }
    }
    if (!complete_write) {
      if (bytes != 0) {
        observation->video_bytes_partial.fetch_add(
            bytes, std::memory_order_relaxed);
      }
      settle_failed();
      return;
    }
    maybe_complete(now_ns);
  }

  void adjust_total_bytes(std::uint64_t new_total) noexcept {
    if (new_total <= total_bytes) {
      return;
    }
    const std::uint64_t delta = new_total - total_bytes;
    total_bytes = new_total;
    observation->video_bytes_enqueued.fetch_add(
        delta, std::memory_order_relaxed);
  }
};

HostSendScheduler::HostSendScheduler(ByteIo& io, MonotonicClock& clock,
                                     SendSchedulerConfig config)
    : io_(io),
      clock_(clock),
      config_(config),
      observation_state_(std::make_shared<ObservationState>()),
      recovery_diag_(std::make_shared<RecoveryDiagState>()) {
  observation_state_->clock = &clock_;
}

HostSendScheduler::~HostSendScheduler() {
  if (observation_state_ != nullptr) {
    std::lock_guard lock(observation_state_->clock_mutex);
    observation_state_->active.store(false, std::memory_order_release);
    observation_state_->clock = nullptr;
  }
  if (recovery_diag_ != nullptr) {
    recovery_diag_->invalidate(/*advance_generation=*/false,
                               /*clear_last_completion=*/false);
  }
}

void HostSendScheduler::enqueue_priority(std::vector<std::uint8_t> packet) {
  if (stopping_ || packet.empty()) {
    return;
  }
  priority_.push_back(std::move(packet));
}

void HostSendScheduler::enqueue_audio_packet(std::vector<std::uint8_t> packet) {
  if (stopping_ || packet.empty()) {
    return;
  }
  const std::size_t max_packets =
      std::max<std::size_t>(1U, config_.max_pending_audio_packets);
  while (audio_.size() >= max_packets) {
    audio_.pop_front();
  }
  audio_.push_back(std::move(packet));
}

void HostSendScheduler::enqueue_low_priority(std::vector<std::uint8_t> packet) {
  if (stopping_ || packet.empty()) {
    return;
  }
  const std::size_t max_packets =
      std::max<std::size_t>(1U, config_.max_pending_low_priority_packets);
  while (low_priority_.size() >= max_packets) {
    low_priority_.pop_front();
  }
  low_priority_.push_back(std::move(packet));
}

SchedulerQueueStatus HostSendScheduler::enqueue_video_frame(
    std::vector<std::vector<std::uint8_t>> fragments) {
  ScheduledVideoFrame frame;
  frame.fragments = std::move(fragments);
  return enqueue_video_frame(std::move(frame));
}

SchedulerQueueStatus HostSendScheduler::enqueue_video_frame(
    ScheduledVideoFrame frame) {
  if (stopping_) {
    return SchedulerQueueStatus::Stopped;
  }
  if (frame.fragments.empty()) {
    return SchedulerQueueStatus::InvalidArgument;
  }

  if (frame.keyframe && idr_request_.has_value() && frame.recovery_id.has_value() &&
      *frame.recovery_id != idr_request_->recovery_id) {
    return SchedulerQueueStatus::InvalidArgument;
  }

  const std::size_t incoming_bytes = fragment_bytes(frame.fragments, 0);
  const SchedulerQueueStatus admitted =
      admit_video_frame(frame.keyframe, incoming_bytes);
  if (admitted != SchedulerQueueStatus::Queued) {
    return admitted;
  }

  if (idr_request_.has_value() && frame.keyframe) {
    if (frame.recovery_id.has_value() &&
        *frame.recovery_id != idr_request_->recovery_id) {
      return SchedulerQueueStatus::InvalidArgument;
    }
    frame.recovery_id = idr_request_->recovery_id;
    if (!mark_recovery_fragments(frame, idr_request_->recovery_id)) {
      return SchedulerQueueStatus::InvalidArgument;
    }
  }

  queue_video_frame(std::move(frame));
  return SchedulerQueueStatus::Queued;
}

SchedulerQueueStatus HostSendScheduler::enqueue_video_frame(
    VideoFrameToSend frame, std::size_t fragment_payload) {
  if (stopping_) {
    return SchedulerQueueStatus::Stopped;
  }
  if (frame.payload.empty() || fragment_payload == 0) {
    return SchedulerQueueStatus::InvalidArgument;
  }
  const bool keyframe = (frame.flags & kFlagKeyFrame) != 0;
  if (keyframe && idr_request_.has_value() && frame.recovery_id.has_value() &&
      *frame.recovery_id != idr_request_->recovery_id) {
    return SchedulerQueueStatus::InvalidArgument;
  }
  const bool carries_recovery =
      keyframe && (idr_request_.has_value() || frame.recovery_id.has_value());
  const std::size_t recovery_prefix = carries_recovery ? 4U : 0U;
  const SchedulerQueueStatus admitted = admit_video_frame(
      keyframe, encoded_video_bytes(frame.payload.size() + recovery_prefix,
                                    fragment_payload));
  if (admitted != SchedulerQueueStatus::Queued) {
    return admitted;
  }

  if (idr_request_.has_value() && keyframe) {
    if (frame.recovery_id.has_value() &&
        *frame.recovery_id != idr_request_->recovery_id) {
      return SchedulerQueueStatus::InvalidArgument;
    }
    frame.flags |= kFlagRecoveryIdr;
    frame.recovery_id = idr_request_->recovery_id;
  }
  auto fragments =
      encode_video_fragments(frame, fragment_payload);
  if (!fragments) {
    return SchedulerQueueStatus::InvalidArgument;
  }

  ScheduledVideoFrame scheduled;
  scheduled.fragments = std::move(fragments.value());
  scheduled.keyframe = keyframe;
  scheduled.recovery_id = frame.recovery_id;
  scheduled.video_stream_id = frame.video_stream_id;
  queue_video_frame(std::move(scheduled));
  return SchedulerQueueStatus::Queued;
}

SchedulerQueueStatus HostSendScheduler::admit_video_frame(
    bool keyframe, std::size_t incoming_bytes) {
  if (idr_request_.has_value() && !keyframe) {
    return SchedulerQueueStatus::IdrRequired;
  }
  const auto pending_bytes = pending_video_bytes();
  if (pending_bytes + incoming_bytes > config_.max_pending_video_bytes) {
    if (!idr_request_.has_value()) {
      trace_recovery("queue_bytes", clock_.now_ns(), pending_bytes,
                     incoming_bytes, 0, 0);
    }
    drop_unstarted_video_frames();
    request_recovery(IdrRequestReason::Congestion);
    if (!keyframe) {
      return SchedulerQueueStatus::IdrRequired;
    }
  }
  return SchedulerQueueStatus::Queued;
}

void HostSendScheduler::queue_video_frame(ScheduledVideoFrame frame) {
  auto state = std::make_shared<FrameWriteState>();
  state->observation = observation_state_;
  state->diag = recovery_diag_;
  state->total_bytes = fragment_bytes(frame.fragments, 0);
  observation_state_->video_frames_enqueued.fetch_add(
      1, std::memory_order_relaxed);
  observation_state_->video_bytes_enqueued.fetch_add(
      state->total_bytes, std::memory_order_relaxed);
  attach_recovery_record(state, frame.recovery_id);

  VideoFrame queued;
  queued.fragments = std::move(frame.fragments);
  queued.enqueue_ns = clock_.now_ns();
  queued.keyframe = frame.keyframe;
  queued.recovery_id = frame.recovery_id;
  queued.video_stream_id = frame.video_stream_id;
  queued.observation = std::move(state);
  video_.push_back(std::move(queued));
}

void HostSendScheduler::request_idr_with_id(std::uint32_t recovery_id,
                                            IdrRequestReason reason) {
  if (stopping_ || recovery_id == 0) {
    return;
  }
  const bool pending_is_explicit_id =
      idr_request_.has_value() &&
      (idr_request_->reason == IdrRequestReason::PeerRequest ||
       idr_request_->reason == IdrRequestReason::LocalModeRecovery);
  if ((pending_is_explicit_id && idr_request_->recovery_id == recovery_id) ||
      active_recovery_id_ == recovery_id ||
      std::any_of(video_.begin(), video_.end(), [recovery_id](const auto& frame) {
        return frame.next_fragment > 0 &&
               frame.next_fragment < frame.fragments.size() &&
               frame.recovery_id == recovery_id;
      })) {
    return;
  }
  const auto now = clock_.now_ns();
  trace_recovery(reason == IdrRequestReason::LocalModeRecovery
                     ? "local_mode_recovery"
                     : "peer_request",
                 now, 0, 0, 0, recovery_id);
  last_recovery_id_ = std::max(last_recovery_id_, recovery_id);
  idr_request_ = SchedulerIdrRequest{recovery_id, reason, now};
  (void)create_recovery_record(reason, now);
  drop_unstarted_video_frames();
  mark_queued_recovery_keyframe();
  sync_pending_request_state();
}

void HostSendScheduler::request_idr_from_peer(std::uint32_t recovery_id) {
  request_idr_with_id(recovery_id, IdrRequestReason::PeerRequest);
}

void HostSendScheduler::request_idr_local_mode_recovery() {
  if (stopping_) {
    return;
  }
  std::uint32_t next_low = (last_recovery_id_ & 0x7FFFFFFFU) + 1U;
  if (next_low == 0U || next_low == 0x80000000U) {
    next_low = 1U;
  }
  request_idr_with_id(0x80000000U | next_low,
                      IdrRequestReason::LocalModeRecovery);
}

void HostSendScheduler::request_idr_local_mode_recovery(
    std::uint32_t recovery_id) {
  request_idr_with_id(recovery_id, IdrRequestReason::LocalModeRecovery);
}

bool HostSendScheduler::acknowledge_external_idr(std::uint32_t recovery_id) {
  if (stopping_ || recovery_id == 0 || !idr_request_.has_value() ||
      idr_request_->recovery_id != recovery_id) {
    return false;
  }
  const auto now = clock_.now_ns();
  idr_request_.reset();
  if (recovery_diag_ != nullptr) {
    recovery_diag_->complete_external(recovery_id, now);
  }
  return true;
}

void HostSendScheduler::pump() {
  pump_priority();
  if (stopping_ || active_.has_value()) {
    return;
  }

  while (!audio_.empty()) {
    active_ = std::move(audio_.front());
    audio_.pop_front();
    active_is_video_ = false;
    active_offset_ = 0;
    write_active();
    if (stopping_ || active_.has_value()) {
      return;
    }
  }

  check_oldest_unsent_frame_age();
  std::size_t submitted = 0;
  while (submitted < config_.max_video_urbs) {
    std::shared_ptr<FrameWriteState> observation;
    auto fragment = next_video_fragment(observation);
    if (!fragment.has_value()) {
      break;
    }
    active_ = std::move(*fragment);
    active_is_video_ = true;
    active_observation_ = std::move(observation);
    active_offset_ = 0;
    ++submitted;
    write_active();
    if (active_.has_value()) {
      return;
    }
  }

  if (!stopping_ && !active_.has_value() && !idr_request_.has_value() &&
      priority_.empty() && audio_.empty() && video_.empty() &&
      !low_priority_.empty()) {
    active_ = std::move(low_priority_.front());
    low_priority_.pop_front();
    active_is_video_ = false;
    active_offset_ = 0;
    write_active();
  }
}

void HostSendScheduler::pump_priority() {
  if (stopping_) {
    for (auto& frame : video_) {
      settle_queued_frame(frame.observation, frame.next_fragment > 0);
    }
    priority_.clear();
    audio_.clear();
    video_.clear();
    low_priority_.clear();
    if (active_is_video_) {
      settle_queued_frame(active_observation_, true);
    }
    active_.reset();
    active_is_video_ = false;
    active_observation_.reset();
    active_offset_ = 0;
    invalidate_recovery_records(/*advance_generation=*/false,
                                /*clear_last_completion=*/false);
    return;
  }

  if (active_.has_value()) {
    write_active();
    if (active_.has_value()) {
      return;
    }
  }

  while (!priority_.empty()) {
    active_ = std::move(priority_.front());
    priority_.pop_front();
    active_is_video_ = false;
    active_offset_ = 0;
    write_active();
    if (active_.has_value()) {
      return;
    }
  }
}

void HostSendScheduler::discard_pending_video_frames() noexcept {
  for (auto& frame : video_) {
    settle_queued_frame(frame.observation, frame.next_fragment > 0);
  }
  video_.clear();
  invalidate_recovery_records(/*advance_generation=*/false,
                              /*clear_last_completion=*/false);
}

void HostSendScheduler::discard_pending_audio_packets() noexcept {
  audio_.clear();
}

void HostSendScheduler::discard_pending_low_priority_packets() noexcept {
  low_priority_.clear();
}

void HostSendScheduler::discard_unstarted_video_frames() noexcept {
  auto frame = video_.begin();
  while (frame != video_.end()) {
    if (frame->next_fragment == 0) {
      settle_queued_frame(frame->observation, false);
      frame = video_.erase(frame);
    } else {
      ++frame;
    }
  }
  sync_pending_request_state();
}

void HostSendScheduler::clear_started_video_streams() noexcept {
  started_video_streams_.clear();
  invalidate_recovery_records(/*advance_generation=*/true,
                              /*clear_last_completion=*/true);
}

void HostSendScheduler::begin_stopping() noexcept {
  stopping_ = true;
  for (auto& frame : video_) {
    settle_queued_frame(frame.observation, frame.next_fragment > 0);
  }
  if (active_is_video_) {
    settle_queued_frame(active_observation_, true);
  }
  priority_.clear();
  audio_.clear();
  video_.clear();
  low_priority_.clear();
  active_.reset();
  active_is_video_ = false;
  active_recovery_id_.reset();
  active_observation_.reset();
  active_offset_ = 0;
  idr_request_.reset();
  invalidate_recovery_records(/*advance_generation=*/false,
                              /*clear_last_completion=*/false);
  started_video_streams_.clear();
}

bool HostSendScheduler::has_started_video_stream(
    std::uint32_t video_stream_id) const noexcept {
  return std::find(started_video_streams_.begin(),
                   started_video_streams_.end(),
                   video_stream_id) != started_video_streams_.end();
}

bool HostSendScheduler::idle() const noexcept {
  return priority_.empty() && audio_.empty() && video_.empty() &&
         low_priority_.empty() && !active_.has_value();
}

std::size_t HostSendScheduler::pending_video_bytes() const noexcept {
  std::size_t bytes = 0;
  for (const VideoFrame& frame : video_) {
    bytes += fragment_bytes(frame.fragments, frame.next_fragment);
  }
  if (active_.has_value() && active_is_video_) {
    bytes += active_->size() - active_offset_;
  }
  return bytes;
}

void HostSendScheduler::drop_unstarted_video_frames() {
  std::optional<std::size_t> keep_index;
  for (std::size_t index = video_.size(); index > 0; --index) {
    const VideoFrame& frame = video_[index - 1];
    if (frame.next_fragment == 0 && frame.keyframe) {
      keep_index = index - 1;
      break;
    }
  }

  auto frame = video_.begin();
  std::size_t index = 0;
  while (frame != video_.end()) {
    const bool keep = frame->next_fragment != 0 ||
                      (keep_index.has_value() && index == *keep_index);
    if (keep) {
      ++frame;
      ++index;
      continue;
    }
    settle_queued_frame(frame->observation, frame->next_fragment > 0);
    frame = video_.erase(frame);
    if (keep_index.has_value() && index < *keep_index) {
      --*keep_index;
    }
  }
  sync_pending_request_state();
}

void HostSendScheduler::mark_queued_recovery_keyframe() {
  if (!idr_request_.has_value()) {
    return;
  }

  auto keyframe = video_.end();
  for (auto frame = video_.begin(); frame != video_.end(); ++frame) {
    if (frame->next_fragment == 0 && frame->keyframe) {
      keyframe = frame;
    }
  }
  if (keyframe == video_.end()) {
    return;
  }

  const std::uint32_t recovery_id = idr_request_->recovery_id;
  if ((keyframe->recovery_id.has_value() &&
       *keyframe->recovery_id != recovery_id)) {
    settle_queued_frame(keyframe->observation, false);
    video_.erase(keyframe);
    sync_pending_request_state();
    return;
  }

  const std::uint64_t previous_bytes =
      keyframe->observation != nullptr ? keyframe->observation->total_bytes
                                       : 0;
  ScheduledVideoFrame marked{
      .fragments = keyframe->fragments,
      .keyframe = true,
      .recovery_id = recovery_id,
  };
  if (!mark_recovery_fragments(marked, recovery_id)) {
    settle_queued_frame(keyframe->observation, false);
    video_.erase(keyframe);
    sync_pending_request_state();
    return;
  }
  keyframe->fragments = std::move(marked.fragments);
  keyframe->recovery_id = marked.recovery_id;
  if (keyframe->observation != nullptr) {
    const std::uint64_t new_bytes =
        fragment_bytes(keyframe->fragments, 0);
    if (new_bytes > previous_bytes) {
      keyframe->observation->adjust_total_bytes(new_bytes);
    }
    rebind_recovery_record(keyframe->observation, recovery_id);
  }
}

void HostSendScheduler::check_oldest_unsent_frame_age() {
  const std::uint64_t now = clock_.now_ns();
  const auto oldest = std::find_if(
      video_.begin(), video_.end(),
      [](const VideoFrame& frame) { return frame.next_fragment == 0; });
  if (oldest == video_.end()) {
    return;
  }
  if (now < oldest->enqueue_ns ||
      now - oldest->enqueue_ns < config_.max_oldest_unsent_frame_age_ns) {
    return;
  }
  if (!idr_request_.has_value()) {
    trace_recovery("queue_age", now, 0, 0, now - oldest->enqueue_ns, 0);
  }
  drop_unstarted_video_frames();
  request_recovery(IdrRequestReason::Congestion);
}

void HostSendScheduler::request_recovery(IdrRequestReason reason) {
  if (idr_request_.has_value()) {
    return;
  }
  ++last_recovery_id_;
  if (last_recovery_id_ == 0) {
    ++last_recovery_id_;
  }
  const std::uint64_t now_ns = clock_.now_ns();
  idr_request_ = SchedulerIdrRequest{last_recovery_id_, reason, now_ns};
  (void)create_recovery_record(reason, now_ns);
  drop_unstarted_video_frames();
  mark_queued_recovery_keyframe();
  sync_pending_request_state();
}

bool HostSendScheduler::has_pending_output() const noexcept {
  return !priority_.empty() || !audio_.empty() || !video_.empty() ||
         !low_priority_.empty() || active_.has_value();
}

std::optional<std::vector<std::uint8_t>>
HostSendScheduler::next_video_fragment(
    std::shared_ptr<FrameWriteState>& observation) {
  while (!video_.empty()) {
    VideoFrame& frame = video_.front();
    if (frame.next_fragment < frame.fragments.size()) {
      if (frame.next_fragment == 0) {
        if (std::find(started_video_streams_.begin(),
                      started_video_streams_.end(),
                      frame.video_stream_id) ==
            started_video_streams_.end()) {
          started_video_streams_.push_back(frame.video_stream_id);
        }
      }
      if (frame.next_fragment == 0 && frame.keyframe &&
          frame.recovery_id.has_value() && idr_request_.has_value() &&
          idr_request_->recovery_id == *frame.recovery_id) {
        idr_request_.reset();
        sync_pending_request_state();
      }
      active_recovery_id_ = frame.recovery_id;
      observation = frame.observation;
      auto fragment = std::move(frame.fragments[frame.next_fragment++]);
      if (frame.next_fragment >= frame.fragments.size()) {
        video_.pop_front();
      }
      return fragment;
    }
    video_.pop_front();
  }
  return std::nullopt;
}

std::shared_ptr<HostSendScheduler::RecoveryRecord>
HostSendScheduler::create_recovery_record(IdrRequestReason reason,
                                          std::uint64_t requested_at_ns) {
  const std::uint32_t recovery_id =
      idr_request_.has_value() ? idr_request_->recovery_id : 0;
  return recovery_diag_->record_request(recovery_id, reason, requested_at_ns);
}

void HostSendScheduler::attach_recovery_record(
    const std::shared_ptr<FrameWriteState>& frame,
    std::optional<std::uint32_t> recovery_id) {
  if (frame == nullptr || !recovery_id.has_value() ||
      frame->recovery != nullptr) {
    return;
  }
  frame->recovery = recovery_diag_->attach_record(recovery_id);
}

void HostSendScheduler::rebind_recovery_record(
    const std::shared_ptr<FrameWriteState>& frame,
    std::optional<std::uint32_t> recovery_id) {
  if (frame == nullptr || !recovery_id.has_value() ||
      frame->started.load(std::memory_order_acquire) ||
      frame->recovery_ref_released.load(std::memory_order_acquire)) {
    return;
  }
  recovery_diag_->rebind_record(frame->recovery, recovery_id);
}

void HostSendScheduler::invalidate_recovery_records(
    bool advance_generation, bool clear_last_completion) noexcept {
  if (recovery_diag_ != nullptr) {
    recovery_diag_->invalidate(advance_generation, clear_last_completion);
  }
}

void HostSendScheduler::sync_pending_request_state() noexcept {
  if (recovery_diag_ == nullptr) {
    return;
  }
  const bool has_pending = idr_request_.has_value() && !stopping_;
  const std::uint32_t pending_id =
      has_pending ? idr_request_->recovery_id : 0U;
  recovery_diag_->sync_pending(has_pending, pending_id);
}

void HostSendScheduler::settle_queued_frame(
    const std::shared_ptr<FrameWriteState>& frame, bool started) noexcept {
  if (frame == nullptr) {
    return;
  }
  if (started) {
    frame->settle_failed();
  } else {
    frame->settle_dropped();
  }
}

const std::optional<SchedulerRecoveryCompletion>&
HostSendScheduler::last_recovery_completion() const {
  last_recovery_completion_cache_ = recovery_diag_->snapshot_last_completion();
  return last_recovery_completion_cache_;
}

SchedulerRecoveryStats HostSendScheduler::recovery_stats() const {
  return recovery_diag_->snapshot_stats();
}

SchedulerOutputStats HostSendScheduler::output_stats() const noexcept {
  SchedulerOutputStats stats;
  if (observation_state_ == nullptr) {
    return stats;
  }
  stats.video_frames_enqueued = observation_state_->video_frames_enqueued.load(
      std::memory_order_relaxed);
  stats.video_frames_submitted = observation_state_->video_frames_submitted.load(
      std::memory_order_relaxed);
  stats.video_frames_completed = observation_state_->video_frames_completed.load(
      std::memory_order_relaxed);
  stats.video_frames_failed = observation_state_->video_frames_failed.load(
      std::memory_order_relaxed);
  stats.video_frames_dropped = observation_state_->video_frames_dropped.load(
      std::memory_order_relaxed);
  stats.video_bytes_enqueued = observation_state_->video_bytes_enqueued.load(
      std::memory_order_relaxed);
  stats.video_bytes_submitted = observation_state_->video_bytes_submitted.load(
      std::memory_order_relaxed);
  stats.video_bytes_completed = observation_state_->video_bytes_completed.load(
      std::memory_order_relaxed);
  stats.video_bytes_partial = observation_state_->video_bytes_partial.load(
      std::memory_order_relaxed);
  return stats;
}

std::size_t HostSendScheduler::pending_recovery_count() const {
  return recovery_diag_->active_record_count();
}

std::vector<SchedulerRecoveryRecord> HostSendScheduler::recovery_records()
    const {
  return recovery_diag_->snapshot_records();
}

void HostSendScheduler::write_active() {
  while (active_.has_value()) {
    const std::span<const std::uint8_t> remaining(
        active_->data() + active_offset_, active_->size() - active_offset_);
    std::shared_ptr<FrameWriteState> observation = active_observation_;
    const IoResult result =
        active_is_video_ && observation != nullptr
            ? io_.write_with_completion(
                  remaining,
                  [observation](WriteCompletion completion) {
                    observation->on_completion(
                        completion, observation->current_time_ns());
                  })
            : io_.write(remaining);
    if (result.status == IoStatus::WouldBlock) {
      return;
    }
    if (result.status != IoStatus::Ok || result.bytes == 0 ||
        result.bytes > remaining.size()) {
      if (active_is_video_ && active_observation_ != nullptr) {
        active_observation_->settle_failed();
      }
      begin_stopping();
      return;
    }
    if (active_is_video_ && active_observation_ != nullptr) {
      active_observation_->on_submitted(result.bytes);
    }
    active_offset_ += result.bytes;
    if (active_offset_ == active_->size()) {
      active_.reset();
      active_is_video_ = false;
      active_recovery_id_.reset();
      active_observation_.reset();
      active_offset_ = 0;
      return;
    }
  }
}

}  // namespace deskmate::protocol
