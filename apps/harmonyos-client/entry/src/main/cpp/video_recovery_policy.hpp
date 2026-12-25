#pragma once

#include "deskmate/platform/performance_diagnostics.hpp"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <optional>
#include <utility>

namespace deskmate::device {

inline constexpr std::size_t kVideoMaxQueuedFrames = 48;
inline constexpr std::int64_t kVideoMinIdrRequestIntervalNs = 2'000'000'000LL;
inline constexpr std::int64_t kLanRenderStallTimeoutMs = 1500;
inline constexpr std::int64_t kLanWaitingKeyframeEscalationMs = 2200;
inline constexpr std::int64_t kLanIdrResponseWindowMs = 800;
inline constexpr std::int64_t kLanKeyframeDecodeGraceMs = 300;
inline constexpr std::int64_t kDisplayRenderDeadTimeoutMs = 4000;
inline constexpr std::int64_t kDisplayLocalRecoveryGraceMs = 2500;

enum class IdrRequestResult : std::uint8_t {
    Accepted = 0,            // New RequestIdr queued by DeviceSession (SessionCommandStatus::Ok)
    Duplicate = 1,           // DeviceRecoveryGate already active & retrying (SessionCommandStatus::Duplicate)
    InvalidState = 2,        // Session not Streaming / paused / no stream (SessionCommandStatus::InvalidState)
    Throttled = 3,           // Suppressed by shared 2s new-request throttle
    SuppressedInFlight = 4,  // Same in-flight protocol recovery cycle already active; local request_idr skipped
};

enum class VideoPushDecision : std::uint8_t {
    Enqueue = 0,
    DropWaitingKeyframe = 1,
    DropOverflow = 2,
};

struct VideoPushOutcome {
    VideoPushDecision decision = VideoPushDecision::Enqueue;
    bool clear_stale_queue = false;
    std::uint64_t stale_dropped = 0;
};

struct VideoQueueRecoveryStats {
    std::uint64_t frames_received = 0;
    std::uint64_t frames_dropped_waiting_keyframe = 0;
    std::uint64_t frames_dropped_superseded = 0;
    std::uint64_t frames_submitted = 0;
    std::uint64_t frames_rendered = 0;
    std::uint64_t idr_requests_emitted = 0;
    bool waiting_for_keyframe = false;
    bool deferred_idr_pending = false;
};

// Pure state machine for VideoDecoder queue overflow, keyframe-wait dropping,
// 2s IDR cooldown with deferred re-issuance, cancellation on recovery, and
// IDR storm prevention.
class VideoQueueRecoveryPolicy {
public:
    void Reset(bool initial_waiting_for_keyframe = false,
               std::int64_t initial_idr_request_ns = 0,
               bool lan_mode = true,
               platform::RecoveryRequestSource initial_source =
                   platform::RecoveryRequestSource::FirstFrame)
    {
        stats_ = VideoQueueRecoveryStats{};
        stats_.waiting_for_keyframe = initial_waiting_for_keyframe;
        lan_mode_ = lan_mode;
        last_idr_request_ns_ = lan_mode ? initial_idr_request_ns : 0;
        idr_request_ready_ = false;
        if (initial_waiting_for_keyframe) {
            pending_idr_source_ = initial_source;
        } else {
            pending_idr_source_.reset();
        }
    }

    void SyncThrottleAnchor(std::int64_t anchor_ns)
    {
        if (lan_mode_ && anchor_ns > 0) {
            last_idr_request_ns_ = anchor_ns;
        }
    }

    // Re-enter keyframe-wait state without clearing cumulative push counters.
    void EnterWaitingForKeyframe(
        std::int64_t now_ns,
        platform::RecoveryRequestSource source =
            platform::RecoveryRequestSource::InputFailure)
    {
        stats_.waiting_for_keyframe = true;
        if (!pending_idr_source_.has_value()) {
            pending_idr_source_ = source;
        }
        if (lan_mode_) {
            ScheduleOrEmitIdrLocked(now_ns);
        } else if (last_idr_request_ns_ == 0 ||
                   now_ns - last_idr_request_ns_ >= kVideoMinIdrRequestIntervalNs) {
            last_idr_request_ns_ = now_ns;
            idr_request_ready_ = true;
        }
    }

