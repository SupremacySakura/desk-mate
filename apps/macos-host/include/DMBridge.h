#pragma once

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct DMBridge DMBridge;

typedef struct DMInputEvent {
    int32_t kind;
    int32_t pointer_id;
    int32_t flags;
    float x;
    float y;
    float dx;
    float dy;
    uint32_t keycode;
    uint64_t timestamp_us;
} DMInputEvent;

typedef struct DMPenInputEvent {
    int32_t phase;
    int32_t flags;
    float x;
    float y;
    float pressure;
    float tilt_x;
    float tilt_y;
    float twist;
    uint64_t timestamp_us;
} DMPenInputEvent;

typedef void (*DMLogCallback)(const char *message, void *context);
typedef void (*DMIntentCallback)(int32_t capture, int32_t input, void *context);
typedef void (*DMInputCallback)(void *context);
typedef void (*DMLinkIntentCallback)(uint64_t link_id, int32_t capture, int32_t input, void *context);
typedef void (*DMLinkInputCallback)(uint64_t link_id, void *context);
typedef void (*DMLinkClipboardCallback)(uint64_t link_id, const char *utf8_text,
                                        size_t utf8_len, void *context);
typedef void (*DMLinkTextInputCallback)(uint64_t link_id, const char *utf8_text,
                                        size_t utf8_len, uint64_t arbiter_gen,
                                        void *context);

typedef struct DMClipboardGuard DMClipboardGuard;

enum {
    DM_CLIPBOARD_SEND = 0,
    DM_CLIPBOARD_IGNORE_EMPTY = 1,
    DM_CLIPBOARD_SUPPRESS_LOOP = 2,
    DM_CLIPBOARD_TOO_LARGE = 3,
    DM_CLIPBOARD_INVALID_UTF8 = 4,
};

typedef struct DMBridgeConfig {
    const char *device_selector; /* NULL for auto-detect 12d1:5000 */
    int32_t width;
    int32_t height;
    int32_t refresh_hz;
    int32_t prefer_hevc;
    int32_t auto_match_device_resolution;
    int32_t supports_hdr10_p010;
} DMBridgeConfig;

DMBridge *dm_bridge_create(const DMBridgeConfig *config);
void dm_bridge_destroy(DMBridge *bridge);

void dm_bridge_set_log(DMBridge *bridge, DMLogCallback callback, void *context);
void dm_bridge_set_intent_callback(DMBridge *bridge, DMIntentCallback callback,
                                   void *context);
void dm_bridge_set_input_callback(DMBridge *bridge, DMInputCallback callback,
                                  void *context);
void dm_bridge_set_link_intent_callback(DMBridge *bridge,
                                        DMLinkIntentCallback callback,
                                        void *context);
void dm_bridge_set_link_input_callback(DMBridge *bridge,
                                       DMLinkInputCallback callback,
                                       void *context);
void dm_bridge_set_link_clipboard_callback(DMBridge *bridge,
                                           DMLinkClipboardCallback callback,
                                           void *context);
void dm_bridge_set_link_text_input_callback(DMBridge *bridge,
                                            DMLinkTextInputCallback callback,
                                            void *context);

/* Starts the USB/AOA/session worker. Returns 0 on success. */
int32_t dm_bridge_start(DMBridge *bridge);
/* Stops the worker and returns the device to its normal (HDC) mode. */
void dm_bridge_stop(DMBridge *bridge);
/* Updates whether new sessions auto-accept the connected device's resolution. */
void dm_bridge_set_auto_match_resolution(DMBridge *bridge, int32_t enabled);
/* Updates the host computer display name reported during AOA switching. */
void dm_bridge_set_host_name(DMBridge *bridge, const char *host_name);
/* Configures host OS, trackpad backend, and input capability flags advertised during handshake. */
void dm_bridge_set_host_capabilities(DMBridge *bridge, uint8_t host_os,
                                     uint8_t trackpad_backend,
                                     uint16_t input_capabilities);
