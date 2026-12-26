#include "../entry/src/main/cpp/mic_capture_lifecycle.hpp"

#include <array>
#include <atomic>
#include <cassert>
#include <cstdio>
#include <functional>
#include <memory>
#include <mutex>
#include <vector>

using namespace deskmate::device;
using namespace deskmate::protocol;

namespace {

struct FakeBackendStats {
    int created = 0;
    int open_calls = 0;
    int close_calls = 0;
    int destroyed = 0;
    bool last_muted = false;
    std::vector<IMicCapturerBackend::PcmCallback> captured_callbacks;
};

class FakeMicBackend final : public IMicCapturerBackend {
public:
    FakeMicBackend(FakeBackendStats *stats, bool open_result,
                   std::function<void()> on_open_hook = nullptr)
        : stats_(stats),
          open_result_(open_result),
          on_open_hook_(std::move(on_open_hook))
    {
        ++stats_->created;
    }

    ~FakeMicBackend() override { ++stats_->destroyed; }

    bool Open(std::uint32_t, std::uint8_t, PcmCallback on_pcm) override
    {
        ++stats_->open_calls;
        stats_->captured_callbacks.push_back(on_pcm);
        if (on_open_hook_) {
            on_open_hook_();
        }
        return open_result_;
    }

    void Close() override { ++stats_->close_calls; }

    void SetMuted(bool muted) override { stats_->last_muted = muted; }

