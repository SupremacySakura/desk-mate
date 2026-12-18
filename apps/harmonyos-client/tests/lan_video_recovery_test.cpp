#include "../entry/src/main/cpp/video_recovery_policy.hpp"
#include "deskmate/byte_io.hpp"
#include "deskmate/clock.hpp"
#include "deskmate/session.hpp"

#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <deque>
#include <string>
#include <vector>

using namespace deskmate::device;
using namespace deskmate::protocol;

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

// ============================================================================
// In-memory bidirectional ByteIo for real HostSession <-> DeviceSession tests
// ============================================================================
struct LoopbackPipe {
    std::deque<std::uint8_t> host_to_device;
    std::deque<std::uint8_t> device_to_host;
};

class PipeEndpoint final : public ByteIo {
public:
    PipeEndpoint(std::deque<std::uint8_t> &rx, std::deque<std::uint8_t> &tx)
        : rx_(rx), tx_(tx) {}

    IoResult read(std::span<std::uint8_t> destination) override
    {
        if (rx_.empty()) {
            return IoResult{IoStatus::WouldBlock, 0};
        }
        const std::size_t n = std::min(destination.size(), rx_.size());
        for (std::size_t i = 0; i < n; ++i) {
            destination[i] = rx_.front();
            rx_.pop_front();
        }
        return IoResult{IoStatus::Ok, n};
    }

    IoResult write(std::span<const std::uint8_t> source) override
    {
        tx_.insert(tx_.end(), source.begin(), source.end());
        return IoResult{IoStatus::Ok, source.size()};
    }

private:
    std::deque<std::uint8_t> &rx_;
    std::deque<std::uint8_t> &tx_;
};

