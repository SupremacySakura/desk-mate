#pragma once

#include "audio_player.hpp"
#include "deskmate/platform/lan_client_service.hpp"
#include "harmony_performance_diagnostics.hpp"
#include "deskmate/session.hpp"
#include "mic_capture_lifecycle.hpp"
#include "mic_capturer.hpp"
#include "session_reconnect_policy.hpp"
#include "video_decoder.hpp"

#include <atomic>
#include <chrono>
#include <cstdint>
#include <deque>
#include <functional>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <thread>
#include <vector>

namespace deskmate::device {

// Owns the device-side session for the whole process lifetime.
//
// The AOA re-enumeration puts the Ability in the background, so nothing here
// depends on ArkTS callbacks firing: the worker thread owns the session, the
// descriptor, the decoder and the timer, and keeps running until ArkTS closes
// the accessory handle.
class DeviceEngine {
public:
    static DeviceEngine &Instance();

    DeviceEngine(const DeviceEngine &) = delete;
    DeviceEngine &operator=(const DeviceEngine &) = delete;
    ~DeviceEngine();

    bool StartSession(int accessory_fd);
    bool StartLan(const std::string &config_json);
    bool StopLan();
    std::string DiscoverLanHostsJson(int timeout_ms,
                                     const std::string &extra_ifaces_json = "") const;
    std::string ProbeLanHostJson(const std::string &target_ip, int timeout_ms) const;
    std::string GetLanTrustedHostsJson(const std::string &trust_store_path) const;
    bool ForgetLanHost(const std::string &trust_store_path,
                       const std::string &fingerprint) const;
    std::string ParseLanPairingUriJson(const std::string &uri) const;
    // Non-blocking: sets the stop flag and pokes the wake eventfd. ArkTS must
    // call usbManager.closeAccessory() between RequestStop() and StopSession():
    // only the official close produces the POLLHUP that unblocks poll().
    void RequestStop();
    // Returns once the worker has joined.
    bool StopSession();
    bool ReconnectSession();
    bool Running() const { return running_.load(); }

    bool SurfaceCreated(const std::string &surface_id);
    bool SurfaceDestroyed(const std::string &surface_id);
    void SetNativeWindow(void *window);

    bool SendInput(std::uint8_t kind, std::uint8_t pointer_id,
                   std::uint16_t flags, float x, float y, float dx, float dy,
                   std::uint32_t keycode);
    bool SendPenInput(std::uint8_t phase, std::uint16_t flags, float x, float y,
                      float pressure, float tilt_x, float tilt_y, float twist);

    void NoteLifecycle(const std::string &event);
    bool SetWorkMode(int mode);
    bool SetStreamQuality(int preset, int max_bitrate_mbps);
    bool SetColorProfile(int color_mode);
    bool SetDynamicRangeMode(int dynamic_range_mode);
    void SetAudioPlaybackEnabled(bool enabled);
    bool SetMicAecEnabled(bool enabled);
    bool StartMicCapture(std::uint64_t expected_session_gen = 0,
                         std::uint64_t expected_request_gen = 0,
                         std::optional<bool> aec_enabled_override = std::nullopt);
    bool StopMicCapture();
    bool SetMicLocalMuted(bool muted);
    bool SetMicMuted(bool muted);
    bool RequestMicHotStandby(bool enabled);
    float MicRmsLevel() const noexcept
    {
        return mic_rms_level_.load(std::memory_order_acquire);
    }
    bool ReportMicPermissionDenied();
    bool SendTouchBarSubscribe(std::uint16_t feature_mask, std::uint8_t flags,
                               std::uint8_t spectrum_hz,
                               std::uint8_t spectrum_bands);
    bool SendTouchBarAction(std::uint8_t action_kind, std::int32_t param_i32,
                            const std::string &payload);
    std::string TouchBarStateJson() const;