    bool aec_ns_enabled() const override { return false; }

private:
    FakeBackendStats *stats_;
    bool open_result_;
    std::function<void()> on_open_hook_;
};

void EmitSamplePcm(const IMicCapturerBackend::PcmCallback &cb)
{
    std::array<std::uint8_t, 960> pcm{};
    pcm.fill(0x2A);
    cb(pcm.data(), pcm.size(), 48000U, 1U);
}

void TestOpenFalseCleansOldAndNewStateAndNotifiesHost()
{
    std::mutex mutex;
    MicCaptureState state{};
    std::atomic<bool> has_uplink{false};
    std::atomic<bool> has_ctrl{false};
    FakeBackendStats stats{};
    int wake_count = 0;

    bool ready = true;
    bool bg = false;
    state.session_gen = 1;
    state.request_gen = 1;
    state.requested = true;

    MicCaptureHooks hooks;
    hooks.is_session_ready = [&] { return ready; };
    hooks.is_background = [&] { return bg; };
    hooks.wake_worker = [&] { ++wake_count; };
    hooks.create_backend = [&]() {
        return std::make_unique<FakeMicBackend>(&stats, /*open_result=*/true);
    };

    // 1. Start succeeds and enqueues a PCM frame.
    assert(StartMicCaptureWithCleanup(mutex, state, has_uplink, has_ctrl, hooks, 1, 1));
    assert(state.active);
    assert(state.active_session_gen == 1 && state.active_request_gen == 1);
    EmitSamplePcm(stats.captured_callbacks.back());
    assert(has_uplink.load() && state.uplink_queue.size() == 1);
    state.control_outbound_queue.clear();
    has_ctrl.store(false);

    // 2. Re-enter Start with a failing Open()==false backend.
    ++state.request_gen;
    hooks.create_backend = [&]() {
        return std::make_unique<FakeMicBackend>(&stats, /*open_result=*/false);
    };
    const bool ok =
        StartMicCaptureWithCleanup(mutex, state, has_uplink, has_ctrl, hooks, 1, 2);
    assert(!ok);
    // Both old and new backends must be closed and destroyed; no auto-retry loop.
    assert(stats.open_calls == 2);
    assert(stats.close_calls == 2);
    assert(stats.destroyed == 2);
    assert(state.capturer == nullptr);
    assert(!state.active);
    assert(!state.requested);
    assert(state.active_session_gen == 0 && state.active_request_gen == 0);
    assert(state.uplink_queue.empty() && !has_uplink.load());
    // Host must be notified via StatusReport(flags=0).
    assert(has_ctrl.load() && state.control_outbound_queue.size() == 1);
    assert(state.control_outbound_queue.front().command ==
           MicControlCommand::StatusReport);
    assert(state.control_outbound_queue.front().flags == 0);

    // Late callback from old backend must be dropped.
    EmitSamplePcm(stats.captured_callbacks[0]);
    assert(state.uplink_queue.empty() && !has_uplink.load());
    std::puts("PASS HarmonyOS StartMicCapture Open()==false unified cleanup & host notify");
}

void TestStopDuringOpenCleansUpAndInvalidatesCallbacks()
{
    std::mutex mutex;
    MicCaptureState state{};
    std::atomic<bool> has_uplink{false};
    std::atomic<bool> has_ctrl{false};
    FakeBackendStats stats{};

    state.session_gen = 3;
    state.request_gen = 10;
    state.requested = true;

    MicCaptureHooks hooks;
    hooks.is_session_ready = [] { return true; };
    hooks.is_background = [] { return false; };
    hooks.wake_worker = [] {};
    hooks.create_backend = [&]() {
        return std::make_unique<FakeMicBackend>(&stats, /*open_result=*/true, [&]() {
            // Simulate host Stop arriving while OHAudio Open() is in flight.
            std::lock_guard lock(mutex);
            state.requested = false;
            ++state.request_gen;
        });
    };

    const bool ok =
        StartMicCaptureWithCleanup(mutex, state, has_uplink, has_ctrl, hooks, 3, 10);
    assert(!ok);
    assert(stats.close_calls == 1 && stats.destroyed == 1);
    assert(state.capturer == nullptr && !state.active);
    assert(state.active_session_gen == 0 && state.active_request_gen == 0);
    assert(state.uplink_queue.empty() && !has_uplink.load());
    assert(has_ctrl.load() && !state.control_outbound_queue.empty());
    assert(state.control_outbound_queue.back().command ==
               MicControlCommand::StatusReport &&
           state.control_outbound_queue.back().flags == 0);

    EmitSamplePcm(stats.captured_callbacks.back());
    assert(state.uplink_queue.empty() && !has_uplink.load());
    std::puts("PASS HarmonyOS Stop during Open() closes capturer and invalidates callback");
}

void TestStartStopStartDropsLateOldCallbackAndRecoversCleanly()
{
    std::mutex mutex;
    MicCaptureState state{};
    std::atomic<bool> has_uplink{false};
    std::atomic<bool> has_ctrl{false};
    FakeBackendStats stats{};

    state.session_gen = 5;
    state.request_gen = 1;
    state.requested = true;

    MicCaptureHooks hooks;
    hooks.is_session_ready = [] { return true; };
    hooks.is_background = [] { return false; };
    hooks.wake_worker = [] {};
    hooks.create_backend = [&]() {
        return std::make_unique<FakeMicBackend>(&stats, /*open_result=*/true);
    };

    // Start #1
    assert(StartMicCaptureWithCleanup(mutex, state, has_uplink, has_ctrl, hooks, 5, 1));
    const auto old_cb = stats.captured_callbacks.back();

    // Stop
    {
        std::lock_guard lock(mutex);
        state.requested = false;
        ++state.request_gen;
    }
    StopAndCleanupMicCapture(mutex, state, has_uplink, has_ctrl, hooks.wake_worker, false);
    assert(!state.active && state.capturer == nullptr);

    // Start #2 (new request generation)
    {
        std::lock_guard lock(mutex);
        state.requested = true;
        ++state.request_gen;
    }
    assert(StartMicCaptureWithCleanup(mutex, state, has_uplink, has_ctrl, hooks, 5, 3));
    const auto new_cb = stats.captured_callbacks.back();

    // Late callback from Start #1 must NOT enqueue PCM.
    EmitSamplePcm(old_cb);
    assert(state.uplink_queue.empty() && !has_uplink.load());

    // Callback from Start #2 enqueues PCM normally.
    EmitSamplePcm(new_cb);
    assert(state.uplink_queue.size() == 1 && has_uplink.load());

    // Late callback from Start #1 arriving AFTER Start #2 already queued PCM
    // must NOT clear Start #2's active uplink queue or pending flag.
    EmitSamplePcm(old_cb);
    assert(state.uplink_queue.size() == 1 && has_uplink.load());

    // Rapid re-entry Start #3 replaces #2 cleanly and closes #2.
    {
        std::lock_guard lock(mutex);
        ++state.request_gen;
    }
    assert(StartMicCaptureWithCleanup(mutex, state, has_uplink, has_ctrl, hooks, 5, 4));
    assert(stats.close_calls == 2 && stats.destroyed == 2);
    EmitSamplePcm(new_cb);
    assert(state.uplink_queue.empty() && !has_uplink.load());
    EmitSamplePcm(stats.captured_callbacks.back());
    assert(state.uplink_queue.size() == 1 && has_uplink.load());

    StopAndCleanupMicCapture(mutex, state, has_uplink, has_ctrl, hooks.wake_worker, false);
    assert(stats.close_calls == 3 && stats.destroyed == 3);
    std::puts("PASS HarmonyOS Start->Stop->Start late callback drop & rapid re-entry");
}

void TestVibeHotStandbyReuseKeepsPcmFlowing()
{
    std::mutex mutex;
    MicCaptureState state{};
    std::atomic<bool> has_uplink{false};
    std::atomic<bool> has_ctrl{false};
    FakeBackendStats stats{};

    state.session_gen = 7;
    state.request_gen = 1;
    state.requested = true;

    MicCaptureHooks hooks;
    hooks.is_session_ready = [] { return true; };
    hooks.is_background = [] { return false; };
    hooks.wake_worker = [] {};
    hooks.create_backend = [&]() {
        return std::make_unique<FakeMicBackend>(&stats, /*open_result=*/true);
    };

    // 1. Start capturer and confirm initial PCM frame enqueues normally.
    assert(StartMicCaptureWithCleanup(mutex, state, has_uplink, has_ctrl, hooks, 7, 1));
    const auto live_cb = stats.captured_callbacks.back();
    EmitSamplePcm(live_cb);
    assert(state.uplink_queue.size() == 1 && has_uplink.load());

    // 2. Enter Vibe hot-standby reuse (muted=true) while capturer is already active.
    {
        std::lock_guard lock(mutex);
        const std::uint64_t gen_before = state.request_gen;
        const std::uint64_t seq_before = state.control_seq;
        const bool reused = ReuseActiveMicCaptureLocked(state, has_uplink, /*muted=*/true);
        assert(reused);
        assert(state.requested);
        assert(state.muted);
        assert(stats.last_muted);
        assert(state.request_gen == gen_before);
        assert(state.active_request_gen == gen_before);
        assert(state.control_seq == seq_before + 1);
        assert(state.uplink_queue.empty() && !has_uplink.load());
    }
    assert(stats.open_calls == 1 && stats.close_calls == 0);

    // 3. While muted, PCM frames must be dropped.
    EmitSamplePcm(live_cb);
    assert(state.uplink_queue.empty() && !has_uplink.load());

    // 4. Unmute for PTT and push 10 PCM frames (queue cap is 8, so count via draining).
    {
        std::lock_guard lock(mutex);
        state.muted = false;
        state.capturer->SetMuted(false);
    }
    int enqueued_count = 0;
    for (int i = 0; i < 10; ++i) {
        EmitSamplePcm(live_cb);
        std::lock_guard lock(mutex);
        if (!state.uplink_queue.empty()) {
            enqueued_count += static_cast<int>(state.uplink_queue.size());
            state.uplink_queue.clear();
            has_uplink.store(false, std::memory_order_release);
        }
    }
    assert(enqueued_count == 10);

    StopAndCleanupMicCapture(mutex, state, has_uplink, has_ctrl, hooks.wake_worker, false);
    assert(stats.close_calls == 1 && stats.destroyed == 1);
    std::puts("PASS HarmonyOS P0-1 Vibe hot-standby reuse keeps 10/10 PCM frames flowing");
}

void TestDuplicateStartReuseKeepsPcmFlowing()
{
    std::mutex mutex;
    MicCaptureState state{};
    std::atomic<bool> has_uplink{false};
    std::atomic<bool> has_ctrl{false};
    FakeBackendStats stats{};

    state.session_gen = 9;
    state.request_gen = 2;
    state.requested = true;

    MicCaptureHooks hooks;
    hooks.is_session_ready = [] { return true; };
    hooks.is_background = [] { return false; };
    hooks.wake_worker = [] {};
    hooks.create_backend = [&]() {
        return std::make_unique<FakeMicBackend>(&stats, /*open_result=*/true);
    };

    assert(StartMicCaptureWithCleanup(mutex, state, has_uplink, has_ctrl, hooks, 9, 2));
    const auto live_cb = stats.captured_callbacks.back();

    // Duplicate MicControlCommand::Start while already active reuses safely.
    {
        std::lock_guard lock(mutex);
        const std::uint64_t seq_before = state.control_seq;
        assert(ReuseActiveMicCaptureLocked(state, has_uplink, /*muted=*/false));
        assert(state.request_gen == 2);
        assert(state.active_request_gen == 2);
        assert(state.control_seq == seq_before + 1);
        assert(!state.muted);
    }

    int enqueued_count = 0;
    for (int i = 0; i < 5; ++i) {
        EmitSamplePcm(live_cb);
        std::lock_guard lock(mutex);
        enqueued_count += static_cast<int>(state.uplink_queue.size());
        state.uplink_queue.clear();
        has_uplink.store(false, std::memory_order_release);
    }
    assert(enqueued_count == 5);

    // Mismatched request_gen must NOT reuse and must cleanly detach stale capturer.
    std::unique_ptr<IMicCapturerBackend> detached;
    {
        std::lock_guard lock(mutex);
        ++state.request_gen;
        assert(!ReuseActiveMicCaptureLocked(state, has_uplink, /*muted=*/false));
        detached = DetachInvalidActiveCapturerLocked(state);
        assert(detached != nullptr);
        assert(!state.active && state.capturer == nullptr);
        assert(state.active_session_gen == 0 && state.active_request_gen == 0);
    }
    detached->Close();
    detached.reset();
    assert(stats.close_calls == 1 && stats.destroyed == 1);
    EmitSamplePcm(live_cb);
    assert(state.uplink_queue.empty() && !has_uplink.load());
    std::puts("PASS HarmonyOS duplicate Start reuse keeps PCM flowing & rejects stale gen");
}

void TestDriverUnavailableStopsCapturerAndPreservesFlag()
{
    std::mutex mutex;
    MicCaptureState state{};
    std::atomic<bool> has_uplink{false};
    std::atomic<bool> has_ctrl{false};
    std::atomic<bool> driver_unavailable{false};
    std::atomic<bool> host_ack{true};
    std::atomic<bool> vibe_standby{true};
    std::atomic<float> rms_level{0.65f};
    FakeBackendStats stats{};

    state.session_gen = 11;
    state.request_gen = 4;
    state.requested = true;

    MicCaptureHooks hooks;
    hooks.is_session_ready = [] { return true; };
    hooks.is_background = [] { return false; };
    hooks.wake_worker = [] {};
    hooks.create_backend = [&]() {
        return std::make_unique<FakeMicBackend>(&stats, /*open_result=*/true);
    };

    assert(StartMicCaptureWithCleanup(mutex, state, has_uplink, has_ctrl, hooks, 11, 4));
    const auto live_cb = stats.captured_callbacks.back();
    EmitSamplePcm(live_cb);
    assert(state.uplink_queue.size() == 1 && has_uplink.load());
    state.control_outbound_queue.clear();
    has_ctrl.store(false);

    {
        std::lock_guard lock(mutex);
        const std::uint64_t seq_before = state.control_seq;
        HandleMicDriverUnavailableLocked(
            state, has_uplink, driver_unavailable, host_ack, vibe_standby, rms_level);
        assert(driver_unavailable.load());
        assert(!host_ack.load());
        assert(!vibe_standby.load());
        assert(rms_level.load() == 0.0f);
        assert(!state.requested);
        assert(state.muted);
        assert(state.request_gen == 5);
        assert(state.control_seq == seq_before + 1);
        assert(state.uplink_queue.empty() && !has_uplink.load());
    }

    // DrainMicControl calls StopMicCaptureInternal() (clear_requested_and_notify_stopped=false).
    StopAndCleanupMicCapture(mutex, state, has_uplink, has_ctrl, hooks.wake_worker, false);
    assert(stats.close_calls == 1 && stats.destroyed == 1);
    assert(!state.active && state.capturer == nullptr);
    assert(!state.requested);
    assert(state.muted);
    // driver_unavailable MUST remain latched after StopAndCleanupMicCapture.
    assert(driver_unavailable.load());
    assert(state.uplink_queue.empty() && !has_uplink.load());
    // Must NOT send a redundant StatusReport(flags=0).
    assert(!has_ctrl.load() && state.control_outbound_queue.empty());

    // Any late callback from the closed capturer must be dropped.
    EmitSamplePcm(live_cb);
    assert(state.uplink_queue.empty() && !has_uplink.load());
    std::puts("PASS HarmonyOS P1-2 DriverUnavailable stops capturer & preserves latch");
}

}  // namespace

int main()
{
    TestOpenFalseCleansOldAndNewStateAndNotifiesHost();
    TestStopDuringOpenCleansUpAndInvalidatesCallbacks();
    TestStartStopStartDropsLateOldCallbackAndRecoversCleanly();
    TestVibeHotStandbyReuseKeepsPcmFlowing();
    TestDuplicateStartReuseKeepsPcmFlowing();
    TestDriverUnavailableStopsCapturerAndPreservesFlag();
    return 0;
}