// Production-faithful LAN video recovery harness wrapping real HostSession +
// DeviceSession + VideoQueueRecoveryPolicy + LanVideoRecoveryCoordinator +
// LanStallRecoveryWatchdog + DisplayRecoveryWatchdog.
struct LanRecoveryHarness {
    ManualClock clock{1'000'000'000ULL};  // starts at t = 1000 ms
    LoopbackPipe pipe;
    PipeEndpoint host_io{pipe.device_to_host, pipe.host_to_device};
    PipeEndpoint device_io{pipe.host_to_device, pipe.device_to_host};
    HostSession host;
    DeviceSession device;

    VideoQueueRecoveryPolicy decoder_policy;
    LanVideoRecoveryCoordinator coordinator;
    LanStallRecoveryWatchdog lan_watchdog;
    DisplayRecoveryWatchdog display_watchdog;

    std::size_t queued_frames = 0;
    std::uint32_t stream_id = 1;
    bool surface_attached = true;
    bool is_background = false;
    int work_mode = 1;
    std::uint64_t frames_received_total = 0;
    std::uint64_t lan_unrecoverable = 0;
    std::uint64_t decoder_recoveries = 0;
    std::int64_t last_decoder_recovery_ms = -10000;
    std::vector<std::int64_t> accepted_idr_timestamps_ms;

    static CapabilitySet MakeCaps()
    {
        CapabilitySet caps;
        caps.encoders = {VideoEncoder::Hevc, VideoEncoder::H264};
        caps.pixel_formats = {PixelFormat::Nv12};
        caps.resolutions = {DisplayResolution{1920, 1080, 60}};
        return caps;
    }

    static HostSessionConfig MakeHostConfig()
    {
        HostSessionConfig cfg;
        cfg.capabilities = MakeCaps();
        cfg.video_stream_id = 1U;
        return cfg;
    }

    static DeviceSessionConfig MakeDeviceConfig()
    {
        DeviceSessionConfig cfg;
        cfg.session_nonce = 0x55667788U;
        cfg.capabilities = MakeCaps();
        cfg.client_platform = ClientPlatform::HarmonyOS;
        return cfg;
    }

    LanRecoveryHarness()
        : host(host_io, clock, MakeHostConfig()),
          device(device_io, clock, MakeDeviceConfig())
    {
        host.start();
        device.start();
        PumpBoth(10);
        // Complete initial IDR handshake so HostSession & DeviceSession enter Streaming.
        static const std::uint8_t kInitIdr[4] = {0x00, 0x00, 0x00, 0x01};
        (void)host.send_video_frame(
            kInitIdr, static_cast<std::uint64_t>(NowMs()) * 1000ULL,
            /*keyframe=*/true);
        PumpBoth(10);
        (void)device.take_video_frames();
        stream_id = device.video_stream_id() != 0 ? device.video_stream_id() : 1U;
        // Simulate production VideoDecoder::Open(Reset(true, open_now))
        OpenDecoder(stream_id);
        lan_watchdog.Reset(NowMs());
        display_watchdog.Reset(NowMs());
    }

    std::int64_t NowNs() const { return static_cast<std::int64_t>(clock.now_ns()); }
    std::int64_t NowMs() const { return NowNs() / 1'000'000LL; }

    void AdvanceMs(std::int64_t delta_ms)
    {
        std::int64_t remaining = delta_ms;
        while (remaining > 500) {
            clock.advance_ns(500ULL * 1'000'000ULL);
            PumpBoth(2);
            remaining -= 500;
        }
        if (remaining > 0) {
            clock.advance_ns(static_cast<std::uint64_t>(remaining) * 1'000'000ULL);
        }
    }

    void PumpBoth(int rounds = 4)
    {
        for (int i = 0; i < rounds; ++i) {
            host.pump();
            device.pump();
        }
    }

    // Simulates production VideoDecoder::Open + DeviceEngine::EnsureDecoder on LAN.
    void OpenDecoder(std::uint32_t target_stream_id)
    {
        stream_id = target_stream_id;
        queued_frames = 0;
        const std::int64_t open_now_ns = NowNs();
        decoder_policy.Reset(/*initial_waiting_for_keyframe=*/true, open_now_ns);
        coordinator.OnDecoderOpened(target_stream_id, open_now_ns);
        decoder_policy.SyncThrottleAnchor(coordinator.throttle_anchor_ns());
    }

    IdrRequestResult RequestLanIdrIfAllowed()
    {
        const std::int64_t now_ns = NowNs();
        if (device.state() != SessionState::Streaming) {
            coordinator.RecordIdrAttempt(now_ns, IdrRequestResult::InvalidState);
            return IdrRequestResult::InvalidState;
        }
        if (!coordinator.CanRequestNewIdr(now_ns)) {
            coordinator.RecordIdrAttempt(now_ns, IdrRequestResult::Throttled);
            return IdrRequestResult::Throttled;
        }
        const SessionCommandStatus st = device.request_idr();
        IdrRequestResult res = IdrRequestResult::InvalidState;
        switch (st) {
            case SessionCommandStatus::Ok:
                res = IdrRequestResult::Accepted;
                accepted_idr_timestamps_ms.push_back(NowMs());
                break;
            case SessionCommandStatus::Duplicate:
                res = IdrRequestResult::Duplicate;
                break;
            case SessionCommandStatus::InvalidState:
            default:
                res = IdrRequestResult::InvalidState;
                break;
        }
        coordinator.RecordIdrAttempt(now_ns, res);
        return res;
    }

    // Simulates DeviceEngine::RecoverDecoder on LAN.
    bool RecoverDecoder()
    {
        if (device.state() != SessionState::Streaming || !surface_attached) {
            return false;
        }
        const std::int64_t now_ms = NowMs();
        if (now_ms - last_decoder_recovery_ms < 1500) {
            return false;
        }
        last_decoder_recovery_ms = now_ms;
        ++decoder_recoveries;
        OpenDecoder(stream_id);
        lan_watchdog.Reset(now_ms);
        const IdrRequestResult res = RequestLanIdrIfAllowed();
        decoder_policy.CompleteKeyframeRequest(NowNs(), res);
        return true;
    }

    // Simulates DeviceEngine::ApplyPendingSurface re-attach on LAN.
    void ReattachSurface()
    {
        surface_attached = true;
        OpenDecoder(stream_id);
        if (device.state() == SessionState::Streaming) {
            const IdrRequestResult res = RequestLanIdrIfAllowed();
            decoder_policy.CompleteKeyframeRequest(NowNs(), res);
        }
    }

    // Simulates Host sending a video frame through real HostSession -> DeviceSession
    // and DeviceEngine::DrainLanVideo pushing it into VideoDecoder.
    void DeliverHostFrame(bool keyframe, bool render_it = false)
    {
        // Flush any queued device->host RequestIdr before host encodes next frame.
        PumpBoth(4);
        static const std::uint8_t kPayload[4] = {0x00, 0x00, 0x00, 0x01};
        (void)host.send_video_frame(
            kPayload, static_cast<std::uint64_t>(NowMs()) * 1000ULL, keyframe);
        PumpBoth(4);
        DrainLanVideoFromSession(render_it);
    }

    void DrainLanVideoFromSession(bool render_new_enqueued = false)
    {
        const bool paused = device.state() == SessionState::Paused;
        auto frames = device.take_video_frames();
        for (const auto &f : frames) {
            if (paused || f.header.video_stream_id != stream_id) {
                continue;
            }
            const bool kf = (f.header.flags & kFlagKeyFrame) != 0;
            const bool was_waiting = decoder_policy.stats().waiting_for_keyframe;
            const auto out = decoder_policy.OnPush(queued_frames, NowNs(), kf);
            ++frames_received_total;
            if (out.clear_stale_queue) {
                queued_frames = 0;
            }
            if (out.decision == VideoPushDecision::Enqueue) {
                ++queued_frames;
                if (kf) {
                    coordinator.OnKeyframeEnqueued(NowMs(), was_waiting);
                }
                if (render_new_enqueued) {
                    RenderQueued(1);
                }
            }
        }
        DrainKeyframeRequest();
    }

    // Simulates UDP/direct push (when frames arrive over UDP without TCP recovery gate).
    void PushUdpFrame(bool keyframe, bool render_it = false)
    {
        if (device.state() == SessionState::Paused) {
            return;
        }
        const bool was_waiting = decoder_policy.stats().waiting_for_keyframe;
        const auto out = decoder_policy.OnPush(queued_frames, NowNs(), keyframe);
        ++frames_received_total;
        if (out.clear_stale_queue) {
            queued_frames = 0;
        }
        if (out.decision == VideoPushDecision::Enqueue) {
            ++queued_frames;
            if (keyframe) {
                coordinator.OnKeyframeEnqueued(NowMs(), was_waiting);
            }
            if (render_it) {
                RenderQueued(1);
            }
        }
    }

    void RenderQueued(std::size_t count)
    {
        const std::size_t n = std::min(count, queued_frames);
        for (std::size_t i = 0; i < n; ++i) {
            --queued_frames;
            decoder_policy.OnFrameRendered();
            coordinator.OnFrameRendered();
        }
    }

    IdrRequestResult DrainKeyframeRequest()
    {
        const std::int64_t now_ns = NowNs();
        if (decoder_policy.HasPendingKeyframeRequest(
                now_ns, coordinator.throttle_anchor_ns())) {
            const IdrRequestResult res = RequestLanIdrIfAllowed();
            decoder_policy.CompleteKeyframeRequest(now_ns, res);
            PumpBoth(2);
            return res;
        }
        return IdrRequestResult::Throttled;
    }

    // Simulates one RunLanConnection loop iteration: DrainLanVideo + Watchdog.
    LanRecoveryAction StepLanLoopIteration()
    {
        PumpBoth(2);
        DrainLanVideoFromSession(false);
        const auto ds = decoder_policy.stats();
        LanWatchdogSample s{};
        s.now_ms = NowMs();
        s.is_streaming = (device.state() == SessionState::Streaming);
        s.is_video_work_mode = (work_mode != 2 && work_mode != 4);
        s.surface_attached = surface_attached;
        s.is_background = is_background;
        s.work_mode = work_mode;
        s.stream_id = stream_id;
        s.frames_received = frames_received_total;
        s.frames_dropped_waiting_keyframe = ds.frames_dropped_waiting_keyframe;
        s.frames_submitted = ds.frames_submitted;
        s.frames_rendered = ds.frames_rendered;
        s.lan_unrecoverable = lan_unrecoverable;
        s.waiting_for_keyframe = ds.waiting_for_keyframe;
        s.deferred_idr_pending = ds.deferred_idr_pending;
        s.idr_response_window_until_ms = coordinator.response_window_until_ms();
        const LanRecoveryAction act = lan_watchdog.Evaluate(s);
        if (act == LanRecoveryAction::RecoverDecoder) {
            (void)RecoverDecoder();
        }
        return act;
    }

    DisplayWatchdogAction EvaluateDisplayWatchdog(int fps)
    {
        const auto ds = decoder_policy.stats();
        DisplayWatchdogSample s{};
        s.now_ms = NowMs();
        s.is_lan_transport = true;
        s.is_streaming = (device.state() == SessionState::Streaming);
        s.in_foreground_with_surface = !is_background && surface_attached;
        s.work_mode = work_mode;
        s.fps = fps;
        s.frames_received = frames_received_total;
        s.frames_dropped_waiting_keyframe = ds.frames_dropped_waiting_keyframe;
        s.frames_submitted = ds.frames_submitted;
        s.frames_rendered = ds.frames_rendered;
        s.lan_unrecoverable = lan_unrecoverable;
        s.decoder_recoveries = decoder_recoveries;
        s.waiting_for_keyframe = ds.waiting_for_keyframe;
        return display_watchdog.Evaluate(s);
    }
};

// ============================================================================
// Existing unit regressions (preserved)
// ============================================================================

// 1. 48-frame queue overflow -> IDR #1 received -> 2nd overflow within 2s
// cooldown -> deferred IDR MUST fire on schedule after cooldown, with NO storm.
void TestSecondOverflowWithinCooldownDefersAndEmitsWithoutStorm()
{
    const char *name = "second_overflow_within_2s_cooldown";
    VideoQueueRecoveryPolicy policy;
    std::size_t queue_size = 0;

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

    const std::int64_t t0_ms = 1400;
    out = policy.OnPush(queue_size, MsToNs(t0_ms), /*keyframe=*/false);
    Check(out.decision == VideoPushDecision::DropOverflow, name, "overflow #1 drops P-frame");
    Check(policy.stats().waiting_for_keyframe, name, "overflow #1 sets waiting_for_keyframe");
    Check(policy.ConsumeKeyframeRequest(MsToNs(t0_ms)), name, "overflow #1 emits IDR #1 immediately");
    Check(!policy.ConsumeKeyframeRequest(MsToNs(t0_ms + 10)), name, "IDR #1 consumed once");

    const std::int64_t t1_ms = t0_ms + 300;
    out = policy.OnPush(queue_size, MsToNs(t1_ms), /*keyframe=*/true);
    Check(out.decision == VideoPushDecision::Enqueue, name, "IDR #1 enqueued");
    Check(out.clear_stale_queue && out.stale_dropped == 48, name, "IDR #1 clears stale 48 frames");
    queue_size = 1;
    policy.OnFrameRendered();
    Check(!policy.stats().waiting_for_keyframe, name, "IDR #1 clears waiting_for_keyframe");

    std::int64_t cur_ms = t1_ms;
    for (int i = 0; i < 47; ++i) {
        cur_ms += 8;
        out = policy.OnPush(queue_size, MsToNs(cur_ms), /*keyframe=*/false);
        Check(out.decision == VideoPushDecision::Enqueue, name, "second burst P-frame enqueued");
        ++queue_size;
    }
    Check(queue_size == kVideoMaxQueuedFrames, name, "queue reached 48 again");

    const std::int64_t t2_ms = t0_ms + 900;
    out = policy.OnPush(queue_size, MsToNs(t2_ms), /*keyframe=*/false);
    Check(out.decision == VideoPushDecision::DropOverflow, name, "overflow #2 drops P-frame");
    Check(policy.stats().waiting_for_keyframe, name, "overflow #2 enters waiting_for_keyframe");
    Check(policy.stats().deferred_idr_pending, name, "overflow #2 schedules deferred IDR");
    Check(!policy.ConsumeKeyframeRequest(MsToNs(t2_ms)), name, "cooldown suppresses immediate IDR #2");

    for (std::int64_t ms = t0_ms + 1100; ms <= t0_ms + 1900; ms += 100) {
        out = policy.OnPush(queue_size, MsToNs(ms), /*keyframe=*/false);
        Check(out.decision == VideoPushDecision::DropWaitingKeyframe, name, "waiting P-frame dropped");
        Check(!policy.ConsumeKeyframeRequest(MsToNs(ms)), name, "no IDR before 2s cooldown expires");
    }

    const std::int64_t t_due_ms = t0_ms + 2000;
    Check(policy.ConsumeKeyframeRequest(MsToNs(t_due_ms)), name,
          "deferred IDR #2 fires on schedule at t0 + 2000ms");
    Check(!policy.stats().deferred_idr_pending, name, "deferred flag cleared after emission");

    int extra_idrs = 0;
    for (std::int64_t ms = t_due_ms + 8; ms < t_due_ms + 1900; ms += 50) {
        (void)policy.OnPush(queue_size, MsToNs(ms), /*keyframe=*/false);
        if (policy.ConsumeKeyframeRequest(MsToNs(ms))) {
            ++extra_idrs;
        }
    }
    Check(extra_idrs == 0, name, "no IDR storm within 2s after deferred IDR #2");
    Check(policy.stats().idr_requests_emitted == 2, name, "exact 2 IDR requests emitted");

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

    (void)policy.OnPush(kVideoMaxQueuedFrames, MsToNs(t0_ms), false);
    Check(policy.ConsumeKeyframeRequest(MsToNs(t0_ms)), name, "IDR #1 emitted");

    (void)policy.OnPush(kVideoMaxQueuedFrames, MsToNs(t0_ms + 200), true);
    Check(!policy.stats().waiting_for_keyframe, name, "IDR #1 cleared waiting");

    (void)policy.OnPush(kVideoMaxQueuedFrames, MsToNs(t0_ms + 700), false);
    Check(policy.stats().deferred_idr_pending, name, "deferred IDR scheduled");

    (void)policy.OnPush(kVideoMaxQueuedFrames, MsToNs(t0_ms + 1300), true);
    Check(!policy.stats().waiting_for_keyframe, name, "IDR #2 cleared waiting");
    Check(!policy.stats().deferred_idr_pending, name, "IDR #2 cancelled deferred IDR");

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

    (void)policy.OnPush(0, MsToNs(t_ms), true);
    (void)policy.OnPush(1, MsToNs(t_ms + 8), false);
    (void)policy.OnPush(2, MsToNs(t_ms + 16), false);
    policy.OnFrameRendered();
    policy.OnFrameRendered();

    (void)policy.OnPush(kVideoMaxQueuedFrames, MsToNs(t_ms + 100), false);
    for (int i = 1; i <= 4; ++i) {
        (void)policy.OnPush(kVideoMaxQueuedFrames, MsToNs(t_ms + 100 + i * 8), false);
    }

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

    s.now_ms = 6000;
    Check(wd.Evaluate(s) == LanRecoveryAction::None, name, "static desktop does not trigger");

    s.now_ms = 6500;
    s.frames_received = 160;
    s.frames_submitted = 160;
    Check(wd.Evaluate(s) == LanRecoveryAction::None, name, "500ms stall does not trigger yet");
    s.now_ms = 7500;
    s.frames_received = 280;
    s.frames_submitted = 280;
    Check(wd.Evaluate(s) == LanRecoveryAction::RecoverDecoder, name,
          "1500ms render stall with submitted frames triggers RecoverDecoder");

    s.now_ms = 7700;
    s.frames_rendered = 101;
    Check(wd.Evaluate(s) == LanRecoveryAction::None, name, "render resume clears stall");

    s.now_ms = 8200;
    s.lan_unrecoverable = 5;
    Check(wd.Evaluate(s) == LanRecoveryAction::None, name, "unrecoverable 500ms waits");
    s.now_ms = 9200;
    s.lan_unrecoverable = 10;
    Check(wd.Evaluate(s) == LanRecoveryAction::RecoverDecoder, name,
          "1500ms stall with lan_unrecoverable triggers local RecoverDecoder");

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
    check_guard("non-video mode (KeyboardTrackpad) does not trigger",
                [](LanWatchdogSample &gs) { gs.is_video_work_mode = false; gs.work_mode = 2; });
    check_guard("non-video mode (DrawingTablet) does not trigger",
                [](LanWatchdogSample &gs) { gs.is_video_work_mode = false; gs.work_mode = 4; });
    check_guard("mode switch resets baseline", [](LanWatchdogSample &gs) { gs.work_mode = 3; });
    check_guard("stream switch resets baseline", [](LanWatchdogSample &gs) { gs.stream_id = 2; });
}

// 5. Index.ets 4s reconnect watchdog (C++ mirror sanity + USB preservation).
void TestDisplayWatchdogPrioritizesLocalRecoveryAndPreservesDisconnect()
{
    const char *name = "display_watchdog_lan_recovery";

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

        s.now_ms = 2600;
        s.fps = 0;
        s.frames_received = 250;
        s.frames_submitted = 250;
        s.decoder_recoveries = 1;
        Check(wd.Evaluate(s) == DisplayWatchdogAction::None, name, "A: local recovery noted at 2.6s");

        s.now_ms = 5000;
        s.frames_received = 400;
        s.frames_submitted = 260;
        Check(wd.Evaluate(s) == DisplayWatchdogAction::None, name,
              "A: local recovery grace avoids premature 4s reconnect");

        s.now_ms = 5050;
        s.frames_rendered = 101;
        s.fps = 60;
        Check(wd.Evaluate(s) == DisplayWatchdogAction::None, name, "A: recovered without reconnect");
    }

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

