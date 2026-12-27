#pragma once

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace deskmate::platform {

inline constexpr std::uint64_t kDefaultPerformanceWindowNs = 5'000'000'000ULL;

enum class PerformanceStage : std::uint8_t {
  Capture = 0,
  Encode = 1,
  HostSend = 2,
  LanUdp = 3,
  LanTcp = 4,
  ClientReceive = 5,
  ClientSubmit = 6,
  ClientRender = 7,
};

[[nodiscard]] const char* performance_stage_id(PerformanceStage stage) noexcept;

struct CounterWindowSnapshot {
  std::uint64_t cumulative{0};
  std::uint64_t window_delta{0};
  std::uint64_t last_completed_window_delta{0};
  std::uint64_t epoch{0};
  std::uint64_t rollback_count{0};
  std::uint64_t window_started_ns{0};
  std::uint64_t window_elapsed_ns{0};
  std::uint64_t last_completed_window_elapsed_ns{0};
  bool rollback_detected{false};
};

// Fixed-window delta tracker for cumulative counters. A counter decrease is
// treated as a producer reset: it is never underflowed or folded into a delta,
// and it advances epoch so consumers can discard stale baselines.
class CounterWindow {
 public:
  explicit CounterWindow(
      std::uint64_t window_ns = kDefaultPerformanceWindowNs) noexcept;

  CounterWindowSnapshot observe(std::uint64_t cumulative,
                                std::uint64_t now_ns) noexcept;
  CounterWindowSnapshot sample(std::uint64_t now_ns) noexcept;
  void reset(std::uint64_t now_ns) noexcept;
  void rebase(std::uint64_t cumulative, std::uint64_t now_ns) noexcept;

 private:
  void roll_if_due(std::uint64_t now_ns) noexcept;
  [[nodiscard]] CounterWindowSnapshot snapshot(std::uint64_t now_ns) const
      noexcept;

  std::uint64_t window_ns_{kDefaultPerformanceWindowNs};
  std::uint64_t cumulative_{0};
  std::uint64_t last_cumulative_{0};
  std::uint64_t window_started_ns_{0};
  std::uint64_t window_coverage_started_ns_{0};
  std::uint64_t last_observation_ns_{0};
  std::uint64_t window_delta_{0};
  std::uint64_t last_completed_window_delta_{0};
  std::uint64_t last_completed_window_elapsed_ns_{0};
  std::uint64_t epoch_{0};
  std::uint64_t rollback_count_{0};
  bool initialized_{false};
  bool rollback_detected_{false};
};

struct PerformanceStageSnapshot {
  PerformanceStage stage{PerformanceStage::Capture};
  std::string stage_id{"capture"};
  std::uint64_t frames{0};
  std::uint64_t window_frames{0};
  std::uint64_t window_elapsed_ns{0};
  double window_fps{0.0};
  std::uint64_t epoch{0};
  std::uint64_t rollback_count{0};
  bool rollback_detected{false};
};

[[nodiscard]] PerformanceStageSnapshot make_performance_stage_snapshot(
    PerformanceStage stage, const CounterWindowSnapshot& counter) noexcept;

[[nodiscard]] double compute_window_fps(std::uint64_t frames,
                                        std::uint64_t elapsed_ns) noexcept;

enum class RecoveryRequestSource : std::uint8_t {
  Unknown = 0,
  PeerRequest = 1,
  Congestion = 2,
  FirstFrame = 3,
  QueueOverflow = 4,
  InputFailure = 5,
  RenderStall = 6,
  ForegroundResume = 7,
  DecoderError = 8,
  StreamChange = 9,
};

[[nodiscard]] const char* recovery_request_source_id(
    RecoveryRequestSource source) noexcept;

struct RecoveryRequestSnapshot {
  std::uint64_t requests{0};
  std::uint64_t peer_requests{0};
  std::uint64_t congestion_requests{0};
  std::uint64_t client_requests{0};
  std::uint64_t completed{0};
  std::uint64_t superseded{0};
  std::uint64_t pending{0};
  std::uint64_t last_wait_ns{0};
  std::uint64_t max_wait_ns{0};
  std::uint64_t epoch{0};
  std::string last_source{"none"};
};

// Tracks IDR/recovery requests without affecting request throttling or
// scheduling. A new request replaces the single pending recovery id, matching
// the host/device recovery protocol's current generation semantics.
class RecoveryRequestTracker {
 public:
  void observe_request(RecoveryRequestSource source, std::uint32_t recovery_id,
                       std::uint64_t now_ns);
  void observe_completion(std::uint32_t recovery_id, std::uint64_t now_ns);
  void reset(std::uint64_t now_ns);
  void reset();
  [[nodiscard]] RecoveryRequestSnapshot snapshot() const noexcept;

 private:
  struct PendingRequest {
    std::uint32_t recovery_id{0};
    std::uint64_t requested_at_ns{0};
  };

  RecoveryRequestSnapshot snapshot_{};
  std::optional<PendingRequest> pending_;
  std::uint64_t epoch_{0};
};

struct RecentDisconnect {
  bool valid{false};
  std::string reason{};
  std::uint64_t generation{0};
  std::uint64_t link_id{0};
  std::uint64_t at_unix_ms{0};
};

struct ReconnectTiming {
  std::uint64_t attempts{0};
  std::uint64_t completed{0};
  std::uint64_t last_duration_ms{0};
  std::uint64_t max_duration_ms{0};
  std::string last_source{};
};

struct PerformanceDiagnosticSummary {
  std::uint64_t stream_id{0};
  std::uint64_t generation{0};
  PerformanceStageSnapshot capture{};
  PerformanceStageSnapshot encode{};
  PerformanceStageSnapshot host_send{};
  PerformanceStageSnapshot client_receive{};
  PerformanceStageSnapshot client_submit{};
  PerformanceStageSnapshot client_render{};
  std::uint64_t udp_bytes{0};
  std::uint64_t udp_data_bytes{0};
  std::uint64_t udp_fec_bytes{0};
  std::uint64_t tcp_video_bytes{0};
  std::uint64_t tcp_fallback_frames{0};
  std::uint64_t tcp_total_bytes{0};
  RecoveryRequestSnapshot recovery{};
  RecentDisconnect last_disconnect{};
  ReconnectTiming reconnect{};
};

[[nodiscard]] std::string format_performance_stage(
    const PerformanceStageSnapshot& stage);

// --- Staged Performance Diagnostics (v2.5.0 / T27 / D01) ---

inline constexpr std::size_t kDefaultFrameIntervalWindowCapacity = 256;

// Independent staged snapshot where every optional metric distinguishes
// uncollected/missing (std::nullopt) from an explicit measured zero (0.0 / 0).
struct StagedPerformanceSnapshot {
  std::optional<double> target_refresh_hz{};

  // Independent frame-rate stages (never alias one stage onto another).
  std::optional<double> capture_new_fps{};
  std::optional<double> capture_idle_repeat_fps{};
  std::optional<double> encode_fps{};
  std::optional<double> send_fps{};
  std::optional<double> receive_fps{};
  std::optional<double> decode_output_fps{};
  std::optional<double> render_commit_fps{};
  std::optional<double> system_present_fps{};

  // Separate nearest-rank frame interval percentiles for active vs static.
  std::optional<double> active_frame_interval_p95_ms{};
  std::optional<double> active_frame_interval_p99_ms{};
  std::optional<double> static_frame_interval_p95_ms{};
  std::optional<double> static_frame_interval_p99_ms{};

  // Bitrate breakdown (Mbps).
  std::optional<double> user_bitrate_cap_mbps{};
  std::optional<double> encoder_target_mbps{};
  std::optional<double> source_bitrate_mbps{};
  std::optional<double> wire_bitrate_mbps{};
  bool wire_includes_fec{false};

  // Queueing & per-stage latency (ms).
  std::optional<std::uint32_t> send_queue_depth{};
  std::optional<double> send_queue_wait_ms{};
  std::optional<double> link_rtt_ms{};
  std::optional<double> encode_ms{};
  std::optional<double> decode_ms{};

  // Loss ratio numerator/denominator (missing denominator => nullopt loss %).
  std::optional<std::uint64_t> packets_lost{};
  std::optional<std::uint64_t> packets_total{};

  // Stream / window provenance & mode flags.
  std::uint64_t video_stream_id{0};
  std::uint64_t session_generation{0};
  std::uint64_t sample_window_ms{0};
  std::uint64_t sample_count{0};
  bool is_idle_paced{false};
  bool is_video_mode{true};
};

// Returns packet loss percentage in [0.0, 100.0], or std::nullopt when there
// is no valid denominator (total == 0).
[[nodiscard]] inline std::optional<double> compute_loss_pct(
    std::uint64_t lost, std::uint64_t total) noexcept {
  if (total == 0) {
    return std::nullopt;
  }
  const std::uint64_t clamped_lost = std::min(lost, total);
  return (static_cast<double>(clamped_lost) * 100.0) /
         static_cast<double>(total);
}

[[nodiscard]] inline std::optional<double> compute_loss_pct(
    std::optional<std::uint64_t> lost,
    std::optional<std::uint64_t> total) noexcept {
  if (!lost.has_value() || !total.has_value()) {
    return std::nullopt;
  }
  return compute_loss_pct(*lost, *total);
}

// Labels presentation evidence without conflating render commit or RTT with
// verified optical display presentation.
[[nodiscard]] inline const char* staged_presentation_label(
    const StagedPerformanceSnapshot& snapshot) noexcept {
  if (snapshot.system_present_fps.has_value()) {
    return "system_presented";
  }
  if (snapshot.render_commit_fps.has_value()) {
    return "render_committed";
  }
  return "unconfirmed";
}

// Bounded monotonic ring buffer computing nearest-rank P95 & P99 separately
// for active vs static frame intervals. Clears cleanly on stream generation
// or device switch.
class FrameIntervalWindow {
 public:
  explicit FrameIntervalWindow(
      std::size_t capacity = kDefaultFrameIntervalWindowCapacity)
      : capacity_(capacity > 0 ? capacity : 1) {
    active_ring_.assign(capacity_, 0.0);
    static_ring_.assign(capacity_, 0.0);
  }

  void reset(std::uint64_t video_stream_id = 0,
             std::uint64_t session_generation = 0,
             std::string_view device_id = {}) {
    active_head_ = 0;
    active_count_ = 0;
    static_head_ = 0;
    static_count_ = 0;
    has_last_timestamp_ = false;
    last_timestamp_ns_ = 0;
    video_stream_id_ = video_stream_id;
    session_generation_ = session_generation;
    device_id_.assign(device_id.data(), device_id.size());
  }

  // Clears accumulated samples if stream id, session generation, or device id
  // changed. Returns true when a reset occurred.
  bool sync_stream(std::uint64_t video_stream_id,
                   std::uint64_t session_generation,
                   std::string_view device_id = {}) {
    if (video_stream_id_ != video_stream_id ||
        session_generation_ != session_generation ||
        device_id_ != device_id) {
      reset(video_stream_id, session_generation, device_id);
      return true;
    }
    return false;
  }

  // Records a monotonic frame timestamp in nanoseconds. Non-monotonic jumps
  // reset the baseline without inserting negative or bogus intervals.
  void record_frame(std::uint64_t timestamp_ns, bool is_static_frame) noexcept {
    if (!has_last_timestamp_) {
      has_last_timestamp_ = true;
      last_timestamp_ns_ = timestamp_ns;
      return;
    }
    if (timestamp_ns < last_timestamp_ns_) {
      last_timestamp_ns_ = timestamp_ns;
      return;
    }
    if (timestamp_ns == last_timestamp_ns_) {
      return;
    }
    const double interval_ms =
        static_cast<double>(timestamp_ns - last_timestamp_ns_) / 1'000'000.0;
    last_timestamp_ns_ = timestamp_ns;
    push_interval(interval_ms, is_static_frame);
  }

  void record_frame_for_stream(std::uint64_t timestamp_ns, bool is_static_frame,
                               std::uint64_t video_stream_id,
                               std::uint64_t session_generation,
                               std::string_view device_id = {}) {
    (void)sync_stream(video_stream_id, session_generation, device_id);
    record_frame(timestamp_ns, is_static_frame);
  }

  void record_interval_ms(double interval_ms, bool is_static_frame) noexcept {
    if (!std::isfinite(interval_ms) || interval_ms <= 0.0) {
      return;
    }
    push_interval(interval_ms, is_static_frame);
  }

  [[nodiscard]] std::optional<double> active_p95_ms() const {
    return nearest_rank_percentile(active_ring_, active_count_, 95.0);
  }
  [[nodiscard]] std::optional<double> active_p99_ms() const {
    return nearest_rank_percentile(active_ring_, active_count_, 99.0);
  }
  [[nodiscard]] std::optional<double> static_p95_ms() const {
    return nearest_rank_percentile(static_ring_, static_count_, 95.0);
  }
  [[nodiscard]] std::optional<double> static_p99_ms() const {
    return nearest_rank_percentile(static_ring_, static_count_, 99.0);
  }

  [[nodiscard]] std::size_t active_sample_count() const noexcept {
    return active_count_;
  }
  [[nodiscard]] std::size_t static_sample_count() const noexcept {
    return static_count_;
  }
  [[nodiscard]] std::size_t total_sample_count() const noexcept {
    return active_count_ + static_count_;
  }
  [[nodiscard]] std::size_t capacity() const noexcept { return capacity_; }
  [[nodiscard]] std::uint64_t video_stream_id() const noexcept {
    return video_stream_id_;
  }
  [[nodiscard]] std::uint64_t session_generation() const noexcept {
    return session_generation_;
  }
  [[nodiscard]] const std::string& device_id() const noexcept {
    return device_id_;
  }

  void apply_to(StagedPerformanceSnapshot& snapshot) const {
    snapshot.active_frame_interval_p95_ms = active_p95_ms();
    snapshot.active_frame_interval_p99_ms = active_p99_ms();
    snapshot.static_frame_interval_p95_ms = static_p95_ms();
    snapshot.static_frame_interval_p99_ms = static_p99_ms();
    snapshot.video_stream_id = video_stream_id_;
    snapshot.session_generation = session_generation_;
    snapshot.sample_count = static_cast<std::uint64_t>(total_sample_count());
  }

 private:
  void push_interval(double interval_ms, bool is_static_frame) noexcept {
    auto& ring = is_static_frame ? static_ring_ : active_ring_;
    auto& head = is_static_frame ? static_head_ : active_head_;
    auto& count = is_static_frame ? static_count_ : active_count_;
    ring[head] = interval_ms;
    head = (head + 1) % capacity_;
    if (count < capacity_) {
      ++count;
    }
  }

  [[nodiscard]] static std::optional<double> nearest_rank_percentile(
      const std::vector<double>& ring, std::size_t count, double pct) {
    if (count == 0) {
      return std::nullopt;
    }
    std::vector<double> sorted(ring.begin(),
                               ring.begin() + static_cast<std::ptrdiff_t>(count));
    std::sort(sorted.begin(), sorted.end());
    const double raw_rank =
        std::ceil((pct / 100.0) * static_cast<double>(count));
    const std::size_t rank = std::clamp<std::size_t>(
        static_cast<std::size_t>(raw_rank), 1, count);
    return sorted[rank - 1];
  }

  std::size_t capacity_{kDefaultFrameIntervalWindowCapacity};
  std::vector<double> active_ring_;
  std::size_t active_head_{0};
  std::size_t active_count_{0};
  std::vector<double> static_ring_;
  std::size_t static_head_{0};
  std::size_t static_count_{0};
  bool has_last_timestamp_{false};
  std::uint64_t last_timestamp_ns_{0};
  std::uint64_t video_stream_id_{0};
  std::uint64_t session_generation_{0};
  std::string device_id_{};
};

}  // namespace deskmate::platform
