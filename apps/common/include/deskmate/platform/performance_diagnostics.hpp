#pragma once

#include <cstdint>
#include <optional>
#include <string>
#include <string_view>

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

}  // namespace deskmate::platform