    VideoPushOutcome OnPush(std::size_t queued_size, std::int64_t now_ns,
                            bool keyframe)
    {
        VideoPushOutcome out{};
        ++stats_.frames_received;
        if (keyframe) {
            stats_.waiting_for_keyframe = false;
            pending_idr_source_.reset();
            if (lan_mode_) {
                // Keyframe recovery arrived on LAN: cancel any scheduled or
                // unconsumed IDR request so we never trigger a redundant IDR
                // after recovery already completed.
                stats_.deferred_idr_pending = false;
                idr_request_ready_ = false;
            }
            if (queued_size > 0) {
                out.clear_stale_queue = true;
                out.stale_dropped = queued_size;
                stats_.frames_dropped_superseded += queued_size;
            }
            ++stats_.frames_submitted;
            out.decision = VideoPushDecision::Enqueue;
            return out;
        }
        if (stats_.waiting_for_keyframe) {
            ++stats_.frames_dropped_waiting_keyframe;
            // Waiting P-frames must never overwrite the original recovery source.
            if (lan_mode_) {
                ScheduleOrEmitIdrLocked(now_ns);
            }
            out.decision = VideoPushDecision::DropWaitingKeyframe;
            return out;
        }
        if (queued_size >= kVideoMaxQueuedFrames) {
            stats_.waiting_for_keyframe = true;
            ++stats_.frames_dropped_waiting_keyframe;
            pending_idr_source_ = platform::RecoveryRequestSource::QueueOverflow;
            if (lan_mode_) {
                ScheduleOrEmitIdrLocked(now_ns);
            } else if (last_idr_request_ns_ == 0 ||
                       now_ns - last_idr_request_ns_ >= kVideoMinIdrRequestIntervalNs) {
                // Baseline 77f25b3 USB behavior: stamp cooldown at overflow
                // time and arm a single consumable request.
                last_idr_request_ns_ = now_ns;
                idr_request_ready_ = true;
            }
            out.decision = VideoPushDecision::DropOverflow;
            return out;
        }
        ++stats_.frames_submitted;
        out.decision = VideoPushDecision::Enqueue;
        return out;
    }

    bool HasPendingKeyframeRequest(std::int64_t now_ns,
                                   std::int64_t external_last_idr_ns = 0) const
    {
        if (!lan_mode_) {
            return idr_request_ready_;
        }
        if (!idr_request_ready_ && !stats_.waiting_for_keyframe) {
            return false;
        }
        return CooldownElapsed(now_ns, external_last_idr_ns);
    }

    platform::RecoveryRequestSource PendingKeyframeRequestSource() const noexcept
    {
        return pending_idr_source_.value_or(
            platform::RecoveryRequestSource::FirstFrame);
    }

    std::optional<platform::RecoveryRequestSource> pending_idr_source() const noexcept
    {
        return pending_idr_source_;
    }

    void CompleteKeyframeRequest(
        std::int64_t now_ns, IdrRequestResult result,
        std::optional<platform::RecoveryRequestSource> source = std::nullopt)
    {
        if (source.has_value() && stats_.waiting_for_keyframe) {
            pending_idr_source_ = *source;
        }
        switch (result) {
            case IdrRequestResult::Accepted:
                last_idr_request_ns_ = now_ns;
                idr_request_ready_ = false;
                stats_.deferred_idr_pending = false;
                ++stats_.idr_requests_emitted;
                break;
            case IdrRequestResult::Duplicate:
            case IdrRequestResult::SuppressedInFlight:
                // Protocol recovery gate is already active and running its own
                // 150ms retries. Do not count as a newly queued request or
                // overwrite the accepted-request throttle timestamp, and clear
                // deferred_idr_pending so stall escalation still fires once the
                // single bounded response window expires.
                idr_request_ready_ = false;
                stats_.deferred_idr_pending = false;
                break;
            case IdrRequestResult::InvalidState:
                // Session is not streaming (e.g., paused/reconfiguring). Keep
                // waiting state intact without consuming the throttle window.
                break;
            case IdrRequestResult::Throttled:
                idr_request_ready_ = false;
                if (stats_.waiting_for_keyframe) {
                    stats_.deferred_idr_pending = true;
                }
                break;
        }
    }

    // Legacy single-step API preserved for USB DrainVideo().
    bool ConsumeKeyframeRequest(std::int64_t now_ns)
    {
        if (!lan_mode_) {
            if (!idr_request_ready_) {
                return false;
            }
            idr_request_ready_ = false;
            ++stats_.idr_requests_emitted;
            return true;
        }
        if (!HasPendingKeyframeRequest(now_ns)) {
            return false;
        }
        CompleteKeyframeRequest(now_ns, IdrRequestResult::Accepted);
        return true;
    }

    void OnFrameRendered()
    {
        ++stats_.frames_rendered;
    }

    VideoQueueRecoveryStats stats() const { return stats_; }
    std::int64_t last_idr_request_ns() const { return last_idr_request_ns_; }

private:
    bool CooldownElapsed(std::int64_t now_ns,
                         std::int64_t external_last_idr_ns = 0) const
    {
        const std::int64_t anchor_ns =
            external_last_idr_ns > last_idr_request_ns_
                ? external_last_idr_ns
                : last_idr_request_ns_;
        return anchor_ns == 0 ||
               now_ns - anchor_ns >= kVideoMinIdrRequestIntervalNs;
    }

    void ScheduleOrEmitIdrLocked(std::int64_t now_ns)
    {
        if (idr_request_ready_) {
            return;
        }
        if (CooldownElapsed(now_ns)) {
            idr_request_ready_ = true;
            stats_.deferred_idr_pending = false;
        } else {
            stats_.deferred_idr_pending = true;
        }
    }