        s.now_ms = 5200;
        s.frames_received = 400;
        s.decoder_recoveries = 2;
        Check(wd.Evaluate(s) == DisplayWatchdogAction::TriggerReconnect, name,
              "B: genuine persistent stall still triggers reconnect after bounded grace");
    }

    // USB transport: no LAN local recovery grace extension; 4s triggers directly.
    {
        DisplayRecoveryWatchdog wd;
        wd.Reset(1000);
        DisplayWatchdogSample s{};
        s.now_ms = 1000;
        s.is_lan_transport = false;
        s.is_streaming = true;
        s.in_foreground_with_surface = true;
        s.work_mode = 1;
        s.fps = 60;
        s.frames_received = 100;
        s.frames_rendered = 100;
        (void)wd.Evaluate(s);

        s.now_ms = 2600;
        s.fps = 0;
        s.frames_received = 200;
        s.decoder_recoveries = 1;
        Check(wd.Evaluate(s) == DisplayWatchdogAction::None, name, "USB: 1.6s no reconnect yet");

        s.now_ms = 5000;
        s.frames_received = 300;
        Check(wd.Evaluate(s) == DisplayWatchdogAction::TriggerReconnect, name,
              "USB: triggers reconnect at 4s without LAN grace extension");
    }
}

// ============================================================================
// New integration regressions against real DeviceSession + HostSession
// ============================================================================

