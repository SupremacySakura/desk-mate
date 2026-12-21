#include "session_reconnect_policy.hpp"

#include <cstdio>
#include <cstdlib>

namespace {

int g_failures = 0;

void Check(bool cond, const char *suite, const char *msg)
{
    if (!cond) {
        std::fprintf(stderr, "FAIL [%s] %s\n", suite, msg);
        ++g_failures;
    }
}

void TestRenderStallBackoffAndCap()
{
    const char *suite = "render_stall_backoff_cap";
    using deskmate::device::RenderStallDecision;
    using deskmate::device::RenderStallRecoveryPolicy;
    using deskmate::device::kMaxConsecutiveRenderStallRecoveries;

    Check(kMaxConsecutiveRenderStallRecoveries == 3, suite, "cap must be 3");

    RenderStallRecoveryPolicy p;
    p.Reset(1000, /*frames_received=*/100, /*frames_rendered=*/50);

    // Attempt 1 threshold: 1500ms
    Check(p.Evaluate(2499, 150, 50) == RenderStallDecision::None,
          suite, "attempt 1 must not trigger at 1499ms");
    Check(p.Evaluate(2500, 151, 50) == RenderStallDecision::RecoverDecoder,
          suite, "attempt 1 must trigger at 1500ms");
    p.NoteRecoveryTriggered(2500, 151, 50);
    Check(p.consecutive_recoveries() == 1, suite, "consecutive=1 after attempt 1");

    // Attempt 2 threshold: 3000ms
    Check(p.Evaluate(4000, 200, 50) == RenderStallDecision::None,
          suite, "attempt 2 must not trigger at 1500ms");
    Check(p.Evaluate(5499, 250, 50) == RenderStallDecision::None,
          suite, "attempt 2 must not trigger at 2999ms");
    Check(p.Evaluate(5500, 251, 50) == RenderStallDecision::RecoverDecoder,
          suite, "attempt 2 must trigger at 3000ms");
    p.NoteRecoveryTriggered(5500, 251, 50);
    Check(p.consecutive_recoveries() == 2, suite, "consecutive=2 after attempt 2");

    // Attempt 3 threshold: 5000ms
    Check(p.Evaluate(8500, 350, 50) == RenderStallDecision::None,
          suite, "attempt 3 must not trigger at 3000ms");
    Check(p.Evaluate(10499, 450, 50) == RenderStallDecision::None,
          suite, "attempt 3 must not trigger at 4999ms");
    Check(p.Evaluate(10500, 451, 50) == RenderStallDecision::RecoverDecoder,
          suite, "attempt 3 must trigger at 5000ms");
    p.NoteRecoveryTriggered(10500, 451, 50);
    Check(p.consecutive_recoveries() == 3, suite, "consecutive=3 after attempt 3");

    // Limit reached emitted exactly once, never triggers RecoverDecoder again
    Check(p.Evaluate(11500, 500, 50) == RenderStallDecision::LimitReached,
          suite, "LimitReached must be emitted once after 3 recoveries");
    Check(p.Evaluate(12000, 520, 50) == RenderStallDecision::None,
          suite, "subsequent ticks after LimitReached must stay None");
    Check(p.Evaluate(20000, 900, 50) == RenderStallDecision::None,
          suite, "no further RecoverDecoder after cap");
}

void TestRenderStallSingleFrameDoesNotReset()
{
    const char *suite = "render_stall_single_frame";
    using deskmate::device::RenderStallDecision;
    using deskmate::device::RenderStallRecoveryPolicy;

    RenderStallRecoveryPolicy p;
    p.Reset(1000, 100, 50);

    // Trigger attempt 1
    Check(p.Evaluate(2500, 150, 50) == RenderStallDecision::RecoverDecoder,
          suite, "attempt 1 trigger");
    p.NoteRecoveryTriggered(2500, 150, 50);
    Check(p.consecutive_recoveries() == 1, suite, "consecutive=1");

    // Single rendered frame (50 -> 51) MUST NOT reset consecutive_recoveries
    Check(p.Evaluate(2700, 155, 51) == RenderStallDecision::None,
          suite, "single rendered frame returns None");
    Check(p.consecutive_recoveries() == 1,
          suite, "single rendered frame must NOT reset consecutive_recoveries");

    // Still requires 3000ms backoff (not 1500ms)
    Check(p.Evaluate(4200, 200, 51) == RenderStallDecision::None,
          suite, "after single frame backoff stays at 3000ms");
    Check(p.Evaluate(5700, 250, 51) == RenderStallDecision::RecoverDecoder,
          suite, "attempt 2 fires at 3000ms after single frame");
    p.NoteRecoveryTriggered(5700, 250, 51);
    Check(p.consecutive_recoveries() == 2, suite, "consecutive=2");

    // 4 frames rendered total (51 -> 55) still < 5 -> does NOT reset
    Check(p.Evaluate(5900, 255, 55) == RenderStallDecision::None, suite, "4 frames");
    Check(p.consecutive_recoveries() == 2,
          suite, "4 rendered frames must NOT reset consecutive_recoveries");

    // 5th frame rendered (55 -> 56, total 5) -> RESETS to 0
    Check(p.Evaluate(6100, 260, 56) == RenderStallDecision::None, suite, "5th frame");
    Check(p.consecutive_recoveries() == 0,
          suite, ">=5 rendered frames must reset consecutive_recoveries to 0");
    Check(!p.limit_logged(), suite, "limit_logged cleared on recovery reset");

    // Next stall uses 1500ms again
    Check(p.Evaluate(7600, 300, 56) == RenderStallDecision::RecoverDecoder,
          suite, "after full reset threshold returns to 1500ms");
}

void TestRenderStallStaticDesktopAndRegression()
{
    const char *suite = "render_stall_static_and_regression";
    using deskmate::device::RenderStallDecision;
    using deskmate::device::RenderStallRecoveryPolicy;

    // Early frame followed by completely static desktop must NOT trigger
    RenderStallRecoveryPolicy p;
    p.Reset(1000, 100, 50);
    Check(p.Evaluate(1200, 101, 50) == RenderStallDecision::None,
          suite, "single early frame does not trigger");
    Check(p.Evaluate(2800, 101, 50) == RenderStallDecision::None,
          suite, "no recent rx refreshes stall_since");
    Check(p.Evaluate(6000, 101, 50) == RenderStallDecision::None,
          suite, "long static desktop does not trigger");

    // Counter regression must not false-trigger
    RenderStallRecoveryPolicy p2;
    p2.Reset(1000, 100, 50);
    Check(p2.Evaluate(2200, 120, 50) == RenderStallDecision::None, suite, "pre-regression");
    Check(p2.Evaluate(2600, 0, 50) == RenderStallDecision::None,
          suite, "rx regression resets baseline safely");
    Check(p2.Evaluate(3000, 0, 50) == RenderStallDecision::None,
          suite, "equal after regression stays None");

    // Temporary pause/background (reset_consecutive=false) preserves consecutive count;
    // new session/stream (reset_consecutive=true) clears it.
    RenderStallRecoveryPolicy p3;
    p3.Reset(1000, 100, 50);
    Check(p3.Evaluate(2500, 150, 50) == RenderStallDecision::RecoverDecoder, suite, "trigger 1");
    p3.NoteRecoveryTriggered(2500, 150, 50);
    p3.Reset(3000, 160, 50, /*reset_consecutive=*/false);
    Check(p3.consecutive_recoveries() == 1,
          suite, "pause/background reset preserves consecutive count");
    p3.Reset(4000, 160, 0, /*reset_consecutive=*/true);
    Check(p3.consecutive_recoveries() == 0,
          suite, "new session/stream reset clears consecutive count");
}

void TestSessionRebuildLimit()
{
    const char *suite = "session_rebuild_limit";
    using deskmate::device::EvaluateSessionRebuild;
    using deskmate::device::kMaxSessionRebuilds;

    Check(kMaxSessionRebuilds == 5, suite, "kMaxSessionRebuilds must be 5");

    // Repeated non-I/O handshake timeout / protocol error / pre-streaming PeerReconnect
    int rebuilds = 0;
    for (int i = 1; i <= kMaxSessionRebuilds; ++i) {
        const auto d = EvaluateSessionRebuild(
            /*requested_rebuild=*/true,
            /*enter_disconnected_hold=*/false,
            /*is_io_failure=*/false,
            /*user_initiated_reconnect=*/false,
            /*hung_up=*/false,
            /*stop_requested=*/false,
            rebuilds);
        Check(d.rebuild && !d.enter_disconnected_hold && !d.hit_limit,
              suite, "non-IO failure within limit should rebuild");
        Check(d.next_rebuilds == i, suite, "non-IO failure must increment rebuilds");
        Check(d.sleep_ms == 400, suite, "non-IO failure keeps 400ms backoff");
        rebuilds = d.next_rebuilds;
    }

    // 6th consecutive non-IO failure hits limit and enters disconnected hold
    const auto limit_d = EvaluateSessionRebuild(
        /*requested_rebuild=*/true,
        /*enter_disconnected_hold=*/false,
        /*is_io_failure=*/false,
        /*user_initiated_reconnect=*/false,
        /*hung_up=*/false,
        /*stop_requested=*/false,
        rebuilds);
    Check(limit_d.hit_limit && limit_d.enter_disconnected_hold && !limit_d.rebuild,
          suite, "non-IO failure beyond kMaxSessionRebuilds must enter disconnected hold");
    Check(limit_d.next_rebuilds == kMaxSessionRebuilds,
          suite, "rebuilds must not overflow cap");

    // Mixed non-IO and IO failures share the same rebuild budget
    const auto mixed1 = EvaluateSessionRebuild(true, false, false, false, false, false, 4);
    Check(mixed1.rebuild && mixed1.next_rebuilds == 5, suite, "mixed 5th attempt allowed");
    const auto mixed2 = EvaluateSessionRebuild(true, false, true, false, false, false, mixed1.next_rebuilds);
    Check(mixed2.hit_limit && mixed2.enter_disconnected_hold && !mixed2.rebuild,
          suite, "mixed IO after non-IO hits shared limit");

    // User-initiated soft reconnect is not penalized
    const auto user_d = EvaluateSessionRebuild(true, false, false, true, false, false, 5);
    Check(user_d.rebuild && !user_d.hit_limit && user_d.sleep_ms == 0,
          suite, "user-initiated soft reconnect bypasses auto limit");

    // Hung up / stop_requested exits cleanly without entering hold
    const auto hung_d = EvaluateSessionRebuild(true, false, false, false, true, false, 5);
    Check(!hung_d.rebuild && !hung_d.enter_disconnected_hold, suite, "hung_up exits loop");
    const auto stop_d = EvaluateSessionRebuild(true, false, false, false, false, true, 5);
    Check(!stop_d.rebuild && !stop_d.enter_disconnected_hold, suite, "stop_requested exits loop");

    // Explicit reset (after Streaming or user resume from hold) allows fresh attempts
    const auto fresh_d = EvaluateSessionRebuild(true, false, false, false, false, false, 0);
    Check(fresh_d.rebuild && fresh_d.next_rebuilds == 1 && !fresh_d.hit_limit,
          suite, "after Streaming/user resume rebuilds starts at 0");
}

}  // namespace

int main()
{
    TestRenderStallBackoffAndCap();
    TestRenderStallSingleFrameDoesNotReset();
    TestRenderStallStaticDesktopAndRegression();
    TestSessionRebuildLimit();

    if (g_failures > 0) {
        std::fprintf(stderr, "FAILED: %d session_reconnect_policy assertion(s) failed\n", g_failures);
        return EXIT_FAILURE;
    }
    std::printf("PASS: all HarmonyOS session_reconnect_policy tests passed\n");
    return EXIT_SUCCESS;
}