    VideoQueueRecoveryStats stats_{};
    std::int64_t last_idr_request_ns_ = 0;
    bool idr_request_ready_ = false;
    bool lan_mode_ = true;
    std::optional<platform::RecoveryRequestSource> pending_idr_source_;
};

// Shared cumulative decoder push counters + per-open waiting/deferred state
// used by both VideoDecoder::Push and offline host tests so reopen cumulative
// semantics and drop/submit accounting execute the exact same production logic.
struct VideoDecoderPushCounters {
    std::uint64_t frames_received = 0;
    std::uint64_t frames_submitted = 0;
    std::uint64_t frames_dropped = 0;
    std::uint64_t idr_wait_rejects = 0;
    std::uint64_t idr_cooldown_rejects = 0;
    std::uint64_t queue_overflow_drops = 0;
    std::uint64_t keyframe_superseded_drops = 0;
    std::uint64_t frames_dropped_waiting_keyframe = 0;
    bool waiting_for_keyframe = false;
    bool deferred_idr_pending = false;
};

inline VideoPushOutcome ApplyVideoDecoderPush(
    VideoQueueRecoveryPolicy &policy,
    VideoDecoderPushCounters &counters,
    std::size_t queued_size,
    std::int64_t now_ns,
    bool keyframe,
    bool lan_mode)
{
    const VideoPushOutcome outcome =
        policy.OnPush(queued_size, now_ns, keyframe);
    const VideoQueueRecoveryStats policy_stats = policy.stats();
    ++counters.frames_received;
    counters.waiting_for_keyframe = policy_stats.waiting_for_keyframe;
    counters.deferred_idr_pending = policy_stats.deferred_idr_pending;
    if (outcome.clear_stale_queue && queued_size > 0) {
        const std::uint64_t superseded = static_cast<std::uint64_t>(queued_size);
        counters.frames_dropped += superseded;
        counters.keyframe_superseded_drops += superseded;
    }
    if (outcome.decision == VideoPushDecision::DropWaitingKeyframe) {
        ++counters.frames_dropped;
        ++counters.frames_dropped_waiting_keyframe;
        ++counters.idr_wait_rejects;
        return outcome;
    }
    if (outcome.decision == VideoPushDecision::DropOverflow) {
        ++counters.frames_dropped;
        ++counters.frames_dropped_waiting_keyframe;
        ++counters.queue_overflow_drops;
        if (!lan_mode && !policy.HasPendingKeyframeRequest(now_ns)) {
            ++counters.idr_cooldown_rejects;
        }
        return outcome;
    }
    ++counters.frames_submitted;
    return outcome;
}

inline platform::RecoveryRequestSource MapDecoderRecoveryReason(
    const char *reason) noexcept
{
    if (reason != nullptr &&
        (std::strcmp(reason, "render_stall") == 0 ||
         std::strcmp(reason, "lan_render_stall") == 0)) {
        return platform::RecoveryRequestSource::RenderStall;
    }
    if (reason != nullptr &&
        std::strcmp(reason, "foreground_resume") == 0) {
        return platform::RecoveryRequestSource::ForegroundResume;
    }
    return platform::RecoveryRequestSource::DecoderError;
}

struct LanRecoveryCoordinatorStats {
    std::uint32_t stream_id = 0;
    std::int64_t throttle_anchor_ns = 0;
    std::int64_t last_accepted_idr_ns = 0;
    std::int64_t response_window_until_ms = 0;
    bool protocol_recovery_in_flight = false;
    std::optional<std::uint32_t> active_recovery_id;
    std::uint64_t accepted_idr_requests = 0;
    std::uint64_t duplicate_idr_requests = 0;
    std::uint64_t invalid_state_idr_requests = 0;
    std::uint64_t throttled_idr_requests = 0;
    std::uint64_t suppressed_in_flight_checks = 0;
};

// Stream-scoped LAN IDR coordinator that lives outside VideoDecoder so the
// shared 2s new-request throttle, bounded IDR response window, and in-flight
// protocol recovery gate suppression survive decoder rebuilds on the same
// stream, while resetting cleanly on stream switches or session restarts.
class LanVideoRecoveryCoordinator {
public:
    void Reset()
    {
        stream_id_ = 0;
        throttle_anchor_ns_ = 0;
        last_accepted_idr_ns_ = 0;
        response_window_until_ms_ = 0;
        protocol_recovery_in_flight_ = false;
        protocol_recovery_latched_ = false;
        in_flight_grace_granted_ = false;
        active_recovery_id_.reset();
        keyframe_decode_grace_granted_ = false;
        accepted_idr_requests_ = 0;
        duplicate_idr_requests_ = 0;
        invalid_state_idr_requests_ = 0;
        throttled_idr_requests_ = 0;
        suppressed_in_flight_checks_ = 0;
    }

    void OnDecoderOpened(std::uint32_t stream_id, std::int64_t open_now_ns)
    {
        if (stream_id != stream_id_ || stream_id == 0) {
            stream_id_ = stream_id;
            throttle_anchor_ns_ = open_now_ns;
            last_accepted_idr_ns_ = 0;
            response_window_until_ms_ = 0;
            protocol_recovery_in_flight_ = false;
            protocol_recovery_latched_ = false;
            in_flight_grace_granted_ = false;
            active_recovery_id_.reset();
            keyframe_decode_grace_granted_ = false;
            return;
        }
        // Same stream rebuild (RecoverDecoder / ApplyPendingSurface): preserve
        // throttle_anchor_ns_, last_accepted_idr_ns_, bounded response window,
        // and in-flight protocol recovery latch across decoder reconstruction.
        if (throttle_anchor_ns_ == 0) {
            throttle_anchor_ns_ = open_now_ns;
        }
        keyframe_decode_grace_granted_ = false;
    }

