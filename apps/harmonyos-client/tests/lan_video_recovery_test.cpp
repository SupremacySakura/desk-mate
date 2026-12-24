#include "../entry/src/main/cpp/harmony_performance_diagnostics.hpp"
#include "../entry/src/main/cpp/video_recovery_policy.hpp"
#include "deskmate/byte_io.hpp"
#include "deskmate/clock.hpp"
#include "deskmate/protocol_core.hpp"
#include "deskmate/session.hpp"

#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <deque>
#include <optional>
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
// Wire-level RequestIdr packet tap + in-memory bidirectional ByteIo
// ============================================================================
class WireRequestIdrCounter {
public:
    void Feed(std::span<const std::uint8_t> bytes)
    {
        buf_.insert(buf_.end(), bytes.begin(), bytes.end());
        while (buf_.size() >= kWireHeaderSize) {
            const auto hdr = decode_header(
                std::span<const std::uint8_t>(buf_.data(), kWireHeaderSize));
            if (!hdr) {
                buf_.erase(buf_.begin());
                continue;
            }
            const std::size_t frame_len =
                kWireHeaderSize + static_cast<std::size_t>(hdr.value().payload_len);
            if (buf_.size() < frame_len) {
                break;
            }
            if (hdr.value().type == static_cast<std::uint8_t>(MessageType::Control)) {
                const auto ctrl = decode_control_payload(
                    std::span<const std::uint8_t>(
                        buf_.data() + kWireHeaderSize, hdr.value().payload_len));
                if (ctrl &&
                    ctrl.value().opcode == ControlOpcode::RequestIdr) {
                    ++request_idr_packets_;
                }
            }
            buf_.erase(buf_.begin(),
                       buf_.begin() + static_cast<std::ptrdiff_t>(frame_len));
        }
    }

    std::uint64_t request_idr_packets() const { return request_idr_packets_; }

private:
    std::vector<std::uint8_t> buf_;
    std::uint64_t request_idr_packets_ = 0;
};

struct LoopbackPipe {
    std::deque<std::uint8_t> host_to_device;
    std::deque<std::uint8_t> device_to_host;
};

class PipeEndpoint final : public ByteIo {
public:
    PipeEndpoint(std::deque<std::uint8_t> &rx, std::deque<std::uint8_t> &tx,
                 WireRequestIdrCounter *tx_tap = nullptr)
        : rx_(rx), tx_(tx), tx_tap_(tx_tap) {}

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
        if (tx_tap_ != nullptr) {
            tx_tap_->Feed(source);
        }
        tx_.insert(tx_.end(), source.begin(), source.end());
        return IoResult{IoStatus::Ok, source.size()};
    }

private:
    std::deque<std::uint8_t> &rx_;
    std::deque<std::uint8_t> &tx_;
    WireRequestIdrCounter *tx_tap_ = nullptr;
};

