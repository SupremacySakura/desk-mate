#pragma once

#include "accessory_io.hpp"
#include "audio_player.hpp"
#include "session_reconnect_policy.hpp"
#include "video_decoder.hpp"

#include "deskmate/platform/input_frames.hpp"
#include "deskmate/platform/lan_client_service.hpp"
#include "deskmate/platform/performance_diagnostics.hpp"
#include "deskmate/session.hpp"

#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <deque>
#include <functional>
#include <memory>
#include <mutex>
#include <optional>
#include <span>
#include <string>
#include <thread>
#include <vector>

namespace deskmate::android {

// One Android client session. Java owns the accessory fd and the Surface; this
// object only borrows both for the lifetime of start()..stop().
class ClientEngine {
 public:
  ClientEngine();
  ~ClientEngine();

  ClientEngine(const ClientEngine&) = delete;
  ClientEngine& operator=(const ClientEngine&) = delete;

  bool start(int accessory_fd, ANativeWindow* window, int width, int height,
             int refresh_hz, std::string& error);
  bool start_lan(const deskmate::platform::LanConnectRequest& req,
                 const std::string& trust_store_path, ANativeWindow* window,
                 int width, int height, int refresh_hz, std::string& error,
                 bool allow_preempt_usb = false,
                 bool target_is_usb_ip_hint = false);
  void stop_lan();
  // Non-blocking. Java must close the accessory after this returns to wake
  // poll() with POLLHUP on platforms where the driver blocks reads.
  bool reconnect_session();
  void request_stop();
  void stop();
  [[nodiscard]] bool running() const {
    return running_.load(std::memory_order_acquire) ||
           lan_running_.load(std::memory_order_acquire);
  }
  [[nodiscard]] bool lan_running() const {
    return lan_running_.load(std::memory_order_acquire);
  }

  static std::string discover_lan_hosts_json(
      int timeout_ms, const std::string& extra_ifaces_json = "");
  static std::string probe_lan_host_json(const std::string& target_ip,
                                         int timeout_ms);
  static std::string get_lan_trusted_hosts_json(
      const std::string& trust_store_path);
  static bool forget_lan_host(const std::string& trust_store_path,
                              const std::string& fingerprint);
  static std::string parse_lan_pairing_uri_json(const std::string& uri);

  void set_surface(ANativeWindow* window);
  void set_viewport(int width, int height);
  void set_display_metrics(int width, int height, int refresh_hz);
  void set_preferred_codec(const std::string& codec);
  void set_preferred_refresh_hz(int encoded_hz);
  void set_preferred_resolution(int width, int height);
  void set_touch_enabled(bool enabled);
  void set_audio_playback_enabled(bool enabled);
  void set_display_trackpad_tuning(float pointer_speed, float scroll_speed);
  bool set_work_mode(int mode);
  bool set_stream_quality(int preset, int max_bitrate_mbps);
  bool set_color_profile(int color_mode);
  bool set_dynamic_range_mode(int dynamic_range_mode);
  void set_client_hdr_capabilities(bool supports_hevc_main10,
                                   bool supports_hdr10_display,
                                   const std::string& hevc_hw_codec_name);
  void set_client_hevc444_support(bool supported);
  bool send_input(std::uint8_t kind, std::uint8_t pointer_id,
                  std::uint16_t flags, float x, float y, float dx, float dy,
                  std::uint32_t keycode);
  bool send_text_input(const std::string& utf8);
  bool send_pen_input(std::uint8_t phase, std::uint16_t flags, float x, float y,
                      float pressure, float tilt_x, float tilt_y, float twist);
  bool send_touchbar_subscribe(std::uint16_t feature_mask, std::uint8_t flags,
                               std::uint8_t spectrum_hz,
                               std::uint8_t spectrum_bands);
  bool send_touchbar_action(std::uint8_t action_kind, std::int32_t param_i32,
                            const std::string& payload);
  [[nodiscard]] std::string touchbar_state_json() const;