    void SyncProtocolRecoveryState(bool recovery_gated,
                                   std::optional<std::uint32_t> recovery_id)
    {
        if (!recovery_gated) {
            protocol_recovery_in_flight_ = false;
            protocol_recovery_latched_ = false;
            in_flight_grace_granted_ = false;
            active_recovery_id_.reset();
            return;
        }
        protocol_recovery_in_flight_ = true;
        if (active_recovery_id_.has_value() && recovery_id.has_value() &&
            *active_recovery_id_ != *recovery_id) {
            // A distinct protocol recovery cycle started; allow one fresh
            // observation & single bounded grace window for this new cycle.
            protocol_recovery_latched_ = false;
            in_flight_grace_granted_ = false;
            active_recovery_id_ = recovery_id;
        }
    }

    void BindAcceptedRecoveryId(std::optional<std::uint32_t> recovery_id)
    {
        protocol_recovery_in_flight_ = true;
        protocol_recovery_latched_ = true;
        in_flight_grace_granted_ = true;
        active_recovery_id_ = recovery_id;
    }

    // Observes an active protocol recovery gate (DeviceSession::recovery_gated()).
    // Returns true ONLY on the first observation of this recovery cycle so the
    // caller can log once and skip redundant request_idr() calls on every
    // subsequent poll iteration. Grants at most ONE bounded response window if
    // none is already active; never updates throttle_anchor_ns_ or extends an
    // existing grace window.
    bool ObserveActiveProtocolRecovery(std::optional<std::uint32_t> recovery_id,
                                       std::int64_t now_ns)
    {
        SyncProtocolRecoveryState(/*recovery_gated=*/true, recovery_id);
        ++suppressed_in_flight_checks_;
        if (protocol_recovery_latched_) {
            return false;
        }
        protocol_recovery_latched_ = true;
        active_recovery_id_ = recovery_id;
        const std::int64_t now_ms = now_ns / 1'000'000LL;
        if (!in_flight_grace_granted_ &&
            (response_window_until_ms_ == 0 || now_ms >= response_window_until_ms_)) {
            in_flight_grace_granted_ = true;
            response_window_until_ms_ = now_ms + kLanIdrResponseWindowMs;
        }
        return true;
    }

    bool CanRequestNewIdr(std::int64_t now_ns) const
    {
        return throttle_anchor_ns_ == 0 ||
               now_ns - throttle_anchor_ns_ >= kVideoMinIdrRequestIntervalNs;
    }

    void RecordIdrAttempt(std::int64_t now_ns, IdrRequestResult result)
    {
        const std::int64_t now_ms = now_ns / 1'000'000LL;
        switch (result) {
            case IdrRequestResult::Accepted:
                throttle_anchor_ns_ = now_ns;
                last_accepted_idr_ns_ = now_ns;
                response_window_until_ms_ = now_ms + kLanIdrResponseWindowMs;
                protocol_recovery_in_flight_ = true;
                protocol_recovery_latched_ = true;
                in_flight_grace_granted_ = true;
                keyframe_decode_grace_granted_ = false;
                ++accepted_idr_requests_;
                break;
            case IdrRequestResult::Duplicate:
                protocol_recovery_in_flight_ = true;
                protocol_recovery_latched_ = true;
                ++duplicate_idr_requests_;
                // Never refresh throttle_anchor_ns_ or last_accepted_idr_ns_,
                // and grant at most ONE bounded window for this in-flight cycle.
                if (!in_flight_grace_granted_ &&
                    (response_window_until_ms_ == 0 || now_ms >= response_window_until_ms_)) {
                    in_flight_grace_granted_ = true;
                    response_window_until_ms_ = now_ms + kLanIdrResponseWindowMs;
                }
                break;
            case IdrRequestResult::InvalidState:
                ++invalid_state_idr_requests_;
                break;
            case IdrRequestResult::Throttled:
                ++throttled_idr_requests_;
                break;
            case IdrRequestResult::SuppressedInFlight:
                ++suppressed_in_flight_checks_;
                break;
        }
    }

    void OnKeyframeEnqueued(std::int64_t now_ms, bool was_waiting_for_keyframe)
    {
        // A UDP keyframe enqueue does not confirm TCP DeviceRecoveryGate cleared;
        // keep protocol recovery latch/id tied strictly to DeviceSession.
        if (was_waiting_for_keyframe && !keyframe_decode_grace_granted_) {
            keyframe_decode_grace_granted_ = true;
            const std::int64_t decode_until = now_ms + kLanKeyframeDecodeGraceMs;
            if (decode_until > response_window_until_ms_) {
                response_window_until_ms_ = decode_until;
            }
        }
    }