/* Updates whether MirrorDisplay is available (i.e. at least one physical display is online). */
void dm_bridge_set_mirror_available(DMBridge *bridge, int32_t available);
/* Returns the active WorkMode (1=ExtendedDisplay, 2=KeyboardTrackpad, 3=MirrorDisplay, 4=DrawingTablet). */
int32_t dm_bridge_link_work_mode(DMBridge *bridge, uint64_t link_id);
/* Host-initiated work mode switch on `link_id`. Returns 0 on success, 1 if duplicate, negative on error/unavailable. */
int32_t dm_bridge_set_link_work_mode(DMBridge *bridge, uint64_t link_id, int32_t mode);
/* Sends the target physical display dimensions for DrawingTablet proportional mapping. Returns 0 on success. */
int32_t dm_bridge_send_tablet_target_info_for_link(DMBridge *bridge, uint64_t link_id,
                                                   uint32_t target_width_px,
                                                   uint32_t target_height_px);
/* Reads the latest client-configured stream quality preset (0=Standard, 1=TextSharp), max bitrate Mbps (0=Auto), and monotonic revision atomically under snapshot_mutex. */
int32_t dm_bridge_link_stream_quality(DMBridge *bridge, uint64_t link_id,
                                      int32_t *preset_out,
                                      int32_t *max_bitrate_mbps_out,
                                      uint64_t *revision_out);
int32_t dm_bridge_quality_state_for_link(DMBridge *bridge, uint64_t link_id,
                                         int32_t *preset_out,
                                         int32_t *max_bitrate_mbps_out,
                                         uint64_t *revision_out);
/* Reads the latest client-requested color profile mode (0=Auto, 1=StandardSrgb, 2=DisplayP3) and monotonic revision. */
int32_t dm_bridge_link_color_profile(DMBridge *bridge, uint64_t link_id,
                                     int32_t *mode_out,
                                     uint64_t *revision_out);
/* Reads the latest client-requested color profile mode, dynamic range mode (0=Sdr8Bit, 1=Sdr10Bit, 2=Hdr10Pq, or raw unknown byte), and monotonic revision atomically under snapshot_mutex. */
int32_t dm_bridge_link_color_profile_ex(DMBridge *bridge, uint64_t link_id,
                                        int32_t *mode_out,
                                        int32_t *dynamic_range_mode_out,
                                        uint64_t *revision_out);
int32_t dm_bridge_color_profile_state_for_link(DMBridge *bridge, uint64_t link_id,
                                               int32_t *mode_out,
                                               int32_t *dynamic_range_raw_out,
                                               uint64_t *revision_out);
/* Sends a SetColorProfile Ack with the host's active effective color mode (1=StandardSrgb, 2=DisplayP3). */
int32_t dm_bridge_send_color_profile_ack_for_link(DMBridge *bridge,
                                                  uint64_t link_id,
                                                  int32_t effective_mode);
/* Sends a SetColorProfile Ack with active color mode, dynamic range mode (0=Sdr8Bit, 1=Sdr10Bit, 2=Hdr10Pq), and 8-bit fallback flag. */
int32_t dm_bridge_send_color_profile_ack_ex_for_link(
    DMBridge *bridge, uint64_t link_id, int32_t effective_mode,
    int32_t effective_dynamic_range_mode, int32_t fallback_8bit);
/* Sends a MicControl command (1=Start, 2=Stop, 3=Mute, 4=Unmute) to link_id.
   Returns 0 on success, -1 if link/session is unavailable, -2 if virtual mic
   shared memory validation/open failed (driver reinstall/repair required). */
int32_t dm_bridge_send_mic_control_for_link(DMBridge *bridge, uint64_t link_id,
                                            uint8_t command, uint8_t flags,
                                            uint32_t sample_rate_hz,
                                            uint8_t channels);
/* Copies and clears the latest virtual microphone error message into buf.
   Returns bytes written (excluding NUL), or 0 if no pending error. */