// 6. Production Open Reset(true, open_now): waiting for keyframe at 1500ms does
// NOT rebuild; at 2000ms deferred IDR fires & clears deferred_idr_pending ->
// SAME loop iteration MUST NOT rebuild. Covers both:
//   Branch A: keyframe arrives within bounded window (with NO subsequent P-frames)
//   Branch B: timeout with no response -> escalates to RecoverDecoder & reconnect
void TestWaitingKeyframeDeferredEmitSameIterationAndBothBranches()
{
    const char *name = "open_reset_deferred_same_iteration";

    // Branch A: Keyframe arrives timely inside bounded response window, with
    // zero subsequent P-frames (static desktop after keyframe).
    {
        LanRecoveryHarness h;
        Check(h.device.state() == SessionState::Streaming, name, "A: session streaming");
        // Establish watchdog baseline at t = 1000ms (open_now = 1000ms).
        Check(h.StepLanLoopIteration() == LanRecoveryAction::None, name, "A: baseline at 1000ms");

        // P-frames arrive while waiting for initial keyframe (suppressed by 2s cooldown).
        h.AdvanceMs(500);  // t = 1500ms
        h.PushUdpFrame(false);
        Check(h.StepLanLoopIteration() == LanRecoveryAction::None, name, "A: t=1500ms no rebuild");
        Check(h.decoder_policy.stats().deferred_idr_pending, name, "A: deferred_idr_pending set");

        h.AdvanceMs(1000);  // t = 2500ms (1500ms stall)
        h.PushUdpFrame(false);
        Check(h.StepLanLoopIteration() == LanRecoveryAction::None, name,
              "A: t=2500ms (1500ms stall) no rebuild while waiting deferred IDR");
        Check(h.decoder_recoveries == 0, name, "A: 0 rebuilds at 1500ms");
        Check(h.accepted_idr_timestamps_ms.empty(), name, "A: 0 accepted IDRs before 2000ms");

        // t = 3000ms (2000ms after open_now): deferred IDR fires and clears
        // deferred_idr_pending. Same loop iteration MUST NOT rebuild!
        h.AdvanceMs(500);  // t = 3000ms
        const LanRecoveryAction act_at_emit = h.StepLanLoopIteration();
        Check(act_at_emit == LanRecoveryAction::None, name,
              "A: same-iteration after 2000ms deferred IDR MUST NOT rebuild");
        Check(!h.decoder_policy.stats().deferred_idr_pending, name,
              "A: deferred_idr_pending cleared after accepted IDR");
        Check(h.decoder_recoveries == 0, name, "A: 0 rebuilds on deferred IDR iteration");
        Check(h.accepted_idr_timestamps_ms.size() == 1 &&
                  h.accepted_idr_timestamps_ms[0] == 3000,
              name, "A: exactly 1 accepted IDR at t=3000ms");
        Check(h.coordinator.response_window_until_ms() == 3000 + kLanIdrResponseWindowMs,
              name, "A: bounded response window opened until 3800ms");

        // Keyframe arrives at t = 3400ms (inside 800ms response window), renders at t = 3420ms,
        // and NO subsequent P-frames ever arrive (static desktop).
        h.AdvanceMs(400);  // t = 3400ms
        h.DeliverHostFrame(/*keyframe=*/true, /*render_it=*/false);
        Check(h.StepLanLoopIteration() == LanRecoveryAction::None, name,
              "A: keyframe enqueued does not trigger immediate rebuild before render");
        h.AdvanceMs(20);  // t = 3420ms
        h.RenderQueued(1);
        Check(h.StepLanLoopIteration() == LanRecoveryAction::None, name,
              "A: keyframe rendered clears stall");

        // 5 seconds of static desktop with zero P-frames -> 0 rebuilds, 0 extra IDRs.
        for (int i = 0; i < 10; ++i) {
            h.AdvanceMs(500);
            Check(h.StepLanLoopIteration() == LanRecoveryAction::None, name,
                  "A: static desktop after keyframe with no P-frames stays stable");
        }
        Check(h.decoder_recoveries == 0, name, "A: total decoder rebuilds == 0");
        Check(h.accepted_idr_timestamps_ms.size() == 1, name, "A: total accepted IDRs == 1");
    }

    // Branch B: Timeout with no keyframe response -> escalates to RecoverDecoder
    // after bounded response window AND triggers reconnect via DisplayRecoveryWatchdog.
    {
        LanRecoveryHarness h;
        Check(h.StepLanLoopIteration() == LanRecoveryAction::None, name, "B: baseline");
        (void)h.EvaluateDisplayWatchdog(0);

        h.AdvanceMs(500);  // t = 1500ms
        h.PushUdpFrame(false);
        Check(h.StepLanLoopIteration() == LanRecoveryAction::None, name, "B: t=1500ms");

        h.AdvanceMs(1000);  // t = 2500ms (1500ms stall)
        h.PushUdpFrame(false);
        Check(h.StepLanLoopIteration() == LanRecoveryAction::None, name, "B: t=2500ms no rebuild");

        h.AdvanceMs(500);  // t = 3000ms (2000ms deferred IDR accepted)
        Check(h.StepLanLoopIteration() == LanRecoveryAction::None, name,
              "B: t=3000ms same-iteration no rebuild");
        Check(h.accepted_idr_timestamps_ms.size() == 1 &&
                  h.accepted_idr_timestamps_ms[0] == 3000,
              name, "B: accepted IDR #1 at t=3000ms");

        // Still inside bounded 800ms window at t = 3700ms -> no rebuild yet.
        h.AdvanceMs(700);  // t = 3700ms
        h.PushUdpFrame(false);
        Check(h.StepLanLoopIteration() == LanRecoveryAction::None, name,
              "B: t=3700ms still inside bounded response window");
        Check(h.decoder_recoveries == 0, name, "B: 0 rebuilds before window expires");

        // At t = 3800ms (response window expired, still no keyframe): escalates!
        h.AdvanceMs(100);  // t = 3800ms
        h.PushUdpFrame(false);
        const LanRecoveryAction escalated = h.StepLanLoopIteration();
        Check(escalated == LanRecoveryAction::RecoverDecoder, name,
              "B: t=3800ms bounded response window expired -> escalates to RecoverDecoder");
        Check(h.decoder_recoveries == 1, name, "B: decoder rebuild count == 1");
        // Shared 2s throttle preserved across rebuild: 3800 - 3000 = 800ms < 2000ms,
        // so RecoverDecoder MUST NOT issue an unthrottled IDR #2!
        Check(h.accepted_idr_timestamps_ms.size() == 1, name,
              "B: shared 2s throttle preserved across rebuild (still 1 accepted IDR)");
        Check(h.coordinator.stats().throttled_idr_requests >= 1, name,
              "B: RecoverDecoder IDR attempt was throttled");

        // DisplayRecoveryWatchdog observes decoder_recoveries == 1 at t=3800ms ->
        // grants single 2.5s grace until 6300ms.
        Check(h.EvaluateDisplayWatchdog(0) == DisplayWatchdogAction::None, name,
              "B: DisplayWatchdog notes local recovery at t=3800ms");
        h.AdvanceMs(2000);  // t = 5800ms (inside single 2.5s grace)
        h.PushUdpFrame(false);
        Check(h.EvaluateDisplayWatchdog(0) == DisplayWatchdogAction::None, name,
              "B: inside single 2.5s local recovery grace at t=5800ms");

        // At t = 6400ms (grace expired at 6300ms, still dead) -> MUST reconnect!
        h.AdvanceMs(600);  // t = 6400ms
        h.PushUdpFrame(false);
        Check(h.EvaluateDisplayWatchdog(0) == DisplayWatchdogAction::TriggerReconnect, name,
              "B: persistent no-response still triggers final reconnect after grace");
    }
}