  enum class ClipboardSendStatus : int {
    Queued = 0,
    TooLarge = 1,
    NotNegotiated = 2,
    EmptyPayload = 3,
    InvalidUtf8 = 4,
  };
  using ClipboardCallback = std::function<void(const std::string&)>;

  ClipboardSendStatus send_clipboard_text(const std::string& utf8);
  void set_clipboard_callback(ClipboardCallback callback);
  bool set_mic_capture_gate(bool active, std::uint64_t expected_session_gen,
                            std::uint64_t expected_request_gen);
  bool request_mic_hot_standby(bool enabled);
  bool set_mic_muted(bool muted);
  bool send_uplink_mic_pcm(const std::uint8_t* pcm, std::size_t bytes,
                           std::uint32_t sample_rate_hz,
                           std::uint8_t channels, std::uint16_t flags);
  bool send_mic_control(std::uint8_t command, std::uint8_t flags,
                        std::uint32_t sample_rate_hz, std::uint8_t channels);

  // A full MotionEvent snapshot. TouchTracker diffs against the previous
  // snapshot, so sending one pointer at a time would report the other contacts
  // as released.
  void touch_snapshot(std::span<const deskmate::platform::TouchSample> samples,
                      bool cancel, bool canvas_touch = false);
  void touch_down(int pointer_id, float x, float y);
  void touch_move(int pointer_id, float x, float y);
  void touch_up(int pointer_id, float x, float y);
  void touch_cancel();

  struct InputQueueDebugState {
    std::vector<deskmate::protocol::InputEvent> events;
    std::vector<std::uint64_t> seqs;
  };
  [[nodiscard]] InputQueueDebugState input_queue_debug_state() const;

  struct Snapshot {
    std::string state{"idle"};
    std::string failure;
    std::string profile{"none"};
    std::string codec;
    std::string resolution;
    std::string preferred_codec{"auto"};
    int preferred_refresh_hz{0};
    std::string preferred_refresh_label{"自动"};
    std::string preferred_resolution{"auto"};
    std::string display_resolution;
    int display_refresh_hz{60};
    std::string surface{"none"};
    std::uint32_t surface_generation{0};
    std::string error;
    std::uint64_t frames{};
    std::uint64_t frames_received{};
    std::uint64_t frames_dropped{};
    std::uint64_t decoder_rendered{};
    std::uint64_t decoder_keyframes_rendered{};
    std::uint64_t decoder_submitted{};
    std::uint64_t decoder_dropped{};
    std::uint64_t decoder_errors{};
    double decoder_push_max_gap_ms{};
    double decoder_out_min_gap_ms{};
    double decoder_out_avg_gap_ms{};
    double decoder_out_max_gap_ms{};
    std::uint64_t decoder_frames_5s{};
    std::uint64_t decoder_push_jitter_2x{};
    std::uint64_t decoder_push_jitter_3x{};
    std::uint64_t decoder_out_jitter_2x{};
    std::uint64_t decoder_out_jitter_3x{};
    std::uint64_t decoder_win_push_jitter_2x{};
    std::uint64_t decoder_win_push_jitter_3x{};
    std::uint64_t decoder_win_out_jitter_2x{};
    std::uint64_t decoder_win_out_jitter_3x{};
    std::uint64_t decoder_recoveries{};
    double decode_avg_ms{-1.0};
    double link_rtt_ms{-1.0};
    std::uint64_t decoder_opens{};
    std::uint64_t input_events{};
    std::uint64_t input_rejected{};
    std::uint64_t rx_bytes{};
    std::uint64_t tx_bytes{};
    int work_mode{1};
    std::uint64_t work_mode_rejection_count{0};
    std::uint64_t work_mode_ack_revision{0};
    int stream_quality_preset{0};
    int max_bitrate_mbps{0};
    int color_profile_mode{0};
    int active_color_profile{0};
    bool client_supports_hevc_main10{false};
    bool client_supports_hdr10_display{false};
    bool client_supports_hevc_444{false};
    int dynamic_range_mode{0};
    int active_dynamic_range{0};
    std::string active_pixel_format;
    bool hdr_fallback_8bit{false};
    bool host_supports_mirror_display{false};
    bool host_supports_stream_quality{false};
    bool host_supports_stylus_pen{false};
    bool host_supports_canvas_native_touch{false};
    bool host_supports_color_profile{false};
    bool host_supports_hdr10{false};
    bool host_supports_clipboard_sync{false};
    bool host_supports_text_input{false};
    bool host_supports_mic_uplink{false};
    bool mic_requested{false};
    bool mic_remote_muted{false};
    bool mic_driver_unavailable{false};
    bool mic_host_ack{false};
    bool mic_hot_standby{false};
    bool mic_muted{true};
    std::uint64_t mic_control_seq{0};
    std::uint64_t mic_session_gen{0};
    std::uint64_t mic_request_gen{0};
    std::uint32_t tablet_target_width{0};
    std::uint32_t tablet_target_height{0};
    std::string host_os{"unknown"};
    std::string trackpad_backend{"unknown"};
    std::uint32_t input_capabilities{0};
    bool audio_active{false};
    double audio_fill_ms{0.0};
    double audio_target_ms{0.0};
    double audio_rate_ppm{0.0};
    std::uint64_t audio_underruns{0};
    std::uint64_t audio_trims{0};
    std::string audio_mode{"未启用"};
    std::string transport{"none"};
    bool lan_is_usb_ip{false};
    std::string lan_ip;
    std::string lan_host_name;
    std::string lan_fingerprint;
    double lan_rtt_ms{-1.0};
    double lan_loss_pct{0.0};
    std::uint64_t lan_fec_recovered{0};
    std::uint64_t lan_unrecoverable{0};
    std::uint32_t lan_bitrate_kbps{0};
    std::string lan_error;

