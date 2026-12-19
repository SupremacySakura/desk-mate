#pragma once

#include "deskmate/platform/performance_diagnostics.hpp"

#include <array>
#include <cstdint>
#include <optional>
#include <string>

namespace deskmate::device {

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
    std::array<std::uint64_t, kWindowCount> last_observed_{};

    platform::RecoveryRequestTracker recovery_;
    platform::RecentDisconnect last_disconnect_;
    platform::ReconnectTiming reconnect_;
    std::optional<std::uint64_t> reconnect_started_ns_;
};

}  // namespace deskmate::device
