#pragma once

#include <atomic>
#include <condition_variable>
#include <cstdint>
#include <deque>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

#include <multimedia/player_framework/native_avbuffer.h>
#include <multimedia/player_framework/native_avcodec_base.h>
#include <multimedia/player_framework/native_avcodec_videodecoder.h>

#include "harmony_performance_diagnostics.hpp"
#include "video_recovery_policy.hpp"

namespace deskmate::device {

struct DecoderConfig {
    std::string mime;
    std::int32_t width = 0;
    std::int32_t height = 0;
    double frame_rate = 60.0;
    bool is_10bit = false;
    int dynamic_range_mode = 0;
};

struct HardwareCapabilities {
    bool supports_hevc_main10 = false;
    bool supports_hdr10 = false;
    bool supports_hevc_444 = false;
    std::string hevc_hw_codec_name;
};

// Streaming H.264/HEVC decoder onto a single native window.
//
// Every codec call happens on the owner's control thread. The AVCodec
// callbacks only enqueue events and poke an eventfd, exactly like the Gate 3
// probe, so no teardown ever runs inside a callback.
class VideoDecoder {
public:
    explicit VideoDecoder(int wake_fd);
    ~VideoDecoder();

    VideoDecoder(const VideoDecoder &) = delete;
    VideoDecoder &operator=(const VideoDecoder &) = delete;

    static const HardwareCapabilities &ProbeHardwareCapabilities();

    bool Open(const DecoderConfig &config, void *native_window, bool lan_mode = false);
    bool Reconfigure(const DecoderConfig &config);
    void Close();

    bool Push(std::vector<std::uint8_t> access_unit, std::int64_t pts_us,
              bool keyframe);
    void SetSurface(void *native_window);
    void SetColorMode(int color_mode);
    void SetDynamicRangeMode(int dynamic_range_mode);
    void SetColorProfileState(int color_mode, int dynamic_range_mode, bool is_10bit);

    // Compatibility hook; the dedicated decoder control thread processes all
    // callbacks immediately without blocking the USB I/O thread.
    void ProcessEvents();

    struct Stats {
        std::uint64_t frames_received = 0;
        std::uint64_t frames_submitted = 0;
        std::uint64_t frames_rendered = 0;
        std::uint64_t keyframes_rendered = 0;
        std::uint64_t frames_dropped = 0;
        std::uint64_t idr_wait_rejects = 0;
        std::uint64_t idr_cooldown_rejects = 0;
        std::uint64_t queue_overflow_drops = 0;
        std::uint64_t keyframe_superseded_drops = 0;
        std::uint64_t frames_dropped_waiting_keyframe = 0;
        bool waiting_for_keyframe = false;
        bool deferred_idr_pending = false;
        std::uint64_t input_callbacks = 0;
        std::uint64_t output_callbacks = 0;
        std::uint64_t input_buffers = 0;
        std::uint64_t stale_callbacks = 0;
        std::uint64_t output_errors = 0;
        std::uint64_t stream_changes = 0;
        std::int32_t width = 0;
        std::int32_t height = 0;
        std::int32_t pixel_format = 0;
        double push_max_gap_ms = 0.0;
        double push_avg_gap_ms = 0.0;
        double out_min_gap_ms = 0.0;
        double out_avg_gap_ms = 0.0;
        double out_max_gap_ms = 0.0;
        std::uint64_t frames_5s = 0;
        std::uint64_t push_jitter_2x_frames = 0;
        std::uint64_t push_jitter_3x_frames = 0;
        std::uint64_t out_jitter_2x_frames = 0;
        std::uint64_t out_jitter_3x_frames = 0;
        double queue_wait_avg_ms = 0.0;
        double queue_wait_max_ms = 0.0;
        std::uint32_t queue_depth_max = 0;
        double win_push_max_gap_ms = 0.0;
        double win_out_min_gap_ms = 0.0;
        double win_out_avg_gap_ms = 0.0;
        double win_out_max_gap_ms = 0.0;
        std::uint64_t win_frames = 0;
        std::uint64_t win_push_jitter_2x_frames = 0;
        std::uint64_t win_push_jitter_3x_frames = 0;
        std::uint64_t win_out_jitter_2x_frames = 0;
        std::uint64_t win_out_jitter_3x_frames = 0;
        double win_queue_wait_max_ms = 0.0;
        double decode_avg_ms = -1.0;
    };