    std::uint64_t stream_id{0};
    std::uint64_t session_generation{0};
    std::uint64_t client_receive_frames{0};
    std::uint64_t client_receive_window_frames{0};
    std::uint64_t client_receive_window_elapsed_ns{0};
    double client_receive_window_fps{0.0};
    std::uint64_t client_receive_epoch{0};
    std::uint64_t client_receive_rollback_count{0};
    bool client_receive_rollback_detected{false};
    std::uint64_t client_submit_frames{0};
    std::uint64_t client_submit_window_frames{0};
    std::uint64_t client_submit_window_elapsed_ns{0};
    double client_submit_window_fps{0.0};
    std::uint64_t client_submit_epoch{0};
    std::uint64_t client_submit_rollback_count{0};
    bool client_submit_rollback_detected{false};
    std::uint64_t client_render_frames{0};
    std::uint64_t client_render_window_frames{0};
    std::uint64_t client_render_window_elapsed_ns{0};
    double client_render_window_fps{0.0};
    std::uint64_t client_render_epoch{0};
    std::uint64_t client_render_rollback_count{0};
    bool client_render_rollback_detected{false};
    std::uint64_t keyframe_count{0};
    std::uint64_t keyframe_window{0};
    std::uint64_t keyframe_epoch{0};
    std::uint64_t keyframe_rollback_count{0};
    bool keyframe_rollback_detected{false};
    std::uint64_t mft_congestion{0};
    std::uint64_t mft_congestion_window{0};
    std::uint64_t idr_reject{0};
    std::uint64_t idr_reject_window{0};
    std::uint64_t idr_reject_epoch{0};
    std::uint64_t idr_reject_rollback_count{0};
    bool idr_reject_rollback_detected{false};
    std::uint64_t unrecoverable{0};
    std::uint64_t unrecoverable_window{0};
    std::uint64_t unrecoverable_epoch{0};
    std::uint64_t unrecoverable_rollback_count{0};
    bool unrecoverable_rollback_detected{false};
    std::uint64_t udp_bytes_received{0};
    std::uint64_t udp_data_bytes_received{0};
    std::uint64_t udp_fec_bytes_received{0};
    std::uint64_t udp_bytes_window{0};
    std::uint64_t udp_data_bytes_window{0};
    std::uint64_t udp_fec_bytes_window{0};
    std::uint64_t tcp_bytes_received{0};
    std::uint64_t tcp_bytes_sent{0};
    std::uint64_t tcp_bytes_window{0};
    std::uint64_t tcp_fallback_frames{0};
    std::uint64_t tcp_fallback_frames_window{0};
    std::uint64_t tcp_video_frames{0};
    std::uint64_t tcp_video_frames_window{0};
    double measured_bitrate_kbps{0.0};
    std::uint64_t target_bitrate_kbps{0};
    std::string target_bitrate_source{"client_max_cap"};
    std::uint64_t recovery_requests{0};
    std::uint64_t recovery_peer_requests{0};
    std::uint64_t recovery_congestion_requests{0};
    std::uint64_t recovery_client_requests{0};
    std::uint64_t recovery_completed{0};
    std::uint64_t recovery_superseded{0};
    std::uint64_t recovery_pending{0};
    std::uint64_t recovery_last_wait_ns{0};
    std::uint64_t recovery_max_wait_ns{0};
    std::uint64_t recovery_epoch{0};
    std::string recovery_last_source{"none"};
    std::uint64_t idr_cooldown_rejects{0};
    bool last_disconnect_valid{false};
    std::string last_disconnect_reason;
    std::uint64_t last_disconnect_generation{0};
    std::uint64_t last_disconnect_link_id{0};
    std::uint64_t last_disconnect_at_unix_ms{0};
    std::uint64_t reconnect_attempts{0};
    std::uint64_t reconnect_completed{0};
    std::uint64_t reconnect_last_duration_ms{0};
    std::uint64_t reconnect_max_duration_ms{0};
    std::string reconnect_last_source;
  };
  [[nodiscard]] Snapshot snapshot() const;