    enum class ClipboardSendStatus : int {
        Queued = 0,
        TooLarge = 1,
        NotNegotiated = 2,
        EmptyPayload = 3,
        InvalidUtf8 = 4,
    };
    using ClipboardCallback = std::function<void(const std::string &)>;
    using ExpectedFrameRateCallback = std::function<void(int)>;

    ClipboardSendStatus SendClipboardText(const std::string &utf8);
    bool SendTextInput(const std::string &utf8);
    void SetClipboardCallback(ClipboardCallback callback);
    void SetExpectedFrameRateCallback(ExpectedFrameRateCallback callback);
    std::string TakeClipboardText();
    void SetPreferredCodec(const std::string &codec);
    void SetPreferredRefreshHz(int encoded_hz);
    void SetPreferredResolution(int width, int height);
    void SetDisplayMetrics(int pixel_width, int pixel_height, int refresh_hz);
    std::string SnapshotJson() const;

    // Called by the session boundary on the worker thread.
    bool CanUseHardwareMain10() const;
    bool CommitProfile(const protocol::StreamProfile &profile,
                       std::uint32_t config_id,
                       std::uint32_t video_stream_id);
    void RollbackStream(std::uint32_t config_id,
                        std::uint32_t video_stream_id);
    void ReleaseDecoder(std::uint32_t config_id,
                        std::uint32_t video_stream_id);

private:
    enum class TransportKind { None, Usb, Lan };

    DeviceEngine();

    void WorkerMain();
    void LanWorkerMain(platform::LanConnectRequest req, std::string trust_store_path);
    bool RunLanConnection(platform::LanConnectRequest &req, const std::string &trust_store_path);
    void DrainLanVideo(platform::LanClientSession &lan_client);
    bool PushLanUdpFrame(deskmate::lan::LanReassembledFrame &&frame);
    void CloseAndResetDecoder();
    protocol::CapabilitySet BuildDeviceCapabilities() const;
    bool EnsureDecoder();
    void RequestIdrForObservation(platform::RecoveryRequestSource source);
    void ObserveRecoveryId(platform::RecoveryRequestSource source,
                           std::uint64_t now_ns);
    void ObserveAutoRecovery(platform::RecoveryRequestSource source,
                             std::uint64_t now_ns);
    void NoteDisconnectForObservation(std::string reason);
    void ObservePerformance(std::uint64_t now_ns,
                            const VideoDecoder::Stats &decoder_stats,
                            std::uint64_t session_rx_bytes,
                            const platform::LanClientStats *lan_stats);
    void NotifyExpectedFrameRate(int refresh_hz) const;
    void ApplyPendingSurface();
    void RecoverDecoder(const char *reason);
    IdrRequestResult RequestLanIdrIfAllowed(
        std::int64_t now_ns, const char *source,
        platform::RecoveryRequestSource obs_source);
    void TriggerRuntimeMain10Fallback(const char *reason);
    void DrainVideo();
    void DrainAudio(platform::LanClientSession *lan_client = nullptr);
    void DrainMicControl();
    void DrainTouchBar();
    void DrainClipboard();
    void EnqueueMicControlLocked(const protocol::MicControlMessage &msg);
    void StopMicCaptureInternal();
    void PumpTimer();
    void DrainOrderedInputAndText();
    void ResetReadinessStateLocked();
    void NoteReadinessPacketReceived(std::uint32_t stream_id);
    void UpdateSessionReadiness(const VideoDecoder::Stats &decoder_stats);

