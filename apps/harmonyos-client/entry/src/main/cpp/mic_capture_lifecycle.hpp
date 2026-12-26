#pragma once

#include "deskmate/protocol.hpp"

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <deque>
#include <functional>
#include <memory>
#include <mutex>
#include <utility>

namespace deskmate::device {

// Minimal backend abstraction so HarmonyOS mic capture lifecycle and failure
// cleanup can be shared identically between DeviceEngine (OHAudio) and portable
// host-side regression tests.
class IMicCapturerBackend {
public:
    using PcmCallback = std::function<void(
        const std::uint8_t *pcm_data, std::size_t byte_count,
        std::uint32_t sample_rate_hz, std::uint8_t channels)>;

    virtual ~IMicCapturerBackend() = default;
    virtual bool Open(std::uint32_t sample_rate_hz, std::uint8_t channels,
                      PcmCallback on_pcm) = 0;
    virtual void Close() = 0;
    virtual void SetMuted(bool muted) = 0;
    virtual bool aec_ns_enabled() const = 0;
};

struct MicCaptureState {
    std::unique_ptr<IMicCapturerBackend> capturer;
    bool requested = false;
    bool active = false;
    bool muted = false;
    bool aec_ns_enabled = false;
    std::uint64_t control_seq = 0;
    std::uint64_t session_gen = 0;
    std::uint64_t request_gen = 0;
    std::uint64_t active_session_gen = 0;
    std::uint64_t active_request_gen = 0;
    std::uint64_t active_callback_token = 0;
    std::uint64_t next_callback_token = 0;
    std::deque<protocol::AudioFrame> uplink_queue;
    std::deque<protocol::MicControlMessage> control_outbound_queue;
};

struct MicCaptureHooks {
    std::function<bool()> is_session_ready;
    std::function<bool()> is_background;
    std::function<void()> wake_worker;
    std::function<std::unique_ptr<IMicCapturerBackend>()> create_backend;
};

inline void EnqueueMicControlMessageLocked(
    MicCaptureState &state, std::atomic<bool> &has_pending_control,
    const protocol::MicControlMessage &msg)
{
    if (state.control_outbound_queue.size() >= 16) {
        state.control_outbound_queue.pop_front();
    }
    state.control_outbound_queue.push_back(msg);
    has_pending_control.store(true, std::memory_order_release);
}

// Unified cleanup helper: invalidates all in-flight callbacks, clears active
// state/generations/uplink queue & pending flag, optionally clears requested
// state and notifies host with StatusReport(flags=0), and closes any old
// capturer outside the lock.
inline void StopAndCleanupMicCapture(
    std::mutex &mutex, MicCaptureState &state,
    std::atomic<bool> &has_pending_uplink,
    std::atomic<bool> &has_pending_control,
    const std::function<void()> &wake_worker,
    bool clear_requested_and_notify_stopped)
{
    std::unique_ptr<IMicCapturerBackend> stale;
    bool should_wake = false;
    {
        std::lock_guard lock(mutex);
        stale = std::move(state.capturer);
        ++state.active_callback_token;
        state.active = false;
        state.active_session_gen = 0;
        state.active_request_gen = 0;
        state.aec_ns_enabled = false;
        state.uplink_queue.clear();
        has_pending_uplink.store(false, std::memory_order_release);
        if (clear_requested_and_notify_stopped) {
            state.requested = false;
            state.muted = false;
            ++state.request_gen;
            protocol::MicControlMessage stopped{};
            stopped.command = protocol::MicControlCommand::StatusReport;
            stopped.flags = 0;
            stopped.sample_rate_hz = 48000;
            stopped.channels = 1;
            EnqueueMicControlMessageLocked(state, has_pending_control, stopped);
            should_wake = true;
        }
    }
    if (stale != nullptr) {
        stale->Close();
    }
    if (should_wake && wake_worker) {
        wake_worker();
    }
}

// Reuses an already-running capturer for the current session without changing
// the captured generation tuple (callback_token, session_gen, request_gen)
// held by the live PCM callback. Returns true when reused, or false when the
// caller must invalidate any stale capturer and mint a fresh request_gen.
inline bool ReuseActiveMicCaptureLocked(MicCaptureState &state,
                                        std::atomic<bool> &has_pending_uplink,
                                        bool muted)
{
    const bool can_reuse = state.active &&
                           state.capturer != nullptr &&
                           state.active_session_gen == state.session_gen &&
                           state.active_request_gen != 0 &&
                           state.active_request_gen == state.request_gen;
    if (!can_reuse) {
        return false;
    }
    state.requested = true;
    state.muted = muted;
    state.capturer->SetMuted(muted);
    ++state.control_seq;
    if (muted) {
        state.uplink_queue.clear();
        has_pending_uplink.store(false, std::memory_order_release);
    }
    return true;
}

// Detaches an inconsistent/stale active capturer under mutex so the caller can
// close it outside the lock before starting a fresh request generation.
inline std::unique_ptr<IMicCapturerBackend> DetachInvalidActiveCapturerLocked(
    MicCaptureState &state)
{
    std::unique_ptr<IMicCapturerBackend> stale;
    if (state.active || state.capturer != nullptr) {
        stale = std::move(state.capturer);
        ++state.active_callback_token;
        state.active = false;
        state.active_session_gen = 0;
        state.active_request_gen = 0;
        state.aec_ns_enabled = false;
    }
    return stale;
}

// Applies host StatusReport(kMicControlFlagDriverUnavailable) under mutex:
// latches driver_unavailable, clears standby/ack/rms/requested, mutes locally,
// bumps request_gen/control_seq, and drops queued uplink PCM. Call
// StopAndCleanupMicCapture(..., /*clear_requested_and_notify_stopped=*/false)
// afterward to close the local capturer without clearing driver_unavailable.
inline void HandleMicDriverUnavailableLocked(
    MicCaptureState &state,
    std::atomic<bool> &has_pending_uplink,
    std::atomic<bool> &driver_unavailable,
    std::atomic<bool> &host_ack,
    std::atomic<bool> &vibe_standby,
    std::atomic<float> &rms_level)
{
    driver_unavailable.store(true, std::memory_order_release);
    host_ack.store(false, std::memory_order_release);
    vibe_standby.store(false, std::memory_order_release);
    rms_level.store(0.0f, std::memory_order_release);
    state.requested = false;
    state.muted = true;
    ++state.request_gen;
    ++state.control_seq;
    state.uplink_queue.clear();
    has_pending_uplink.store(false, std::memory_order_release);
}

inline bool StartMicCaptureWithCleanup(
    std::mutex &mutex, MicCaptureState &state,
    std::atomic<bool> &has_pending_uplink,
    std::atomic<bool> &has_pending_control,
    const MicCaptureHooks &hooks,
    std::uint64_t expected_session_gen,
    std::uint64_t expected_request_gen)
{
    std::uint64_t target_session_gen = 0;
    std::uint64_t target_request_gen = 0;
    std::uint64_t callback_token = 0;
    {
        std::lock_guard lock(mutex);
        if (!hooks.is_session_ready || !hooks.is_session_ready() ||
            (hooks.is_background && hooks.is_background()) ||
            !state.requested) {
            return false;
        }
        if (expected_session_gen != 0 &&
            expected_session_gen != state.session_gen) {
            return false;
        }
        if (expected_request_gen != 0 &&
            expected_request_gen != state.request_gen) {
            return false;
        }
        target_session_gen = state.session_gen;
        target_request_gen = state.request_gen;
        callback_token = ++state.next_callback_token;
        if (callback_token == 0) {
            callback_token = ++state.next_callback_token;
        }
    }

    auto capturer = hooks.create_backend ? hooks.create_backend() : nullptr;
    if (capturer == nullptr) {
        StopAndCleanupMicCapture(mutex, state, has_pending_uplink,
                                 has_pending_control, hooks.wake_worker,
                                 /*clear_requested_and_notify_stopped=*/true);
        return false;
    }

    const bool opened = capturer->Open(
        48000, 1,
        [&mutex, &state, &has_pending_uplink,
         is_background = hooks.is_background,
         wake_worker = hooks.wake_worker,
         target_session_gen, target_request_gen, callback_token](
            const std::uint8_t *pcm_data, std::size_t byte_count,
            std::uint32_t sample_rate_hz, std::uint8_t channels) {
            if (pcm_data == nullptr || byte_count == 0) {
                return;
            }
            protocol::AudioFrame frame{};
            frame.codec = protocol::AudioCodec::PcmS16Le;
            frame.channels = channels;
            frame.flags = protocol::kAudioFlagUplinkMic;
            frame.sample_rate_hz = sample_rate_hz;
            frame.data.assign(pcm_data, pcm_data + byte_count);
            {
                std::lock_guard lock(mutex);
                if (state.active_callback_token != callback_token ||
                    state.active_session_gen != target_session_gen ||
                    state.active_request_gen != target_request_gen) {
                    return;
                }
                if (!state.active || state.muted ||
                    (is_background && is_background())) {
                    state.uplink_queue.clear();
                    has_pending_uplink.store(false, std::memory_order_release);
                    return;
                }
                if (state.uplink_queue.size() >= 8) {
                    state.uplink_queue.pop_front();
                }
                state.uplink_queue.push_back(std::move(frame));
                has_pending_uplink.store(true, std::memory_order_release);
            }
            if (wake_worker) {
                wake_worker();
            }
        });

    if (!opened) {
        capturer->Close();
        capturer.reset();
        StopAndCleanupMicCapture(mutex, state, has_pending_uplink,
                                 has_pending_control, hooks.wake_worker,
                                 /*clear_requested_and_notify_stopped=*/true);
        return false;
    }

    std::unique_ptr<IMicCapturerBackend> prev;
    bool still_valid = false;
    {
        std::lock_guard lock(mutex);
        still_valid = hooks.is_session_ready && hooks.is_session_ready() &&
                      !(hooks.is_background && hooks.is_background()) &&
                      state.requested &&
                      state.session_gen == target_session_gen &&
                      state.request_gen == target_request_gen;
        if (still_valid) {
            prev = std::move(state.capturer);
            const bool muted_now = state.muted;
            capturer->SetMuted(muted_now);
            state.aec_ns_enabled = capturer->aec_ns_enabled();
            state.capturer = std::move(capturer);
            state.active = true;
            state.active_callback_token = callback_token;
            state.active_session_gen = target_session_gen;
            state.active_request_gen = target_request_gen;
            state.uplink_queue.clear();
            has_pending_uplink.store(false, std::memory_order_release);
            protocol::MicControlMessage status{};
            status.command = muted_now ? protocol::MicControlCommand::Mute
                                       : protocol::MicControlCommand::StatusReport;
            status.flags = static_cast<std::uint8_t>(
                protocol::kMicControlFlagAck |
                (state.aec_ns_enabled ? protocol::kMicControlFlagAecNsEnabled : 0U));
            status.sample_rate_hz = 48000;
            status.channels = 1;
            EnqueueMicControlMessageLocked(state, has_pending_control, status);
        }
    }

    if (!still_valid) {
        capturer->Close();
        capturer.reset();
        StopAndCleanupMicCapture(mutex, state, has_pending_uplink,
                                 has_pending_control, hooks.wake_worker,
                                 /*clear_requested_and_notify_stopped=*/true);
        return false;
    }

    if (prev != nullptr) {
        prev->Close();
    }
    if (hooks.wake_worker) {
        hooks.wake_worker();
    }
    return true;
}

}  // namespace deskmate::device