 private:
  class Boundary;

  void wake_worker();
  void drain_wake_fd();
  void pump_session_step(
      deskmate::platform::LanClientSession* lan_session = nullptr);
  void worker_main();
  void lan_worker_main(deskmate::platform::LanConnectRequest req,
                       std::string trust_store_path);
  void reset_lan_state(const deskmate::platform::LanConnectRequest& req);
  bool run_lan_connection(deskmate::platform::LanConnectRequest& req,
                          const std::string& trust_store_path);
  void drain_video();
  void drain_lan_video(deskmate::platform::LanClientSession& lan_session,
                       std::vector<deskmate::lan::LanReassembledFrame>& frames);
  bool push_lan_udp_frame(deskmate::lan::LanReassembledFrame&& frame);
  void close_and_reset_decoder();
  void drain_audio(
      deskmate::platform::LanClientSession* lan_session = nullptr);
  void drain_touchbar();
  void drain_clipboard();
  void drain_mic_control();
  void drain_ordered_input_and_text();
  void flush_pen_input();
  void flush_touchbar();
  void flush_clipboard();
  void flush_mic_control();
  void flush_mic_uplink();
  void clear_queues_and_state_for_teardown(const char* next_state,
                                           bool clear_codecs);
  void recover_decoder(const char* reason);
  bool ensure_decoder();
  bool can_use_hardware_main10() const;
  void trigger_runtime_main10_fallback(const char* reason);
  deskmate::protocol::SessionCommandStatus request_recovery(
      deskmate::platform::RecoveryRequestSource source);
  void observe_auto_recovery(
      deskmate::platform::RecoveryRequestSource source =
          deskmate::platform::RecoveryRequestSource::Unknown);
  void observe_recovery_completion(std::uint32_t recovery_id,
                                   std::uint64_t now_ns);
  void reset_diagnostics_for_session();
  void note_diagnostic_stream_change(std::uint32_t stream_id);
  void reset_readiness_state_locked();
  void note_readiness_packet_received(std::uint32_t stream_id);
  void update_session_readiness();
  void note_disconnect(const std::string& reason);
  void note_reconnect_attempt(const std::string& source);
  void note_reconnect_completed(const std::string& source);

