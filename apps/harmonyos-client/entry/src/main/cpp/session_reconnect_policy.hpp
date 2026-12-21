#pragma once

#include <cstdint>

namespace deskmate::device {

inline constexpr int kMaxSessionRebuilds = 5;
inline constexpr int kMaxConsecutiveRenderStallRecoveries = 3;
inline constexpr std::int64_t kRenderStallRecentRxWindowMs = 1500;
inline constexpr std::uint64_t kRenderStallResetMinRenderedFrames = 5;

inline constexpr std::int64_t kRenderStallBackoffMs[] = {
    1500,
    3000,
    5000,
};

inline std::int64_t RenderStallTimeoutMsForAttempt(int consecutive_recoveries) noexcept
{
    if (consecutive_recoveries <= 0) {
        return kRenderStallBackoffMs[0];
    }
    if (consecutive_recoveries == 1) {
        return kRenderStallBackoffMs[1];
    }
    return kRenderStallBackoffMs[2];
}

enum class RenderStallDecision : std::uint8_t {
    None = 0,
    RecoverDecoder = 1,
    LimitReached = 2,
};

// Pure state machine for bounded USB/local `render_stall` decoder recovery:
// - Tracks per-tick receive activity (not stale cumulative diffs) so a static
//   desktop after an earlier frame never triggers decoder rebuild.
// - Applies backoff 1500ms -> 3000ms -> 5000ms across consecutive recoveries.
// - Caps consecutive recoveries at kMaxConsecutiveRenderStallRecoveries (3),
//   emitting LimitReached exactly once so callers log once and defer to upper
//   reconnect/hold policy.
// - Requires >= 5 rendered frames of progress after recovery before clearing
//   consecutive_recoveries (single-frame renders must NOT reset the counter).
class RenderStallRecoveryPolicy {
public:
    void Reset(std::int64_t now_ms,
               std::uint64_t frames_received,
               std::uint64_t frames_rendered,
               bool reset_consecutive = true) noexcept
    {
        stall_since_ms_ = now_ms;
        stall_last_received_ = frames_received;
        stall_last_rendered_ = frames_rendered;
        prev_tick_received_ = frames_received;
        has_prev_tick_ = true;
        last_rx_activity_ms_ = 0;
        if (reset_consecutive) {
            consecutive_recoveries_ = 0;
            rendered_progress_since_recovery_ = 0;
            limit_logged_ = false;
        }
    }

    RenderStallDecision Evaluate(std::int64_t now_ms,
                                 std::uint64_t frames_received,
                                 std::uint64_t frames_rendered) noexcept
    {
        if (!has_prev_tick_) {
            Reset(now_ms, frames_received, frames_rendered, /*reset_consecutive=*/false);
            return RenderStallDecision::None;
        }

        if (frames_received < prev_tick_received_) {
            prev_tick_received_ = frames_received;
            stall_last_received_ = frames_received;
            last_rx_activity_ms_ = 0;
            stall_since_ms_ = now_ms;
        } else if (frames_received > prev_tick_received_) {
            prev_tick_received_ = frames_received;
            last_rx_activity_ms_ = now_ms;
        }

        if (frames_rendered != stall_last_rendered_) {
            if (frames_rendered > stall_last_rendered_) {
                const std::uint64_t delta = frames_rendered - stall_last_rendered_;
                if (consecutive_recoveries_ > 0) {
                    rendered_progress_since_recovery_ += delta;
                    if (rendered_progress_since_recovery_ >= kRenderStallResetMinRenderedFrames) {
                        consecutive_recoveries_ = 0;
                        rendered_progress_since_recovery_ = 0;
                        limit_logged_ = false;
                    }
                }
            } else {
                rendered_progress_since_recovery_ = 0;
            }
            stall_last_rendered_ = frames_rendered;
            stall_last_received_ = frames_received;
            stall_since_ms_ = now_ms;
            return RenderStallDecision::None;
        }

        const bool has_recent_rx =
            last_rx_activity_ms_ > 0 &&
            now_ms >= last_rx_activity_ms_ &&
            (now_ms - last_rx_activity_ms_) <= kRenderStallRecentRxWindowMs;
        if (!has_recent_rx) {
            stall_since_ms_ = now_ms;
            return RenderStallDecision::None;
        }

        if (consecutive_recoveries_ >= kMaxConsecutiveRenderStallRecoveries) {
            if (!limit_logged_) {
                limit_logged_ = true;
                return RenderStallDecision::LimitReached;
            }
            return RenderStallDecision::None;
        }

        const std::int64_t threshold_ms =
            RenderStallTimeoutMsForAttempt(consecutive_recoveries_);
        if (now_ms >= stall_since_ms_ && (now_ms - stall_since_ms_) >= threshold_ms) {
            return RenderStallDecision::RecoverDecoder;
        }
        return RenderStallDecision::None;
    }