    void OnFrameRendered()
    {
        // Render progress resets response window & decode grace only; it must
        // never clear an active protocol recovery cycle latch or recovery_id.
        response_window_until_ms_ = 0;
        keyframe_decode_grace_granted_ = false;
    }

    std::int64_t throttle_anchor_ns() const { return throttle_anchor_ns_; }
    std::int64_t response_window_until_ms() const { return response_window_until_ms_; }
    bool protocol_recovery_in_flight() const { return protocol_recovery_in_flight_; }

    LanRecoveryCoordinatorStats stats() const
    {
        return LanRecoveryCoordinatorStats{
            stream_id_,
            throttle_anchor_ns_,
            last_accepted_idr_ns_,
            response_window_until_ms_,
            protocol_recovery_in_flight_,
            active_recovery_id_,
            accepted_idr_requests_,
            duplicate_idr_requests_,
            invalid_state_idr_requests_,
            throttled_idr_requests_,
            suppressed_in_flight_checks_,
        };
    }

private:
    std::uint32_t stream_id_ = 0;
    std::int64_t throttle_anchor_ns_ = 0;
    std::int64_t last_accepted_idr_ns_ = 0;
    std::int64_t response_window_until_ms_ = 0;
    bool protocol_recovery_in_flight_ = false;
    bool protocol_recovery_latched_ = false;
    bool in_flight_grace_granted_ = false;
    std::optional<std::uint32_t> active_recovery_id_;
    bool keyframe_decode_grace_granted_ = false;
    std::uint64_t accepted_idr_requests_ = 0;
    std::uint64_t duplicate_idr_requests_ = 0;
    std::uint64_t invalid_state_idr_requests_ = 0;
    std::uint64_t throttled_idr_requests_ = 0;
    std::uint64_t suppressed_in_flight_checks_ = 0;
};

struct LanIdrRequestOutcome {
    IdrRequestResult result = IdrRequestResult::InvalidState;
    bool called_session = false;
    bool should_log = false;
};

// Shared production helper used by DeviceEngine::RequestLanIdrIfAllowed and
// integration tests so gate suppression, single bounded grace, and logging
// semantics are verified on the exact same code path.
template <typename RequestIdrFn, typename ReadRecoveryIdFn>
inline LanIdrRequestOutcome ExecuteLanIdrRequest(
    LanVideoRecoveryCoordinator &coordinator,
    std::int64_t now_ns,
    bool is_streaming,
    bool recovery_gated,
    std::optional<std::uint32_t> recovery_id,
    RequestIdrFn &&request_idr_fn,
    ReadRecoveryIdFn &&read_recovery_id_fn)
{
    coordinator.SyncProtocolRecoveryState(recovery_gated, recovery_id);
    if (!is_streaming) {
        coordinator.RecordIdrAttempt(now_ns, IdrRequestResult::InvalidState);
        return LanIdrRequestOutcome{IdrRequestResult::InvalidState, false, false};
    }
    if (recovery_gated) {
        const bool first_observation =
            coordinator.ObserveActiveProtocolRecovery(recovery_id, now_ns);
        return LanIdrRequestOutcome{
            IdrRequestResult::SuppressedInFlight, false, first_observation};
    }
    if (!coordinator.CanRequestNewIdr(now_ns)) {
        coordinator.RecordIdrAttempt(now_ns, IdrRequestResult::Throttled);
        return LanIdrRequestOutcome{IdrRequestResult::Throttled, false, false};
    }
    const IdrRequestResult result = request_idr_fn();
    coordinator.RecordIdrAttempt(now_ns, result);
    if (result == IdrRequestResult::Accepted ||
        result == IdrRequestResult::Duplicate) {
        coordinator.BindAcceptedRecoveryId(read_recovery_id_fn());
    }
    return LanIdrRequestOutcome{result, true, true};
}

struct LanIdrAccountingOutcome {
    LanIdrRequestOutcome request{};
    bool observed_recovery = false;
    bool counted_session_reject = false;
    std::uint32_t observed_recovery_id = 0;
};

// Shared production helper combining ExecuteLanIdrRequest with recovery-source
// observation and real session reject counting, used by both
// DeviceEngine::RequestLanIdrIfAllowed and offline integration tests.
template <typename RequestIdrFn, typename ReadRecoveryIdFn,
          typename ObserveRecoveryFn, typename IncrementRejectFn>
inline LanIdrAccountingOutcome ExecuteLanIdrRequestWithAccounting(
    LanVideoRecoveryCoordinator &coordinator,
    std::int64_t now_ns,
    bool is_streaming,
    bool recovery_gated,
    std::optional<std::uint32_t> recovery_id,
    platform::RecoveryRequestSource obs_source,
    RequestIdrFn &&request_idr_fn,
    ReadRecoveryIdFn &&read_recovery_id_fn,
    ObserveRecoveryFn &&observe_recovery_fn,
    IncrementRejectFn &&increment_reject_fn)
{
    LanIdrAccountingOutcome out{};
    out.request = ExecuteLanIdrRequest(
        coordinator, now_ns, is_streaming, recovery_gated, recovery_id,
        std::forward<RequestIdrFn>(request_idr_fn),
        std::forward<ReadRecoveryIdFn>(read_recovery_id_fn));
    if (out.request.called_session) {
        if (out.request.result == IdrRequestResult::Accepted) {
            const std::optional<std::uint32_t> accepted_id =
                read_recovery_id_fn();
            if (accepted_id.has_value() && *accepted_id != 0) {
                out.observed_recovery = observe_recovery_fn(
                    obs_source, *accepted_id,
                    static_cast<std::uint64_t>(now_ns));
                if (out.observed_recovery) {
                    out.observed_recovery_id = *accepted_id;
                }
            }
        } else if (out.request.result == IdrRequestResult::Duplicate ||
                   out.request.result == IdrRequestResult::InvalidState) {
            increment_reject_fn();
            out.counted_session_reject = true;
        }
    }
    return out;
}

enum class LanRecoveryAction : std::uint8_t {
    None = 0,
    RequestIdr = 1,
    RecoverDecoder = 2,
};

struct LanWatchdogSample {
    std::int64_t now_ms = 0;
    bool is_streaming = false;
    bool is_video_work_mode = true;
    bool surface_attached = false;
    bool is_background = false;
    int work_mode = 1;
    std::uint32_t stream_id = 1;
    std::uint64_t frames_received = 0;
    std::uint64_t frames_dropped_waiting_keyframe = 0;
    std::uint64_t frames_submitted = 0;
    std::uint64_t frames_rendered = 0;
    std::uint64_t lan_unrecoverable = 0;
    bool waiting_for_keyframe = false;
    bool deferred_idr_pending = false;
    std::int64_t idr_response_window_until_ms = 0;
};

// Progress-aware LAN local recovery watchdog for DeviceEngine::RunLanConnection.
// Prioritizes local recovery (deferred IDR / bounded response window /
// RecoverDecoder) on real stall without false triggers on static desktop,
// pause, background, detached Surface, non-video work modes, or mode switches.
class LanStallRecoveryWatchdog {
public:
    void Reset(std::int64_t now_ms = 0)
    {
        initialized_ = false;
        stall_since_ms_ = now_ms;
        last_work_mode_ = 0;
        last_stream_id_ = 0;
        last_rendered_ = 0;
        last_received_ = 0;
        last_submitted_ = 0;
        last_waiting_drops_ = 0;
        last_unrecoverable_ = 0;
    }