int32_t dm_bridge_take_mic_error(DMBridge *bridge, char *buf, size_t buf_cap);
/* Reads the current virtual microphone state and RMS level [0, 1] for link_id. Returns 1 if link exists. */
int32_t dm_bridge_link_mic_state(DMBridge *bridge, uint64_t link_id,
                                 int32_t *enabled_out, int32_t *muted_out,
                                 int32_t *permission_denied_out,
                                 float *rms_out);
/* Reads the latest SessionReadiness (0x1E) feedback and negotiated peer capability flags for link_id. Returns 1 if link exists. */
int32_t dm_bridge_link_readiness_state(DMBridge *bridge, uint64_t link_id,
                                       uint8_t *readiness_stage_out,
                                       uint32_t *surface_generation_out,
                                       uint16_t *peer_protocol_caps_out,
                                       int32_t *peer_is_legacy_out);
/* Immediately zeroes and deactivates the virtual microphone shared ring buffer. */
void dm_bridge_silence_virtual_mic(DMBridge *bridge);
/* Silences, closes the mapped virtual microphone shared ring, and clears any cached error. */
void dm_bridge_close_virtual_mic(DMBridge *bridge);
/* Requests a live session resolution/refresh reconfiguration on `link_id` (e.g. for MirrorDisplay proportional fit). Returns 1 if initiated, 0 otherwise. */
int32_t dm_bridge_request_resolution_for_link(DMBridge *bridge, uint64_t link_id,
                                              int32_t width, int32_t height,
                                              int32_t refresh_hz);

/* Queues one Annex-B access unit. Safe to call from any thread. */
int32_t dm_bridge_submit_video(DMBridge *bridge, const uint8_t *data, size_t size,
                               uint64_t pts_us, int32_t keyframe);
int32_t dm_bridge_submit_video_for_link(DMBridge *bridge, uint64_t link_id,
                                        const uint8_t *data, size_t size,
                                        uint64_t pts_us, int32_t keyframe);
/* Queues one PCM S16LE audio frame (e.g., 10ms @ 48kHz stereo = 1920 bytes). Safe to call from any thread. */
int32_t dm_bridge_submit_audio_for_link(DMBridge *bridge, uint64_t link_id,
                                        const uint8_t *pcm_data, size_t size,
                                        uint32_t sample_rate_hz,
                                        uint8_t channels, uint64_t pts_us);

/* Drains accepted input events. Returns the number written. */
int32_t dm_bridge_take_input(DMBridge *bridge, DMInputEvent *out, int32_t capacity);
int32_t dm_bridge_take_input_for_link(DMBridge *bridge, uint64_t link_id,
                                      DMInputEvent *out, int32_t capacity);
int32_t dm_bridge_take_pen_input_for_link(DMBridge *bridge, uint64_t link_id,
                                          DMPenInputEvent *out, int32_t capacity);

/* Sends or receives a Touch Bar control payload (opcode 0x10..0x17) for a link. */
int32_t dm_bridge_send_touch_bar_for_link(DMBridge *bridge, uint64_t link_id,
                                          uint8_t opcode, const uint8_t *body,
                                          size_t body_len);
int32_t dm_bridge_take_touch_bar_for_link(DMBridge *bridge, uint64_t link_id,
                                          uint8_t *opcode_out,
                                          uint8_t *body_out, size_t body_cap,
                                          size_t *body_len_out);

/* Sends UTF-8 clipboard text (<= 65536 bytes) to one negotiated link or broadcasts
   to all negotiated streaming links. Returns 0 on success (for_link) or count of
   queued links (broadcast), negative on error. */
int32_t dm_bridge_send_clipboard_for_link(DMBridge *bridge, uint64_t link_id,
                                          const char *utf8_text,
                                          size_t utf8_len);
int32_t dm_bridge_broadcast_clipboard(DMBridge *bridge, const char *utf8_text,
                                      size_t utf8_len);

/* Shared anti-loop guard and UTF-8 size validator backed by Rust deskmate-cabi. */
DMClipboardGuard *dm_clipboard_guard_create(uint64_t suppression_window_ms);
void dm_clipboard_guard_destroy(DMClipboardGuard *guard);
void dm_clipboard_guard_reset(DMClipboardGuard *guard);
void dm_clipboard_guard_record_remote(DMClipboardGuard *guard,
                                      const char *utf8_text, size_t utf8_len);
