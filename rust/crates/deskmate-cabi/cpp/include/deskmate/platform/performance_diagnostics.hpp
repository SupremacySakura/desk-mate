#pragma once

#include "deskmate/detail/cabi_helpers.hpp"

#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>

namespace deskmate::platform {

inline constexpr std::uint64_t kDefaultPerformanceWindowNs = 5000000000ULL;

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

[[nodiscard]] inline const char* performance_stage_id(
    PerformanceStage stage) noexcept {
  switch (stage) {
    case PerformanceStage::Capture:
      return "capture";
    case PerformanceStage::Encode:
      return "encode";
    case PerformanceStage::HostSend:
      return "host_send";
    case PerformanceStage::LanUdp:
      return "lan_udp";
    case PerformanceStage::LanTcp:
      return "lan_tcp";
    case PerformanceStage::ClientReceive:
      return "client_receive";
    case PerformanceStage::ClientSubmit:
      return "client_submit";
    case PerformanceStage::ClientRender:
      return "client_render";
  }
  return "capture";
}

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

namespace detail {
[[nodiscard]] inline CounterWindowSnapshot from_c_cw(
    DmCounterWindowSnapshot s) noexcept {
  return CounterWindowSnapshot{s.cumulative, s.window_delta,
                               s.last_completed_window_delta, s.epoch,
                               s.rollback_count, s.window_started_ns,
                               s.window_elapsed_ns,
                               s.last_completed_window_elapsed_ns,
                               s.rollback_detected};
}
}  // namespace detail

class CounterWindow {
 public:
  explicit CounterWindow(
      std::uint64_t window_ns = kDefaultPerformanceWindowNs) noexcept
      : handle_(dm_platform_counter_window_new(window_ns)) {}
  ~CounterWindow() { dm_platform_counter_window_free(handle_); }
  CounterWindow(const CounterWindow&) = delete;
  CounterWindow& operator=(const CounterWindow&) = delete;

  CounterWindowSnapshot observe(std::uint64_t cumulative,
                                std::uint64_t now_ns) noexcept {
    return detail::from_c_cw(
        dm_platform_counter_window_observe(handle_, cumulative, now_ns));
  }
  CounterWindowSnapshot sample(std::uint64_t now_ns) noexcept {
    return detail::from_c_cw(
        dm_platform_counter_window_sample(handle_, now_ns));
  }
  void reset(std::uint64_t now_ns) noexcept {
    dm_platform_counter_window_reset(handle_, now_ns);
  }
  void rebase(std::uint64_t cumulative, std::uint64_t now_ns) noexcept {
    dm_platform_counter_window_rebase(handle_, cumulative, now_ns);
  }

 private:
  DmCounterWindow* handle_{nullptr};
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

[[nodiscard]] inline PerformanceStageSnapshot make_performance_stage_snapshot(
    PerformanceStage stage, const CounterWindowSnapshot& counter) noexcept {
  const DmCounterWindowSnapshot c{counter.cumulative,
                                  counter.window_delta,
                                  counter.last_completed_window_delta,
                                  counter.epoch,
                                  counter.rollback_count,
                                  counter.window_started_ns,
                                  counter.window_elapsed_ns,
                                  counter.last_completed_window_elapsed_ns,
                                  counter.rollback_detected};
  DmPerformanceStageSnapshot out{};
  (void)dm_platform_make_performance_stage_snapshot(
      static_cast<std::uint8_t>(stage), &c, &out);
  return PerformanceStageSnapshot{static_cast<PerformanceStage>(out.stage),
                                  cabi_detail::to_string(out.stage_id),
                                  out.frames,
                                  out.window_frames,
                                  out.window_elapsed_ns,
                                  out.window_fps,
                                  out.epoch,
                                  out.rollback_count,
                                  out.rollback_detected};
}

[[nodiscard]] inline double compute_window_fps(
    std::uint64_t frames, std::uint64_t elapsed_ns) noexcept {
  return dm_platform_compute_window_fps(frames, elapsed_ns);
}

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

[[nodiscard]] inline const char* recovery_request_source_id(
    RecoveryRequestSource source) noexcept {
  switch (source) {
    case RecoveryRequestSource::Unknown:
      return "unknown";
    case RecoveryRequestSource::PeerRequest:
      return "peer_request";
    case RecoveryRequestSource::Congestion:
      return "congestion";
    case RecoveryRequestSource::FirstFrame:
      return "first_frame";
    case RecoveryRequestSource::QueueOverflow:
      return "queue_overflow";
    case RecoveryRequestSource::InputFailure:
      return "input_failure";
    case RecoveryRequestSource::RenderStall:
      return "render_stall";
    case RecoveryRequestSource::ForegroundResume:
      return "foreground_resume";
    case RecoveryRequestSource::DecoderError:
      return "decoder_error";
    case RecoveryRequestSource::StreamChange:
      return "stream_change";
  }
  return "unknown";
}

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

class RecoveryRequestTracker {
 public:
  RecoveryRequestTracker() : handle_(dm_platform_recovery_tracker_new()) {}
  ~RecoveryRequestTracker() { dm_platform_recovery_tracker_free(handle_); }
  RecoveryRequestTracker(const RecoveryRequestTracker&) = delete;
  RecoveryRequestTracker& operator=(const RecoveryRequestTracker&) = delete;