    LanRecoveryAction Evaluate(const LanWatchdogSample &sample)
    {
        const bool eligible = sample.is_streaming &&
                              sample.is_video_work_mode &&
                              sample.surface_attached &&
                              !sample.is_background;
        if (!initialized_ || !eligible ||
            sample.work_mode != last_work_mode_ ||
            sample.stream_id != last_stream_id_) {
            SyncBaseline(sample);
            return LanRecoveryAction::None;
        }

        if (sample.frames_rendered != last_rendered_) {
            SyncBaseline(sample);
            return LanRecoveryAction::None;
        }

        // Handle counter resets (e.g., decoder reopen) conservatively.
        if (sample.frames_received < last_received_) {
            last_received_ = sample.frames_received;
        }
        if (sample.frames_submitted < last_submitted_) {
            last_submitted_ = sample.frames_submitted;
        }
        if (sample.frames_dropped_waiting_keyframe < last_waiting_drops_) {
            last_waiting_drops_ = sample.frames_dropped_waiting_keyframe;
        }
        if (sample.lan_unrecoverable < last_unrecoverable_) {
            last_unrecoverable_ = sample.lan_unrecoverable;
        }

        const bool submitted_advanced = sample.frames_submitted > last_submitted_;
        const bool received_advanced = sample.frames_received > last_received_;
        const bool waiting_drops_advanced =
            sample.frames_dropped_waiting_keyframe > last_waiting_drops_;
        const bool unrecoverable_advanced =
            sample.lan_unrecoverable > last_unrecoverable_;

        const bool has_activity = submitted_advanced || received_advanced ||
                                  waiting_drops_advanced ||
                                  unrecoverable_advanced;
        if (!has_activity) {
            // Static desktop: host is idle with no new frames or packet loss.
            stall_since_ms_ = sample.now_ms;
            return LanRecoveryAction::None;
        }

        // Preserve a bounded response window for a newly accepted IDR (or
        // just-arrived keyframe decode) so clearing deferred_idr_pending never
        // triggers a same-iteration RecoverDecoder before the host can reply.
        if (sample.idr_response_window_until_ms > 0 &&
            sample.now_ms < sample.idr_response_window_until_ms) {
            return LanRecoveryAction::None;
        }

        const std::int64_t stalled_ms = sample.now_ms - stall_since_ms_;
        if (sample.waiting_for_keyframe && sample.deferred_idr_pending) {
            if (stalled_ms >= kLanWaitingKeyframeEscalationMs) {
                SyncBaseline(sample);
                return LanRecoveryAction::RecoverDecoder;
            }
            return LanRecoveryAction::None;
        }

        if (stalled_ms >= kLanRenderStallTimeoutMs) {
            SyncBaseline(sample);
            return LanRecoveryAction::RecoverDecoder;
        }
        return LanRecoveryAction::None;
    }

private:
    void SyncBaseline(const LanWatchdogSample &sample)
    {
        initialized_ = true;
        stall_since_ms_ = sample.now_ms;
        last_work_mode_ = sample.work_mode;
        last_stream_id_ = sample.stream_id;
        last_rendered_ = sample.frames_rendered;
        last_received_ = sample.frames_received;
        last_submitted_ = sample.frames_submitted;
        last_waiting_drops_ = sample.frames_dropped_waiting_keyframe;
        last_unrecoverable_ = sample.lan_unrecoverable;
    }