  struct DiagnosticState {
    bool needs_rebase{true};
    std::uint64_t stream_id{0};
    std::uint64_t generation{0};
    deskmate::platform::CounterWindow receive_window;
    deskmate::platform::CounterWindow submit_window;
    deskmate::platform::CounterWindow render_window;
    deskmate::platform::CounterWindow keyframe_window;
    deskmate::platform::CounterWindow idr_reject_window;
    deskmate::platform::CounterWindow unrecoverable_window;
    deskmate::platform::CounterWindow udp_bytes_window;
    deskmate::platform::CounterWindow udp_data_bytes_window;
    deskmate::platform::CounterWindow udp_fec_bytes_window;
    deskmate::platform::CounterWindow tcp_rx_window;
    deskmate::platform::CounterWindow tcp_tx_window;
    deskmate::platform::CounterWindow tcp_fallback_window;
    deskmate::platform::CounterWindow tcp_video_window;
    deskmate::platform::CounterWindow measured_rx_window;
    deskmate::platform::RecoveryRequestTracker recovery;
    std::uint64_t last_recovery_id{0};
    std::uint32_t pending_recovery_id{0};
    bool has_pending_recovery{false};
    deskmate::platform::RecentDisconnect last_disconnect;
    deskmate::platform::ReconnectTiming reconnect;
    bool reconnect_in_progress{false};
    std::uint64_t reconnect_started_ns{0};
  };

  std::unique_ptr<Boundary> boundary_;
  std::mutex io_mutex_;
  std::unique_ptr<AccessoryIo> io_;
  std::unique_ptr<deskmate::protocol::DeviceSession> session_;
  std::shared_ptr<VideoDecoder> decoder_;
  std::unique_ptr<AudioPlayer> audio_player_;
  std::shared_ptr<VideoDecoder::Counters> decoder_counters_;
  // Pending window handed over by Java; adopted by the worker thread.
  // Release of active_window_ is strictly serialized under
  // decoder_lifecycle_mutex_ after closing the decoder that renders into it.
  ANativeWindow* pending_window_{};
  ANativeWindow* active_window_{};
  std::thread worker_;
  std::thread lan_worker_;
  // Persistent eventfd created in constructor and closed only in destructor
  // after joining all workers, eliminating cross-thread close/write races.
  std::atomic<int> wake_fd_{-1};
  std::atomic<bool> running_{false};
  std::atomic<bool> lan_running_{false};
  std::atomic<bool> stop_requested_{false};
  std::atomic<bool> lan_stop_requested_{false};
  std::mutex lan_session_mutex_;
  deskmate::platform::LanClientSession* active_lan_session_{nullptr};
  std::atomic<bool> reconnect_requested_{false};
  std::atomic<bool> touch_enabled_{false};
  std::atomic<bool> has_pending_input_{false};
  std::atomic<bool> has_pending_text_input_{false};
  std::atomic<bool> has_pending_pen_input_{false};
  std::atomic<bool> decoder_dirty_{false};
  std::atomic<bool> decoder_release_{false};
  // set_surface(nullptr): the SurfaceView is going away but the USB session is
  // not. The worker closes the decoder and releases the window; the session
  // keeps running and re-attaches when a new Surface arrives.
  std::atomic<bool> surface_detached_{false};
  std::atomic<bool> surface_changed_{false};
  std::atomic<bool> surface_attached_{false};
  std::atomic<std::uint32_t> surface_generation_{0};
  std::uint32_t decoder_surface_generation_{0};
  int readiness_work_mode_{0};
  std::uint32_t readiness_stream_id_{0};
  std::uint32_t readiness_surface_generation_{0};
  bool readiness_packets_received_{false};
  std::uint64_t readiness_decoded_baseline_{0};
  std::uint64_t readiness_rendered_baseline_{0};
  std::uint8_t readiness_highest_stage_{0};
  bool readiness_has_emitted_{false};
  std::optional<deskmate::protocol::StreamProfile> decoder_config_;
  std::optional<deskmate::protocol::NegotiatedStream> active_stream_;
  std::optional<deskmate::protocol::NegotiatedStream> previous_stream_;
  std::uint32_t decoder_stream_id_{0};
  // Profile the currently open decoder was configured for.
  std::optional<deskmate::protocol::StreamProfile> decoder_open_profile_;
  int decoder_open_color_mode_{0};
  int decoder_open_dynamic_range_{0};
  bool decoder_open_lan_mode_{false};
  int accessory_fd_{-1};
  int width_{1920};
  int height_{1200};
  int refresh_hz_{60};