    [[nodiscard]] Stats stats() const;
    [[nodiscard]] std::string last_error() const;
    [[nodiscard]] bool open() const { return open_.load(std::memory_order_acquire); }
    [[nodiscard]] bool surface_attached() const
    {
        return open_.load(std::memory_order_acquire) && surface_set_;
    }
    [[nodiscard]] void *attached_window() const
    {
        return attached_window_.load(std::memory_order_acquire);
    }
    [[nodiscard]] bool consume_keyframe_request();
    void sync_idr_throttle_anchor(std::int64_t anchor_ns);
    [[nodiscard]] bool has_pending_keyframe_request(
        std::int64_t now_ns, std::int64_t external_last_idr_ns = 0) const;
    [[nodiscard]] platform::RecoveryRequestSource
    pending_keyframe_request_source() const;
    void complete_keyframe_request(
        std::int64_t now_ns, IdrRequestResult result,
        platform::RecoveryRequestSource source =
            platform::RecoveryRequestSource::Unknown);
    [[nodiscard]] bool consume_recovery_request()
    {
        return needs_recovery_.exchange(false, std::memory_order_acq_rel);
    }

private:
    struct PendingFrame {
        std::vector<std::uint8_t> bytes;
        std::int64_t pts_us = 0;
        std::int64_t enqueued_ns = 0;
        bool keyframe = false;
    };

    struct Event {
        enum class Kind { InputReady, OutputReady, Error, StreamChanged } kind =
            Kind::InputReady;
        std::uint32_t index = 0;
        OH_AVBuffer *buffer = nullptr;
        std::int32_t code = 0;
        std::int32_t width = 0;
        std::int32_t height = 0;
        std::int32_t pixel_format = 0;
        std::int64_t pts_us = 0;
        std::int64_t ready_ns = 0;
    };

    static void OnError(OH_AVCodec *, std::int32_t error_code, void *user_data);
    static void OnStreamChanged(OH_AVCodec *, OH_AVFormat *format,
                                void *user_data);
    static void OnNeedInputBuffer(OH_AVCodec *, std::uint32_t index,
                                  OH_AVBuffer *buffer, void *user_data);
    static void OnNewOutputBuffer(OH_AVCodec *, std::uint32_t index,
                                  OH_AVBuffer *, void *user_data);

    bool CreateCodec(const DecoderConfig &config);
    bool DestroyCodec();
    bool PushOne(const PendingFrame &frame, std::uint32_t index,
                 OH_AVBuffer *buffer);
    void ControlLoop();
    void DrainEventsAndPump();
    void PumpFrames();
    void NoteResult(const char *operation, OH_AVErrCode result);
    void MarkRecoveryNeeded(const char *reason);
    void Enqueue(Event event, bool count_input = false, bool count_output = false);
    void Wake();
    void SetError(std::string message);
    void ApplySurfaceColorSpace(void *native_window);
    void ApplySurfaceColorSpaceOnLeasedWindow();

    int wake_fd_ = -1;
    OH_AVCodec *codec_ = nullptr;
    std::atomic<bool> open_{false};
    std::atomic<bool> needs_recovery_{false};
    std::atomic<void *> attached_window_{nullptr};
    std::atomic<int> color_mode_{0};
    std::atomic<int> dynamic_range_mode_{0};
    std::atomic<bool> is_10bit_{false};
    std::uint32_t consecutive_errors_ = 0;
    DecoderConfig config_{};
    mutable std::mutex window_mutex_;
    void *native_window_ = nullptr;
    void *leased_window_ = nullptr;
    bool surface_set_ = false;
    std::uint64_t generation_ = 0;
    LanFramePacer frame_pacer_{};
    DecoderJitterTracker jitter_tracker_{};

    mutable std::mutex mutex_;
    std::condition_variable control_cv_;
    bool stop_control_ = false;
    std::thread control_thread_;
    std::deque<PendingFrame> queued_;
    bool lan_mode_ = false;
    VideoQueueRecoveryPolicy recovery_policy_{};
    VideoDecoderPushCounters push_counters_{};
    // Input buffers the codec handed us but we had no frame for yet. Dropping
    // one would permanently shrink the codec's buffer pool and eventually
    // stop all input callbacks, so they are held until a frame is available.
    std::deque<std::pair<std::uint32_t, OH_AVBuffer *>> input_ready_;
    std::deque<Event> events_;
    std::deque<std::pair<std::int64_t, std::int64_t>> inflight_pts_ns_;
    std::deque<std::int64_t> pending_keyframe_pts_us_;
    double decode_ema_ms_ = -1.0;
    Stats stats_;
    std::string last_error_;
};

}  // namespace deskmate::device