    bool initialized_ = false;
    std::int64_t stall_since_ms_ = 0;
    int last_work_mode_ = 0;
    std::uint32_t last_stream_id_ = 0;
    std::uint64_t last_rendered_ = 0;
    std::uint64_t last_received_ = 0;
    std::uint64_t last_submitted_ = 0;
    std::uint64_t last_waiting_drops_ = 0;
    std::uint64_t last_unrecoverable_ = 0;
};

struct LanDecoderRebuildOutcome {
    bool reopened = false;
    std::int64_t idr_request_time_ns = 0;
    IdrRequestResult idr_result = IdrRequestResult::InvalidState;
};

// Shared production helper for DeviceEngine::RecoverDecoder (LAN path) so
// decoder reopen completion time and actual IDR request time are strictly
// separated from the pre-rebuild start time, and both coordinator and queue
// completion receive the exact same post-reopen monotonic clock timestamp.
template <typename ClockNsFn, typename ReopenDecoderFn,
          typename IsStreamingFn, typename RequestIdrFn,
          typename CompleteQueueFn>
inline LanDecoderRebuildOutcome ExecuteLanDecoderRebuild(
    LanStallRecoveryWatchdog &watchdog,
    ClockNsFn &&clock_ns_fn,
    ReopenDecoderFn &&reopen_decoder_fn,
    IsStreamingFn &&is_streaming_fn,
    RequestIdrFn &&request_idr_fn,
    CompleteQueueFn &&complete_queue_fn)
{
    LanDecoderRebuildOutcome out{};
    out.reopened = reopen_decoder_fn();
    const std::int64_t post_reopen_now_ns = clock_ns_fn();
    out.idr_request_time_ns = post_reopen_now_ns;
    watchdog.Reset(post_reopen_now_ns / 1'000'000LL);
    if (out.reopened && is_streaming_fn()) {
        out.idr_result = request_idr_fn(post_reopen_now_ns);
        complete_queue_fn(post_reopen_now_ns, out.idr_result);
    }
    return out;
}

enum class DisplayWatchdogAction : std::uint8_t {
    None = 0,
    TriggerReconnect = 1,
};

struct DisplayWatchdogSample {
    std::int64_t now_ms = 0;
    bool is_lan_transport = true;
    bool is_streaming = false;
    bool in_foreground_with_surface = false;
    int work_mode = 1;
    int fps = 0;
    std::uint64_t frames_received = 0;
    std::uint64_t frames_dropped_waiting_keyframe = 0;
    std::uint64_t frames_submitted = 0;
    std::uint64_t frames_rendered = 0;
    std::uint64_t lan_unrecoverable = 0;
    std::uint64_t decoder_recoveries = 0;
    bool waiting_for_keyframe = false;
};

// Mirrors Index.ets DisplayRecoveryWatchdog policy: prioritizes bounded local
// recovery on LAN, preserves reconnect on genuine disconnect/persistent stall,
// and avoids false triggers on static desktop, pause, background, detached
// Surface, non-video work modes, or mode switches.
class DisplayRecoveryWatchdog {
public:
    void Reset(std::int64_t now_ms = 0)
    {
        last_rendered_ = 0;
        last_received_ = 0;
        last_submitted_ = 0;
        last_waiting_drops_ = 0;
        last_unrecoverable_ = 0;
        last_work_mode_ = 0;
        last_decoder_recoveries_ = 0;
        last_render_progress_at_ms_ = now_ms;
        local_recovery_grace_until_ms_ = 0;
        local_recovery_grace_used_ = false;
    }