    mutable std::mutex mutex_;
    mutable std::mutex window_ref_mutex_;
    std::thread worker_;
    std::atomic<bool> running_{false};
    std::atomic<bool> stop_requested_{false};
    std::atomic<bool> reconnect_requested_{false};
    std::atomic<bool> has_pending_input_{false};
    std::atomic<bool> has_pending_pen_input_{false};
    std::atomic<bool> config_dirty_{false};
    std::atomic<bool> quality_dirty_{false};
    std::atomic<bool> color_profile_dirty_{false};
    std::atomic<int> pending_work_mode_{0};
    std::atomic<int> desired_work_mode_{1};
    std::atomic<int> stream_quality_preset_{0};
    std::atomic<int> max_bitrate_mbps_{0};
    std::atomic<int> color_profile_mode_{0};
    std::atomic<int> active_color_profile_{0};
    std::atomic<int> dynamic_range_mode_{0};
    std::atomic<int> active_dynamic_range_{0};
    std::atomic<bool> hdr_fallback_8bit_{false};
    std::atomic<bool> runtime_main10_fallback_{false};
    bool client_supports_hevc_main10_{false};
    bool client_supports_hdr10_display_{false};
    bool decoder_is_10bit_{false};
    std::uint64_t last_color_profile_rev_{0};
    int accessory_fd_ = -1;
    std::atomic<int> wake_fd_{-1};
    std::string surface_id_;
    void *native_window_ = nullptr;
    bool surface_dirty_ = false;
    std::atomic<std::uint32_t> surface_generation_{0};
    std::uint32_t decoder_surface_generation_ = 0;
    int readiness_work_mode_ = 0;
    std::uint32_t readiness_stream_id_ = 0;
    std::uint32_t readiness_surface_generation_ = 0;
    bool readiness_packets_received_ = false;
    std::uint8_t readiness_highest_stage_ = 0;
    bool readiness_has_emitted_ = false;
    std::string lifecycle_ = "unknown";
    std::string last_error_;
    std::unique_ptr<protocol::DeviceSession> session_;
    std::shared_ptr<VideoDecoder> decoder_;
    std::unique_ptr<AudioPlayer> audio_player_;
    std::chrono::steady_clock::time_point last_audio_frame_at_{};
    bool audio_active_ = false;
    AudioDiagnostics audio_diag_{};
    std::atomic<bool> audio_playback_enabled_{true};
    std::atomic<bool> audio_is_lan_{false};
    MicCaptureState mic_{};
    std::atomic<bool> mic_aec_enabled_{true};
    std::atomic<float> mic_rms_level_{0.0f};
    std::atomic<bool> mic_vibe_standby_{false};
    std::atomic<bool> mic_driver_unavailable_{false};
    std::atomic<bool> mic_host_ack_{false};
    std::atomic<bool> has_pending_mic_uplink_{false};
    std::atomic<bool> has_pending_mic_control_{false};
    std::optional<protocol::StreamProfile> pending_profile_;
    std::optional<protocol::NegotiatedStream> active_stream_;
    std::optional<protocol::NegotiatedStream> previous_stream_;
    std::uint32_t decoder_stream_id_ = 0;
    bool profile_dirty_ = false;
    bool release_requested_ = false;
    bool foreground_recovery_requested_ = false;
    bool pending_decoder_recovery_ = false;
    const char *pending_decoder_recovery_reason_ = nullptr;
    std::uint64_t next_outbound_input_seq_ = 0;
    std::deque<protocol::InputEvent> input_queue_;
    std::deque<std::uint64_t> input_seq_queue_;
    std::deque<protocol::PenInputEvent> pen_input_queue_;
    std::atomic<std::uint64_t> frames_received_{0};
    std::uint64_t frames_transport_received_ = 0;
    std::uint64_t tcp_video_payload_bytes_ = 0;
    std::uint64_t frames_dropped_ = 0;
    std::uint64_t rx_bytes_ = 0;
    std::uint64_t input_events_sent_ = 0;
    std::uint64_t input_events_rejected_ = 0;
    std::uint64_t decoder_opens_ = 0;
    std::uint64_t decoder_recoveries_ = 0;
    std::uint64_t performance_generation_ = 0;
    std::uint64_t performance_rx_baseline_bytes_ = 0;
    std::uint64_t session_idr_rejects_ = 0;
    RenderStallRecoveryPolicy render_stall_policy_{};
    std::chrono::steady_clock::time_point last_decoder_recovery_{};
    std::uint64_t sessions_started_ = 0;
    std::uint64_t worker_exits_ = 0;
    std::string preferred_codec_ = "auto";
    int preferred_refresh_hz_ = 0;
    int preferred_width_ = 0;
    int preferred_height_ = 0;
    int display_width_ = 2800;
    int display_height_ = 1840;
    int display_refresh_hz_ = 120;
    std::string session_state_ = "idle";
    std::string session_failure_;
    std::string negotiated_;
    std::string active_codec_;
    std::string active_resolution_;
    std::string active_pixel_format_;
    int work_mode_ = 1;
    std::uint64_t work_mode_rejection_count_ = 0;
    std::uint64_t work_mode_ack_revision_ = 0;
    protocol::HostCapabilities host_capabilities_{};
    std::uint32_t tablet_target_width_ = 0;
    std::uint32_t tablet_target_height_ = 0;
    double link_rtt_ms_ = -1.0;
    std::int64_t clock_offset_us_ = 0;
    std::chrono::steady_clock::time_point last_clock_sync_{};
    VideoDecoder::Stats decoder_stats_{};
    mutable HarmonyPerformanceDiagnostics performance_diagnostics_{};
    std::uint64_t observed_recovery_id_{0};