// 7. Full 48-frame overflow + 2nd overflow within 2s cooldown + deferred emit
// same-iteration + both keyframe-arrives and timeout-no-response paths.
void Test48FrameSecondOverflowIntegrationBothPaths()
{
    const char *name = "48frame_second_overflow_integration";

    auto setup_to_deferred_emit = [&](LanRecoveryHarness &h) {
        // Initial keyframe arrives at t = 1100ms and renders.
        h.AdvanceMs(100);  // t = 1100ms
        h.DeliverHostFrame(true, true);
        Check(h.StepLanLoopIteration() == LanRecoveryAction::None, name, "setup: initial render");

        // Stream runs cleanly past initial 2s open cooldown to t = 3100ms.
        h.AdvanceMs(2000);  // t = 3100ms
        h.DeliverHostFrame(true, true);
        Check(h.StepLanLoopIteration() == LanRecoveryAction::None, name, "setup: healthy at 3100ms");

        // Burst of 48 frames fills queue without rendering (decoder backpressure).
        for (int i = 0; i < 48; ++i) {
            h.AdvanceMs(8);
            h.PushUdpFrame(i == 0, false);
        }
        // t = 3484ms -> advance to 3500ms, 49th frame overflows -> IDR #1 accepted!
        h.AdvanceMs(16);  // t = 3500ms
        h.PushUdpFrame(false);
        Check(h.StepLanLoopIteration() == LanRecoveryAction::None, name, "setup: overflow #1");
        Check(h.accepted_idr_timestamps_ms.size() == 1 &&
                  h.accepted_idr_timestamps_ms[0] == 3500,
              name, "setup: IDR #1 accepted at t=3500ms");

        // Host replies with recovery keyframe at t = 3700ms (clears DeviceRecoveryGate!).
        h.AdvanceMs(200);  // t = 3700ms
        h.DeliverHostFrame(true, true);
        Check(h.StepLanLoopIteration() == LanRecoveryAction::None, name, "setup: IDR #1 recovered");
        Check(!h.device.recovery_gated(), name, "setup: DeviceRecoveryGate cleared by IDR #1");

        // 2nd burst fills 48 frames and overflows at t = 4200ms (700ms after IDR #1 -> deferred).
        for (int i = 0; i < 48; ++i) {
            h.AdvanceMs(8);
            h.PushUdpFrame(i == 0, false);
        }
        h.AdvanceMs(116);  // t = 4200ms
        h.PushUdpFrame(false);
        Check(h.StepLanLoopIteration() == LanRecoveryAction::None, name, "setup: overflow #2 deferred");
        Check(h.decoder_policy.stats().waiting_for_keyframe, name, "setup: waiting_for_keyframe");
        Check(h.decoder_policy.stats().deferred_idr_pending, name, "setup: deferred_idr_pending");

        // At t = 5200ms (1500ms since last render at 3700ms): MUST NOT rebuild yet.
        h.AdvanceMs(1000);  // t = 5200ms
        h.PushUdpFrame(false);
        Check(h.StepLanLoopIteration() == LanRecoveryAction::None, name,
              "setup: t=5200ms (1500ms stall) no premature rebuild before deferred IDR");
        Check(h.decoder_recoveries == 0, name, "setup: 0 rebuilds at 5200ms");

        // At t = 5500ms (3500 + 2000ms): deferred IDR #2 fires & is accepted.
        // Same loop iteration MUST NOT rebuild!
        h.AdvanceMs(300);  // t = 5500ms
        Check(h.StepLanLoopIteration() == LanRecoveryAction::None, name,
              "setup: t=5500ms deferred IDR #2 same-iteration MUST NOT rebuild");
        Check(h.decoder_recoveries == 0, name, "setup: 0 rebuilds on IDR #2 iteration");
        Check(h.accepted_idr_timestamps_ms.size() == 2 &&
                  h.accepted_idr_timestamps_ms[0] == 3500 &&
                  h.accepted_idr_timestamps_ms[1] == 5500,
              name, "setup: exact 2 accepted IDRs at 3500ms and 5500ms");
    };

    // Path A: Keyframe arrives timely at t = 5750ms, renders at 5770ms, no more P-frames.
    {
        LanRecoveryHarness h;
        setup_to_deferred_emit(h);
        h.AdvanceMs(250);  // t = 5750ms
        h.DeliverHostFrame(true, false);
        Check(h.StepLanLoopIteration() == LanRecoveryAction::None, name, "PathA: keyframe enqueued");
        h.AdvanceMs(20);  // t = 5770ms
        h.RenderQueued(1);
        Check(h.StepLanLoopIteration() == LanRecoveryAction::None, name, "PathA: keyframe rendered");
        h.AdvanceMs(3000);  // t = 8770ms, static desktop
        Check(h.StepLanLoopIteration() == LanRecoveryAction::None, name, "PathA: static desktop ok");
        Check(h.decoder_recoveries == 0, name, "PathA: 0 decoder rebuilds");
        Check(h.accepted_idr_timestamps_ms.size() == 2, name, "PathA: 2 accepted IDRs total");
    }

    // Path B: Timeout with no keyframe -> escalates at t = 6300ms (5500 + 800ms).
    {
        LanRecoveryHarness h;
        setup_to_deferred_emit(h);
        h.AdvanceMs(750);  // t = 6250ms (still inside 800ms response window)
        h.PushUdpFrame(false);
        Check(h.StepLanLoopIteration() == LanRecoveryAction::None, name,
              "PathB: t=6250ms inside response window");
        Check(h.decoder_recoveries == 0, name, "PathB: 0 rebuilds at 6250ms");

        h.AdvanceMs(50);  // t = 6300ms (window expired)
        h.PushUdpFrame(false);
        Check(h.StepLanLoopIteration() == LanRecoveryAction::RecoverDecoder, name,
              "PathB: t=6300ms escalates to RecoverDecoder");
        Check(h.decoder_recoveries == 1, name, "PathB: exactly 1 rebuild");
        // Shared 2s throttle from 5500ms suppresses immediate IDR at 6300ms!
        Check(h.accepted_idr_timestamps_ms.size() == 2, name,
              "PathB: still 2 accepted IDRs (rebuild throttled at 6300ms)");
    }
}