int32_t dm_clipboard_guard_evaluate_outgoing(DMClipboardGuard *guard,
                                             const char *utf8_text,
                                             size_t utf8_len);

/* Non-zero when the scheduler asked for a fresh IDR. */
int32_t dm_bridge_needs_keyframe(DMBridge *bridge);
int32_t dm_bridge_needs_keyframe_for_link(DMBridge *bridge, uint64_t link_id);
/* Non-zero recovery_id when the scheduler needs a fresh IDR; 0 otherwise. */
uint32_t dm_bridge_keyframe_request_id(DMBridge *bridge);
uint32_t dm_bridge_keyframe_request_id_for_link(DMBridge *bridge, uint64_t link_id);
/* Returns the negotiated stream profile parameters, or 0 if not yet negotiated.
   codec: 0 = none, 1 = h264, 2 = hevc. */
int32_t dm_bridge_negotiated_width(DMBridge *bridge);
int32_t dm_bridge_negotiated_height(DMBridge *bridge);
int32_t dm_bridge_negotiated_refresh_hz(DMBridge *bridge);
int32_t dm_bridge_negotiated_codec(DMBridge *bridge);
/* Returns the negotiated pixel format (0 = none, 1 = Nv12, 2 = P010). */
int32_t dm_bridge_negotiated_pixel_format(DMBridge *bridge);
int32_t dm_bridge_negotiated_width_for_link(DMBridge *bridge, uint64_t link_id);
int32_t dm_bridge_negotiated_height_for_link(DMBridge *bridge, uint64_t link_id);
int32_t dm_bridge_negotiated_refresh_hz_for_link(DMBridge *bridge, uint64_t link_id);
int32_t dm_bridge_negotiated_codec_for_link(DMBridge *bridge, uint64_t link_id);
int32_t dm_bridge_negotiated_pixel_format_for_link(DMBridge *bridge, uint64_t link_id);
/* Requests a live session pixel format reconfiguration (1=Nv12, 2=P010) on `link_id`.
   Enforces P010-requires-HEVC and capability checks. Returns 1 if initiated, 0 otherwise. */
int32_t dm_bridge_request_pixel_format_for_link(DMBridge *bridge, uint64_t link_id,
                                                int32_t pixel_format);
/* Returns 1 if `link_id` currently has a live session reconfiguration in progress
   (SessionState::Reconfiguring, awaiting StreamCommitted), or 0 otherwise. */
int32_t dm_bridge_is_reconfiguring_for_link(DMBridge *bridge, uint64_t link_id);
/* Returns the maximum refresh rate (Hz) the peer supports for the currently
   negotiated resolution on `link_id`, or 0 if not yet known. */
int32_t dm_bridge_max_refresh_hz_for_link(DMBridge *bridge, uint64_t link_id);
/* Requests a live session refresh-rate upgrade up to `target_hz` on `link_id`
   when the peer supports a higher rate for the active resolution. Returns the
   target refresh rate if reconfiguration was initiated, or 0 otherwise. */
int32_t dm_bridge_request_refresh_hz_for_link(DMBridge *bridge, uint64_t link_id, int32_t target_hz);

/* Host system events; values mirror deskmate::protocol::HostEvent. */
enum {
    DM_HOST_EVENT_SCREEN_LOCKED = 0,
    DM_HOST_EVENT_SCREEN_UNLOCKED = 1,
    DM_HOST_EVENT_WILL_SLEEP = 2,
    DM_HOST_EVENT_SCREEN_RECORDING_REVOKED = 3,
    DM_HOST_EVENT_ACCESSIBILITY_REVOKED = 4,
    DM_HOST_EVENT_DISPLAY_ERROR = 5,
};
int32_t dm_bridge_host_event(DMBridge *bridge, int32_t event);

/* Heap-allocated JSON snapshot; caller must free() it. */
char *dm_bridge_snapshot(DMBridge *bridge);