    std::atomic<bool> has_pending_touchbar_{false};
    std::deque<protocol::ReceivedTouchBarMessage> touchbar_outbound_queue_;
    std::uint64_t touchbar_version_ = 0;
    std::uint64_t tb_media_version_ = 0;
    std::uint64_t tb_art_version_ = 0;
    std::uint64_t tb_spectrum_version_ = 0;
    std::uint16_t touchbar_granted_mask_ = 0;
    std::optional<protocol::TouchBarSystemStateMessage> tb_system_;
    std::optional<protocol::TouchBarMediaStateMessage> tb_media_;
    std::uint64_t tb_media_rx_us_ = 0;
    std::optional<protocol::TouchBarLyricStateMessage> tb_lyric_;
    std::optional<protocol::TouchBarMediaArtMessage> tb_art_;
    std::string tb_art_base64_;
    std::optional<protocol::TouchBarSpectrumMessage> tb_spectrum_;

    std::atomic<bool> has_pending_clipboard_{false};
    std::deque<std::string> clipboard_outbound_queue_;
    std::atomic<bool> has_pending_text_input_{false};
    std::deque<std::string> text_input_outbound_queue_;
    std::deque<std::uint64_t> text_input_seq_queue_;
    std::deque<std::string> clipboard_inbound_queue_;
    bool clipboard_sync_negotiated_ = false;
    mutable std::mutex clipboard_cb_mutex_;
    ClipboardCallback clipboard_callback_;
    mutable std::mutex frame_rate_cb_mutex_;
    ExpectedFrameRateCallback expected_frame_rate_callback_;

    TransportKind transport_kind_ = TransportKind::None;
    bool lan_is_usb_ip_ = false;
    bool lan_user_initiated_ = false;
    std::string lan_transport_label_ = "none";
    std::string lan_ip_;
    std::string lan_host_name_;
    std::string lan_fingerprint_;
    double lan_rtt_ms_ = -1.0;
    double lan_loss_pct_ = 0.0;
    std::uint64_t lan_fec_recovered_ = 0;
    std::uint64_t lan_unrecoverable_ = 0;
    std::uint32_t lan_bitrate_kbps_ = 0;
    std::string lan_error_;
    LanStallRecoveryWatchdog lan_stall_watchdog_{};
    LanVideoRecoveryCoordinator lan_recovery_coordinator_{};
    std::uint64_t lan_last_rendered_seen_ = 0;
    int lan_auto_reconnect_attempts_ = 0;
    std::atomic<bool> lan_session_paused_{false};
    std::atomic<std::int64_t> pending_udp_kf_enqueued_ms_{0};
    mutable std::mutex lan_session_mutex_;
    platform::LanClientSession *active_lan_session_ = nullptr;
};

}  // namespace deskmate::device