// 8. Distinguish Ok, Duplicate, InvalidState, and core's own 150ms protocol retry.
void TestIdrStatusDistinctionAndCoreRetryPreserved()
{
    const char *name = "idr_status_and_core_retry";
    LanRecoveryHarness h;
    h.AdvanceMs(2100);  // t = 3100ms (past initial open cooldown)

    // 1) New request -> Ok (Accepted).
    const IdrRequestResult r1 = h.RequestLanIdrIfAllowed();
    Check(r1 == IdrRequestResult::Accepted, name, "first request_idr returns Accepted");
    Check(h.device.recovery_gated(), name, "core DeviceRecoveryGate is active");
    Check(h.accepted_idr_timestamps_ms.size() == 1 &&
              h.accepted_idr_timestamps_ms[0] == 3100,
          name, "accepted timestamp recorded at 3100ms");

    // 2) Core's own 150ms protocol retry runs on pump() without adding new accepted IDRs.
    h.PumpBoth(2);
    Check(h.host.pending_idr_request().has_value(), name, "host received RequestIdr");
    const std::uint32_t first_recovery_id = h.host.pending_idr_request()->recovery_id;
    h.AdvanceMs(200);  // t = 3300ms (> 150ms retry interval)
    h.PumpBoth(2);
    Check(h.host.pending_idr_request().has_value() &&
              h.host.pending_idr_request()->recovery_id == first_recovery_id,
          name, "core protocol retry keeps same recovery_id");
    Check(h.accepted_idr_timestamps_ms.size() == 1, name,
          "protocol retry does not inflate accepted IDR count");

    // 3) Advance 2000ms past 3100ms while core DeviceRecoveryGate is STILL gated:
    //    shared throttle allows calling session_->request_idr(), which returns Duplicate!
    h.AdvanceMs(1800);  // t = 5100ms
    const IdrRequestResult r2 = h.RequestLanIdrIfAllowed();
    Check(r2 == IdrRequestResult::Duplicate, name,
          "request_idr while DeviceRecoveryGate active returns Duplicate");
    Check(h.coordinator.stats().accepted_idr_requests == 1, name,
          "Duplicate does NOT increment accepted_idr_requests");
    Check(h.coordinator.stats().duplicate_idr_requests == 1, name,
          "Duplicate increments duplicate_idr_requests");
    Check(h.coordinator.stats().last_accepted_idr_ns == MsToNs(3100), name,
          "Duplicate does NOT overwrite last_accepted_idr_ns");

    // 4) Clear DeviceRecoveryGate with a recovery keyframe, then pause session ->
    //    request_idr returns InvalidState and does NOT advance throttle!
    h.DeliverHostFrame(true, true);
    Check(!h.device.recovery_gated(), name, "keyframe cleared DeviceRecoveryGate");
    Check(h.host.pause() == SessionCommandStatus::Ok, name, "host paused session");
    h.PumpBoth(6);
    Check(h.device.state() == SessionState::Paused, name, "device entered Paused");

    h.AdvanceMs(100);  // t = 5200ms
    const IdrRequestResult r3 = h.RequestLanIdrIfAllowed();
    Check(r3 == IdrRequestResult::InvalidState, name,
          "request_idr while Paused returns InvalidState");
    Check(h.coordinator.stats().invalid_state_idr_requests == 1, name,
          "InvalidState increments invalid_state_idr_requests");
    Check(h.coordinator.stats().accepted_idr_requests == 1, name,
          "InvalidState does NOT increment accepted_idr_requests");
    Check(h.coordinator.stats().last_accepted_idr_ns == MsToNs(3100), name,
          "InvalidState does NOT advance last_accepted_idr_ns");

    // Resume on stream_id = 2 -> stream switch resets throttle cleanly and accepts new IDR.
    const StreamProfile resumed_profile{
        VideoEncoder::Hevc, PixelFormat::Nv12, DisplayResolution{1920, 1080, 60}};
    Check(h.host.resume(resumed_profile, /*config_id=*/2, /*video_stream_id=*/2) ==
              SessionCommandStatus::Ok,
          name, "host resumed session on stream 2");
    h.PumpBoth(6);
    h.OpenDecoder(2);
    h.DeliverHostFrame(true, true);
    Check(h.device.state() == SessionState::Streaming, name, "device returned to Streaming");
    Check(h.coordinator.stats().stream_id == 2, name, "coordinator switched to stream 2");
    Check(h.coordinator.stats().last_accepted_idr_ns == 0, name,
          "stream switch cleared previous stream's last_accepted_idr_ns");
}