// Production-faithful LAN video recovery harness wrapping real HostSession +
// DeviceSession + VideoQueueRecoveryPolicy + LanVideoRecoveryCoordinator +
// ExecuteLanIdrRequest + ExecuteLanDecoderRebuild + LanStallRecoveryWatchdog +
// DisplayRecoveryWatchdog.
struct LanRecoveryHarness {
    ManualClock clock{1'000'000'000ULL};  // starts at t = 1000 ms
    LoopbackPipe pipe;
    WireRequestIdrCounter device_tx_tap;
    PipeEndpoint host_io{pipe.device_to_host, pipe.host_to_device};
    PipeEndpoint device_io{pipe.host_to_device, pipe.device_to_host, &device_tx_tap};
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
    std::uint64_t local_request_idr_calls = 0;
    std::uint64_t idr_log_emissions = 0;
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
    std::uint64_t WireRequestIdrPackets() const
    {
        return device_tx_tap.request_idr_packets();
    }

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

    IdrRequestResult RequestLanIdrIfAllowed(std::int64_t now_ns)
    {
        const bool is_streaming = (device.state() == SessionState::Streaming);
        const LanIdrRequestOutcome outcome = ExecuteLanIdrRequest(
            coordinator, now_ns, is_streaming, device.recovery_gated(),
            device.recovery_id(),
            [this]() -> IdrRequestResult {
                ++local_request_idr_calls;
                const SessionCommandStatus st = device.request_idr();
                switch (st) {
                    case SessionCommandStatus::Ok:
                        return IdrRequestResult::Accepted;
                    case SessionCommandStatus::Duplicate:
                        return IdrRequestResult::Duplicate;
                    case SessionCommandStatus::InvalidState:
                    default:
                        return IdrRequestResult::InvalidState;
                }
            },
            [this]() -> std::optional<std::uint32_t> {
                return device.recovery_id();
            });
        if (outcome.result == IdrRequestResult::Accepted) {
            accepted_idr_timestamps_ms.push_back(now_ns / 1'000'000LL);
        }
        if (outcome.should_log) {
            ++idr_log_emissions;
        }
        return outcome.result;
    }

    IdrRequestResult RequestLanIdrIfAllowed()
    {
        return RequestLanIdrIfAllowed(NowNs());
    }

    // Simulates DeviceEngine::RecoverDecoder on LAN using the exact shared
    // production helper ExecuteLanDecoderRebuild.
    bool RecoverDecoder(std::int64_t rebuild_duration_ms = 0)
    {
        if (device.state() != SessionState::Streaming || !surface_attached) {
            return false;
        }
        const std::int64_t rebuild_start_ms = NowMs();
        if (rebuild_start_ms - last_decoder_recovery_ms < 1500) {
            return false;
        }
        last_decoder_recovery_ms = rebuild_start_ms;
        ++decoder_recoveries;
        const auto outcome = ExecuteLanDecoderRebuild(
            lan_watchdog,
            [this]() -> std::int64_t { return NowNs(); },
            [this, rebuild_duration_ms]() -> bool {
                if (rebuild_duration_ms > 0) {
                    AdvanceMs(rebuild_duration_ms);
                }
                OpenDecoder(stream_id);
                return true;
            },
            [this]() -> bool {
                return device.state() == SessionState::Streaming;
            },
            [this](std::int64_t idr_now_ns) -> IdrRequestResult {
                return RequestLanIdrIfAllowed(idr_now_ns);
            },
            [this](std::int64_t idr_now_ns, IdrRequestResult res) {
                decoder_policy.CompleteKeyframeRequest(idr_now_ns, res);
            });
        PumpBoth(2);
        return outcome.reopened;
    }

    // Simulates DeviceEngine::ApplyPendingSurface re-attach on LAN.
    void ReattachSurface()
    {
        surface_attached = true;
        OpenDecoder(stream_id);
        if (device.state() == SessionState::Streaming) {
            const std::int64_t now_ns = NowNs();
            const IdrRequestResult res = RequestLanIdrIfAllowed(now_ns);
            decoder_policy.CompleteKeyframeRequest(now_ns, res);
        }
    }

    // Simulates Host sending a video frame through real HostSession -> DeviceSession
    // and DeviceEngine::DrainLanVideo pushing it into VideoDecoder.
    void DeliverHostFrame(bool keyframe, bool render_it = false)
    {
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
        coordinator.SyncProtocolRecoveryState(
            device.recovery_gated(), device.recovery_id());
        const std::int64_t now_ns = NowNs();
        if (decoder_policy.HasPendingKeyframeRequest(
                now_ns, coordinator.throttle_anchor_ns())) {
            const IdrRequestResult res = RequestLanIdrIfAllowed(now_ns);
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
// Round 1 integration regressions (preserved)
// ============================================================================

void TestWaitingKeyframeDeferredEmitSameIterationAndBothBranches()
{
    const char *name = "open_reset_deferred_same_iteration";

    // Branch A: Keyframe arrives timely inside bounded response window, with
    // zero subsequent P-frames (static desktop after keyframe).
    {
        LanRecoveryHarness h;
        Check(h.device.state() == SessionState::Streaming, name, "A: session streaming");
        Check(h.StepLanLoopIteration() == LanRecoveryAction::None, name, "A: baseline at 1000ms");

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

        h.AdvanceMs(400);  // t = 3400ms
        h.DeliverHostFrame(/*keyframe=*/true, /*render_it=*/false);
        Check(h.StepLanLoopIteration() == LanRecoveryAction::None, name,
              "A: keyframe enqueued does not trigger immediate rebuild before render");
        h.AdvanceMs(20);  // t = 3420ms
        h.RenderQueued(1);
        Check(h.StepLanLoopIteration() == LanRecoveryAction::None, name,
              "A: keyframe rendered clears stall");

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

        h.AdvanceMs(700);  // t = 3700ms
        h.PushUdpFrame(false);
        Check(h.StepLanLoopIteration() == LanRecoveryAction::None, name,
              "B: t=3700ms still inside bounded response window");
        Check(h.decoder_recoveries == 0, name, "B: 0 rebuilds before window expires");

        h.AdvanceMs(100);  // t = 3800ms
        h.PushUdpFrame(false);
        const LanRecoveryAction escalated = h.StepLanLoopIteration();
        Check(escalated == LanRecoveryAction::RecoverDecoder, name,
              "B: t=3800ms bounded response window expired -> escalates to RecoverDecoder");
        Check(h.decoder_recoveries == 1, name, "B: decoder rebuild count == 1");
        Check(h.accepted_idr_timestamps_ms.size() == 1, name,
              "B: shared throttle & in-flight gate prevent extra accepted IDR at 3800ms");

        Check(h.EvaluateDisplayWatchdog(0) == DisplayWatchdogAction::None, name,
              "B: DisplayWatchdog notes local recovery at t=3800ms");
        h.AdvanceMs(2000);  // t = 5800ms
        h.PushUdpFrame(false);
        Check(h.EvaluateDisplayWatchdog(0) == DisplayWatchdogAction::None, name,
              "B: inside single 2.5s local recovery grace at t=5800ms");

        h.AdvanceMs(600);  // t = 6400ms
        h.PushUdpFrame(false);
        Check(h.EvaluateDisplayWatchdog(0) == DisplayWatchdogAction::TriggerReconnect, name,
              "B: persistent no-response still triggers final reconnect after grace");
    }
}

void Test48FrameSecondOverflowIntegrationBothPaths()
{
    const char *name = "48frame_second_overflow_integration";

    auto setup_to_deferred_emit = [&](LanRecoveryHarness &h) {
        h.AdvanceMs(100);  // t = 1100ms
        h.DeliverHostFrame(true, true);
        Check(h.StepLanLoopIteration() == LanRecoveryAction::None, name, "setup: initial render");

        h.AdvanceMs(2000);  // t = 3100ms
        h.DeliverHostFrame(true, true);
        Check(h.StepLanLoopIteration() == LanRecoveryAction::None, name, "setup: healthy at 3100ms");

        for (int i = 0; i < 48; ++i) {
            h.AdvanceMs(8);
            h.PushUdpFrame(i == 0, false);
        }
        h.AdvanceMs(16);  // t = 3500ms
        h.PushUdpFrame(false);
        Check(h.StepLanLoopIteration() == LanRecoveryAction::None, name, "setup: overflow #1");
        Check(h.accepted_idr_timestamps_ms.size() == 1 &&
                  h.accepted_idr_timestamps_ms[0] == 3500,
              name, "setup: IDR #1 accepted at t=3500ms");

        h.AdvanceMs(200);  // t = 3700ms
        h.DeliverHostFrame(true, true);
        Check(h.StepLanLoopIteration() == LanRecoveryAction::None, name, "setup: IDR #1 recovered");
        Check(!h.device.recovery_gated(), name, "setup: DeviceRecoveryGate cleared by IDR #1");

        for (int i = 0; i < 48; ++i) {
            h.AdvanceMs(8);
            h.PushUdpFrame(i == 0, false);
        }
        h.AdvanceMs(116);  // t = 4200ms
        h.PushUdpFrame(false);
        Check(h.StepLanLoopIteration() == LanRecoveryAction::None, name, "setup: overflow #2 deferred");
        Check(h.decoder_policy.stats().waiting_for_keyframe, name, "setup: waiting_for_keyframe");
        Check(h.decoder_policy.stats().deferred_idr_pending, name, "setup: deferred_idr_pending");

        h.AdvanceMs(1000);  // t = 5200ms
        h.PushUdpFrame(false);
        Check(h.StepLanLoopIteration() == LanRecoveryAction::None, name,
              "setup: t=5200ms (1500ms stall) no premature rebuild before deferred IDR");
        Check(h.decoder_recoveries == 0, name, "setup: 0 rebuilds at 5200ms");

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
        h.AdvanceMs(750);  // t = 6250ms
        h.PushUdpFrame(false);
        Check(h.StepLanLoopIteration() == LanRecoveryAction::None, name,
              "PathB: t=6250ms inside response window");
        Check(h.decoder_recoveries == 0, name, "PathB: 0 rebuilds at 6250ms");

        h.AdvanceMs(50);  // t = 6300ms
        h.PushUdpFrame(false);
        Check(h.StepLanLoopIteration() == LanRecoveryAction::RecoverDecoder, name,
              "PathB: t=6300ms escalates to RecoverDecoder");
        Check(h.decoder_recoveries == 1, name, "PathB: exactly 1 rebuild");
        Check(h.accepted_idr_timestamps_ms.size() == 2, name,
              "PathB: still 2 accepted IDRs (rebuild does not issue extra IDR at 6300ms)");
    }
}

void TestIdrStatusDistinctionAndCoreRetryPreserved()
{
    const char *name = "idr_status_and_core_retry";
    LanRecoveryHarness h;
    h.AdvanceMs(2100);  // t = 3100ms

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
    const std::uint64_t wire_after_first = h.WireRequestIdrPackets();
    h.AdvanceMs(200);  // t = 3300ms (> 150ms retry interval)
    h.PumpBoth(2);
    Check(h.host.pending_idr_request().has_value() &&
              h.host.pending_idr_request()->recovery_id == first_recovery_id,
          name, "core protocol retry keeps same recovery_id");
    Check(h.WireRequestIdrPackets() > wire_after_first, name,
          "core 150ms protocol retry emits wire RequestIdr packet");
    Check(h.accepted_idr_timestamps_ms.size() == 1, name,
          "protocol retry does not inflate accepted IDR count");

    // 3) Advance 2000ms past 3100ms while core DeviceRecoveryGate is STILL gated:
    //    - Direct DeviceSession::request_idr() returns Duplicate (core invariant).
    //    - Production RequestLanIdrIfAllowed() suppresses calling request_idr()
    //      and returns SuppressedInFlight without updating throttle or extending grace.
    h.AdvanceMs(1800);  // t = 5100ms
    const std::uint64_t local_calls_before = h.local_request_idr_calls;
    const IdrRequestResult r2 = h.RequestLanIdrIfAllowed();
    Check(r2 == IdrRequestResult::SuppressedInFlight, name,
          "RequestLanIdrIfAllowed while same recovery_id gated returns SuppressedInFlight");
    Check(h.local_request_idr_calls == local_calls_before, name,
          "SuppressedInFlight does NOT call DeviceSession::request_idr()");
    Check(h.device.request_idr() == SessionCommandStatus::Duplicate, name,
          "direct DeviceSession::request_idr() while gated still returns Duplicate");
    Check(h.coordinator.stats().accepted_idr_requests == 1, name,
          "suppression does NOT increment accepted_idr_requests");
    Check(h.coordinator.stats().last_accepted_idr_ns == MsToNs(3100), name,
          "suppression does NOT overwrite last_accepted_idr_ns");

    // Verify RecordIdrAttempt(Duplicate) also never refreshes throttle or extends grace.
    LanVideoRecoveryCoordinator dup_coord;
    dup_coord.OnDecoderOpened(1, MsToNs(1000));
    dup_coord.RecordIdrAttempt(MsToNs(3100), IdrRequestResult::Duplicate);
    Check(dup_coord.response_window_until_ms() == 3900, name,
          "first Duplicate grants single bounded 800ms window");
    Check(dup_coord.throttle_anchor_ns() == MsToNs(1000) &&
              dup_coord.stats().last_accepted_idr_ns == 0,
          name, "Duplicate does NOT refresh throttle_anchor_ns or last_accepted_idr_ns");
    dup_coord.RecordIdrAttempt(MsToNs(3500), IdrRequestResult::Duplicate);
    Check(dup_coord.response_window_until_ms() == 3900, name,
          "second Duplicate does NOT extend bounded response window");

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

    // Resume on stream_id = 2 -> stream switch resets throttle cleanly.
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

void TestSharedThrottleAcrossSurfaceAndForegroundRecovery()
{
    const char *name = "shared_throttle_surface_foreground";
    LanRecoveryHarness h;

    h.AdvanceMs(100);  // t = 1100ms
    h.DeliverHostFrame(true, true);
    h.AdvanceMs(2000);  // t = 3100ms

    for (int i = 0; i < 48; ++i) {
        h.PushUdpFrame(i == 0, false);
    }
    h.PushUdpFrame(false);
    Check(h.DrainKeyframeRequest() == IdrRequestResult::Accepted, name,
          "overflow IDR #1 accepted at t=3100ms");
    Check(h.accepted_idr_timestamps_ms.size() == 1 &&
              h.accepted_idr_timestamps_ms[0] == 3100,
          name, "IDR #1 at 3100ms");

    h.AdvanceMs(100);  // t = 3200ms
    h.DeliverHostFrame(true, true);

    h.surface_attached = false;
    h.is_background = true;
    h.AdvanceMs(600);  // t = 3800ms
    Check(h.StepLanLoopIteration() == LanRecoveryAction::None, name,
          "background + detached surface does not trigger stall rebuild");

    h.is_background = false;
    h.ReattachSurface();
    Check(h.accepted_idr_timestamps_ms.size() == 1, name,
          "surface re-attach within 2s cooldown shares throttle (no extra IDR at 3800ms)");
    Check(h.coordinator.stats().throttled_idr_requests >= 1, name,
          "surface re-attach IDR was throttled");
    Check(h.decoder_policy.stats().deferred_idr_pending, name,
          "deferred_idr_pending set after throttled surface re-attach");

    h.AdvanceMs(1300);  // t = 5100ms
    Check(h.StepLanLoopIteration() == LanRecoveryAction::None, name,
          "t=5100ms deferred IDR fires cleanly without same-iteration rebuild");
    Check(h.accepted_idr_timestamps_ms.size() == 2 &&
              h.accepted_idr_timestamps_ms[1] == 5100,
          name, "IDR #2 accepted on schedule at t=5100ms");
}

// ============================================================================
// Round 2 regression #1:
// Separate decoder rebuild start time from actual post-reopen IDR request time
// ============================================================================
void TestRebuildTimingSeparatesStartAndActualIdrRequest()
{
    const char *name = "round2_rebuild_timing";

    // Case 1A: 1000ms first open -> 4000ms start rebuild -> 4600ms same-stream
    // reopen completes -> IDR requested & accepted AFTER reopen at 4600ms.
    // Assert:
    //   - response_window_until_ms == 5400 (4600 + 800)
    //   - coordinator & queue completion use identical 4600ms timestamp
    //   - at 6000ms (1400ms elapsed): new request still disallowed (Throttled)
    //   - at 6600ms (2000ms elapsed): new request allowed & Accepted
    {
        LanRecoveryHarness h;
        Check(h.NowMs() == 1000, name, "1A: first open at 1000ms");
        Check(h.coordinator.throttle_anchor_ns() == MsToNs(1000), name,
              "1A: initial throttle anchor at 1000ms");

        // Advance to 4000ms and run production RecoverDecoder with 600ms reopen duration.
        h.AdvanceMs(3000);  // t = 4000ms
        Check(h.NowMs() == 4000, name, "1A: rebuild starts at 4000ms");
        Check(h.RecoverDecoder(/*rebuild_duration_ms=*/600), name,
              "1A: RecoverDecoder succeeded");
        Check(h.NowMs() == 4600, name, "1A: same-stream reopen finished at 4600ms");
        Check(h.accepted_idr_timestamps_ms.size() == 1 &&
                  h.accepted_idr_timestamps_ms[0] == 4600,
              name, "1A: IDR accepted at post-reopen 4600ms (not pre-rebuild 4000ms)");
        Check(h.coordinator.throttle_anchor_ns() == MsToNs(4600), name,
              "1A: coordinator throttle_anchor_ns == 4600ms");
        Check(h.decoder_policy.last_idr_request_ns() == MsToNs(4600), name,
              "1A: queue completion received identical 4600ms timestamp");
        Check(h.coordinator.response_window_until_ms() == 5400, name,
              "1A: 800ms response window extends to 5400ms (not 4800ms)");

        // Deliver keyframe at 4700ms so DeviceRecoveryGate clears and we test the 2s throttle.
        h.AdvanceMs(100);  // t = 4700ms
        h.DeliverHostFrame(true, true);
        Check(!h.device.recovery_gated(), name, "1A: gate cleared by keyframe at 4700ms");

        // At 6000ms: only 1400ms elapsed since 4600ms -> MUST NOT allow new IDR!
        h.AdvanceMs(1300);  // t = 6000ms
        Check(h.NowMs() == 6000, name, "1A: at 6000ms");
        const bool can_at_6000 = h.coordinator.CanRequestNewIdr(MsToNs(6000));
        Check(!can_at_6000, name, "1A: 6000ms (1400ms elapsed) still disallowed");
        Check(h.RequestLanIdrIfAllowed() == IdrRequestResult::Throttled, name,
              "1A: RequestLanIdrIfAllowed at 6000ms returns Throttled");
        Check(h.accepted_idr_timestamps_ms.size() == 1, name,
              "1A: still only 1 accepted IDR at 6000ms");

        // At 6600ms: 2000ms elapsed since 4600ms -> MUST allow new IDR!
        h.AdvanceMs(600);  // t = 6600ms
        Check(h.NowMs() == 6600, name, "1A: at 6600ms");
        const bool can_at_6600 = h.coordinator.CanRequestNewIdr(MsToNs(6600));
        Check(can_at_6600, name, "1A: 6600ms (2000ms elapsed) allows new request");
        Check(h.RequestLanIdrIfAllowed() == IdrRequestResult::Accepted, name,
              "1A: RequestLanIdrIfAllowed at 6600ms returns Accepted");
        Check(h.accepted_idr_timestamps_ms.size() == 2 &&
                  h.accepted_idr_timestamps_ms[1] == 6600,
              name, "1A: second IDR accepted at 6600ms");

        std::printf(
            "METRIC [rebuild_600ms] open=1000ms rebuild_start=4000ms reopen_done=4600ms "
            "idr_accepted=%lldms window_until=%lldms can_at_6000=%d can_at_6600=%d\n",
            static_cast<long long>(h.accepted_idr_timestamps_ms[0]),
            static_cast<long long>(5400),
            can_at_6000 ? 1 : 0, can_at_6600 ? 1 : 0);

        // Stream switch resets throttle cleanly.
        h.AdvanceMs(200);  // t = 6800ms
        h.OpenDecoder(2);
        Check(h.coordinator.stats().stream_id == 2 &&
                  h.coordinator.stats().last_accepted_idr_ns == 0 &&
                  h.coordinator.throttle_anchor_ns() == MsToNs(6800),
              name, "1A: stream switch resets throttle anchor & accepted timestamp");
    }

    // Case 1B: Rebuild duration > 800ms (900ms: 4000ms -> 4900ms).
    // Old pre-rebuild timestamp would set response_window_until = 4800ms, already
    // expired at 4900ms! Fixed path MUST set response_window_until = 5700ms.
    {
        LanRecoveryHarness h;
        h.AdvanceMs(3000);  // t = 4000ms
        Check(h.RecoverDecoder(/*rebuild_duration_ms=*/900), name,
              "1B: 900ms RecoverDecoder succeeded");
        Check(h.NowMs() == 4900, name, "1B: reopen finished at 4900ms");
        Check(h.accepted_idr_timestamps_ms.size() == 1 &&
                  h.accepted_idr_timestamps_ms[0] == 4900,
              name, "1B: IDR accepted at 4900ms");
        Check(h.coordinator.response_window_until_ms() == 5700, name,
              "1B: response_window_until == 5700ms (not expired at 4900ms)");

        // Push P-frames during [4900ms, 5600ms]: MUST NOT prematurely rebuild!
        h.PushUdpFrame(false);
        Check(h.StepLanLoopIteration() == LanRecoveryAction::None, name,
              "1B: t=4900ms no immediate rebuild");
        h.AdvanceMs(700);  // t = 5600ms
        h.PushUdpFrame(false);
        Check(h.StepLanLoopIteration() == LanRecoveryAction::None, name,
              "1B: t=5600ms inside 800ms window no rebuild");
        Check(h.decoder_recoveries == 1, name, "1B: still 1 rebuild at 5600ms");

        // After window (5700ms) and waiting-keyframe escalation (4900 + 2200 = 7100ms),
        // watchdog MUST still escalate if no keyframe ever arrived.
        h.AdvanceMs(1500);  // t = 7100ms
        h.PushUdpFrame(false);
        Check(h.StepLanLoopIteration() == LanRecoveryAction::RecoverDecoder, name,
              "1B: t=7100ms escalates after window + 2200ms waiting-keyframe timeout");
        Check(h.decoder_recoveries == 2, name, "1B: escalated to rebuild #2 at 7100ms");

        std::printf(
            "METRIC [rebuild_900ms] rebuild_start=4000ms reopen_done=4900ms "
            "idr_accepted=%lldms window_until=%lldms expired_at_4900=%d\n",
            static_cast<long long>(h.accepted_idr_timestamps_ms[0]),
            static_cast<long long>(5700),
            (4900 >= 5700) ? 1 : 0);
    }
}

// ============================================================================
// Round 2 regression #2:
// Real DeviceSession 500x2ms gated loop: suppress repeated request_idr calls
// and per-iteration logs while preserving core 150ms protocol retries and
// distinguishing local calls vs actual wire RequestIdr packets.
// ============================================================================
void TestGatedRecoverySuppressesRepeatedCallsAndLogs500Iterations()
{
    const char *name = "round2_500x2ms_gated_suppression";

    // Subtest 2A: Self-initiated recovery stays gated past 2s cooldown ->
    // 500 poll iterations at 2ms intervals (1000ms total).
    {
        LanRecoveryHarness h;
        h.AdvanceMs(2100);  // t = 3100ms

        // Overflow -> IDR #1 accepted at 3100ms; DeviceRecoveryGate becomes active.
        for (int i = 0; i < 48; ++i) {
            h.PushUdpFrame(i == 0, false);
        }
        h.PushUdpFrame(false);
        Check(h.DrainKeyframeRequest() == IdrRequestResult::Accepted, name,
              "2A: initial IDR accepted at 3100ms");
        Check(h.device.recovery_gated(), name, "2A: DeviceSession recovery_gated == true");
        Check(h.coordinator.response_window_until_ms() == 3900, name,
              "2A: initial 800ms window until 3900ms");

        // Advance 2000ms to 5100ms while keeping same recovery_id gated (no keyframe sent).
        h.AdvanceMs(2000);  // t = 5100ms
        Check(h.device.recovery_gated(), name, "2A: still gated at 5100ms");

        const std::size_t accepted_before = h.accepted_idr_timestamps_ms.size();
        const std::uint64_t local_calls_before = h.local_request_idr_calls;
        const std::uint64_t logs_before = h.idr_log_emissions;
        const std::uint64_t wire_before = h.WireRequestIdrPackets();

        // 500 iterations at 2ms intervals (5100ms -> 6100ms, 1000ms total)
        for (int i = 0; i < 500; ++i) {
            h.AdvanceMs(2);
            h.PumpBoth(1);
            const IdrRequestResult res = h.DrainKeyframeRequest();
            Check(res == IdrRequestResult::SuppressedInFlight, name,
                  "2A: gated poll returns SuppressedInFlight");
        }

        const std::size_t new_accepted =
            h.accepted_idr_timestamps_ms.size() - accepted_before;
        const std::uint64_t new_local_calls =
            h.local_request_idr_calls - local_calls_before;
        const std::uint64_t new_logs = h.idr_log_emissions - logs_before;
        const std::uint64_t new_wire_packets =
            h.WireRequestIdrPackets() - wire_before;

        Check(new_accepted == 0, name, "2A: 0 newly accepted IDRs during 500x2ms loop");
        Check(new_local_calls == 0, name,
              "2A: 0 redundant local request_idr() calls during 500x2ms loop");
        Check(new_logs == 0, name,
              "2A: 0 redundant log emissions during 500x2ms loop");
        Check(new_wire_packets >= 5 && new_wire_packets <= 8, name,
              "2A: core 150ms protocol retry emitted ~6-7 wire RequestIdr packets in 1000ms");
        Check(h.coordinator.throttle_anchor_ns() == MsToNs(3100), name,
              "2A: throttle anchor NOT refreshed by gated polls");
        Check(h.coordinator.response_window_until_ms() == 3900, name,
              "2A: bounded response window NOT extended by gated polls");

        std::printf(
            "METRIC [gated_500x2ms_self] iterations=500 new_accepted=%zu "
            "new_local_calls=%llu new_logs=%llu new_wire_request_idr_packets=%llu "
            "total_local_calls=%llu total_wire_packets=%llu\n",
            new_accepted,
            static_cast<unsigned long long>(new_local_calls),
            static_cast<unsigned long long>(new_logs),
            static_cast<unsigned long long>(new_wire_packets),
            static_cast<unsigned long long>(h.local_request_idr_calls),
            static_cast<unsigned long long>(h.WireRequestIdrPackets()));
    }

    // Subtest 2B: Externally initiated protocol recovery (e.g. UDP unrecoverable
    // frame called DeviceSession::request_idr() directly) -> 500x2ms poll loop
    // grants at most ONE bounded 800ms grace, logs ONCE, and makes 0 redundant
    // local request_idr() calls while core's 150ms wire retries continue.
    {
        LanRecoveryHarness h;
        h.AdvanceMs(2100);  // t = 3100ms

        // External caller (lan_client.pump_media) triggers protocol recovery gate directly.
        Check(h.device.request_idr() == SessionCommandStatus::Ok, name,
              "2B: external request_idr() activates DeviceRecoveryGate");
        h.PumpBoth(2);
        Check(h.device.recovery_gated(), name, "2B: recovery_gated == true");

        // Decoder is waiting_for_keyframe (from initial Open Reset(true, 1000ms)),
        // and 2s open cooldown has elapsed.
        const std::size_t accepted_before = h.accepted_idr_timestamps_ms.size();
        const std::uint64_t local_calls_before = h.local_request_idr_calls;
        const std::uint64_t logs_before = h.idr_log_emissions;
        const std::uint64_t wire_before = h.WireRequestIdrPackets();

        for (int i = 0; i < 500; ++i) {
            h.AdvanceMs(2);
            h.PumpBoth(1);
            const IdrRequestResult res = h.DrainKeyframeRequest();
            Check(res == IdrRequestResult::SuppressedInFlight, name,
                  "2B: externally gated poll returns SuppressedInFlight");
        }

        const std::size_t new_accepted =
            h.accepted_idr_timestamps_ms.size() - accepted_before;
        const std::uint64_t new_local_calls =
            h.local_request_idr_calls - local_calls_before;
        const std::uint64_t new_logs = h.idr_log_emissions - logs_before;
        const std::uint64_t new_wire_packets =
            h.WireRequestIdrPackets() - wire_before;

        Check(new_accepted == 0, name, "2B: 0 newly accepted IDRs");
        Check(new_local_calls == 0, name, "2B: 0 redundant local request_idr() calls");
        Check(new_logs == 1, name, "2B: exactly 1 observation log across 500 iterations");
        Check(h.coordinator.response_window_until_ms() == 3102 + kLanIdrResponseWindowMs,
              name, "2B: single bounded 800ms grace granted on first observation only");
        Check(h.coordinator.throttle_anchor_ns() == MsToNs(1000), name,
              "2B: throttle anchor NOT refreshed by external gated observation");
        Check(new_wire_packets >= 5 && new_wire_packets <= 8, name,
              "2B: core 150ms wire retries continued (~6-7 packets in 1000ms)");

        std::printf(
            "METRIC [gated_500x2ms_external] iterations=500 new_accepted=%zu "
            "new_local_calls=%llu new_logs=%llu new_wire_request_idr_packets=%llu "
            "window_until=%lldms\n",
            new_accepted,
            static_cast<unsigned long long>(new_local_calls),
            static_cast<unsigned long long>(new_logs),
            static_cast<unsigned long long>(new_wire_packets),
            static_cast<long long>(h.coordinator.response_window_until_ms()));

        // Subtest 2C: Gate clears (host sends keyframe to DeviceSession), but decoder
        // still needs recovery (e.g. reopened/waiting after gate cleared) -> next poll
        // MUST NOT remain stuck suppressed; it immediately accepts a fresh IDR!
        static const std::uint8_t kKf[4] = {0x00, 0x00, 0x00, 0x01};
        (void)h.host.send_video_frame(
            kKf, static_cast<std::uint64_t>(h.NowMs()) * 1000ULL, /*keyframe=*/true);
        h.PumpBoth(4);
        (void)h.device.take_video_frames();  // discard to simulate decoder still waiting
        Check(!h.device.recovery_gated(), name, "2C: DeviceRecoveryGate cleared");
        Check(h.decoder_policy.stats().waiting_for_keyframe, name,
              "2C: decoder still waiting_for_keyframe");

        h.AdvanceMs(10);
        const IdrRequestResult after_clear = h.DrainKeyframeRequest();
        Check(after_clear == IdrRequestResult::Accepted, name,
              "2C: after gate clears, still-waiting decoder immediately accepts fresh IDR");
        Check(h.accepted_idr_timestamps_ms.size() == 1, name,
              "2C: fresh IDR accepted after gate cleared");
    }
}

// ============================================================================
// Round 3 regression #1:
// USB baseline 77f25b3 behavior restored & contrasted with LAN.
// ============================================================================
void TestUsbBaselineRestoredAndContrastedWithLan()
{
    const char *name = "round3_usb_baseline_vs_lan";

    // 1A: USB opened at 1000ms, waiting with no keyframe through 3001ms -> 0 IDR emitted.
    {
        VideoQueueRecoveryPolicy usb;
        usb.Reset(/*initial_waiting_for_keyframe=*/true,
                  /*initial_idr_request_ns=*/MsToNs(1000),
                  /*lan_mode=*/false);
        Check(usb.last_idr_request_ns() == 0, name,
              "1A: USB Reset ignores open_now anchor (last_idr_request_ns == 0)");
        Check(!usb.HasPendingKeyframeRequest(MsToNs(3001)), name,
              "1A: USB does not proactively emit IDR at 3001ms while initially waiting");
        Check(!usb.ConsumeKeyframeRequest(MsToNs(3001)), name,
              "1A: USB ConsumeKeyframeRequest returns false at 3001ms");
        // Drop a P-frame while waiting -> still does NOT arm IDR.
        const auto drop = usb.OnPush(0, MsToNs(3001), /*keyframe=*/false);
        Check(drop.decision == VideoPushDecision::DropWaitingKeyframe, name,
              "1A: USB drops P-frame while initially waiting");
        Check(!usb.ConsumeKeyframeRequest(MsToNs(3001)), name,
              "1A: USB still does not emit IDR after waiting P-frame");

        // Contrast: LAN opened at 1000ms DOES defer-emit at 3000ms.
        VideoQueueRecoveryPolicy lan;
        lan.Reset(/*initial_waiting_for_keyframe=*/true,
                  /*initial_idr_request_ns=*/MsToNs(1000),
                  /*lan_mode=*/true);
        Check(!lan.HasPendingKeyframeRequest(MsToNs(2999)), name,
              "1A: LAN suppresses before 2s open cooldown");
        Check(lan.HasPendingKeyframeRequest(MsToNs(3000)), name,
              "1A: LAN emits deferred IDR at 3000ms");
    }

    // 1B: USB receives keyframe within first 2s, fills 48 frames + incoming P-frame ->
    // consumable once same round; empty polls crossing 2s do NOT re-emit.
    {
        VideoQueueRecoveryPolicy usb;
        usb.Reset(true, 0, /*lan_mode=*/false);
        (void)usb.OnPush(0, MsToNs(1100), /*keyframe=*/true);
        std::size_t q = 1;
        for (int i = 0; i < 47; ++i) {
            (void)usb.OnPush(q, MsToNs(1200 + i * 8), /*keyframe=*/false);
            ++q;
        }
        Check(q == kVideoMaxQueuedFrames, name, "1B: USB queue reached 48 frames");
        const auto ov = usb.OnPush(q, MsToNs(1600), /*keyframe=*/false);
        Check(ov.decision == VideoPushDecision::DropOverflow, name,
              "1B: USB overflow drops P-frame");
        Check(usb.stats().waiting_for_keyframe, name,
              "1B: USB enters waiting_for_keyframe on overflow");
        Check(usb.ConsumeKeyframeRequest(MsToNs(1600)), name,
              "1B: USB consumes overflow IDR once immediately");
        Check(!usb.ConsumeKeyframeRequest(MsToNs(1601)), name,
              "1B: USB second consume same round is false");
        // Empty polls crossing 2s (1600 -> 3600 -> 5000ms) MUST NOT re-emit!
        Check(!usb.HasPendingKeyframeRequest(MsToNs(3600)), name,
              "1B: USB empty poll at +2000ms does not re-emit");
        Check(!usb.ConsumeKeyframeRequest(MsToNs(3600)), name,
              "1B: USB consume at +2000ms is false");
        Check(!usb.ConsumeKeyframeRequest(MsToNs(5000)), name,
              "1B: USB consume at +3400ms is false");
        Check(usb.stats().idr_requests_emitted == 1, name,
              "1B: USB total emitted == 1");
    }

    // 1C: USB same-batch overflow followed by keyframe arrival preserves baseline
    // 77f25b3 semantics: keyframe clears waiting_for_keyframe and stale queue,
    // while keeping the already-armed consumable request.
    {
        VideoQueueRecoveryPolicy usb;
        usb.Reset(true, 0, /*lan_mode=*/false);
        (void)usb.OnPush(0, MsToNs(1000), /*keyframe=*/true);
        const auto ov = usb.OnPush(kVideoMaxQueuedFrames, MsToNs(1500), /*keyframe=*/false);
        Check(ov.decision == VideoPushDecision::DropOverflow, name, "1C: USB overflow armed IDR");
        const auto kf = usb.OnPush(kVideoMaxQueuedFrames, MsToNs(1505), /*keyframe=*/true);
        Check(kf.decision == VideoPushDecision::Enqueue && kf.clear_stale_queue &&
                  kf.stale_dropped == kVideoMaxQueuedFrames,
              name, "1C: USB keyframe enqueued and clears stale 48 frames");
        Check(!usb.stats().waiting_for_keyframe, name,
              "1C: USB keyframe clears waiting_for_keyframe");
        Check(usb.ConsumeKeyframeRequest(MsToNs(1510)), name,
              "1C: USB preserves baseline same-batch armed request after keyframe");
        Check(!usb.ConsumeKeyframeRequest(MsToNs(1511)), name,
              "1C: USB request consumed only once");
    }

    // 1D: USB DisplayRecoveryWatchdog ignores LAN-only activity signals
    // (framesSubmitted, framesDroppedWaitingKeyframe, lanUnrecoverable) and
    // checks framesReceived only.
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

        s.now_ms = 5000;
        s.fps = 0;
        s.frames_submitted = 200;
        s.frames_dropped_waiting_keyframe = 50;
        s.lan_unrecoverable = 10;
        Check(wd.Evaluate(s) == DisplayWatchdogAction::None, name,
              "1D: USB watchdog ignores submitted/waitingDrops/lanUnrecoverable");

        // Advance past another 4000ms with framesReceived advancing -> triggers reconnect.
        s.now_ms = 9000;
        s.frames_received = 101;
        Check(wd.Evaluate(s) == DisplayWatchdogAction::TriggerReconnect, name,
              "1D: USB watchdog triggers reconnect at 4s when framesReceived advances");
    }
}

// ============================================================================
// Round 3 regression #2:
// Decouple protocol recovery cycle from render progress & UDP keyframes;
// expired old response_window_until_ms must never block a new cycle's grace.
// ============================================================================
void TestRound3ProtocolRecoveryDecoupledFromRenderAndUdpKeyframe()
{
    const char *name = "round3_protocol_cycle_decoupled";

    // 2A: Real DeviceSession keeping same recovery_id: 500x2ms polls with
    // old-frame renders interleaved MUST NOT clear latch, re-log, re-call
    // request_idr(), or grant another 800ms grace.
    {
        LanRecoveryHarness h;
        h.AdvanceMs(2100);  // t = 3100ms
        Check(h.device.request_idr() == SessionCommandStatus::Ok, name,
              "2A: activate external protocol recovery gate");
        h.PumpBoth(2);
        Check(h.device.recovery_gated(), name, "2A: recovery_gated == true");
        const auto first_id = h.device.recovery_id();

        const std::uint64_t local_calls_before = h.local_request_idr_calls;
        const std::uint64_t logs_before = h.idr_log_emissions;
        const std::uint64_t wire_before = h.WireRequestIdrPackets();

        // First observation grants single 800ms window and logs once.
        Check(h.DrainKeyframeRequest() == IdrRequestResult::SuppressedInFlight, name,
              "2A: initial observation suppressed");
        const std::int64_t initial_window = h.coordinator.response_window_until_ms();
        Check(initial_window == 3100 + kLanIdrResponseWindowMs, name,
              "2A: initial 800ms window == 3900ms");
        Check(h.idr_log_emissions - logs_before == 1, name,
              "2A: logged exactly once on first observation");

        // 500x2ms loop with interleaved old-frame renders (OnFrameRendered)
        for (int i = 0; i < 500; ++i) {
            h.AdvanceMs(2);
            h.PumpBoth(1);
            if (i % 25 == 0) {
                h.decoder_policy.OnFrameRendered();
                h.coordinator.OnFrameRendered();
            }
            const IdrRequestResult res = h.DrainKeyframeRequest();
            Check(res == IdrRequestResult::SuppressedInFlight, name,
                  "2A: suppressed even after interleaved old-frame render");
        }
        Check(h.device.recovery_id() == first_id, name,
              "2A: same recovery_id throughout 500x2ms loop");
        Check(h.local_request_idr_calls == local_calls_before, name,
              "2A: 0 redundant local request_idr() calls");
        Check(h.idr_log_emissions - logs_before == 1, name,
              "2A: NO duplicate log after old-frame renders");
        Check(h.coordinator.response_window_until_ms() == 0, name,
              "2A: old-frame render did NOT re-grant another 800ms grace");
        const std::uint64_t new_wire = h.WireRequestIdrPackets() - wire_before;
        Check(new_wire >= 5 && new_wire <= 8, name,
              "2A: core 150ms protocol retries preserved");
    }

    // 2B: UDP keyframe arrives while TCP recovery_gated is still true (same
    // recovery_id), then queue overflows again -> zero extra local calls,
    // zero duplicate logs, no second 800ms grace.
    {
        LanRecoveryHarness h;
        h.AdvanceMs(2100);  // t = 3100ms
        Check(h.device.request_idr() == SessionCommandStatus::Ok, name,
              "2B: activate external protocol recovery gate");
        h.PumpBoth(2);
        Check(h.device.recovery_gated(), name, "2B: recovery_gated == true");

        const std::uint64_t local_calls_before = h.local_request_idr_calls;
        const std::uint64_t logs_before = h.idr_log_emissions;

        Check(h.DrainKeyframeRequest() == IdrRequestResult::SuppressedInFlight, name,
              "2B: first observation suppressed");
        const std::int64_t window_after_first = h.coordinator.response_window_until_ms();
        Check(h.idr_log_emissions - logs_before == 1, name, "2B: 1 observation log");

        // UDP keyframe arrives at t = 3200ms (TCP gate still active!).
        h.AdvanceMs(100);
        h.PushUdpFrame(/*keyframe=*/true, /*render_it=*/false);
        Check(h.device.recovery_gated(), name, "2B: TCP gate still active after UDP keyframe");

        // Re-overflow 48 frames + P-frame at t = 4200ms (after first 800ms window expired).
        h.AdvanceMs(1000);
        for (int i = 0; i < 48; ++i) {
            h.PushUdpFrame(/*keyframe=*/false, /*render_it=*/false);
        }
        h.PushUdpFrame(/*keyframe=*/false, /*render_it=*/false);
        const IdrRequestResult res_after_reoverflow = h.DrainKeyframeRequest();
        Check(res_after_reoverflow == IdrRequestResult::SuppressedInFlight, name,
              "2B: re-overflow under same active recovery_id stays SuppressedInFlight");
        Check(h.local_request_idr_calls == local_calls_before, name,
              "2B: 0 extra local request_idr() calls after UDP keyframe + re-overflow");
        Check(h.idr_log_emissions - logs_before == 1, name,
              "2B: 0 duplicate logs after UDP keyframe + re-overflow");
        Check(h.coordinator.response_window_until_ms() == window_after_first, name,
              "2B: NO second 800ms grace granted for same in-flight recovery_id");
    }

    // 2C: Expired old response_window_until_ms must NOT block a NEW recovery_id
    // cycle from getting its single bounded 800ms grace.
    {
        LanVideoRecoveryCoordinator c;
        c.OnDecoderOpened(1, MsToNs(1000));
        Check(c.ObserveActiveProtocolRecovery(1, MsToNs(3100)), name,
              "2C: cycle 1 observed");
        Check(c.response_window_until_ms() == 3900, name,
              "2C: cycle 1 window == 3900ms");

        // Old window (3900ms) is expired when recovery_id=2 begins at 5000ms.
        Check(c.ObserveActiveProtocolRecovery(2, MsToNs(5000)), name,
              "2C: cycle 2 observed as new recovery cycle");
        Check(c.response_window_until_ms() == 5800, name,
              "2C: expired old window did NOT block cycle 2's 800ms grace");

        // Same cycle 2 repeated observation must NOT extend grace again.
        Check(!c.ObserveActiveProtocolRecovery(2, MsToNs(5400)), name,
              "2C: repeated cycle 2 suppressed");
        Check(c.response_window_until_ms() == 5800, name,
              "2C: cycle 2 window NOT extended");

        // Gate clears -> cycle 3 enters at 7000ms -> gets fresh 800ms grace.
        c.SyncProtocolRecoveryState(/*recovery_gated=*/false, std::nullopt);
        Check(c.ObserveActiveProtocolRecovery(3, MsToNs(7000)), name,
              "2C: cycle 3 after gate clear observed");
        Check(c.response_window_until_ms() == 7800, name,
              "2C: cycle 3 gets fresh 800ms grace");
    }
}

// ============================================================================
// Integrated diagnostics + LAN recovery regressions (reusing production
// HarmonyPerformanceDiagnostics, ExecuteLanIdrRequest, ExecuteLanDecoderRebuild,
// VideoQueueRecoveryPolicy, LanVideoRecoveryCoordinator, HostSession,
// DeviceSession).
// ============================================================================
struct IntegratedLanDiagnosticsHarness : LanRecoveryHarness {
    HarmonyPerformanceDiagnostics perf;
    std::uint64_t observed_recovery_id = 0;
    std::uint64_t session_idr_rejects = 0;

    IntegratedLanDiagnosticsHarness()
    {
        perf.ObserveGeneration(1, static_cast<std::uint64_t>(NowNs()));
        perf.ObserveStream(stream_id, static_cast<std::uint64_t>(NowNs()));
    }

    bool ObserveRecoveryRecord(deskmate::platform::RecoveryRequestSource source,
                               std::uint32_t recovery_id,
                               std::uint64_t now_ns)
    {
        if (recovery_id == 0 || recovery_id == observed_recovery_id) {
            return false;
        }
        observed_recovery_id = recovery_id;
        perf.ObserveRecoveryRequest(source, recovery_id, now_ns);
        return true;
    }

    void ObserveAutoRecovery(deskmate::platform::RecoveryRequestSource source,
                             std::uint64_t now_ns)
    {
        if (device.state() != SessionState::Streaming) {
            return;
        }
        const std::optional<std::uint32_t> recovery_id = device.recovery_id();
        if (recovery_id.has_value()) {
            (void)ObserveRecoveryRecord(source, *recovery_id, now_ns);
        }
    }

    LanIdrAccountingOutcome RequestLanIdrWithDiagnostics(
        std::int64_t now_ns, deskmate::platform::RecoveryRequestSource obs_source)
    {
        const bool is_streaming = (device.state() == SessionState::Streaming);
        const LanIdrAccountingOutcome accounting =
            ExecuteLanIdrRequestWithAccounting(
                coordinator, now_ns, is_streaming, device.recovery_gated(),
                device.recovery_id(), obs_source,
                [this]() -> IdrRequestResult {
                    ++local_request_idr_calls;
                    const SessionCommandStatus st = device.request_idr();
                    switch (st) {
                        case SessionCommandStatus::Ok:
                            return IdrRequestResult::Accepted;
                        case SessionCommandStatus::Duplicate:
                            return IdrRequestResult::Duplicate;
                        case SessionCommandStatus::InvalidState:
                        default:
                            return IdrRequestResult::InvalidState;
                    }
                },
                [this]() -> std::optional<std::uint32_t> {
                    return device.recovery_id();
                },
                [this](deskmate::platform::RecoveryRequestSource src,
                       std::uint32_t rec_id, std::uint64_t ts_ns) -> bool {
                    return ObserveRecoveryRecord(src, rec_id, ts_ns);
                },
                [this]() {
                    ++session_idr_rejects;
                });
        if (accounting.request.called_session &&
            accounting.request.result == IdrRequestResult::Accepted) {
            accepted_idr_timestamps_ms.push_back(now_ns / 1'000'000LL);
        }
        if (accounting.request.should_log) {
            ++idr_log_emissions;
        }
        perf.ObserveIdrReject(session_idr_rejects,
                              static_cast<std::uint64_t>(now_ns));
        return accounting;
    }

    void ReattachSurfaceWithDiagnostics()
    {
        surface_attached = true;
        perf.ObserveDecoderRebuild(session_idr_rejects,
                                   static_cast<std::uint64_t>(NowNs()));
        OpenDecoder(stream_id);
        if (device.state() == SessionState::Streaming) {
            const std::int64_t now_ns = NowNs();
            const auto res = RequestLanIdrWithDiagnostics(
                now_ns, deskmate::platform::RecoveryRequestSource::ForegroundResume);
            decoder_policy.CompleteKeyframeRequest(
                now_ns, res.request.result,
                deskmate::platform::RecoveryRequestSource::ForegroundResume);
        }
    }

    bool RecoverDecoderWithDiagnostics(const char *reason,
                                       std::int64_t rebuild_duration_ms = 0)
    {
        if (device.state() != SessionState::Streaming || !surface_attached) {
            return false;
        }
        const std::int64_t rebuild_start_ms = NowMs();
        if (rebuild_start_ms - last_decoder_recovery_ms < 1500) {
            return false;
        }
        last_decoder_recovery_ms = rebuild_start_ms;
        ++decoder_recoveries;
        const auto obs_source = MapDecoderRecoveryReason(reason);
        const auto outcome = ExecuteLanDecoderRebuild(
            lan_watchdog,
            [this]() -> std::int64_t { return NowNs(); },
            [this, rebuild_duration_ms]() -> bool {
                perf.ObserveDecoderRebuild(session_idr_rejects,
                                           static_cast<std::uint64_t>(NowNs()));
                if (rebuild_duration_ms > 0) {
                    AdvanceMs(rebuild_duration_ms);
                }
                OpenDecoder(stream_id);
                return true;
            },
            [this]() -> bool {
                return device.state() == SessionState::Streaming;
            },
            [this, obs_source](std::int64_t idr_now_ns) -> IdrRequestResult {
                return RequestLanIdrWithDiagnostics(idr_now_ns, obs_source)
                    .request.result;
            },
            [this, obs_source](std::int64_t idr_now_ns, IdrRequestResult res) {
                decoder_policy.CompleteKeyframeRequest(idr_now_ns, res,
                                                       obs_source);
            });
        PumpBoth(2);
        return outcome.reopened;
    }

    IdrRequestResult DrainKeyframeRequestWithDiagnostics()
    {
        coordinator.SyncProtocolRecoveryState(device.recovery_gated(),
                                              device.recovery_id());
        const std::int64_t now_ns = NowNs();
        if (decoder_policy.HasPendingKeyframeRequest(
                now_ns, coordinator.throttle_anchor_ns())) {
            const auto pending_source =
                decoder_policy.PendingKeyframeRequestSource();
            const auto acc = RequestLanIdrWithDiagnostics(now_ns, pending_source);
            decoder_policy.CompleteKeyframeRequest(now_ns, acc.request.result,
                                                   pending_source);
            PumpBoth(2);
            return acc.request.result;
        }
        return IdrRequestResult::Throttled;
    }

    void DeliverRecoveryKeyframe()
    {
        PumpBoth(4);
        static const std::uint8_t kKf[4] = {0x00, 0x00, 0x00, 0x01};
        (void)host.send_video_frame(
            kKf, static_cast<std::uint64_t>(NowMs()) * 1000ULL,
            /*keyframe=*/true);
        PumpBoth(4);
        auto frames = device.take_video_frames();
        for (const auto &f : frames) {
            const bool kf = (f.header.flags & kFlagKeyFrame) != 0;
            const auto out = decoder_policy.OnPush(queued_frames, NowNs(), kf);
            if (out.clear_stale_queue) {
                queued_frames = 0;
            }
            if (out.decision == VideoPushDecision::Enqueue) {
                ++queued_frames;
            }
            if (f.recovery_id.has_value()) {
                perf.ObserveRecoveryCompletion(
                    *f.recovery_id, static_cast<std::uint64_t>(NowNs()));
            }
        }
    }
};

void TestIntegratedLanDiagnosticsSingleSendAndSources()
{
    const char *name = "integrated_lan_single_send_and_sources";
    IntegratedLanDiagnosticsHarness h;
    h.AdvanceMs(2100);  // t = 3100ms

    // 1) Surface attach -> ForegroundResume (single send, exact recovery_id)
    const std::uint64_t wire_before_surface = h.WireRequestIdrPackets();
    const auto out1 = h.RequestLanIdrWithDiagnostics(
        h.NowNs(), deskmate::platform::RecoveryRequestSource::ForegroundResume);
    h.PumpBoth(2);
    const std::uint32_t id1 = h.device.recovery_id().value_or(0);
    Check(out1.request.called_session &&
              out1.request.result == IdrRequestResult::Accepted,
          name, "surface_attach accepted via single session call");
    Check(h.local_request_idr_calls == 1, name, "surface_attach calls == 1");
    Check(h.WireRequestIdrPackets() - wire_before_surface == 1, name,
          "surface_attach sends exactly 1 wire RequestIdr");
    Check(id1 != 0 && h.perf.recovery().requests == 1 &&
              h.perf.recovery().last_source == "foreground_resume",
          name, "surface_attach observed as foreground_resume");
    h.AdvanceMs(40);
    h.DeliverRecoveryKeyframe();
    Check(h.perf.recovery().completed == 1, name, "surface_attach completed");

    // 2) lan_render_stall -> RenderStall via ExecuteLanDecoderRebuild
    h.AdvanceMs(2100);
    const std::uint64_t calls_before_stall = h.local_request_idr_calls;
    Check(h.RecoverDecoderWithDiagnostics("lan_render_stall", 100), name,
          "lan_render_stall rebuild succeeded");
    const std::uint32_t id2 = h.device.recovery_id().value_or(0);
    Check(h.local_request_idr_calls - calls_before_stall == 1, name,
          "lan_render_stall issues exactly 1 request_idr call");
    Check(id2 != 0 && id2 != id1 && h.perf.recovery().requests == 2 &&
              h.perf.recovery().last_source == "render_stall",
          name, "lan_render_stall mapped to render_stall");
    h.AdvanceMs(40);
    h.DeliverRecoveryKeyframe();

    // 3) decoder_error -> DecoderError
    h.AdvanceMs(2100);
    Check(h.RecoverDecoderWithDiagnostics("decoder_error", 0), name,
          "decoder_error rebuild succeeded");
    const std::uint32_t id3 = h.device.recovery_id().value_or(0);
    Check(id3 != 0 && id3 != id2 && h.perf.recovery().requests == 3 &&
              h.perf.recovery().last_source == "decoder_error",
          name, "decoder_error mapped to decoder_error");
    h.AdvanceMs(40);
    h.DeliverRecoveryKeyframe();

    // 4) QueueOverflow -> QueueOverflow
    h.AdvanceMs(2100);
    const auto out4 = h.RequestLanIdrWithDiagnostics(
        h.NowNs(), deskmate::platform::RecoveryRequestSource::QueueOverflow);
    h.PumpBoth(2);
    const std::uint32_t id4 = h.device.recovery_id().value_or(0);
    Check(out4.request.called_session &&
              out4.request.result == IdrRequestResult::Accepted,
          name, "queue_overflow accepted");
    Check(id4 != 0 && id4 != id3 && h.perf.recovery().requests == 4 &&
              h.perf.recovery().last_source == "queue_overflow",
          name, "queue_overflow observed as queue_overflow");
    Check(h.local_request_idr_calls == 4 && h.session_idr_rejects == 0 &&
              h.perf.idr_reject().cumulative == 0,
          name, "4 accepted calls == 4 requests, 0 rejects");

    std::printf(
        "METRIC [integrated_lan_sources] calls=%llu requests=%llu completed=%llu "
        "rejects=%llu ids=[%u,%u,%u,%u] last_source=%s\n",
        static_cast<unsigned long long>(h.local_request_idr_calls),
        static_cast<unsigned long long>(h.perf.recovery().requests),
        static_cast<unsigned long long>(h.perf.recovery().completed),
        static_cast<unsigned long long>(h.session_idr_rejects),
        id1, id2, id3, id4, h.perf.recovery().last_source.c_str());
}

void TestIntegratedNoInflationVsRealSessionReject()
{
    const char *name = "integrated_no_inflation_vs_real_and_injected_reject";
    IntegratedLanDiagnosticsHarness h;
    h.AdvanceMs(2100);  // t = 3100ms

    // Accepted IDR #1 -> gate active on real DeviceSession
    const auto accepted = h.RequestLanIdrWithDiagnostics(
        h.NowNs(), deskmate::platform::RecoveryRequestSource::QueueOverflow);
    h.PumpBoth(2);
    Check(accepted.request.called_session &&
              accepted.request.result == IdrRequestResult::Accepted,
          name, "initial IDR accepted");

    // 50x2ms in-flight polls while recovery_gated == true -> SuppressedInFlight
    for (int i = 0; i < 50; ++i) {
        h.AdvanceMs(2);
        h.PumpBoth(1);
        const auto sup = h.RequestLanIdrWithDiagnostics(
            h.NowNs(), deskmate::platform::RecoveryRequestSource::QueueOverflow);
        Check(!sup.request.called_session &&
                  sup.request.result == IdrRequestResult::SuppressedInFlight,
              name, "in-flight poll suppressed without calling session");
    }
    Check(h.local_request_idr_calls == 1, name, "in-flight polls add 0 session calls");
    Check(h.perf.recovery().requests == 1, name, "in-flight polls add 0 requests");
    Check(h.session_idr_rejects == 0 && h.perf.idr_reject().cumulative == 0, name,
          "in-flight polls add 0 rejects");

    // Independent real DeviceSession verification #1: direct request_idr()
    // while recovery_gated == true returns real SessionCommandStatus::Duplicate.
    const SessionCommandStatus real_dup_status = h.device.request_idr();
    Check(real_dup_status == SessionCommandStatus::Duplicate, name,
          "real DeviceSession::request_idr while gated returns Duplicate");

    // Clear gate with keyframe, then request inside 2s throttle -> Throttled
    h.DeliverRecoveryKeyframe();
    Check(!h.device.recovery_gated(), name, "gate cleared");
    h.AdvanceMs(200);
    const auto thr = h.RequestLanIdrWithDiagnostics(
        h.NowNs(), deskmate::platform::RecoveryRequestSource::ForegroundResume);
    Check(!thr.request.called_session &&
              thr.request.result == IdrRequestResult::Throttled,
          name, "within 2s throttle returns Throttled without calling session");
    Check(h.local_request_idr_calls == 1 && h.perf.recovery().requests == 1 &&
              h.session_idr_rejects == 0 && h.perf.idr_reject().cumulative == 0,
          name, "Throttled does not inflate calls, requests, or rejects");

    // Pause session -> non-streaming precheck returns InvalidState with called_session=false
    Check(h.host.pause() == SessionCommandStatus::Ok, name, "host paused");
    h.PumpBoth(6);
    Check(h.device.state() == SessionState::Paused, name, "device paused");
    const auto precheck = h.RequestLanIdrWithDiagnostics(
        h.NowNs(), deskmate::platform::RecoveryRequestSource::QueueOverflow);
    Check(!precheck.request.called_session &&
              precheck.request.result == IdrRequestResult::InvalidState,
          name, "non-streaming precheck does not call session");
    Check(h.session_idr_rejects == 0 && h.perf.idr_reject().cumulative == 0, name,
          "non-streaming precheck does not inflate rejects");

    // Independent real DeviceSession verification #2: direct request_idr()
    // while Paused returns real SessionCommandStatus::InvalidState.
    const SessionCommandStatus real_paused_status = h.device.request_idr();
    Check(real_paused_status == SessionCommandStatus::InvalidState, name,
          "real DeviceSession::request_idr while Paused returns InvalidState");

    // Explicitly labeled INJECTED-return accounting check through shared
    // production helper ExecuteLanIdrRequestWithAccounting.
    LanVideoRecoveryCoordinator injected_coord;
    std::uint64_t injected_session_rejects = 0;
    std::uint64_t injected_observed_requests = 0;
    const auto injected_dup = ExecuteLanIdrRequestWithAccounting(
        injected_coord, h.NowNs(), /*is_streaming=*/true,
        /*recovery_gated=*/false, std::nullopt,
        deskmate::platform::RecoveryRequestSource::QueueOverflow,
        []() { return IdrRequestResult::Duplicate; },
        []() -> std::optional<std::uint32_t> { return 99U; },
        [&](deskmate::platform::RecoveryRequestSource, std::uint32_t,
            std::uint64_t) {
            ++injected_observed_requests;
            return true;
        },
        [&]() { ++injected_session_rejects; });
    const auto injected_inv = ExecuteLanIdrRequestWithAccounting(
        injected_coord, h.NowNs() + MsToNs(2500), /*is_streaming=*/true,
        /*recovery_gated=*/false, std::nullopt,
        deskmate::platform::RecoveryRequestSource::QueueOverflow,
        []() { return IdrRequestResult::InvalidState; },
        []() -> std::optional<std::uint32_t> { return std::nullopt; },
        [&](deskmate::platform::RecoveryRequestSource, std::uint32_t,
            std::uint64_t) {
            ++injected_observed_requests;
            return true;
        },
        [&]() { ++injected_session_rejects; });
    h.perf.ObserveIdrReject(injected_session_rejects,
                            static_cast<std::uint64_t>(h.NowNs() + MsToNs(2500)));
    Check(injected_dup.request.called_session && injected_dup.counted_session_reject &&
              injected_inv.request.called_session && injected_inv.counted_session_reject,
          name, "injected Duplicate/InvalidState counted via shared helper");
    Check(injected_session_rejects == 2 && injected_observed_requests == 0 &&
              h.perf.idr_reject().cumulative == 2,
          name, "injected rejects increment reject count without inflating requests");
    Check(h.perf.recovery().requests == 1, name,
          "rejects do not inflate recovery requests");

    std::printf(
        "METRIC [integrated_no_inflation] calls=%llu requests=%llu "
        "suppressed_checks=%llu throttled=%llu "
        "injected_session_rejects=%llu "
        "real_device_session_duplicate=%d real_device_session_invalid_state=%d\n",
        static_cast<unsigned long long>(h.local_request_idr_calls),
        static_cast<unsigned long long>(h.perf.recovery().requests),
        static_cast<unsigned long long>(h.coordinator.stats().suppressed_in_flight_checks),
        static_cast<unsigned long long>(h.coordinator.stats().throttled_idr_requests),
        static_cast<unsigned long long>(injected_session_rejects),
        real_dup_status == SessionCommandStatus::Duplicate ? 1 : 0,
        real_paused_status == SessionCommandStatus::InvalidState ? 1 : 0);
}

void TestIntegratedProtocolAutoRecoveryDedup()
{
    const char *name = "integrated_protocol_auto_recovery_dedup";
    IntegratedLanDiagnosticsHarness h;
    h.AdvanceMs(2100);

    // Simulate protocol auto-request from lan_client.pump_media (should_request_idr)
    Check(h.device.request_idr() == SessionCommandStatus::Ok, name,
          "protocol auto-request accepted by DeviceSession");
    h.PumpBoth(2);
    const std::uint32_t auto_id = h.device.recovery_id().value_or(0);
    Check(auto_id != 0, name, "auto recovery_id assigned");

    const std::uint64_t t_ns = static_cast<std::uint64_t>(h.NowNs());
    h.ObserveAutoRecovery(deskmate::platform::RecoveryRequestSource::Congestion, t_ns);
    h.ObserveAutoRecovery(deskmate::platform::RecoveryRequestSource::Unknown, t_ns + 1000);
    h.ObserveAutoRecovery(deskmate::platform::RecoveryRequestSource::Congestion, t_ns + 2000);

    Check(h.perf.recovery().requests == 1, name, "same recovery_id deduped to 1");
    Check(h.perf.recovery().congestion_requests == 1, name,
          "congestion_requests == 1");
    Check(h.perf.recovery().last_source == "congestion", name,
          "first source (congestion) preserved after dedup");

    std::printf(
        "METRIC [integrated_auto_dedup] recovery_id=%u requests=%llu "
        "congestion=%llu source=%s\n",
        auto_id,
        static_cast<unsigned long long>(h.perf.recovery().requests),
        static_cast<unsigned long long>(h.perf.recovery().congestion_requests),
        h.perf.recovery().last_source.c_str());
}

void TestIntegratedSameStreamRebuildVsCrossStreamAndGenerationReset()
{
    const char *name = "integrated_rebuild_vs_cross_stream_and_generation";
    IntegratedLanDiagnosticsHarness h;
    h.AdvanceMs(3000);  // t = 4000ms

    // Same-stream rebuild preserves throttle anchor and records 1 RenderStall request
    Check(h.RecoverDecoderWithDiagnostics("lan_render_stall", 500), name,
          "same-stream rebuild succeeded");
    const std::int64_t anchor_after_rebuild = h.coordinator.throttle_anchor_ns();
    Check(anchor_after_rebuild == MsToNs(4500), name,
          "same-stream rebuild sets post-reopen anchor at 4500ms");
    Check(h.perf.recovery().requests == 1 &&
              h.perf.recovery().last_source == "render_stall",
          name, "same-stream rebuild recorded 1 render_stall request");

    // Clear gate and switch to stream_id = 2 -> isolates diagnostics & coordinator
    h.AdvanceMs(50);
    h.DeliverRecoveryKeyframe();
    h.AdvanceMs(200);  // t = 4750ms
    h.OpenDecoder(2);
    h.perf.ObserveStream(2, static_cast<std::uint64_t>(h.NowNs()));
    h.observed_recovery_id = 0;
    Check(h.coordinator.stats().stream_id == 2 &&
              h.coordinator.throttle_anchor_ns() == MsToNs(4750) &&
              h.coordinator.stats().last_accepted_idr_ns == 0,
          name, "cross-stream switch resets coordinator anchor");
    Check(h.perf.video_stream_id() == 2 && h.perf.recovery().requests == 0,
          name, "cross-stream switch resets diagnostics recovery tracker");

    // New session generation -> isolates stats
    h.AdvanceMs(250);  // t = 5000ms
    h.perf.ObserveGeneration(2, static_cast<std::uint64_t>(h.NowNs()));
    h.coordinator.Reset();
    h.observed_recovery_id = 0;
    Check(h.perf.generation() == 2 && h.perf.recovery().requests == 0 &&
              h.coordinator.throttle_anchor_ns() == 0,
          name, "new session generation isolates diagnostics and coordinator");

    std::printf(
        "METRIC [integrated_stream_gen] rebuild_anchor_ms=%lld "
        "stream2_id=%llu gen=%llu post_reset_requests=%llu\n",
        static_cast<long long>(anchor_after_rebuild / 1'000'000LL),
        static_cast<unsigned long long>(h.perf.video_stream_id()),
        static_cast<unsigned long long>(h.perf.generation()),
        static_cast<unsigned long long>(h.perf.recovery().requests));
}

void TestIntegratedQueueOverflowDiagnosticsAndUsbIsolation()
{
    const char *name = "integrated_queue_overflow_and_usb_isolation";
    auto push_frame = [](VideoQueueRecoveryPolicy &policy, bool lan_mode,
                         std::size_t &queued, std::int64_t now_ns,
                         bool keyframe, VideoDecoderPushCounters &c) {
        const VideoPushOutcome out = ApplyVideoDecoderPush(
            policy, c, queued, now_ns, keyframe, lan_mode);
        if (out.clear_stale_queue && queued > 0) {
            queued = 0;
        }
        if (out.decision == VideoPushDecision::Enqueue) {
            ++queued;
        }
    };

    // LAN: overflow #1 + 3 waiting drops + keyframe supersedes 48 + overflow #2 inside 2s cooldown
    VideoQueueRecoveryPolicy lan;
    lan.Reset(true, 0, /*lan_mode=*/true);
    VideoDecoderPushCounters lan_c{};
    std::size_t lan_q = 0;
    push_frame(lan, true, lan_q, MsToNs(1000), true, lan_c);
    for (int i = 0; i < 47; ++i) {
        push_frame(lan, true, lan_q, MsToNs(1010 + i), false, lan_c);
    }
    push_frame(lan, true, lan_q, MsToNs(1500), false, lan_c);  // overflow #1
    Check(lan.HasPendingKeyframeRequest(MsToNs(1500)), name, "LAN overflow #1 pending");
    lan.CompleteKeyframeRequest(MsToNs(1500), IdrRequestResult::Accepted,
                                deskmate::platform::RecoveryRequestSource::QueueOverflow);
    for (int i = 0; i < 3; ++i) {
        push_frame(lan, true, lan_q, MsToNs(1510 + i), false, lan_c);
    }
    push_frame(lan, true, lan_q, MsToNs(1600), true, lan_c);  // supersedes 48
    for (int i = 0; i < 47; ++i) {
        push_frame(lan, true, lan_q, MsToNs(1610 + i), false, lan_c);
    }
    push_frame(lan, true, lan_q, MsToNs(2000), false, lan_c);  // overflow #2 inside 2s
    Check(lan_c.queue_overflow_drops == 2 && lan_c.idr_wait_rejects == 3 &&
              lan_c.keyframe_superseded_drops == 48 &&
              lan_c.frames_dropped_waiting_keyframe == 5 &&
              lan_c.frames_submitted == 96 &&
              lan_c.deferred_idr_pending,
          name, "LAN queue overflow counters accurate via shared helper");
    Check(lan_c.idr_cooldown_rejects == 0, name,
          "LAN throttling does NOT increment idr_cooldown_rejects");

    // USB: overflow #1 consumed, overflow #2 inside 2s increments idr_cooldown_rejects, no deferred IDR
    VideoQueueRecoveryPolicy usb;
    usb.Reset(true, 0, /*lan_mode=*/false);
    VideoDecoderPushCounters usb_c{};
    std::size_t usb_q = 0;
    push_frame(usb, false, usb_q, MsToNs(1000), true, usb_c);
    for (int i = 0; i < 47; ++i) {
        push_frame(usb, false, usb_q, MsToNs(1010 + i), false, usb_c);
    }
    push_frame(usb, false, usb_q, MsToNs(1500), false, usb_c);  // overflow #1
    Check(usb.ConsumeKeyframeRequest(MsToNs(1500)), name, "USB overflow #1 consumed");
    push_frame(usb, false, usb_q, MsToNs(1600), true, usb_c);  // supersedes 48
    for (int i = 0; i < 47; ++i) {
        push_frame(usb, false, usb_q, MsToNs(1610 + i), false, usb_c);
    }
    push_frame(usb, false, usb_q, MsToNs(2000), false, usb_c);  // overflow #2 inside 2s
    Check(usb_c.queue_overflow_drops == 2 && usb_c.idr_cooldown_rejects == 1 &&
              usb_c.keyframe_superseded_drops == 48 &&
              usb_c.frames_submitted == 96 &&
              !usb_c.deferred_idr_pending &&
              !usb.HasPendingKeyframeRequest(MsToNs(4500)),
          name, "USB counts idr_cooldown_rejects and disables LAN deferred IDR");

    std::printf(
        "METRIC [integrated_queue_usb] lan(ov=%llu,wait=%llu,sup=%llu,sub=%llu,cd_rej=%llu) "
        "usb(ov=%llu,sup=%llu,sub=%llu,cd_rej=%llu,deferred=%d)\n",
        static_cast<unsigned long long>(lan_c.queue_overflow_drops),
        static_cast<unsigned long long>(lan_c.idr_wait_rejects),
        static_cast<unsigned long long>(lan_c.keyframe_superseded_drops),
        static_cast<unsigned long long>(lan_c.frames_submitted),
        static_cast<unsigned long long>(lan_c.idr_cooldown_rejects),
        static_cast<unsigned long long>(usb_c.queue_overflow_drops),
        static_cast<unsigned long long>(usb_c.keyframe_superseded_drops),
        static_cast<unsigned long long>(usb_c.frames_submitted),
        static_cast<unsigned long long>(usb_c.idr_cooldown_rejects),
        usb_c.deferred_idr_pending ? 1 : 0);
}

void TestSameInstanceReopenCumulativeCountersAndRebuildRollback()
{
    const char *name = "same_instance_reopen_cumulative_and_rebuild_rollback";

    auto run_reopen_case = [&](bool lan_mode, const char *mode_label) {
        VideoQueueRecoveryPolicy policy;
        VideoDecoderPushCounters counters{};
        HarmonyPerformanceDiagnostics perf(1'000'000'000ULL);
        perf.ObserveGeneration(1, 1'000'000'000ULL);
        perf.ObserveStream(1, 1'000'000'000ULL);

        // Initial open on stream 1
        policy.Reset(true, MsToNs(1000), lan_mode,
                     deskmate::platform::RecoveryRequestSource::FirstFrame);
        counters.waiting_for_keyframe = true;
        counters.deferred_idr_pending = false;
        std::size_t queued = 0;
        std::uint64_t rendered = 0;

        // Submit 300 frames, render 298
        for (int i = 0; i < 300; ++i) {
            const auto out = ApplyVideoDecoderPush(
                policy, counters, queued, MsToNs(1010 + i * 2), i == 0,
                lan_mode);
            Check(out.decision == VideoPushDecision::Enqueue, name,
                  "initial 300 frames enqueued");
            ++queued;
            if (rendered < 298) {
                --queued;
                ++rendered;
                policy.OnFrameRendered();
            }
        }
        perf.ObserveSubmit(counters.frames_submitted, 2'000'000'000ULL);
        perf.ObserveRender(rendered, 2'000'000'000ULL);
        Check(counters.frames_submitted == 300 && rendered == 298, name,
              "pre-reopen submitted=300 rendered=298");

        // Stream switch reusing the SAME VideoDecoder instance: VideoDecoder::Open
        // resets policy and per-open state while preserving cumulative counters.
        perf.ObserveStream(2, 2'500'000'000ULL);
        queued = 0;
        policy.Reset(true, MsToNs(2500), lan_mode,
                     deskmate::platform::RecoveryRequestSource::FirstFrame);
        counters.waiting_for_keyframe = true;
        counters.deferred_idr_pending = false;

        // Drop a waiting P-frame first: must NOT increment frames_submitted.
        const auto drop_wait = ApplyVideoDecoderPush(
            policy, counters, queued, MsToNs(2510), /*keyframe=*/false,
            lan_mode);
        Check(drop_wait.decision == VideoPushDecision::DropWaitingKeyframe,
              name, "waiting P-frame dropped after reopen");
        Check(counters.frames_submitted == 300 &&
                  counters.frames_dropped_waiting_keyframe == 1 &&
                  counters.idr_wait_rejects == 1,
              name, "waiting drop does not increment frames_submitted");

        // Enqueue 1 keyframe on stream 2 -> cumulative submitted=301, window_delta=1, rollback=0.
        const auto enq = ApplyVideoDecoderPush(
            policy, counters, queued, MsToNs(2520), /*keyframe=*/true,
            lan_mode);
        Check(enq.decision == VideoPushDecision::Enqueue, name,
              "post-reopen keyframe enqueued");
        ++queued;
        perf.ObserveSubmit(counters.frames_submitted, 2'520'000'000ULL);
        perf.ObserveRender(rendered, 2'520'000'000ULL);

        Check(counters.frames_submitted == 301, name,
              "same-instance reopen cumulative submitted == 301");
        Check(counters.frames_received == 302, name,
              "same-instance reopen cumulative received == 302");
        Check(perf.submit().window_delta == 1, name,
              "same-instance reopen submit window_delta == 1");
        Check(!perf.submit().rollback_detected && perf.submit().rollback_count == 0,
              name, "same-instance reopen rollback_count == 0");
        Check(!perf.render().rollback_detected && perf.render().rollback_count == 0,
              name, "same-instance reopen render rollback_count == 0");

        std::printf(
            "METRIC [same_instance_reopen_%s] pre_submitted=300 pre_rendered=298 "
            "after_reopen_push1_submitted=%llu received=%llu wait_drops=%llu "
            "submit_window_delta=%llu rollback_count=%llu\n",
            mode_label,
            static_cast<unsigned long long>(counters.frames_submitted),
            static_cast<unsigned long long>(counters.frames_received),
            static_cast<unsigned long long>(counters.frames_dropped_waiting_keyframe),
            static_cast<unsigned long long>(perf.submit().window_delta),
            static_cast<unsigned long long>(perf.submit().rollback_count));
    };

    run_reopen_case(/*lan_mode=*/true, "lan");
    run_reopen_case(/*lan_mode=*/false, "usb");

    // Known new-instance rebuild vs genuine rollback
    HarmonyPerformanceDiagnostics perf(1'000'000'000ULL);
    perf.ObserveGeneration(1, 1'000'000'000ULL);
    perf.ObserveStream(1, 1'000'000'000ULL);
    perf.ObserveSubmit(300, 1'500'000'000ULL);
    perf.ObserveRender(298, 1'500'000'000ULL);
    perf.ObserveIdrReject(1, 1'500'000'000ULL);

    // Known rebuild rebases decoder counters to 0 -> 0 false rollbacks
    perf.ObserveDecoderRebuild(1, 1'600'000'000ULL);
    perf.ObserveSubmit(0, 1'600'000'000ULL);
    perf.ObserveRender(0, 1'600'000'000ULL);
    perf.ObserveIdrReject(1, 1'600'000'000ULL);
    perf.ObserveSubmit(1, 1'620'000'000ULL);
    perf.ObserveRender(1, 1'620'000'000ULL);
    const std::uint64_t rebuild_rollbacks = perf.submit().rollback_count;
    const std::uint64_t rebuild_submit_delta = perf.submit().window_delta;
    Check(rebuild_rollbacks == 0 && !perf.submit().rollback_detected &&
              rebuild_submit_delta == 1,
          name, "known new-instance rebuild produces 0 false rollbacks");

    // Genuine unexpected counter drop without rebuild -> rollback_count == 1
    perf.ObserveSubmit(10, 1'700'000'000ULL);
    perf.ObserveSubmit(3, 1'750'000'000ULL);
    const std::uint64_t genuine_rollbacks = perf.submit().rollback_count;
    Check(perf.submit().rollback_detected && genuine_rollbacks == 1, name,
          "genuine rollback still detected");

    std::printf(
        "METRIC [new_instance_rebuild_and_genuine_rollback] "
        "rebuild_submit_delta=%llu rebuild_rollbacks=%llu genuine_rollbacks=%llu\n",
        static_cast<unsigned long long>(rebuild_submit_delta),
        static_cast<unsigned long long>(rebuild_rollbacks),
        static_cast<unsigned long long>(genuine_rollbacks));
}

void TestDeferredIdrSourceAttributionAndLifecycle()
{
    const char *name = "deferred_idr_source_attribution_and_lifecycle";
    IntegratedLanDiagnosticsHarness h;

    // 1) Initial open waiting 2s with no overflow (waiting P-frames must NOT
    //    overwrite pending source) -> FirstFrame.
    Check(h.decoder_policy.PendingKeyframeRequestSource() ==
              deskmate::platform::RecoveryRequestSource::FirstFrame,
          name, "initial open pending source is FirstFrame");
    for (int i = 0; i < 5; ++i) {
        h.AdvanceMs(200);
        h.PushUdpFrame(/*keyframe=*/false, /*render_it=*/false);
    }
    Check(h.decoder_policy.PendingKeyframeRequestSource() ==
              deskmate::platform::RecoveryRequestSource::FirstFrame,
          name, "waiting P-frames do not overwrite FirstFrame source");
    h.AdvanceMs(1000);  // t = 3000ms (2000ms since open at 1000ms)
    Check(h.DrainKeyframeRequestWithDiagnostics() == IdrRequestResult::Accepted,
          name, "initial open 2s due request accepted");
    const std::uint32_t id_first = h.device.recovery_id().value_or(0);
    const std::string src_first = h.perf.recovery().last_source;
    Check(h.local_request_idr_calls == 1 && id_first != 0 &&
              src_first == "first_frame",
          name, "initial open 2s deferred IDR attributed to first_frame");
    h.AdvanceMs(40);
    h.DeliverRecoveryKeyframe();

    // 2) Same-stream foreground/surface attach suppressed inside 2s cooldown,
    //    waiting P-frames arrive, then fires when due -> ForegroundResume.
    h.AdvanceMs(500);  // inside 2s cooldown from 3000ms
    h.ReattachSurfaceWithDiagnostics();
    Check(h.local_request_idr_calls == 1 && h.decoder_policy.stats().deferred_idr_pending,
          name, "surface attach inside cooldown is throttled & deferred");
    Check(h.decoder_policy.PendingKeyframeRequestSource() ==
              deskmate::platform::RecoveryRequestSource::ForegroundResume,
          name, "throttled surface attach preserves ForegroundResume source");
    for (int i = 0; i < 4; ++i) {
        h.AdvanceMs(100);
        h.PushUdpFrame(/*keyframe=*/false, /*render_it=*/false);
    }
    Check(h.decoder_policy.PendingKeyframeRequestSource() ==
              deskmate::platform::RecoveryRequestSource::ForegroundResume,
          name, "waiting P-frames do not overwrite ForegroundResume source");
    h.AdvanceMs(1100);  // past 3000 + 2000 = 5000ms
    Check(h.DrainKeyframeRequestWithDiagnostics() == IdrRequestResult::Accepted,
          name, "deferred surface attach fires when cooldown expires");
    const std::uint32_t id_fg = h.device.recovery_id().value_or(0);
    const std::string src_fg = h.perf.recovery().last_source;
    Check(h.local_request_idr_calls == 2 && id_fg != 0 && id_fg != id_first &&
              src_fg == "foreground_resume",
          name, "deferred surface attach attributed to foreground_resume");
    h.AdvanceMs(40);
    h.DeliverRecoveryKeyframe();

    // 3) Same-stream rebuild (lan_render_stall) suppressed in cooldown -> RenderStall.
    h.AdvanceMs(500);
    Check(h.RecoverDecoderWithDiagnostics("lan_render_stall", 0), name,
          "lan_render_stall rebuild in cooldown succeeded");
    Check(h.local_request_idr_calls == 2 && h.decoder_policy.stats().deferred_idr_pending,
          name, "lan_render_stall inside cooldown deferred");
    Check(h.decoder_policy.PendingKeyframeRequestSource() ==
              deskmate::platform::RecoveryRequestSource::RenderStall,
          name, "deferred lan_render_stall preserves RenderStall source");
    h.PushUdpFrame(/*keyframe=*/false, /*render_it=*/false);
    h.AdvanceMs(1500);
    Check(h.DrainKeyframeRequestWithDiagnostics() == IdrRequestResult::Accepted,
          name, "deferred lan_render_stall fires when due");
    const std::uint32_t id_stall = h.device.recovery_id().value_or(0);
    const std::string src_stall = h.perf.recovery().last_source;
    Check(h.local_request_idr_calls == 3 && id_stall != 0 && id_stall != id_fg &&
              src_stall == "render_stall",
          name, "deferred lan_render_stall attributed to render_stall");
    h.AdvanceMs(40);
    h.DeliverRecoveryKeyframe();

    // 4) Same-stream decoder_error suppressed in cooldown -> DecoderError.
    h.AdvanceMs(1600);  // >1500ms decoder recovery cooldown, <2000ms IDR cooldown
    Check(h.RecoverDecoderWithDiagnostics("decoder_error", 0), name,
          "decoder_error rebuild in IDR cooldown succeeded");
    Check(h.local_request_idr_calls == 3 && h.decoder_policy.stats().deferred_idr_pending,
          name, "decoder_error inside IDR cooldown deferred");
    h.PushUdpFrame(/*keyframe=*/false, /*render_it=*/false);
    h.AdvanceMs(450);
    Check(h.DrainKeyframeRequestWithDiagnostics() == IdrRequestResult::Accepted,
          name, "deferred decoder_error fires when due");
    const std::uint32_t id_dec = h.device.recovery_id().value_or(0);
    const std::string src_dec = h.perf.recovery().last_source;
    Check(h.local_request_idr_calls == 4 && id_dec != 0 && id_dec != id_stall &&
              src_dec == "decoder_error",
          name, "deferred decoder_error attributed to decoder_error");
    h.AdvanceMs(40);
    h.DeliverRecoveryKeyframe();

    // 5) Real 48-frame queue overflow inside cooldown -> QueueOverflow.
    h.AdvanceMs(200);
    h.queued_frames = 0;
    for (int i = 0; i < 48; ++i) {
        h.PushUdpFrame(i == 0, /*render_it=*/false);
    }
    h.PushUdpFrame(/*keyframe=*/false, /*render_it=*/false);  // 49th -> real overflow
    Check(h.decoder_policy.PendingKeyframeRequestSource() ==
              deskmate::platform::RecoveryRequestSource::QueueOverflow,
          name, "real 48-frame overflow sets QueueOverflow source");
    h.AdvanceMs(1800);
    Check(h.DrainKeyframeRequestWithDiagnostics() == IdrRequestResult::Accepted,
          name, "deferred 48-frame overflow fires when due");
    const std::uint32_t id_ov = h.device.recovery_id().value_or(0);
    const std::string src_ov = h.perf.recovery().last_source;
    Check(h.local_request_idr_calls == 5 && id_ov != 0 && id_ov != id_dec &&
              src_ov == "queue_overflow",
          name, "real 48-frame overflow attributed to queue_overflow");

    // 6) 50 in-flight polls while recovery_gated == true: 0 extra sends, 0 rejects.
    const std::uint64_t calls_before_poll50 = h.local_request_idr_calls;
    const std::uint64_t reqs_before_poll50 = h.perf.recovery().requests;
    const std::uint64_t rejects_before_poll50 = h.session_idr_rejects;
    for (int i = 0; i < 50; ++i) {
        h.AdvanceMs(2);
        h.PumpBoth(1);
        const auto res = h.RequestLanIdrWithDiagnostics(
            h.NowNs(), h.decoder_policy.PendingKeyframeRequestSource());
        Check(!res.request.called_session &&
                  res.request.result == IdrRequestResult::SuppressedInFlight,
              name, "in-flight poll50 suppressed");
    }
    const std::uint64_t poll50_extra_calls =
        h.local_request_idr_calls - calls_before_poll50;
    const std::uint64_t poll50_extra_reqs =
        h.perf.recovery().requests - reqs_before_poll50;
    const std::uint64_t poll50_extra_rejects =
        h.session_idr_rejects - rejects_before_poll50;
    Check(poll50_extra_calls == 0 && poll50_extra_reqs == 0 &&
              poll50_extra_rejects == 0,
          name, "50 in-flight polls produce 0 sends and 0 rejects");
    h.DeliverRecoveryKeyframe();

    // 7) Early keyframe arrival cancels pending deferred IDR and clears source.
    h.AdvanceMs(300);
    h.ReattachSurfaceWithDiagnostics();
    Check(h.decoder_policy.stats().deferred_idr_pending &&
              h.decoder_policy.pending_idr_source() ==
                  deskmate::platform::RecoveryRequestSource::ForegroundResume,
          name, "deferred ForegroundResume armed before early keyframe");
    h.AdvanceMs(200);
    h.PushUdpFrame(/*keyframe=*/true, /*render_it=*/true);
    const bool cancelled_by_kf =
        !h.decoder_policy.stats().waiting_for_keyframe &&
        !h.decoder_policy.stats().deferred_idr_pending &&
        !h.decoder_policy.pending_idr_source().has_value();
    Check(cancelled_by_kf, name, "early keyframe cancels deferred IDR & clears source");
    h.AdvanceMs(2000);
    const std::uint64_t calls_before_after_cancel = h.local_request_idr_calls;
    (void)h.DrainKeyframeRequestWithDiagnostics();
    Check(h.local_request_idr_calls == calls_before_after_cancel, name,
          "no IDR emitted after early keyframe cancellation");

    // 8) Stream switch clears old source and isolates diagnostics & throttle.
    h.ReattachSurfaceWithDiagnostics();
    h.AdvanceMs(100);
    h.OpenDecoder(2);
    h.perf.ObserveStream(2, static_cast<std::uint64_t>(h.NowNs()));
    h.observed_recovery_id = 0;
    const bool stream_switched_clean =
        h.decoder_policy.PendingKeyframeRequestSource() ==
            deskmate::platform::RecoveryRequestSource::FirstFrame &&
        h.perf.video_stream_id() == 2 && h.perf.recovery().requests == 0;
    Check(stream_switched_clean, name,
          "stream switch resets pending source to FirstFrame and isolates stats");

    std::printf(
        "METRIC [deferred_idr_sources] calls=%llu "
        "first=(id=%u,src=%s) fg=(id=%u,src=%s) stall=(id=%u,src=%s) "
        "dec=(id=%u,src=%s) overflow=(id=%u,src=%s)\n",
        static_cast<unsigned long long>(h.local_request_idr_calls),
        id_first, src_first.c_str(), id_fg, src_fg.c_str(),
        id_stall, src_stall.c_str(), id_dec, src_dec.c_str(),
        id_ov, src_ov.c_str());
    std::printf(
        "METRIC [deferred_idr_cancel_switch_poll50] "
        "early_kf_cancelled=%d stream_switch_isolated=%d "
        "poll50_extra_calls=%llu poll50_extra_reqs=%llu poll50_extra_rejects=%llu\n",
        cancelled_by_kf ? 1 : 0, stream_switched_clean ? 1 : 0,
        static_cast<unsigned long long>(poll50_extra_calls),
        static_cast<unsigned long long>(poll50_extra_reqs),
        static_cast<unsigned long long>(poll50_extra_rejects));
}

void TestLanFramePacerUsbAndWirelessJitter()
{
    const char *name = "LanFramePacer";
    constexpr std::int64_t kPeriod120Ns = 8'333'333LL;
    constexpr std::int64_t kSmooth75Ns = (kPeriod120Ns * 75) / 100;   // 6.25 ms
    constexpr std::int64_t kCatchup45Ns = (kPeriod120Ns * 45) / 100;  // 3.75 ms
    constexpr std::int64_t kUsb30Ns = (kPeriod120Ns * 30) / 100;      // 2.50 ms

    // 1) Evenly spaced 120 Hz frames on LAN add 0 ms latency.
    {
        LanFramePacer pacer;
        for (std::int64_t i = 0; i < 6; ++i) {
            const std::int64_t now = 100'000'000LL + i * kPeriod120Ns;
            const std::int64_t target =
                pacer.NextRenderTargetNs(now, 120.0, /*lan_mode=*/true, 0);
            Check(target == now, name, "evenly spaced LAN frame adds 0 ms latency");
        }
    }

    // 2) Two-frame Wi-Fi burst arriving 0.5 ms apart at 120 Hz is spaced by
    //    75% period (~6.25 ms) and never exceeds 1.0 period ahead of now_ns.
    {
        LanFramePacer pacer;
        const std::int64_t t0 = 200'000'000LL;
        const std::int64_t r0 =
            pacer.NextRenderTargetNs(t0, 120.0, /*lan_mode=*/true, 1);
        Check(r0 == t0, name, "first frame after reset renders immediately");

        const std::int64_t t1 = t0 + 500'000LL;  // +0.5 ms
        const std::int64_t r1 =
            pacer.NextRenderTargetNs(t1, 120.0, /*lan_mode=*/true, 1);
        Check(r1 == t0 + kSmooth75Ns, name,
              "2-frame Wi-Fi burst spaced smoothly by 75% period");
        Check(r1 - t1 <= kPeriod120Ns, name,
              "LAN pacing delay strictly bounded to <= 1.0 period");
    }

    // 3) Deep backlog (queued_depth >= 3) switches to tight 45% catch-up pacing
    //    capped at <= 0.5 period ahead so latency never accumulates.
    {
        LanFramePacer pacer;
        const std::int64_t t0 = 300'000'000LL;
        (void)pacer.NextRenderTargetNs(t0, 120.0, /*lan_mode=*/true, 3);
        const std::int64_t t1 = t0 + 500'000LL;
        const std::int64_t r1 =
            pacer.NextRenderTargetNs(t1, 120.0, /*lan_mode=*/true, 3);
        Check(r1 == t0 + kCatchup45Ns, name,
              "deep backlog uses 45% catch-up spacing");
        Check(r1 - t1 <= kPeriod120Ns / 2, name,
              "catch-up pacing capped at <= 0.5 period ahead");
    }

    // 4) Stale target (> 4 * period elapsed) resets smoothly to now_ns.
    {
        LanFramePacer pacer;
        const std::int64_t t0 = 400'000'000LL;
        (void)pacer.NextRenderTargetNs(t0, 120.0, /*lan_mode=*/true, 0);
        const std::int64_t t1 = t0 + 5 * kPeriod120Ns;
        const std::int64_t r1 =
            pacer.NextRenderTargetNs(t1, 120.0, /*lan_mode=*/true, 0);
        Check(r1 == t1, name, "stale LAN target resets cleanly to now_ns");
    }

    // 5) USB mode preserves exact 30% anti-collapse step.
    {
        LanFramePacer pacer;
        const std::int64_t t0 = 500'000'000LL;
        const std::int64_t r0 =
            pacer.NextRenderTargetNs(t0, 120.0, /*lan_mode=*/false, 0);
        Check(r0 == t0, name, "USB first frame renders immediately");
        const std::int64_t t1 = t0 + 500'000LL;
        const std::int64_t r1 =
            pacer.NextRenderTargetNs(t1, 120.0, /*lan_mode=*/false, 0);
        Check(r1 == t0 + kUsb30Ns, name,
              "USB mode preserves exact 30% anti-collapse spacing");
        Check(r1 - t1 <= kPeriod120Ns / 2, name,
              "USB pacing capped at <= 0.5 period ahead");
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
    TestWaitingKeyframeDeferredEmitSameIterationAndBothBranches();
    Test48FrameSecondOverflowIntegrationBothPaths();
    TestIdrStatusDistinctionAndCoreRetryPreserved();
    TestSharedThrottleAcrossSurfaceAndForegroundRecovery();
    TestRebuildTimingSeparatesStartAndActualIdrRequest();
    TestGatedRecoverySuppressesRepeatedCallsAndLogs500Iterations();
    TestUsbBaselineRestoredAndContrastedWithLan();
    TestRound3ProtocolRecoveryDecoupledFromRenderAndUdpKeyframe();
    TestIntegratedLanDiagnosticsSingleSendAndSources();
    TestIntegratedNoInflationVsRealSessionReject();
    TestIntegratedProtocolAutoRecoveryDedup();
    TestIntegratedSameStreamRebuildVsCrossStreamAndGenerationReset();
    TestIntegratedQueueOverflowDiagnosticsAndUsbIsolation();
    TestSameInstanceReopenCumulativeCountersAndRebuildRollback();
    TestDeferredIdrSourceAttributionAndLifecycle();
    TestLanFramePacerUsbAndWirelessJitter();

    if (g_failures > 0) {
        std::printf("FAILED: %d assertion(s) failed\n", g_failures);
        return 1;
    }
    std::printf("PASS: all HarmonyOS LAN video recovery unit + integration tests passed\n");
    return 0;
}