    void NoteRecoveryTriggered(std::int64_t now_ms,
                               std::uint64_t frames_received,
                               std::uint64_t frames_rendered) noexcept
    {
        if (consecutive_recoveries_ < kMaxConsecutiveRenderStallRecoveries) {
            ++consecutive_recoveries_;
        }
        rendered_progress_since_recovery_ = 0;
        stall_since_ms_ = now_ms;
        stall_last_received_ = frames_received;
        stall_last_rendered_ = frames_rendered;
        prev_tick_received_ = frames_received;
        has_prev_tick_ = true;
        last_rx_activity_ms_ = 0;
    }

    int consecutive_recoveries() const noexcept { return consecutive_recoveries_; }
    std::uint64_t rendered_progress_since_recovery() const noexcept
    {
        return rendered_progress_since_recovery_;
    }
    bool limit_logged() const noexcept { return limit_logged_; }
    std::int64_t stall_since_ms() const noexcept { return stall_since_ms_; }
    std::int64_t last_rx_activity_ms() const noexcept { return last_rx_activity_ms_; }
    std::uint64_t prev_tick_received() const noexcept { return prev_tick_received_; }
    std::uint64_t stall_last_received() const noexcept { return stall_last_received_; }
    std::uint64_t stall_last_rendered() const noexcept { return stall_last_rendered_; }

private:
    bool has_prev_tick_ = false;
    bool limit_logged_ = false;
    int consecutive_recoveries_ = 0;
    std::uint64_t rendered_progress_since_recovery_ = 0;
    std::uint64_t stall_last_received_ = 0;
    std::uint64_t stall_last_rendered_ = 0;
    std::uint64_t prev_tick_received_ = 0;
    std::int64_t stall_since_ms_ = 0;
    std::int64_t last_rx_activity_ms_ = 0;
};

struct SessionRebuildDecision {
    bool rebuild = false;
    bool enter_disconnected_hold = false;
    bool hit_limit = false;
    int next_rebuilds = 0;
    int sleep_ms = 0;
};

// Pure decision function for automatic terminal session rebuild accounting.
// Counts ALL non-user, non-streaming automatic terminal rebuilds (IO errors,
// handshake timeouts, protocol errors, and repeated PeerReconnect before
// reaching Streaming) against kMaxSessionRebuilds.
inline SessionRebuildDecision EvaluateSessionRebuild(
    bool requested_rebuild,
    bool enter_disconnected_hold,
    bool is_io_failure,
    bool user_initiated_reconnect,
    bool hung_up,
    bool stop_requested,
    int current_rebuilds,
    int max_rebuilds = kMaxSessionRebuilds) noexcept
{
    SessionRebuildDecision out{};
    out.rebuild = requested_rebuild;
    out.enter_disconnected_hold = enter_disconnected_hold;
    out.next_rebuilds = current_rebuilds;

    if (hung_up || stop_requested) {
        out.rebuild = false;
        out.enter_disconnected_hold = false;
        return out;
    }

    if (!out.rebuild) {
        return out;
    }

    if (user_initiated_reconnect) {
        out.sleep_ms = 0;
        return out;
    }

    if (current_rebuilds + 1 > max_rebuilds) {
        out.hit_limit = true;
        out.enter_disconnected_hold = true;
        out.rebuild = false;
        out.next_rebuilds = current_rebuilds;
        return out;
    }

    out.next_rebuilds = current_rebuilds + 1;
    out.sleep_ms = is_io_failure ? 300 : 400;
    return out;
}

}  // namespace deskmate::device
