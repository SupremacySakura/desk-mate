#pragma once

#include "deskmate/platform/performance_diagnostics.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <optional>
#include <string>

namespace deskmate::device {

inline constexpr std::int64_t kDefaultDecoderJitterWindowNs = 5'000'000'000LL;

struct DecoderJitterSnapshot {
    double target_frame_rate = 60.0;
    double fps_5s = 0.0;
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
};

// Pure observation tracker for decoder push/queue/output frame-interval jitter.
// Safe to unit test directly on host toolchains without OHOS headers.
class DecoderJitterTracker {
public:
    explicit DecoderJitterTracker(
        std::int64_t window_ns = kDefaultDecoderJitterWindowNs) noexcept
        : window_ns_(window_ns > 0 ? window_ns : kDefaultDecoderJitterWindowNs)
    {
    }

    void Reset(double target_frame_rate = 60.0) noexcept
    {
        target_frame_rate_ =
            target_frame_rate > 1.0 ? target_frame_rate : 60.0;
        target_interval_ns_ = static_cast<std::int64_t>(
            std::llround(1'000'000'000.0 / target_frame_rate_));
        last_push_ns_ = 0;
        last_out_ns_ = 0;
        win_start_ns_ = 0;
        ResetWindowAccumulators();
        completed_ = DecoderJitterSnapshot{};
        completed_.target_frame_rate = target_frame_rate_;
    }

    void OnPush(std::int64_t now_ns, std::size_t queue_depth) noexcept
    {
        if (last_push_ns_ > 0 && now_ns > last_push_ns_) {
            const std::int64_t gap = now_ns - last_push_ns_;
            win_push_sum_ns_ += gap;
            ++win_push_gap_count_;
            if (gap > win_push_max_ns_) {
                win_push_max_ns_ = gap;
            }
            if (target_interval_ns_ > 0) {
                if (gap >= target_interval_ns_ * 3) {
                    ++win_push_jitter_3x_;
                    ++win_push_jitter_2x_;
                } else if (gap >= target_interval_ns_ * 2) {
                    ++win_push_jitter_2x_;
                }
            }
        }
        last_push_ns_ = now_ns;
        const auto depth_u32 = static_cast<std::uint32_t>(
            std::min<std::size_t>(queue_depth, 0xFFFF'FFFFU));
        if (depth_u32 > win_queue_depth_max_) {
            win_queue_depth_max_ = depth_u32;
        }
    }

    void OnQueuePop(std::int64_t enqueued_ns, std::int64_t now_ns) noexcept
    {
        if (enqueued_ns <= 0 || now_ns < enqueued_ns) {
            return;
        }
        const std::int64_t wait_ns = now_ns - enqueued_ns;
        win_queue_wait_sum_ns_ += wait_ns;
        ++win_queue_wait_count_;
        if (wait_ns > win_queue_wait_max_ns_) {
            win_queue_wait_max_ns_ = wait_ns;
        }
    }

    [[nodiscard]] bool OnOutput(std::int64_t now_ns) noexcept
    {
        if (win_start_ns_ == 0) {
            win_start_ns_ = now_ns;
        }
        if (last_out_ns_ > 0 && now_ns > last_out_ns_) {
            const std::int64_t gap = now_ns - last_out_ns_;
            win_out_sum_ns_ += gap;
            ++win_out_gap_count_;
            if (win_out_min_ns_ == 0 || gap < win_out_min_ns_) {
                win_out_min_ns_ = gap;
            }
            if (gap > win_out_max_ns_) {
                win_out_max_ns_ = gap;
            }
            if (target_interval_ns_ > 0) {
                if (gap >= target_interval_ns_ * 3) {
                    ++win_out_jitter_3x_;
                    ++win_out_jitter_2x_;
                } else if (gap >= target_interval_ns_ * 2) {
                    ++win_out_jitter_2x_;
                }
            }
        }
        last_out_ns_ = now_ns;
        ++win_frames_;
        const std::int64_t elapsed_ns = now_ns - win_start_ns_;
        if (elapsed_ns < window_ns_) {
            return false;
        }
        completed_.target_frame_rate = target_frame_rate_;
        completed_.fps_5s =
            elapsed_ns > 0
                ? (static_cast<double>(win_frames_) * 1'000'000'000.0 /
                   static_cast<double>(elapsed_ns))
                : 0.0;
        completed_.push_max_gap_ms = NsToMs(win_push_max_ns_);
        completed_.push_avg_gap_ms =
            win_push_gap_count_ > 0
                ? (NsToMs(win_push_sum_ns_) /
                   static_cast<double>(win_push_gap_count_))
                : 0.0;
        completed_.out_min_gap_ms = NsToMs(win_out_min_ns_);
        completed_.out_avg_gap_ms =
            win_out_gap_count_ > 0
                ? (NsToMs(win_out_sum_ns_) /
                   static_cast<double>(win_out_gap_count_))
                : 0.0;
        completed_.out_max_gap_ms = NsToMs(win_out_max_ns_);
        completed_.frames_5s = win_frames_;
        completed_.push_jitter_2x_frames = win_push_jitter_2x_;
        completed_.push_jitter_3x_frames = win_push_jitter_3x_;
        completed_.out_jitter_2x_frames = win_out_jitter_2x_;
        completed_.out_jitter_3x_frames = win_out_jitter_3x_;
        completed_.queue_wait_avg_ms =
            win_queue_wait_count_ > 0
                ? (NsToMs(win_queue_wait_sum_ns_) /
                   static_cast<double>(win_queue_wait_count_))
                : 0.0;
        completed_.queue_wait_max_ms = NsToMs(win_queue_wait_max_ns_);
        completed_.queue_depth_max = win_queue_depth_max_;
        win_start_ns_ = now_ns;
        ResetWindowAccumulators();
        return true;
    }

    [[nodiscard]] DecoderJitterSnapshot snapshot() const noexcept
    {
        DecoderJitterSnapshot out = completed_;
        out.win_push_max_gap_ms = NsToMs(win_push_max_ns_);
        out.win_out_min_gap_ms = NsToMs(win_out_min_ns_);
        out.win_out_avg_gap_ms =
            win_out_gap_count_ > 0
                ? (NsToMs(win_out_sum_ns_) /
                   static_cast<double>(win_out_gap_count_))
                : 0.0;
        out.win_out_max_gap_ms = NsToMs(win_out_max_ns_);
        out.win_frames = win_frames_;
        out.win_push_jitter_2x_frames = win_push_jitter_2x_;
        out.win_push_jitter_3x_frames = win_push_jitter_3x_;
        out.win_out_jitter_2x_frames = win_out_jitter_2x_;
        out.win_out_jitter_3x_frames = win_out_jitter_3x_;
        out.win_queue_wait_max_ms = NsToMs(win_queue_wait_max_ns_);
        return out;
    }

private:
    static double NsToMs(std::int64_t ns) noexcept
    {
        return static_cast<double>(ns) / 1'000'000.0;
    }

    void ResetWindowAccumulators() noexcept
    {
        win_frames_ = 0;
        win_push_sum_ns_ = 0;
        win_push_gap_count_ = 0;
        win_push_max_ns_ = 0;
        win_push_jitter_2x_ = 0;
        win_push_jitter_3x_ = 0;
        win_out_min_ns_ = 0;
        win_out_max_ns_ = 0;
        win_out_sum_ns_ = 0;
        win_out_gap_count_ = 0;
        win_out_jitter_2x_ = 0;
        win_out_jitter_3x_ = 0;
        win_queue_wait_sum_ns_ = 0;
        win_queue_wait_count_ = 0;
        win_queue_wait_max_ns_ = 0;
        win_queue_depth_max_ = 0;
    }

    std::int64_t window_ns_ = kDefaultDecoderJitterWindowNs;
    double target_frame_rate_ = 60.0;
    std::int64_t target_interval_ns_ = 16'666'667LL;
    std::int64_t last_push_ns_ = 0;
    std::int64_t last_out_ns_ = 0;
    std::int64_t win_start_ns_ = 0;
    std::uint64_t win_frames_ = 0;
    std::int64_t win_push_sum_ns_ = 0;
    std::uint64_t win_push_gap_count_ = 0;
    std::int64_t win_push_max_ns_ = 0;
    std::uint64_t win_push_jitter_2x_ = 0;
    std::uint64_t win_push_jitter_3x_ = 0;
    std::int64_t win_out_min_ns_ = 0;
    std::int64_t win_out_max_ns_ = 0;
    std::int64_t win_out_sum_ns_ = 0;
    std::uint64_t win_out_gap_count_ = 0;
    std::uint64_t win_out_jitter_2x_ = 0;
    std::uint64_t win_out_jitter_3x_ = 0;
    std::int64_t win_queue_wait_sum_ns_ = 0;
    std::uint64_t win_queue_wait_count_ = 0;
    std::int64_t win_queue_wait_max_ns_ = 0;
    std::uint32_t win_queue_depth_max_ = 0;
    DecoderJitterSnapshot completed_{};
};

// Observation-only aggregation for the HarmonyOS client. It consumes counters
// already produced by the decoder, transport and session layers and never
// participates in scheduling, recovery throttling or transport decisions.
class HarmonyPerformanceDiagnostics {
public:
    explicit HarmonyPerformanceDiagnostics(
        std::uint64_t window_ns =
            platform::kDefaultPerformanceWindowNs) noexcept;

    void ObserveStream(std::uint64_t video_stream_id, std::uint64_t now_ns);
    void ObserveGeneration(std::uint64_t generation, std::uint64_t now_ns);
    void ObserveDecoderRebuild(std::uint64_t session_idr_rejects,
                               std::uint64_t now_ns);
    void ResetForNewStream(std::uint64_t now_ns);
    void ObserveReceive(std::uint64_t frames, std::uint64_t now_ns);
    void ObserveSubmit(std::uint64_t frames, std::uint64_t now_ns);
    void ObserveRender(std::uint64_t frames, std::uint64_t now_ns);
    void ObserveKeyframes(std::uint64_t count, std::uint64_t now_ns);
    void ObserveMftCongestion(std::uint64_t count, std::uint64_t now_ns);
    void ObserveIdrReject(std::uint64_t count, std::uint64_t now_ns);
    void ObserveUnrecoverable(std::uint64_t count, std::uint64_t now_ns);

    void ObserveUdpBytes(std::uint64_t total_bytes,
                         std::uint64_t data_bytes,
                         std::uint64_t fec_bytes,
                         std::uint64_t now_ns);
    void ObserveUdpDatagrams(std::uint64_t received,
                             std::uint64_t accepted);
    void ObserveTcpBytes(std::uint64_t video_bytes,
                         std::uint64_t total_bytes,
                         std::uint64_t fallback_frames,
                         std::uint64_t now_ns);
    void ObserveTargetBitrateKbps(std::uint32_t configured_max_kbps);
    void ObserveMeasuredRxBytes(std::uint64_t bytes, std::uint64_t now_ns);
    void ObserveLanBitrateKbps(std::uint32_t rx_kbps);
    void ObserveDecoderObservationCounters(std::uint64_t idr_wait_rejects,
                                           std::uint64_t queue_overflow_drops,
                                           std::uint64_t keyframe_superseded_drops,
                                           std::uint64_t now_ns);
    void ObserveDecoderJitter(const DecoderJitterSnapshot &jitter);

    void ObserveRecoveryRequest(platform::RecoveryRequestSource source,
                                std::uint32_t recovery_id,
                                std::uint64_t now_ns);
    void ObserveRecoveryCompletion(std::uint32_t recovery_id,
                                   std::uint64_t now_ns);

    void NoteDisconnect(std::string reason, std::uint64_t generation,
                        std::uint64_t link_id, std::uint64_t at_unix_ms);
    void NoteReconnectAttempt(std::string source, std::uint64_t now_ns);
    void NoteReconnectCompleted(std::uint64_t now_ns);

    [[nodiscard]] std::uint64_t video_stream_id() const noexcept
    {
        return video_stream_id_;
    }
    [[nodiscard]] std::uint64_t generation() const noexcept { return generation_; }

    [[nodiscard]] platform::CounterWindowSnapshot receive() const noexcept
    {
        return receive_.sample(now_ns_);
    }
    [[nodiscard]] platform::CounterWindowSnapshot submit() const noexcept
    {
        return submit_.sample(now_ns_);
    }
    [[nodiscard]] platform::CounterWindowSnapshot render() const noexcept
    {
        return render_.sample(now_ns_);
    }
    [[nodiscard]] platform::CounterWindowSnapshot keyframes() const noexcept
    {
        return keyframes_.sample(now_ns_);
    }
    [[nodiscard]] platform::CounterWindowSnapshot mft_congestion() const noexcept
    {
        return mft_congestion_.sample(now_ns_);
    }
    [[nodiscard]] platform::CounterWindowSnapshot idr_reject() const noexcept
    {
        return idr_reject_.sample(now_ns_);
    }
    [[nodiscard]] platform::CounterWindowSnapshot unrecoverable() const noexcept
    {
        return unrecoverable_.sample(now_ns_);
    }
    [[nodiscard]] platform::CounterWindowSnapshot udp_bytes() const noexcept
    {
        return udp_bytes_.sample(now_ns_);
    }
    [[nodiscard]] platform::CounterWindowSnapshot udp_data_bytes() const noexcept
    {
        return udp_data_bytes_.sample(now_ns_);
    }
    [[nodiscard]] platform::CounterWindowSnapshot udp_fec_bytes() const noexcept
    {
        return udp_fec_bytes_.sample(now_ns_);
    }
    [[nodiscard]] platform::CounterWindowSnapshot tcp_video_bytes() const noexcept
    {
        return tcp_video_bytes_.sample(now_ns_);
    }
    [[nodiscard]] platform::CounterWindowSnapshot tcp_total_bytes() const noexcept
    {
        return tcp_total_bytes_.sample(now_ns_);
    }
    [[nodiscard]] platform::CounterWindowSnapshot tcp_fallback_frames() const noexcept
    {
        return tcp_fallback_frames_.sample(now_ns_);
    }
    [[nodiscard]] platform::CounterWindowSnapshot measured_rx_bytes() const noexcept
    {
        return measured_rx_bytes_.sample(now_ns_);
    }

    [[nodiscard]] std::uint64_t udp_bytes_total() const noexcept
    {
        return udp_bytes_total_;
    }
    [[nodiscard]] std::uint64_t udp_data_bytes_total() const noexcept
    {
        return udp_data_bytes_total_;
    }
    [[nodiscard]] std::uint64_t udp_fec_bytes_total() const noexcept
    {
        return udp_fec_bytes_total_;
    }
    [[nodiscard]] std::uint64_t udp_datagrams_received() const noexcept
    {
        return udp_datagrams_received_;
    }
    [[nodiscard]] std::uint64_t udp_datagrams_accepted() const noexcept
    {
        return udp_datagrams_accepted_;
    }
    [[nodiscard]] std::uint64_t tcp_video_bytes_total() const noexcept
    {
        return tcp_video_bytes_total_;
    }
    [[nodiscard]] std::uint64_t tcp_total_bytes_total() const noexcept
    {
        return tcp_total_bytes_total_;
    }
    [[nodiscard]] std::uint64_t tcp_fallback_frames_total() const noexcept
    {
        return tcp_fallback_frames_total_;
    }
    [[nodiscard]] std::uint64_t target_bitrate_kbps() const noexcept
    {
        return target_bitrate_kbps_;
    }
    [[nodiscard]] std::uint64_t configured_max_bitrate_kbps() const noexcept
    {
        return configured_max_bitrate_kbps_;
    }
    [[nodiscard]] double measured_rx_bitrate_kbps() const noexcept;
    [[nodiscard]] std::uint64_t lan_bitrate_kbps() const noexcept
    {
        return lan_bitrate_kbps_;
    }
    [[nodiscard]] const std::string& target_bitrate_source() const noexcept
    {
        return target_bitrate_source_;
    }
    [[nodiscard]] bool mft_congestion_applicable() const noexcept
    {
        return mft_congestion_applicable_;
    }
    [[nodiscard]] std::uint64_t decoder_idr_wait_rejects() const noexcept
    {
        return decoder_idr_wait_rejects_;
    }
    [[nodiscard]] std::uint64_t decoder_queue_overflow_drops() const noexcept
    {
        return decoder_queue_overflow_drops_;
    }
    [[nodiscard]] std::uint64_t decoder_keyframe_superseded_drops() const noexcept
    {
        return decoder_keyframe_superseded_drops_;
    }
    [[nodiscard]] platform::RecoveryRequestSnapshot recovery() const noexcept
    {
        return recovery_.snapshot();
    }
    [[nodiscard]] std::uint64_t receive_cumulative() const noexcept
    {
        return receive_.sample(now_ns_).cumulative;
    }
    [[nodiscard]] std::uint64_t submit_cumulative() const noexcept
    {
        return submit_.sample(now_ns_).cumulative;
    }
    [[nodiscard]] std::uint64_t render_cumulative() const noexcept
    {
        return render_.sample(now_ns_).cumulative;
    }
    [[nodiscard]] const platform::RecentDisconnect& last_disconnect() const noexcept
    {
        return last_disconnect_;
    }
    [[nodiscard]] const platform::ReconnectTiming& reconnect() const noexcept
    {
        return reconnect_;
    }
    [[nodiscard]] bool reconnect_in_progress() const noexcept
    {
        return reconnect_started_ns_.has_value();
    }

    void SetNowNs(std::uint64_t now_ns) noexcept { now_ns_ = now_ns; }
    [[nodiscard]] std::string ToJson(std::uint64_t now_ns) const;

private:
    enum WindowIndex : std::size_t {
        kReceive = 0,
        kSubmit,
        kRender,
        kKeyframes,
        kMftCongestion,
        kIdrReject,
        kUnrecoverable,
        kUdpBytes,
        kUdpDataBytes,
        kUdpFecBytes,
        kTcpVideoBytes,
        kTcpTotalBytes,
        kTcpFallbackFrames,
        kMeasuredRxBytes,
        kWindowCount,
    };

    platform::CounterWindowSnapshot ObserveWindow(
        std::size_t index, platform::CounterWindow &window,
        std::uint64_t cumulative, std::uint64_t now_ns) noexcept;
    void RebaseStreamWindows(std::uint64_t now_ns);
    void ResetForNewGeneration(std::uint64_t now_ns);

    std::uint64_t video_stream_id_{0};
    std::uint64_t generation_{0};
    mutable std::uint64_t now_ns_{0};

    mutable platform::CounterWindow receive_;
    mutable platform::CounterWindow submit_;
    mutable platform::CounterWindow render_;
    mutable platform::CounterWindow keyframes_;
    mutable platform::CounterWindow mft_congestion_;
    mutable platform::CounterWindow idr_reject_;
    mutable platform::CounterWindow unrecoverable_;
    mutable platform::CounterWindow udp_bytes_;
    mutable platform::CounterWindow udp_data_bytes_;
    mutable platform::CounterWindow udp_fec_bytes_;
    mutable platform::CounterWindow tcp_video_bytes_;
    mutable platform::CounterWindow tcp_total_bytes_;
    mutable platform::CounterWindow tcp_fallback_frames_;
    mutable platform::CounterWindow measured_rx_bytes_;

    std::uint64_t udp_bytes_total_{0};
    std::uint64_t udp_data_bytes_total_{0};
    std::uint64_t udp_fec_bytes_total_{0};
    std::uint64_t udp_datagrams_received_{0};
    std::uint64_t udp_datagrams_accepted_{0};
    std::uint64_t tcp_video_bytes_total_{0};
    std::uint64_t tcp_total_bytes_total_{0};
    std::uint64_t tcp_fallback_frames_total_{0};
    std::uint64_t configured_max_bitrate_kbps_{0};
    std::uint64_t target_bitrate_kbps_{0};
    std::uint64_t lan_bitrate_kbps_{0};
    std::string target_bitrate_source_{"auto"};
    bool mft_congestion_applicable_{false};
    std::uint64_t decoder_idr_wait_rejects_{0};
    std::uint64_t decoder_queue_overflow_drops_{0};
    std::uint64_t decoder_keyframe_superseded_drops_{0};
    DecoderJitterSnapshot decoder_jitter_{};
    std::array<std::uint64_t, kWindowCount> last_observed_{};

    platform::RecoveryRequestTracker recovery_;
    platform::RecentDisconnect last_disconnect_;
    platform::ReconnectTiming reconnect_;
    std::optional<std::uint64_t> reconnect_started_ns_;
};

}  // namespace deskmate::device