/* Updates the list of blocked device IDs; disconnects the active device if blocked. */
void dm_bridge_set_blocked_devices(DMBridge *bridge,
                                   const char *const *device_ids,
                                   int32_t count);
/* Syncs persisted display aliases (e.g. custom names from PairedDeviceStore) for device_ids
   so cross-transport arbitration can match USB devices with generic USB product strings (like "HDC Device"). */
void dm_bridge_set_device_aliases(DMBridge *bridge,
                                  const char *const *device_ids,
                                  const char *const *alias_names,
                                  int32_t count);
/* Controls whether newly plugged USB devices automatically trigger AOA handshake. */
void dm_bridge_set_auto_connect_on_plug(DMBridge *bridge, int32_t enabled);
/* Updates the list of device IDs that require manual connect instead of auto AOA handshake. */
void dm_bridge_set_manual_connect_devices(DMBridge *bridge,
                                          const char *const *device_ids,
                                          int32_t count);
/* Grants a one-shot manual connection window (20s) for a pending device (or all if NULL/empty) and wakes discovery. */
void dm_bridge_connect_pending_device(DMBridge *bridge, const char *device_id);
/* Disconnects the active USB accessory session if device_id is NULL or matches. */
void dm_bridge_disconnect_device(DMBridge *bridge, const char *device_id);
/* Disconnects the active USB accessory session matching link_id. */
void dm_bridge_disconnect_link(DMBridge *bridge, uint64_t link_id);
/* Clears manual-disconnect hold and AOA cooldowns for device_id (or all devices if NULL/empty) and wakes discovery. */
void dm_bridge_reconnect_device(DMBridge *bridge, const char *device_id);
/* Clears sleep guards, stale AOA/passive disconnect state and dead link handles after wake, then triggers discovery reload/rescan. */
void dm_bridge_handle_system_wake(DMBridge *bridge);
/* Scans currently attached matching USB devices and returns a heap-allocated JSON array; caller must free() it. */
char *dm_bridge_scan_devices(DMBridge *bridge);

/* LAN wireless host transport metrics for a single link. */
typedef struct DMLanLinkMetrics {
    int32_t is_lan;
    int32_t udp_active;
    int32_t fallback_tcp;
    int32_t silenced_by_usb;
    uint32_t rtt_us;
    uint32_t jitter_us;
    uint32_t loss_ppm;
    uint32_t fec_recovered_frames;
    uint32_t unrecoverable_frames;
    uint32_t target_bitrate_kbps;
    uint64_t udp_frames_sent;
    uint64_t tcp_fallback_frames;
    uint64_t udp_bytes_sent;
    uint64_t udp_data_bytes_sent;
    uint64_t udp_fec_bytes_sent;
    uint64_t udp_datagrams_sent;
    uint64_t udp_frames_failed;
    uint64_t udp_partial_bytes_sent;
    uint64_t fallback_no_bind_frames;
    uint64_t fallback_config_frames;
    uint64_t fallback_frame_too_large_frames;
    uint64_t fallback_session_gate_frames;
    uint64_t fallback_stream_mismatch_frames;
    uint64_t fallback_send_error_frames;
    uint64_t fallback_attempts;
    uint64_t fallback_tcp_queued_frames;
    uint64_t fallback_tcp_rejected_frames;
    uint64_t fallback_resolved_attempts;
} DMLanLinkMetrics;