    DisplayWatchdogAction Evaluate(const DisplayWatchdogSample &sample)
    {
        const bool is_video_mode =
            sample.work_mode != 2 && sample.work_mode != 4;
        const bool mode_changed =
            last_work_mode_ != 0 && sample.work_mode != last_work_mode_;
        last_work_mode_ = sample.work_mode;

        if (sample.decoder_recoveries > last_decoder_recoveries_) {
            last_decoder_recoveries_ = sample.decoder_recoveries;
            if (sample.is_lan_transport && sample.is_streaming &&
                !local_recovery_grace_used_) {
                local_recovery_grace_used_ = true;
                local_recovery_grace_until_ms_ =
                    sample.now_ms + kDisplayLocalRecoveryGraceMs;
            }
        } else if (sample.decoder_recoveries < last_decoder_recoveries_) {
            last_decoder_recoveries_ = sample.decoder_recoveries;
        }

        if (sample.frames_rendered > 0 &&
            sample.frames_rendered != last_rendered_) {
            SyncProgress(sample, /*clear_grace=*/true);
            return DisplayWatchdogAction::None;
        }

        if (last_render_progress_at_ms_ == 0 ||
            !sample.in_foreground_with_surface ||
            !sample.is_streaming ||
            !is_video_mode ||
            mode_changed) {
            SyncProgress(sample, /*clear_grace=*/!sample.is_streaming);
            return DisplayWatchdogAction::None;
        }

        if (sample.frames_received < last_received_) {
            last_received_ = sample.frames_received;
        }
        if (sample.frames_submitted < last_submitted_) {
            last_submitted_ = sample.frames_submitted;
        }
        if (sample.frames_dropped_waiting_keyframe < last_waiting_drops_) {
            last_waiting_drops_ = sample.frames_dropped_waiting_keyframe;
        }
        if (sample.lan_unrecoverable < last_unrecoverable_) {
            last_unrecoverable_ = sample.lan_unrecoverable;
        }

        const bool has_activity =
            sample.frames_received > last_received_ ||
            (sample.is_lan_transport &&
             (sample.frames_submitted > last_submitted_ ||
              sample.frames_dropped_waiting_keyframe > last_waiting_drops_ ||
              sample.lan_unrecoverable > last_unrecoverable_));
        if (!has_activity) {
            last_render_progress_at_ms_ = sample.now_ms;
            return DisplayWatchdogAction::None;
        }

        const bool in_local_recovery_grace =
            sample.is_lan_transport &&
            local_recovery_grace_until_ms_ > 0 &&
            sample.now_ms < local_recovery_grace_until_ms_;
        if (sample.fps == 0 && !in_local_recovery_grace &&
            (sample.now_ms - last_render_progress_at_ms_) >=
                kDisplayRenderDeadTimeoutMs) {
            return DisplayWatchdogAction::TriggerReconnect;
        }
        return DisplayWatchdogAction::None;
    }

private:
    void SyncProgress(const DisplayWatchdogSample &sample, bool clear_grace)
    {
        last_rendered_ = sample.frames_rendered;
        last_received_ = sample.frames_received;
        last_submitted_ = sample.frames_submitted;
        last_waiting_drops_ = sample.frames_dropped_waiting_keyframe;
        last_unrecoverable_ = sample.lan_unrecoverable;
        last_render_progress_at_ms_ = sample.now_ms;
        if (clear_grace) {
            local_recovery_grace_until_ms_ = 0;
            local_recovery_grace_used_ = false;
        }
    }

    std::uint64_t last_rendered_ = 0;
    std::uint64_t last_received_ = 0;
    std::uint64_t last_submitted_ = 0;
    std::uint64_t last_waiting_drops_ = 0;
    std::uint64_t last_unrecoverable_ = 0;
    int last_work_mode_ = 0;
    std::uint64_t last_decoder_recoveries_ = 0;
    std::int64_t last_render_progress_at_ms_ = 0;
    std::int64_t local_recovery_grace_until_ms_ = 0;
    bool local_recovery_grace_used_ = false;
};

// Lightweight jitter-aware frame pacer for OH_VideoDecoder_RenderOutputBufferAtTime.
// - USB mode (!lan_mode): preserves exact 30% anti-collapse spacing (zero USB latency change).
// - LAN/Wireless mode (lan_mode): absorbs 3-10 ms Wi-Fi burst deliveries smoothly
//   without adding latency when frames arrive evenly.
//   * queued_depth <= 2: smooth step = 75% * period, capped <= 1.0 * period ahead.
//   * queued_depth >= 3: catch-up step = 45% * period, capped <= 0.5 * period ahead.
//   * stale target (> 4 * period elapsed) resets cleanly to now_ns.
class LanFramePacer {
public:
    void Reset() noexcept { last_render_target_ns_ = 0; }

    std::int64_t NextRenderTargetNs(std::int64_t now_ns, double frame_rate_hz,
                                    bool lan_mode,
                                    std::size_t queued_depth = 0) noexcept
    {
        const std::int64_t period_ns = static_cast<std::int64_t>(
            std::llround(1'000'000'000.0 / std::max(30.0, frame_rate_hz)));

        if (!lan_mode) {
            const std::int64_t min_step_ns = (period_ns * 30) / 100;
            std::int64_t target_ns = now_ns;
            if (last_render_target_ns_ > 0 &&
                target_ns < last_render_target_ns_ + min_step_ns) {
                target_ns =
                    std::min(last_render_target_ns_ + min_step_ns,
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
                std::min(last_render_target_ns_ + step_ns,
                         now_ns + max_ahead_ns);
        }
        if (target_ns < now_ns) {
            target_ns = now_ns;
        }
        last_render_target_ns_ = target_ns;
        return target_ns;
    }

    std::int64_t last_render_target_ns() const noexcept
    {
        return last_render_target_ns_;
    }

private:
    std::int64_t last_render_target_ns_ = 0;
};

}  // namespace deskmate::device
