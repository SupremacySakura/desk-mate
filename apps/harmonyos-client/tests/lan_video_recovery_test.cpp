#include "../entry/src/main/cpp/video_recovery_policy.hpp"

#include <cstdint>
#include <cstdio>
#include <string>
#include <vector>

using namespace deskmate::device;

namespace {

int g_failures = 0;

void Check(bool cond, const char *test_name, const char *detail)
{
    if (!cond) {
        std::printf("FAIL [%s] %s\n", test_name, detail);
        ++g_failures;
    }
}

constexpr std::int64_t MsToNs(std::int64_t ms)
{
    return ms * 1'000'000LL;
}

// 1. 48-frame queue overflow -> IDR #1 received -> 2nd overflow within 2s
// cooldown -> deferred IDR MUST fire on schedule after cooldown, with NO storm.
void TestSecondOverflowWithinCooldownDefersAndEmitsWithoutStorm()
{
    const char *name = "second_overflow_within_2s_cooldown";
    VideoQueueRecoveryPolicy policy;
    std::size_t queue_size = 0;

    // Initial IDR + 47 P-frames fill queue to 48 frames (119.88Hz ~8.34ms/frame).
    std::int64_t t_ms = 1000;
    auto out = policy.OnPush(queue_size, MsToNs(t_ms), /*keyframe=*/true);
    Check(out.decision == VideoPushDecision::Enqueue, name, "initial IDR enqueued");
    ++queue_size;
    for (int i = 0; i < 47; ++i) {
        t_ms += 8;
        out = policy.OnPush(queue_size, MsToNs(t_ms), /*keyframe=*/false);
        Check(out.decision == VideoPushDecision::Enqueue, name, "fill P-frame enqueued");
        ++queue_size;
    }
    Check(queue_size == kVideoMaxQueuedFrames, name, "queue reached 48");

    // Overflow #1 at t0 = 1400ms.
    const std::int64_t t0_ms = 1400;
    out = policy.OnPush(queue_size, MsToNs(t0_ms), /*keyframe=*/false);
    Check(out.decision == VideoPushDecision::DropOverflow, name, "overflow #1 drops P-frame");
    Check(policy.stats().waiting_for_keyframe, name, "overflow #1 sets waiting_for_keyframe");
    Check(policy.ConsumeKeyframeRequest(MsToNs(t0_ms)), name, "overflow #1 emits IDR #1 immediately");
    Check(!policy.ConsumeKeyframeRequest(MsToNs(t0_ms + 10)), name, "IDR #1 consumed once");

    // Host sends IDR #1 at t0 + 300ms -> supersedes stale 48 frames and resumes.
    const std::int64_t t1_ms = t0_ms + 300;
    out = policy.OnPush(queue_size, MsToNs(t1_ms), /*keyframe=*/true);
    Check(out.decision == VideoPushDecision::Enqueue, name, "IDR #1 enqueued");
    Check(out.clear_stale_queue && out.stale_dropped == 48, name, "IDR #1 clears stale 48 frames");
    queue_size = 1;
    policy.OnFrameRendered();
    Check(!policy.stats().waiting_for_keyframe, name, "IDR #1 clears waiting_for_keyframe");

    // Large scene change stalls decoder again: 47 more P-frames fill queue to 48.
    std::int64_t cur_ms = t1_ms;
    for (int i = 0; i < 47; ++i) {
        cur_ms += 8;
        out = policy.OnPush(queue_size, MsToNs(cur_ms), /*keyframe=*/false);
        Check(out.decision == VideoPushDecision::Enqueue, name, "second burst P-frame enqueued");
        ++queue_size;
    }
    Check(queue_size == kVideoMaxQueuedFrames, name, "queue reached 48 again");

    // Overflow #2 at t2 = t0 + 900ms (inside 2000ms cooldown from t0!).
    const std::int64_t t2_ms = t0_ms + 900;
    out = policy.OnPush(queue_size, MsToNs(t2_ms), /*keyframe=*/false);
    Check(out.decision == VideoPushDecision::DropOverflow, name, "overflow #2 drops P-frame");
    Check(policy.stats().waiting_for_keyframe, name, "overflow #2 enters waiting_for_keyframe");
    Check(policy.stats().deferred_idr_pending, name, "overflow #2 schedules deferred IDR");
    Check(!policy.ConsumeKeyframeRequest(MsToNs(t2_ms)), name, "cooldown suppresses immediate IDR #2");

    // P-frames arrive during remaining cooldown (t0 + 1100ms .. t0 + 1900ms).
    for (std::int64_t ms = t0_ms + 1100; ms <= t0_ms + 1900; ms += 100) {
        out = policy.OnPush(queue_size, MsToNs(ms), /*keyframe=*/false);
        Check(out.decision == VideoPushDecision::DropWaitingKeyframe, name, "waiting P-frame dropped");
        Check(!policy.ConsumeKeyframeRequest(MsToNs(ms)), name, "no IDR before 2s cooldown expires");
    }

    // Cooldown expires at t0 + 2000ms: deferred IDR #2 MUST fire on schedule even
    // via ConsumeKeyframeRequest alone (no P-frame needed to trigger it).
    const std::int64_t t_due_ms = t0_ms + 2000;
    Check(policy.ConsumeKeyframeRequest(MsToNs(t_due_ms)), name,
          "deferred IDR #2 fires on schedule at t0 + 2000ms");
    Check(!policy.stats().deferred_idr_pending, name, "deferred flag cleared after emission");

    // IDR storm prevention: burst of P-frames right after t_due_ms must NOT emit again.
    int extra_idrs = 0;
    for (std::int64_t ms = t_due_ms + 8; ms < t_due_ms + 1900; ms += 50) {
        (void)policy.OnPush(queue_size, MsToNs(ms), /*keyframe=*/false);
        if (policy.ConsumeKeyframeRequest(MsToNs(ms))) {
            ++extra_idrs;
        }
    }
    Check(extra_idrs == 0, name, "no IDR storm within 2s after deferred IDR #2");
    Check(policy.stats().idr_requests_emitted == 2, name, "exact 2 IDR requests emitted");

    // If IDR #2 itself was lost on UDP and still waiting after another 2s, retry once.
    Check(policy.ConsumeKeyframeRequest(MsToNs(t_due_ms + 2000)), name,
          "still waiting after another 2s retries IDR once");
    Check(!policy.ConsumeKeyframeRequest(MsToNs(t_due_ms + 2010)), name,
          "retry IDR does not storm");
}

// 2. Recovery IDR arriving before cooldown expires MUST cancel deferred IDR.
void TestDeferredIdrCancelledWhenRecoveryCompletesBeforeCooldown()
{
    const char *name = "deferred_idr_cancelled_on_recovery";
    VideoQueueRecoveryPolicy policy;
    const std::int64_t t0_ms = 5000;

    // Overflow #1 -> IDR #1.
    (void)policy.OnPush(kVideoMaxQueuedFrames, MsToNs(t0_ms), false);
    Check(policy.ConsumeKeyframeRequest(MsToNs(t0_ms)), name, "IDR #1 emitted");

    // IDR #1 arrives at t0 + 200ms.
    (void)policy.OnPush(kVideoMaxQueuedFrames, MsToNs(t0_ms + 200), true);
    Check(!policy.stats().waiting_for_keyframe, name, "IDR #1 cleared waiting");

    // Overflow #2 at t0 + 700ms inside 2s cooldown -> deferred IDR scheduled.
    (void)policy.OnPush(kVideoMaxQueuedFrames, MsToNs(t0_ms + 700), false);
    Check(policy.stats().deferred_idr_pending, name, "deferred IDR scheduled");

    // Host sends IDR #2 at t0 + 1300ms (before t0 + 2000ms).
    (void)policy.OnPush(kVideoMaxQueuedFrames, MsToNs(t0_ms + 1300), true);
    Check(!policy.stats().waiting_for_keyframe, name, "IDR #2 cleared waiting");
    Check(!policy.stats().deferred_idr_pending, name, "IDR #2 cancelled deferred IDR");

    // After t0 + 2000ms passes, NO deferred IDR may fire.
    Check(!policy.ConsumeKeyframeRequest(MsToNs(t0_ms + 2000)), name,
          "no deferred IDR at t0 + 2000ms after recovery");
    Check(!policy.ConsumeKeyframeRequest(MsToNs(t0_ms + 3000)), name,
          "no deferred IDR at t0 + 3000ms after recovery");
    Check(policy.stats().idr_requests_emitted == 1, name, "only original IDR #1 emitted");
}

// 3. Distinguish received, waiting-for-keyframe dropped, submitted, rendered.
void TestCountersDistinguishReceivedWaitingDroppedSubmittedRendered()
{
    const char *name = "counters_distinguish_stages";
    VideoQueueRecoveryPolicy policy;
    std::int64_t t_ms = 10000;

    // 1 IDR + 2 P-frames submitted, 2 rendered.
    (void)policy.OnPush(0, MsToNs(t_ms), true);
    (void)policy.OnPush(1, MsToNs(t_ms + 8), false);
    (void)policy.OnPush(2, MsToNs(t_ms + 16), false);
    policy.OnFrameRendered();
    policy.OnFrameRendered();

    // Overflow + 4 waiting-for-keyframe P-frames dropped.
    (void)policy.OnPush(kVideoMaxQueuedFrames, MsToNs(t_ms + 100), false);
    for (int i = 1; i <= 4; ++i) {
        (void)policy.OnPush(kVideoMaxQueuedFrames, MsToNs(t_ms + 100 + i * 8), false);
    }

    // Recovery IDR arrives and is submitted + rendered.
    (void)policy.OnPush(kVideoMaxQueuedFrames, MsToNs(t_ms + 300), true);
    policy.OnFrameRendered();

    const auto s = policy.stats();
    Check(s.frames_received == 9, name, "received == 9");
    Check(s.frames_dropped_waiting_keyframe == 5, name, "waiting_keyframe_drops == 5");
    Check(s.frames_submitted == 4, name, "submitted == 4 (excludes waiting drops)");
    Check(s.frames_rendered == 3, name, "rendered == 3");
    Check(s.frames_received == s.frames_submitted + s.frames_dropped_waiting_keyframe,
          name, "received == submitted + waiting_keyframe_drops");
}

// 4. LAN DeviceEngine stall watchdog: local recovery vs false-trigger guards.
void TestLanWatchdogLocalRecoveryAndNoFalseTriggers()
{
    const char *name = "lan_watchdog_local_recovery";
    LanStallRecoveryWatchdog wd;
    wd.Reset(1000);

    // Normal streaming with render progress -> None.
    LanWatchdogSample s{};
    s.now_ms = 1000;
    s.is_streaming = true;
    s.is_video_work_mode = true;
    s.surface_attached = true;
    s.is_background = false;
    s.work_mode = 1;
    s.stream_id = 1;
    s.frames_received = 100;
    s.frames_submitted = 100;
    s.frames_rendered = 100;
    Check(wd.Evaluate(s) == LanRecoveryAction::None, name, "baseline healthy");

    // Static desktop: 5 seconds pass with zero new frames received/submitted/unrecoverable -> None.
    s.now_ms = 6000;
    Check(wd.Evaluate(s) == LanRecoveryAction::None, name, "static desktop does not trigger");

    // Decoder stall: frames received & submitted advance, rendered frozen for 1500ms -> RecoverDecoder.
    s.now_ms = 6500;
    s.frames_received = 160;
    s.frames_submitted = 160;
    Check(wd.Evaluate(s) == LanRecoveryAction::None, name, "500ms stall does not trigger yet");
    s.now_ms = 7500;
    s.frames_received = 280;
    s.frames_submitted = 280;
    Check(wd.Evaluate(s) == LanRecoveryAction::RecoverDecoder, name,
          "1500ms render stall with submitted frames triggers RecoverDecoder");

    // Render resumes -> resets watchdog.
    s.now_ms = 7700;
    s.frames_rendered = 101;
    Check(wd.Evaluate(s) == LanRecoveryAction::None, name, "render resume clears stall");

    // MatePad Pro scenario: lan_unrecoverable accumulates to 10 while rendered stays frozen.
    s.now_ms = 8200;
    s.lan_unrecoverable = 5;
    Check(wd.Evaluate(s) == LanRecoveryAction::None, name, "unrecoverable 500ms waits");
    s.now_ms = 9200;
    s.lan_unrecoverable = 10;
    Check(wd.Evaluate(s) == LanRecoveryAction::RecoverDecoder, name,
          "1500ms stall with lan_unrecoverable triggers local RecoverDecoder");

    // False-trigger guards: paused, background, no Surface, KeyboardTrackpad, mode switch.
    auto check_guard = [&](const char *guard_label, auto mutate) {
        LanStallRecoveryWatchdog g;
        g.Reset(1000);
        LanWatchdogSample gs{};
        gs.now_ms = 1000;
        gs.is_streaming = true;
        gs.is_video_work_mode = true;
        gs.surface_attached = true;
        gs.frames_received = 10;
        gs.frames_submitted = 10;
        gs.frames_rendered = 10;
        (void)g.Evaluate(gs);

        mutate(gs);
        gs.now_ms = 4000;
        gs.frames_received = 300;
        gs.frames_submitted = 300;
        Check(g.Evaluate(gs) == LanRecoveryAction::None, name, guard_label);
    };

    check_guard("paused does not trigger", [](LanWatchdogSample &gs) { gs.is_streaming = false; });
    check_guard("background does not trigger", [](LanWatchdogSample &gs) { gs.is_background = true; });
    check_guard("no surface does not trigger", [](LanWatchdogSample &gs) { gs.surface_attached = false; });
    check_guard("non-video mode does not trigger", [](LanWatchdogSample &gs) { gs.is_video_work_mode = false; });
    check_guard("mode switch resets baseline", [](LanWatchdogSample &gs) { gs.work_mode = 3; });
}

// 5. Index.ets 4s reconnect watchdog: prioritize local recovery, preserve
// genuine disconnect reconnect, avoid false triggers.
void TestDisplayWatchdogPrioritizesLocalRecoveryAndPreservesDisconnect()
{
    const char *name = "display_watchdog_lan_recovery";

    // Case A: Local recovery fires at 1.5s and render resumes at 4.5s -> NO reconnect.
    {
        DisplayRecoveryWatchdog wd;
        wd.Reset(1000);
        DisplayWatchdogSample s{};
        s.now_ms = 1000;
        s.is_lan_transport = true;
        s.is_streaming = true;
        s.in_foreground_with_surface = true;
        s.work_mode = 1;
        s.fps = 120;
        s.frames_received = 100;
        s.frames_submitted = 100;
        s.frames_rendered = 100;
        Check(wd.Evaluate(s) == DisplayWatchdogAction::None, name, "A: healthy");

        // Stall starts, fps drops to 0, native local recovery fires at t=2600ms.
        s.now_ms = 2600;
        s.fps = 0;
        s.frames_received = 250;
        s.frames_submitted = 250;
        s.decoder_recoveries = 1;
        Check(wd.Evaluate(s) == DisplayWatchdogAction::None, name, "A: local recovery noted at 2.6s");

        // At t=5000ms (4.0s since last render, but inside local recovery grace window: 2600+2500=5100ms).
        s.now_ms = 5000;
        s.frames_received = 400;
        s.frames_submitted = 260;
        Check(wd.Evaluate(s) == DisplayWatchdogAction::None, name,
              "A: local recovery grace avoids premature 4s reconnect");

        // Render recovers at t=5050ms.
        s.now_ms = 5050;
        s.frames_rendered = 101;
        s.fps = 60;
        Check(wd.Evaluate(s) == DisplayWatchdogAction::None, name, "A: recovered without reconnect");
    }

    // Case B: Genuine unrecoverable stall even after local recovery -> MUST reconnect.
    {
        DisplayRecoveryWatchdog wd;
        wd.Reset(1000);
        DisplayWatchdogSample s{};
        s.now_ms = 1000;
        s.is_lan_transport = true;
        s.is_streaming = true;
        s.in_foreground_with_surface = true;
        s.work_mode = 1;
        s.fps = 120;
        s.frames_received = 100;
        s.frames_submitted = 100;
        s.frames_rendered = 100;
        (void)wd.Evaluate(s);

        s.now_ms = 2600;
        s.fps = 0;
        s.frames_received = 200;
        s.decoder_recoveries = 1;
        (void)wd.Evaluate(s);

        // Even if decoder_recoveries keeps bumping, grace is bounded (max 1 extension)
        // so genuine disconnect / wedged pipeline still reconnects!
        s.now_ms = 5200;
        s.frames_received = 400;
        s.decoder_recoveries = 2;
        Check(wd.Evaluate(s) == DisplayWatchdogAction::TriggerReconnect, name,
              "B: genuine persistent stall still triggers reconnect after bounded grace");
    }

    // Case C: Paused for 5s then resumed to streaming -> MUST NOT immediately reconnect!
    {
        DisplayRecoveryWatchdog wd;
        wd.Reset(1000);
        DisplayWatchdogSample s{};
        s.now_ms = 1000;
        s.is_lan_transport = true;
        s.is_streaming = true;
        s.in_foreground_with_surface = true;
        s.work_mode = 1;
        s.fps = 60;
        s.frames_received = 50;
        s.frames_submitted = 50;
        s.frames_rendered = 50;
        (void)wd.Evaluate(s);

        // Paused for 5s with a stray frame received right before pause.
        s.is_streaming = false;
        s.fps = 0;
        s.frames_received = 51;
        s.now_ms = 6000;
        Check(wd.Evaluate(s) == DisplayWatchdogAction::None, name, "C: paused does not trigger");

        // Resumed at 6100ms before first new frame renders.
        s.is_streaming = true;
        s.now_ms = 6100;
        Check(wd.Evaluate(s) == DisplayWatchdogAction::None, name,
              "C: resume from 5s pause does not immediately trigger 4s reconnect");
    }

    // Case D: Mode switch resets baseline (no false trigger).
    {
        DisplayRecoveryWatchdog wd;
        wd.Reset(1000);
        DisplayWatchdogSample s{};
        s.now_ms = 1000;
        s.is_lan_transport = true;
        s.is_streaming = true;
        s.in_foreground_with_surface = true;
        s.work_mode = 1;
        s.fps = 60;
        s.frames_received = 50;
        s.frames_rendered = 50;
        (void)wd.Evaluate(s);

        s.now_ms = 4900;
        s.fps = 0;
        s.frames_received = 80;
        s.work_mode = 3;  // switched to mirror
        Check(wd.Evaluate(s) == DisplayWatchdogAction::None, name,
              "D: work mode switch resets progress baseline");
    }
}

}  // namespace

int main()
{
    TestSecondOverflowWithinCooldownDefersAndEmitsWithoutStorm();
    TestDeferredIdrCancelledWhenRecoveryCompletesBeforeCooldown();
    TestCountersDistinguishReceivedWaitingDroppedSubmittedRendered();
    TestLanWatchdogLocalRecoveryAndNoFalseTriggers();
    TestDisplayWatchdogPrioritizesLocalRecoveryAndPreservesDisconnect();

    if (g_failures > 0) {
        std::printf("FAILED: %d assertion(s) failed\n", g_failures);
        return 1;
    }
    std::printf("PASS: all HarmonyOS LAN video recovery tests passed\n");
    return 0;
}