  mutable std::mutex mutex_;
  std::mutex decoder_lifecycle_mutex_;
  std::mutex surface_mutex_;
  std::condition_variable surface_cv_;
  std::uint64_t surface_detach_ack_{0};
  std::string state_{"idle"};
  std::string failure_;
  std::string profile_{"none"};
  std::string active_codec_;
  std::string active_resolution_;
  std::string active_pixel_format_;
  std::string preferred_codec_{"auto"};
  int preferred_refresh_hz_{0};
  int preferred_width_{0};
  int preferred_height_{0};
  std::string last_error_;
  std::atomic<std::uint64_t> frames_{0};
  std::atomic<std::uint64_t> frames_received_{0};
  std::atomic<std::uint64_t> frames_dropped_{0};
  std::atomic<std::uint64_t> decoder_opens_{0};
  std::atomic<std::uint64_t> decoder_recoveries_{0};
  std::atomic<std::uint64_t> input_events_{0};
  std::atomic<std::uint64_t> input_rejected_{0};
  std::atomic<std::uint64_t> rx_bytes_{0};
  std::atomic<std::uint64_t> tx_bytes_{0};
  std::atomic<std::uint64_t> session_idr_rejects_{0};
  mutable std::mutex diagnostics_mutex_;
  mutable DiagnosticState diagnostics_;
  std::atomic<std::int64_t> link_rtt_us_{-1};
  std::atomic<std::int64_t> clock_offset_us_{0};
  std::atomic<std::uint32_t> display_trackpad_tuning_{0};
  std::atomic<int> pending_work_mode_{0};
  std::atomic<int> desired_work_mode_{1};
  std::atomic<bool> pending_stream_quality_{false};
  std::atomic<int> desired_quality_preset_{0};
  std::atomic<int> desired_max_bitrate_mbps_{0};
  std::atomic<bool> pending_color_profile_{false};
  std::atomic<int> desired_color_profile_{0};
  std::atomic<int> active_color_profile_{0};
  std::atomic<int> desired_dynamic_range_{0};
  std::atomic<int> active_dynamic_range_{0};
  std::atomic<bool> hdr_fallback_8bit_{false};
  std::atomic<bool> runtime_main10_fallback_{false};
  std::atomic<bool> client_supports_hevc_main10_{false};
  std::atomic<bool> client_supports_hdr10_display_{false};
  std::atomic<bool> client_supports_hevc_444_{false};
  std::string hevc_hw_codec_name_;
  std::uint64_t last_color_profile_rev_{0};
  int work_mode_{1};
  std::uint64_t work_mode_rejection_count_{0};
  std::uint64_t work_mode_ack_revision_{0};
  deskmate::protocol::HostCapabilities host_capabilities_{};
  deskmate::protocol::TabletTargetInfoMessage tablet_target_info_{};
  std::chrono::steady_clock::time_point last_audio_frame_at_{};
  std::atomic<bool> audio_playback_enabled_{true};
  std::atomic<bool> audio_is_lan_{false};
  bool audio_active_{false};
  AudioDiagnostics audio_diag_{};
  std::string active_transport_{"none"};
  bool lan_is_usb_ip_{false};
  bool lan_user_initiated_{false};
  int lan_auto_reconnect_attempts_{0};
  std::atomic<bool> lan_session_paused_{false};
  std::string lan_ip_;
  std::string lan_host_name_;
  std::string lan_fingerprint_;
  double lan_rtt_ms_{-1.0};
  double lan_loss_pct_{0.0};
  std::uint64_t lan_fec_recovered_{0};
  std::uint64_t lan_unrecoverable_{0};
  std::uint32_t lan_bitrate_kbps_{0};
  std::uint64_t lan_udp_bytes_received_{0};
  std::uint64_t lan_udp_data_bytes_received_{0};
  std::uint64_t lan_udp_fec_bytes_received_{0};
  std::uint64_t lan_tcp_total_bytes_received_{0};
  std::uint64_t lan_tcp_total_bytes_sent_{0};
  std::uint64_t lan_tcp_fallback_frames_{0};
  std::uint64_t lan_tcp_video_frames_{0};
  std::string lan_error_;