  void observe_request(RecoveryRequestSource source, std::uint32_t recovery_id,
                       std::uint64_t now_ns) {
    dm_platform_recovery_tracker_observe_request(
        handle_, static_cast<std::uint8_t>(source), recovery_id, now_ns);
  }
  void observe_completion(std::uint32_t recovery_id, std::uint64_t now_ns) {
    dm_platform_recovery_tracker_observe_completion(handle_, recovery_id,
                                                    now_ns);
  }
  void reset(std::uint64_t now_ns) {
    dm_platform_recovery_tracker_reset(handle_, true, now_ns);
  }
  void reset() { dm_platform_recovery_tracker_reset(handle_, false, 0); }
  [[nodiscard]] RecoveryRequestSnapshot snapshot() const noexcept {
    RecoveryRequestSnapshot out{};
    auto cb = [](void* ctx, const DmRecoveryRequestSnapshot* s) {
      auto* d = static_cast<RecoveryRequestSnapshot*>(ctx);
      d->requests = s->requests;
      d->peer_requests = s->peer_requests;
      d->congestion_requests = s->congestion_requests;
      d->client_requests = s->client_requests;
      d->completed = s->completed;
      d->superseded = s->superseded;
      d->pending = s->pending;
      d->last_wait_ns = s->last_wait_ns;
      d->max_wait_ns = s->max_wait_ns;
      d->epoch = s->epoch;
      d->last_source = cabi_detail::to_string(s->last_source);
    };
    dm_platform_recovery_tracker_snapshot(handle_, &out, cb);
    return out;
  }

 private:
  DmRecoveryRequestTracker* handle_{nullptr};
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

[[nodiscard]] inline std::string format_performance_stage(
    const PerformanceStageSnapshot& stage) {
  const DmPerformanceStageSnapshot c{
      static_cast<std::uint8_t>(stage.stage),
      cabi_detail::to_slice(stage.stage_id),
      stage.frames,
      stage.window_frames,
      stage.window_elapsed_ns,
      stage.window_fps,
      stage.epoch,
      stage.rollback_count,
      stage.rollback_detected};
  cabi_detail::OwnedBytesGuard out;
  (void)dm_platform_format_performance_stage(&c, &out.buf);
  return out.to_string();
}

inline constexpr std::size_t kDefaultFrameIntervalWindowCapacity = 256;

struct StagedPerformanceSnapshot {
  std::optional<double> target_refresh_hz{};
  std::optional<double> capture_new_fps{};
  std::optional<double> capture_idle_repeat_fps{};
  std::optional<double> encode_fps{};
  std::optional<double> send_fps{};
  std::optional<double> receive_fps{};
  std::optional<double> decode_output_fps{};
  std::optional<double> render_commit_fps{};
  std::optional<double> system_present_fps{};
  std::optional<double> active_frame_interval_p95_ms{};
  std::optional<double> active_frame_interval_p99_ms{};
  std::optional<double> static_frame_interval_p95_ms{};
  std::optional<double> static_frame_interval_p99_ms{};
  std::optional<double> user_bitrate_cap_mbps{};
  std::optional<double> encoder_target_mbps{};
  std::optional<double> source_bitrate_mbps{};
  std::optional<double> wire_bitrate_mbps{};
  bool wire_includes_fec{false};
  std::optional<std::uint32_t> send_queue_depth{};
  std::optional<double> send_queue_wait_ms{};
  std::optional<double> link_rtt_ms{};
  std::optional<double> encode_ms{};
  std::optional<double> decode_ms{};
  std::optional<std::uint64_t> packets_lost{};
  std::optional<std::uint64_t> packets_total{};
  std::uint64_t video_stream_id{0};
  std::uint64_t session_generation{0};
  std::uint64_t sample_window_ms{0};
  std::uint64_t sample_count{0};
  bool is_idle_paced{false};
  bool is_video_mode{true};
};

[[nodiscard]] inline std::optional<double> compute_loss_pct(
    std::uint64_t lost, std::uint64_t total) noexcept {
  double pct = 0.0;
  if (!dm_platform_compute_loss_pct(lost, total, &pct)) {
    return std::nullopt;
  }
  return pct;
}

[[nodiscard]] inline std::optional<double> compute_loss_pct(
    std::optional<std::uint64_t> lost,
    std::optional<std::uint64_t> total) noexcept {
  if (!lost.has_value() || !total.has_value()) {
    return std::nullopt;
  }
  return compute_loss_pct(*lost, *total);
}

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

class FrameIntervalWindow {
 public:
  explicit FrameIntervalWindow(
      std::size_t capacity = kDefaultFrameIntervalWindowCapacity)
      : handle_(dm_platform_frame_interval_window_new(capacity)) {}
  ~FrameIntervalWindow() { dm_platform_frame_interval_window_free(handle_); }
  FrameIntervalWindow(const FrameIntervalWindow&) = delete;
  FrameIntervalWindow& operator=(const FrameIntervalWindow&) = delete;

