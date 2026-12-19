#include "deskmate/platform/performance_diagnostics.hpp"

#include <algorithm>
#include <sstream>

namespace deskmate::platform {

namespace {

std::uint64_t elapsed_between(std::uint64_t start_ns,
                              std::uint64_t now_ns) noexcept {
  return now_ns >= start_ns ? now_ns - start_ns : 0;
}

}  // namespace

const char* performance_stage_id(PerformanceStage stage) noexcept {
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
  return "unknown";
}

CounterWindow::CounterWindow(std::uint64_t window_ns) noexcept
    : window_ns_(window_ns) {}

CounterWindowSnapshot CounterWindow::snapshot(std::uint64_t now_ns) const
    noexcept {
  CounterWindowSnapshot out;
  out.cumulative = cumulative_;
  out.window_delta = window_delta_;
  out.last_completed_window_delta = last_completed_window_delta_;
  out.last_completed_window_elapsed_ns =
      last_completed_window_elapsed_ns_;
  out.epoch = epoch_;
  out.rollback_count = rollback_count_;
  out.window_started_ns = window_started_ns_;
  out.window_elapsed_ns = initialized_
                              ? (window_delta_ == 0
                                     ? elapsed_between(window_started_ns_, now_ns)
                                     : elapsed_between(
                                           window_coverage_started_ns_, now_ns))
                              : 0;
  out.rollback_detected = rollback_detected_;
  return out;
}

void CounterWindow::roll_if_due(std::uint64_t now_ns) noexcept {
  if (!initialized_ || window_ns_ == 0 || now_ns < window_started_ns_) {
    return;
  }
  const std::uint64_t elapsed_ns = now_ns - window_started_ns_;
  if (elapsed_ns < window_ns_) {
    return;
  }

  const std::uint64_t completed_windows = elapsed_ns / window_ns_;
  if (completed_windows < 2) {
    last_completed_window_delta_ = window_delta_;
    last_completed_window_elapsed_ns_ =
        window_delta_ == 0
            ? 0
            : elapsed_between(window_coverage_started_ns_,
                              last_observation_ns_);
  } else {
    last_completed_window_delta_ = 0;
    last_completed_window_elapsed_ns_ = 0;
  }

  window_started_ns_ += completed_windows * window_ns_;
  window_coverage_started_ns_ = window_started_ns_;
  window_delta_ = 0;
  rollback_detected_ = false;
}

CounterWindowSnapshot CounterWindow::observe(std::uint64_t cumulative,
                                             std::uint64_t now_ns) noexcept {
  if (!initialized_) {
    initialized_ = true;
    cumulative_ = cumulative;
    last_cumulative_ = cumulative;
    window_started_ns_ = now_ns;
    window_coverage_started_ns_ = now_ns;
    last_observation_ns_ = now_ns;
    window_delta_ = cumulative;
    rollback_detected_ = false;
    return snapshot(now_ns);
  }

  if (cumulative < last_cumulative_) {
    ++epoch_;
    ++rollback_count_;
    rollback_detected_ = true;
    cumulative_ = cumulative;
    last_cumulative_ = cumulative;
    window_delta_ = 0;
    last_completed_window_delta_ = 0;
    last_completed_window_elapsed_ns_ = 0;
    window_started_ns_ = now_ns;
    window_coverage_started_ns_ = now_ns;
    last_observation_ns_ = now_ns;
    return snapshot(now_ns);
  }

  const std::uint64_t previous_observation_ns = last_observation_ns_;
  const std::uint64_t delta = cumulative - last_cumulative_;
  const std::uint64_t elapsed_ns =
      now_ns >= window_started_ns_ ? now_ns - window_started_ns_ : 0;
  const bool exact_boundary =
      initialized_ && window_ns_ != 0 && now_ns >= window_started_ns_ &&
      elapsed_ns >= window_ns_ && elapsed_ns % window_ns_ == 0;
  if (exact_boundary) {
    cumulative_ = cumulative;
    last_cumulative_ = cumulative;
    if (elapsed_ns == window_ns_) {
      if (delta != 0 && window_delta_ == 0) {
        window_coverage_started_ns_ =
            std::min(window_coverage_started_ns_, previous_observation_ns);
      }
      window_delta_ += delta;
      last_completed_window_delta_ = window_delta_;
      last_completed_window_elapsed_ns_ =
          window_delta_ == 0
              ? 0
              : elapsed_between(window_coverage_started_ns_, now_ns);
    } else {
      last_completed_window_delta_ = delta;
      last_completed_window_elapsed_ns_ =
          delta == 0 ? 0 : elapsed_between(previous_observation_ns, now_ns);
    }
    last_observation_ns_ = now_ns;
    window_started_ns_ = now_ns;
    window_coverage_started_ns_ = now_ns;
    window_delta_ = 0;
    rollback_detected_ = false;
    return snapshot(now_ns);
  }

  roll_if_due(now_ns);
  if (delta != 0 && window_delta_ == 0) {
    window_coverage_started_ns_ =
        std::min(window_coverage_started_ns_, previous_observation_ns);
  }
  cumulative_ = cumulative;
  last_cumulative_ = cumulative;
  window_delta_ += delta;
  last_observation_ns_ = now_ns;
  return snapshot(now_ns);
}

CounterWindowSnapshot CounterWindow::sample(std::uint64_t now_ns) noexcept {
  CounterWindow snapshot_window = *this;
  snapshot_window.roll_if_due(now_ns);
  return snapshot_window.snapshot(now_ns);
}

void CounterWindow::reset(std::uint64_t now_ns) noexcept {
  ++epoch_;
  cumulative_ = 0;
  last_cumulative_ = 0;
  window_started_ns_ = now_ns;
  window_coverage_started_ns_ = now_ns;
  last_observation_ns_ = now_ns;
  window_delta_ = 0;
  last_completed_window_delta_ = 0;
  last_completed_window_elapsed_ns_ = 0;
  initialized_ = false;
  rollback_detected_ = false;
}

void CounterWindow::rebase(std::uint64_t cumulative,
                           std::uint64_t now_ns) noexcept {
  ++epoch_;
  cumulative_ = cumulative;
  last_cumulative_ = cumulative;
  window_started_ns_ = now_ns;
  window_coverage_started_ns_ = now_ns;
  last_observation_ns_ = now_ns;
  window_delta_ = 0;
  last_completed_window_delta_ = 0;
  last_completed_window_elapsed_ns_ = 0;
  initialized_ = true;
  rollback_detected_ = false;
}

double compute_window_fps(std::uint64_t frames,
                          std::uint64_t elapsed_ns) noexcept {
  if (frames == 0 || elapsed_ns == 0) {
    return 0.0;
  }
  return static_cast<double>(frames) * 1'000'000'000.0 /
         static_cast<double>(elapsed_ns);
}

PerformanceStageSnapshot make_performance_stage_snapshot(
    PerformanceStage stage, const CounterWindowSnapshot& counter) noexcept {
  PerformanceStageSnapshot out;
  out.stage = stage;
  out.stage_id = performance_stage_id(stage);
  out.frames = counter.cumulative;
  out.window_frames = counter.window_delta;
  out.window_elapsed_ns = counter.window_elapsed_ns;
  out.window_fps =
      compute_window_fps(counter.window_delta, counter.window_elapsed_ns);
  out.epoch = counter.epoch;
  out.rollback_count = counter.rollback_count;
  out.rollback_detected = counter.rollback_detected;
  return out;
}

const char* recovery_request_source_id(RecoveryRequestSource source) noexcept {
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

void RecoveryRequestTracker::observe_request(RecoveryRequestSource source,
                                              std::uint32_t recovery_id,
                                              std::uint64_t now_ns) {
  if (pending_.has_value() && pending_->recovery_id == recovery_id) {
    return;
  }
  if (pending_.has_value()) {
    ++snapshot_.superseded;
  }
  ++snapshot_.requests;
  switch (source) {
    case RecoveryRequestSource::PeerRequest:
      ++snapshot_.peer_requests;
      break;
    case RecoveryRequestSource::Congestion:
      ++snapshot_.congestion_requests;
      break;
    case RecoveryRequestSource::Unknown:
      break;
    default:
      ++snapshot_.client_requests;
      break;
  }
  snapshot_.last_source = recovery_request_source_id(source);
  snapshot_.pending = 1;
  snapshot_.epoch = ++epoch_;
  pending_ = PendingRequest{recovery_id, now_ns};
}

void RecoveryRequestTracker::observe_completion(std::uint32_t recovery_id,
                                                std::uint64_t now_ns) {
  if (!pending_.has_value() || pending_->recovery_id != recovery_id) {
    return;
  }
  const std::uint64_t wait_ns =
      now_ns >= pending_->requested_at_ns
          ? now_ns - pending_->requested_at_ns
          : 0;
  snapshot_.last_wait_ns = wait_ns;
  snapshot_.max_wait_ns = std::max(snapshot_.max_wait_ns, wait_ns);
  ++snapshot_.completed;
  snapshot_.pending = 0;
  pending_.reset();
}

void RecoveryRequestTracker::reset(std::uint64_t now_ns) {
  (void)now_ns;
  snapshot_ = {};
  pending_.reset();
  snapshot_.epoch = ++epoch_;
}

void RecoveryRequestTracker::reset() { reset(0); }

RecoveryRequestSnapshot RecoveryRequestTracker::snapshot() const noexcept {
  return snapshot_;
}

std::string format_performance_stage(
    const PerformanceStageSnapshot& stage) {
  std::ostringstream out;
  out << stage.stage_id << " frames=" << stage.frames
      << " win=" << stage.window_frames << "/" << stage.window_elapsed_ns
      << "ns fps=" << stage.window_fps << " epoch=" << stage.epoch;
  if (stage.rollback_detected || stage.rollback_count != 0) {
    out << " rollback=" << stage.rollback_count
        << (stage.rollback_detected ? " current" : "");
  }
  return out.str();
}

}  // namespace deskmate::platform