  std::atomic<bool> has_pending_touchbar_{false};
  std::deque<deskmate::protocol::ReceivedTouchBarMessage>
      touchbar_outbound_queue_;
  std::uint64_t touchbar_version_{0};
  std::uint64_t tb_media_version_{0};
  std::uint64_t tb_art_version_{0};
  std::uint64_t tb_spectrum_version_{0};
  std::uint16_t touchbar_granted_mask_{0};
  std::optional<deskmate::protocol::TouchBarSystemStateMessage> tb_system_;
  std::optional<deskmate::protocol::TouchBarMediaStateMessage> tb_media_;
  std::uint64_t tb_media_rx_us_{0};
  std::optional<deskmate::protocol::TouchBarLyricStateMessage> tb_lyric_;
  std::optional<deskmate::protocol::TouchBarMediaArtMessage> tb_art_;
  std::string tb_art_base64_;
  std::optional<deskmate::protocol::TouchBarSpectrumMessage> tb_spectrum_;

  std::atomic<bool> has_pending_clipboard_{false};
  std::deque<std::string> clipboard_outbound_queue_;
  bool clipboard_sync_negotiated_{false};
  mutable std::mutex clipboard_cb_mutex_;
  ClipboardCallback clipboard_callback_;

  std::atomic<bool> has_pending_mic_control_{false};
  std::atomic<bool> has_pending_mic_uplink_{false};
  mutable std::mutex mic_mutex_;
  std::deque<deskmate::protocol::MicControlMessage> mic_control_outbound_queue_;
  std::deque<deskmate::protocol::AudioFrame> mic_uplink_queue_;
  bool mic_requested_{false};
  bool mic_remote_muted_{false};
  bool mic_hot_standby_{false};
  bool mic_muted_{true};
  bool mic_driver_unavailable_{false};
  bool mic_host_ack_{false};
  bool mic_capture_active_{false};
  std::uint64_t mic_control_seq_{0};
  std::uint64_t mic_session_gen_{0};
  std::uint64_t mic_request_gen_{0};
  std::uint64_t mic_active_session_gen_{0};
  std::uint64_t mic_active_request_gen_{0};

  RenderStallRecoveryPolicy render_stall_policy_{};
  std::deque<deskmate::protocol::InputEvent> input_queue_;
  std::deque<std::uint64_t> input_seq_queue_;
  std::deque<std::string> text_input_outbound_queue_;
  std::deque<std::uint64_t> text_input_seq_queue_;
  std::uint64_t next_outbound_input_seq_{0};
  std::deque<deskmate::protocol::PenInputEvent> pen_input_queue_;
  std::mutex input_mutex_;
  deskmate::platform::TouchTracker touches_;
};

}  // namespace deskmate::android