/* Enables or disables the private-LAN TCP/UDP-FEC host service. Returns 0 on success. */
int32_t dm_bridge_set_lan_enabled(DMBridge *bridge, int32_t enabled);
int32_t dm_bridge_get_lan_enabled(DMBridge *bridge);
/* Returns a heap-allocated JSON snapshot of LAN service status, private IP, port, 6-digit PIN, QR URI, and trusted devices; caller must free() it. */
char *dm_bridge_lan_status_json(DMBridge *bridge);
/* Selects the advertised LAN IPv4 address for pairing QR URI generation (empty/NULL resets to preferred IP). Returns 0 on success, -1 if invalid or unavailable. */
int32_t dm_bridge_select_lan_ip(DMBridge *bridge, const char *ip);
/* Immediately refreshes enumerated local LAN / USB-tether IPv4 interfaces without waiting for the periodic poll timer. */
void dm_bridge_refresh_local_network(DMBridge *bridge);
/* Rotates the 6-digit pairing PIN and 128-bit one-time QR token. Returns 0 on success. */
int32_t dm_bridge_lan_refresh_pairing(DMBridge *bridge);
/* Revokes one trusted LAN device by fingerprint (returns 0 if removed, -1 otherwise). */
int32_t dm_bridge_lan_revoke_device(DMBridge *bridge, const char *fingerprint);
/* Clears all trusted LAN devices from the trust store. Returns 0 on success. */
int32_t dm_bridge_lan_clear_trusted_devices(DMBridge *bridge);
/* Reads LAN transport and ABR metrics for link_id. Returns 1 if link_id exists, 0 otherwise. */
int32_t dm_bridge_link_lan_metrics(DMBridge *bridge, uint64_t link_id,
                                   DMLanLinkMetrics *out_metrics);
/* Reads the latest authoritative dispatched (capture, input, arbiter_generation) intent atomically. */
int32_t dm_bridge_current_link_intent_for_link(DMBridge *bridge,
                                               uint64_t link_id,
                                               int32_t *capture_out,
                                               int32_t *input_out,
                                               uint64_t *generation_out);
/* Returns 1 if link_id is a LAN link currently silenced by USB priority takeover, 0 otherwise. */
int32_t dm_bridge_is_lan_silenced_for_link(DMBridge *bridge, uint64_t link_id);
/* Manually switches the active transport for the device owning `link_id`.
   `target_transport`: "usb_aoa", "usb_ip", "lan", or "auto" (reset to priority).
   Returns 0 on success, -1 on invalid arg/missing link, -2 if target transport is offline. */
int32_t dm_bridge_switch_link_transport(DMBridge *bridge, uint64_t link_id,
                                        const char *target_transport);
/* Returns the monotonic arbiter generation for link_id (0 if missing). */
uint64_t dm_bridge_arbiter_generation_for_link(DMBridge *bridge, uint64_t link_id);
/* Returns 1 if link_id is not silenced and its current arbiter generation matches `generation`. */
int32_t dm_bridge_is_lan_input_generation_valid(DMBridge *bridge, uint64_t link_id,
                                                uint64_t generation);
/* Generation-tagged input dequeue APIs for rejecting stale batches across USB takeover. */
int32_t dm_bridge_take_input_with_gen_for_link(DMBridge *bridge, uint64_t link_id,
                                               DMInputEvent *out, int32_t capacity,
                                               uint64_t *generation_out);
/* Pops the next ordered input or UTF-8 text-input item atomically in FIFO order.
   Returns 1 on item popped (*is_text_out==0 for DMInputEvent, ==1 for UTF-8 text),
   0 if empty, or -1 if silenced/stale. */
int32_t dm_bridge_take_ordered_input_or_text_for_link(
    DMBridge *bridge, uint64_t link_id, DMInputEvent *event_out,
    int32_t *is_text_out, char *text_buf, size_t text_cap,
    size_t *text_len_out, uint64_t *generation_out);
int32_t dm_bridge_take_pen_input_with_gen_for_link(DMBridge *bridge, uint64_t link_id,
                                                   DMPenInputEvent *out, int32_t capacity,
                                                   uint64_t *generation_out);
/* Test/diagnostics override: configures custom trust store path, ephemeral ports (0), and loopback acceptance before dm_bridge_start. */
void dm_bridge_set_lan_test_config(DMBridge *bridge,
                                   const char *trust_store_path,
                                   uint16_t tcp_port, uint16_t udp_video_port,
                                   uint16_t discovery_udp_port,
                                   int32_t allow_loopback,
                                   uint32_t pbkdf2_iterations);

#ifdef __cplusplus
}
#endif