// 9. Shared 2s throttle across Surface recovery, background/foreground, and
// decoder rebuild on the same stream.
void TestSharedThrottleAcrossSurfaceAndForegroundRecovery()
{
    const char *name = "shared_throttle_surface_foreground";
    LanRecoveryHarness h;

    // Initial keyframe rendered, then move past initial 2s open cooldown.
    h.AdvanceMs(100);  // t = 1100ms
    h.DeliverHostFrame(true, true);
    h.AdvanceMs(2000);  // t = 3100ms

    // Overflow emits IDR #1 at t = 3100ms.
    for (int i = 0; i < 48; ++i) {
        h.PushUdpFrame(i == 0, false);
    }
    h.PushUdpFrame(false);
    Check(h.DrainKeyframeRequest() == IdrRequestResult::Accepted, name,
          "overflow IDR #1 accepted at t=3100ms");
    Check(h.accepted_idr_timestamps_ms.size() == 1 &&
              h.accepted_idr_timestamps_ms[0] == 3100,
          name, "IDR #1 at 3100ms");

    // Host sends keyframe at t = 3200ms so DeviceRecoveryGate is clear.
    h.AdvanceMs(100);  // t = 3200ms
    h.DeliverHostFrame(true, true);

    // Surface detach -> background -> foreground -> surface re-attach at t = 3800ms
    // (only 700ms after IDR #1 on same stream_id = 1): shared 2s throttle MUST suppress!
    h.surface_attached = false;
    h.is_background = true;
    h.AdvanceMs(600);  // t = 3800ms
    Check(h.StepLanLoopIteration() == LanRecoveryAction::None, name,
          "background + detached surface does not trigger stall rebuild");

    h.is_background = false;
    h.ReattachSurface();  // reopens decoder on same stream_id = 1 and attempts IDR
    Check(h.accepted_idr_timestamps_ms.size() == 1, name,
          "surface re-attach within 2s cooldown shares throttle (no extra IDR at 3800ms)");
    Check(h.coordinator.stats().throttled_idr_requests >= 1, name,
          "surface re-attach IDR was throttled");
    Check(h.decoder_policy.stats().deferred_idr_pending, name,
          "deferred_idr_pending set after throttled surface re-attach");

    // Once 2000ms elapses (t = 5100ms), deferred IDR fires automatically!
    h.AdvanceMs(1300);  // t = 5100ms
    Check(h.StepLanLoopIteration() == LanRecoveryAction::None, name,
          "t=5100ms deferred IDR fires cleanly without same-iteration rebuild");
    Check(h.accepted_idr_timestamps_ms.size() == 2 &&
              h.accepted_idr_timestamps_ms[1] == 5100,
          name, "IDR #2 accepted on schedule at t=5100ms");
}

}  // namespace

int main()
{
    TestSecondOverflowWithinCooldownDefersAndEmitsWithoutStorm();
    TestDeferredIdrCancelledWhenRecoveryCompletesBeforeCooldown();
    TestCountersDistinguishReceivedWaitingDroppedSubmittedRendered();
    TestLanWatchdogLocalRecoveryAndNoFalseTriggers();
    TestDisplayWatchdogPrioritizesLocalRecoveryAndPreservesDisconnect();
    TestWaitingKeyframeDeferredEmitSameIterationAndBothBranches();
    Test48FrameSecondOverflowIntegrationBothPaths();
    TestIdrStatusDistinctionAndCoreRetryPreserved();
    TestSharedThrottleAcrossSurfaceAndForegroundRecovery();

    if (g_failures > 0) {
        std::printf("FAILED: %d assertion(s) failed\n", g_failures);
        return 1;
    }
    std::printf("PASS: all HarmonyOS LAN video recovery unit + integration tests passed\n");
    return 0;
}