  void reset(std::uint64_t video_stream_id = 0,
             std::uint64_t session_generation = 0,
             std::string_view device_id = {}) {
    dm_platform_frame_interval_window_reset(
        handle_, video_stream_id, session_generation,
        cabi_detail::to_slice(device_id));
  }
  bool sync_stream(std::uint64_t video_stream_id,
                   std::uint64_t session_generation,
                   std::string_view device_id = {}) {
    return dm_platform_frame_interval_window_sync_stream(
        handle_, video_stream_id, session_generation,
        cabi_detail::to_slice(device_id));
  }
  void record_frame(std::uint64_t timestamp_ns, bool is_static_frame) noexcept {
    dm_platform_frame_interval_window_record_frame(handle_, timestamp_ns,
                                                   is_static_frame);
  }
  void record_frame_for_stream(std::uint64_t timestamp_ns, bool is_static_frame,
                               std::uint64_t video_stream_id,
                               std::uint64_t session_generation,
                               std::string_view device_id = {}) {
    (void)sync_stream(video_stream_id, session_generation, device_id);
    record_frame(timestamp_ns, is_static_frame);
  }
  void record_interval_ms(double interval_ms, bool is_static_frame) noexcept {
    dm_platform_frame_interval_window_record_interval_ms(handle_, interval_ms,
                                                         is_static_frame);
  }
  [[nodiscard]] std::optional<double> active_p95_ms() const {
    return get_pct(0);
  }
  [[nodiscard]] std::optional<double> active_p99_ms() const {
    return get_pct(1);
  }
  [[nodiscard]] std::optional<double> static_p95_ms() const {
    return get_pct(2);
  }
  [[nodiscard]] std::optional<double> static_p99_ms() const {
    return get_pct(3);
  }
  [[nodiscard]] std::size_t active_sample_count() const noexcept {
    std::size_t a = 0;
    dm_platform_frame_interval_window_counts(handle_, &a, nullptr, nullptr,
                                             nullptr, nullptr, nullptr);
    return a;
  }
  [[nodiscard]] std::size_t static_sample_count() const noexcept {
    std::size_t s = 0;
    dm_platform_frame_interval_window_counts(handle_, nullptr, &s, nullptr,
                                             nullptr, nullptr, nullptr);
    return s;
  }
  [[nodiscard]] std::size_t total_sample_count() const noexcept {
    std::size_t a = 0, s = 0;
    dm_platform_frame_interval_window_counts(handle_, &a, &s, nullptr, nullptr,
                                             nullptr, nullptr);
    return a + s;
  }
  [[nodiscard]] std::size_t capacity() const noexcept {
    std::size_t c = 0;
    dm_platform_frame_interval_window_counts(handle_, nullptr, nullptr, &c,
                                             nullptr, nullptr, nullptr);
    return c;
  }
  [[nodiscard]] std::uint64_t video_stream_id() const noexcept {
    std::uint64_t v = 0;
    dm_platform_frame_interval_window_counts(handle_, nullptr, nullptr, nullptr,
                                             &v, nullptr, nullptr);
    return v;
  }
  [[nodiscard]] std::uint64_t session_generation() const noexcept {
    std::uint64_t g = 0;
    dm_platform_frame_interval_window_counts(handle_, nullptr, nullptr, nullptr,
                                             nullptr, &g, nullptr);
    return g;
  }
  [[nodiscard]] const std::string& device_id() const noexcept {
    cabi_detail::OwnedBytesGuard id;
    dm_platform_frame_interval_window_counts(handle_, nullptr, nullptr, nullptr,
                                             nullptr, nullptr, &id.buf);
    device_id_cache_ = id.to_string();
    return device_id_cache_;
  }
  void apply_to(StagedPerformanceSnapshot& snapshot) const {
    snapshot.active_frame_interval_p95_ms = active_p95_ms();
    snapshot.active_frame_interval_p99_ms = active_p99_ms();
    snapshot.static_frame_interval_p95_ms = static_p95_ms();
    snapshot.static_frame_interval_p99_ms = static_p99_ms();
    snapshot.video_stream_id = video_stream_id();
    snapshot.session_generation = session_generation();
    snapshot.sample_count = static_cast<std::uint64_t>(total_sample_count());
  }

 private:
  [[nodiscard]] std::optional<double> get_pct(int idx) const {
    bool ha = false, hb = false, hc = false, hd = false;
    double a = 0.0, b = 0.0, c = 0.0, d = 0.0;
    dm_platform_frame_interval_window_percentiles(handle_, &ha, &a, &hb, &b,
                                                  &hc, &c, &hd, &d);
    switch (idx) {
      case 0:
        return ha ? std::optional<double>(a) : std::nullopt;
      case 1:
        return hb ? std::optional<double>(b) : std::nullopt;
      case 2:
        return hc ? std::optional<double>(c) : std::nullopt;
      default:
        return hd ? std::optional<double>(d) : std::nullopt;
    }
  }

  DmFrameIntervalWindow* handle_{nullptr};
  mutable std::string device_id_cache_;
};

}  // namespace deskmate::platform
