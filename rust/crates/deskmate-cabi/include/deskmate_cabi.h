#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "deskmate/wire_abi.h"

#ifdef __cplusplus
extern "C" {
#endif

/* =========================================================================
 * Existing legacy dm_cabi_* symbols (preserved unchanged)
 * ========================================================================= */

/** Returns the wire protocol version compiled into deskmate-cabi. */
uint16_t dm_cabi_protocol_version(void);

/**
 * Converts four-byte length-prefixed H.264/HEVC to Annex B, preserving the
 * input when it already has Annex B framing or cannot be parsed as AVCC/HVCC.
 */
bool dm_cabi_to_annex_b(const uint8_t *source, size_t source_len,
                        uint8_t *destination, size_t destination_capacity);

/** Validates a private-LAN IP literal without invoking DNS. */
uint8_t dm_cabi_validate_lan_address(const uint8_t *ip, size_t ip_len,
                                     bool allow_loopback,
                                     bool *out_is_loopback);

/** Returns true iff ip is in RFC 6598 CGNAT / Tailscale range (100.64.0.0/10). */
bool dm_cabi_is_cgnat_lan_ipv4(const uint8_t *ip, size_t ip_len);

/** Returns true iff ip belongs to DeskMate USB RNDIS/CDC-ECM or Android USB tethering subnet. */
bool dm_cabi_is_usb_lan_ipv4(const uint8_t *ip, size_t ip_len);

/** Computes the directed IPv4 subnet broadcast address into out_buf. */
bool dm_cabi_compute_subnet_broadcast_ipv4(const uint8_t *ipv4, size_t ipv4_len,
                                           const uint8_t *mask, size_t mask_len,
                                           uint8_t *out_buf, size_t out_capacity,
                                           size_t *out_len);

/** Resolves LAN TCP connect timeout and UDP max shard payload. */
bool dm_cabi_resolve_lan_connect_params(const uint8_t *ip, size_t ip_len,
                                        int32_t requested_timeout_ms,
                                        uint16_t requested_max_shard_payload,
                                        int32_t *out_timeout_ms,
                                        uint16_t *out_max_shard_payload);

/** Computes SHA-256 digest into 32-byte out_digest. */
bool dm_cabi_sha256(const uint8_t *data, size_t len, uint8_t *out_digest);

/** ChaCha20-Poly1305 AEAD seal (key=32B, nonce=12B, tag_out=16B). */
bool dm_cabi_aead_seal(const uint8_t *key, const uint8_t *nonce,
                       const uint8_t *aad, size_t aad_len,
                       const uint8_t *plaintext, size_t plaintext_len,
                       uint8_t *ciphertext_out, uint8_t *tag_out);

/** ChaCha20-Poly1305 AEAD open (key=32B, nonce=12B, tag=16B). */
bool dm_cabi_aead_open(const uint8_t *key, const uint8_t *nonce,
                       const uint8_t *aad, size_t aad_len,
                       const uint8_t *ciphertext, size_t ciphertext_len,
                       const uint8_t *tag, uint8_t *plaintext_out);

/** Builds a 24-byte authenticated DMBD UDP bind packet. */
bool dm_cabi_build_udp_bind_packet(const uint8_t *udp_video_key,
                                   uint32_t session_nonce,
                                   uint8_t *out_packet);

/** Verifies a 24-byte authenticated DMBD UDP bind packet in constant time. */
bool dm_cabi_verify_udp_bind_packet(const uint8_t *udp_video_key,
                                    uint32_t session_nonce,
                                    const uint8_t *datagram,
                                    size_t datagram_len);

/** Selects adaptive RS FEC parity shard count. */
uint8_t dm_cabi_select_lan_fec_parity_shards(uint16_t data_shards,
                                             bool is_keyframe,
                                             uint16_t loss_permille);

/** Computes 32-bit FNV-1a clipboard hash. */
uint32_t dm_cabi_clipboard_hash_fnv1a(const uint8_t *data, size_t len);

/** Validates UTF-8 byte sequence. */
bool dm_cabi_is_valid_utf8(const uint8_t *data, size_t len);

/** Compares two SemVer strings (-1, 0, 1, or -2 on parse error). */
int32_t dm_cabi_compare_semver(const uint8_t *lhs, size_t lhs_len,
                               const uint8_t *rhs, size_t rhs_len);

/* =========================================================================
 * Shared primitives & buffer ownership
 * ========================================================================= */

typedef struct DmSlice {
  const uint8_t *ptr;
  size_t len;
} DmSlice;

typedef struct DmOwnedBytes {
  uint8_t *ptr;
  size_t len;
  size_t cap;
} DmOwnedBytes;

void dm_cabi_bytes_free(DmOwnedBytes buf);

typedef struct DmProtoError {
  uint32_t code;
  uint32_t action;
  DmSlice detail;
} DmProtoError;

/* =========================================================================
 * Protocol structs
 * ========================================================================= */

typedef struct DmInputEvent {
  uint8_t kind;
  uint8_t pointer_id;
  uint16_t flags;
  float x;
  float y;
  float dx;
  float dy;
  uint32_t keycode;
  uint64_t timestamp_us;
} DmInputEvent;

#define DM_INPUT_KIND_MOUSE 8

#define DM_MOUSE_ACTION_MOVE 1
#define DM_MOUSE_ACTION_BUTTON_DOWN 2
#define DM_MOUSE_ACTION_BUTTON_UP 3
#define DM_MOUSE_ACTION_SCROLL 4
#define DM_MOUSE_ACTION_RELEASE_ALL 5

#define DM_MOUSE_BUTTON_LEFT 1
#define DM_MOUSE_BUTTON_RIGHT 2
#define DM_MOUSE_BUTTON_MIDDLE 3
#define DM_MOUSE_BUTTON_BACK 4
#define DM_MOUSE_BUTTON_FORWARD 5

#define DM_MOUSE_FLAG_RELATIVE 0x0001
#define DM_MOUSE_FLAG_HAS_POSITION 0x0002
#define DM_MOUSE_FLAG_SMOOTH_SCROLL 0x0004
#define DM_MOUSE_FLAG_PRIMARY_SCREEN 0x0010

typedef struct DmPenInputEvent {
  uint8_t phase;
  uint16_t flags;
  float x;
  float y;
  float pressure;
  float tilt_x;
  float tilt_y;
  float twist;
  uint64_t timestamp_us;
} DmPenInputEvent;

typedef struct DmAudioFrame {
  uint8_t codec;
  uint8_t channels;
  uint16_t flags;
  uint32_t sample_rate_hz;
  DmSlice data;
} DmAudioFrame;

typedef struct DmHostCapabilities {
  uint8_t host_os;
  uint8_t trackpad_backend;
  uint16_t input_capabilities;
} DmHostCapabilities;

typedef struct DmSetWorkModeMessage {
  uint8_t mode;
  uint8_t flags;
} DmSetWorkModeMessage;

typedef struct DmStreamQualityMessage {
  uint8_t preset;
  uint8_t chroma_hint;
  uint16_t max_bitrate_mbps;
  uint8_t flags;
} DmStreamQualityMessage;

typedef struct DmTabletTargetInfoMessage {
  uint8_t flags;
  uint32_t target_width_px;
  uint32_t target_height_px;
} DmTabletTargetInfoMessage;

typedef struct DmColorProfileMessage {
  uint8_t flags;
  uint8_t color_mode;
  uint8_t dynamic_range_mode;
} DmColorProfileMessage;

typedef struct DmMicControlMessage {
  uint8_t command;
  uint8_t flags;
  uint8_t channels;
  uint32_t sample_rate_hz;
} DmMicControlMessage;

typedef struct DmLanVideoConfigMessage {
  uint8_t version;
  uint8_t flags;
  uint16_t udp_port;
  uint16_t max_shard_payload;
  uint8_t fec_mode;
  uint8_t key_epoch;
  uint32_t video_stream_id;
} DmLanVideoConfigMessage;

typedef struct DmLanTransportFeedbackMessage {
  uint8_t version;
  uint8_t flags;
  uint32_t rtt_us;
  uint32_t jitter_us;
  uint32_t loss_ppm;
  uint32_t fec_recovered_frames;
  uint32_t unrecoverable_frames;
  uint32_t rx_bitrate_kbps;
} DmLanTransportFeedbackMessage;

typedef struct DmSessionReadinessMessage {
  uint8_t version;
  uint8_t work_mode;
  uint8_t stage;
  uint8_t flags;
  uint32_t video_stream_id;
  uint32_t surface_generation;
  uint32_t config_generation;
  uint16_t reason_code;
} DmSessionReadinessMessage;

typedef struct DmInputShareControlMessage {
  uint8_t version;
  uint8_t action;
  uint8_t flags;
  uint32_t auth_generation;
  uint32_t lease_ttl_ms;
  uint16_t reason_code;
  DmSlice host_identity_hash;
} DmInputShareControlMessage;

typedef struct DmDisplayResolution {
  uint16_t width;
  uint16_t height;
  uint16_t refresh_hz;
} DmDisplayResolution;

typedef struct DmCapabilitySetView {
  const uint8_t *encoders;
  size_t encoders_len;
  const uint8_t *pixel_formats;
  size_t pixel_formats_len;
  const DmDisplayResolution *resolutions;
  size_t resolutions_len;
} DmCapabilitySetView;

typedef struct DmStreamProfile {
  uint8_t encoder;
  uint8_t pixel_format;
  DmDisplayResolution resolution;
} DmStreamProfile;

typedef struct DmClipboardSyncChunk {
  uint8_t encoding_version;
  uint8_t flags;
  uint8_t chunk_index;
  uint8_t chunk_total;
  uint32_t transfer_id;
  uint32_t total_utf8_bytes;
  uint32_t content_hash32;
  DmSlice utf8_chunk;
} DmClipboardSyncChunk;

typedef struct DmClipboardFeedResult {
  uint8_t status;
  bool has_text;
  uint32_t transfer_id;
  uint32_t total_utf8_bytes;
  uint32_t content_hash32;
  uint32_t text_transfer_id;
  uint32_t text_content_hash32;
  DmSlice text;
} DmClipboardFeedResult;

typedef struct DmClockMessage {
  uint8_t kind;
  uint64_t t0_ns;
  uint64_t t1_ns;
  uint64_t t2_ns;
} DmClockMessage;

typedef struct DmClockSample {
  uint64_t t0_host_ns;
  uint64_t t1_device_ns;
  uint64_t t2_device_ns;
  uint64_t t3_host_ns;
} DmClockSample;

typedef struct DmClockEstimate {
  int64_t offset_ns;
  uint64_t rtt_ns;
  int64_t drift_ppb;
  uint64_t error_bound_ns;
  size_t sample_count;
} DmClockEstimate;

typedef struct DmTouchBarSubscribeMessage {
  uint8_t flags;
  uint16_t feature_mask;
  uint8_t spectrum_hz;
  uint8_t spectrum_bands;
  uint8_t art_max_px;
  uint8_t system_stats_hz;
} DmTouchBarSubscribeMessage;

typedef struct DmTouchBarSystemStateMessage {
  uint8_t app_category;
  uint16_t state_flags;
  uint8_t volume_pct;
  uint8_t brightness_pct;
  uint8_t cpu_pct;
  uint8_t mem_pct;
  uint8_t battery_pct;
  uint8_t ime_mode;
  uint64_t host_epoch_ms;
  DmSlice app_id;
  DmSlice app_name;
  DmSlice ime_label;
} DmTouchBarSystemStateMessage;

typedef struct DmTouchBarMediaStateMessage {
  uint8_t playback_state;
  uint16_t media_flags;
  uint32_t track_id;
  uint32_t duration_ms;
  uint32_t position_ms;
  uint16_t playback_rate_x1000;
  uint64_t anchor_host_us;
  DmSlice title;
  DmSlice artist;
  DmSlice album;
  DmSlice source_app;
} DmTouchBarMediaStateMessage;

typedef struct DmTouchBarLyricWordSpan {
  uint16_t offset_ms;
  uint8_t duration_x10_ms;
  uint8_t utf8_byte_len;
} DmTouchBarLyricWordSpan;

typedef struct DmTouchBarLyricStateMessage {
  uint8_t lyric_flags;
  uint32_t track_id;
  uint32_t line_index;
  uint32_t line_start_ms;
  uint32_t line_end_ms;
  DmSlice text;
  DmSlice sub_text;
  DmSlice next_text;
  const DmTouchBarLyricWordSpan *word_spans;
  size_t word_spans_len;
} DmTouchBarLyricStateMessage;

typedef struct DmTouchBarMediaArtMessage {
  uint8_t image_format;
  uint16_t width;
  uint16_t height;
  uint8_t accent_r;
  uint8_t accent_g;
  uint8_t accent_b;
  uint32_t track_id;
  DmSlice image_bytes;
} DmTouchBarMediaArtMessage;

typedef struct DmTouchBarSpectrumMessage {
  uint8_t peak_level;
  uint8_t flags;
  uint32_t frame_seq;
  DmSlice bands;
} DmTouchBarSpectrumMessage;

typedef struct DmTouchBarActionMessage {
  uint8_t action_kind;
  uint16_t flags;
  int32_t param_i32;
  DmSlice payload;
} DmTouchBarActionMessage;

typedef struct DmTouchBarAppEntry {
  uint8_t flags;
  uint8_t badge_count;
  DmSlice app_id;
  DmSlice name;
} DmTouchBarAppEntry;

/* Opaque protocol handles */
typedef struct DmClipboardReassembler DmClipboardReassembler;
typedef struct DmClockSyncEstimator DmClockSyncEstimator;

/* Core framing */
bool dm_proto_encode_header(const dm_wire_header *header, uint8_t *out_32);
DmProtoError dm_proto_decode_header(DmSlice bytes, dm_wire_header *out_header);
DmProtoError dm_proto_encode_packet(const dm_wire_header *header, DmSlice payload, DmOwnedBytes *out_bytes);
DmProtoError dm_proto_encode_video_fragments(
    uint32_t session_nonce, uint32_t video_stream_id, uint32_t seq,
    uint64_t timestamp_us, uint16_t flags, bool has_recovery_id,
    uint32_t recovery_id, DmSlice payload, size_t max_fragment_payload,
    void *ctx, void (*on_fragment)(void *ctx, DmSlice fragment));
DmProtoError dm_proto_encode_control_payload(uint8_t opcode, uint32_t proto_rev,
                                             uint32_t config_id, DmSlice body,
                                             DmOwnedBytes *out_bytes);
DmProtoError dm_proto_decode_control_payload(DmSlice payload, uint8_t *out_opcode,
                                             uint32_t *out_proto_rev,
                                             uint32_t *out_config_id,
                                             DmOwnedBytes *out_body);
bool dm_proto_is_supported_message_type(uint8_t msg_type);
bool dm_proto_is_session_level_message(uint8_t msg_type);
DmProtoError dm_proto_validate_header_structure(const dm_wire_header *header);

/* Input / Pen / Audio */
DmProtoError dm_proto_encode_input_payload(const DmInputEvent *event, DmOwnedBytes *out_bytes);
DmProtoError dm_proto_decode_input_payload(DmSlice payload, DmInputEvent *out_event);
bool dm_proto_is_pen_input_payload(DmSlice payload);
DmProtoError dm_proto_encode_pen_input_payload(const DmPenInputEvent *event, DmOwnedBytes *out_bytes);
DmProtoError dm_proto_decode_pen_input_payload(DmSlice payload, DmPenInputEvent *out_event);
DmProtoError dm_proto_encode_audio_payload(const DmAudioFrame *frame, DmOwnedBytes *out_bytes);
DmProtoError dm_proto_decode_audio_payload(DmSlice payload, uint8_t *out_codec,
                                           uint8_t *out_channels, uint16_t *out_flags,
                                           uint32_t *out_sample_rate_hz,
                                           DmOwnedBytes *out_data);

/* Control message codecs */
DmProtoError dm_proto_encode_set_work_mode(const DmSetWorkModeMessage *msg, DmOwnedBytes *out_bytes);
DmProtoError dm_proto_decode_set_work_mode(DmSlice body, DmSetWorkModeMessage *out_msg);
DmProtoError dm_proto_encode_stream_quality(const DmStreamQualityMessage *msg, DmOwnedBytes *out_bytes);
DmProtoError dm_proto_decode_stream_quality(DmSlice body, DmStreamQualityMessage *out_msg);
DmProtoError dm_proto_encode_tablet_target_info(const DmTabletTargetInfoMessage *msg, DmOwnedBytes *out_bytes);
DmProtoError dm_proto_decode_tablet_target_info(DmSlice body, DmTabletTargetInfoMessage *out_msg);
DmProtoError dm_proto_encode_color_profile(const DmColorProfileMessage *msg, DmOwnedBytes *out_bytes);
DmProtoError dm_proto_decode_color_profile(DmSlice body, DmColorProfileMessage *out_msg);
DmProtoError dm_proto_encode_mic_control(const DmMicControlMessage *msg, DmOwnedBytes *out_bytes);
DmProtoError dm_proto_decode_mic_control(DmSlice body, DmMicControlMessage *out_msg);
DmProtoError dm_proto_encode_lan_video_config(const DmLanVideoConfigMessage *msg, DmOwnedBytes *out_bytes);
DmProtoError dm_proto_decode_lan_video_config(DmSlice body, DmLanVideoConfigMessage *out_msg);
DmProtoError dm_proto_encode_lan_transport_feedback(const DmLanTransportFeedbackMessage *msg, DmOwnedBytes *out_bytes);
DmProtoError dm_proto_decode_lan_transport_feedback(DmSlice body, DmLanTransportFeedbackMessage *out_msg);
DmProtoError dm_proto_encode_text_input(DmSlice text, DmOwnedBytes *out_bytes);
DmProtoError dm_proto_decode_text_input(DmSlice body, DmOwnedBytes *out_text);
DmProtoError dm_proto_encode_session_readiness(const DmSessionReadinessMessage *msg, DmOwnedBytes *out_bytes);
DmProtoError dm_proto_decode_session_readiness(DmSlice body, DmSessionReadinessMessage *out_msg);
DmProtoError dm_proto_encode_input_share_control(const DmInputShareControlMessage *msg, DmOwnedBytes *out_bytes);
DmProtoError dm_proto_decode_input_share_control(DmSlice body, DmInputShareControlMessage *out_msg, DmOwnedBytes *out_hash);

/* Name helpers */
DmSlice dm_proto_stream_quality_preset_name(uint8_t v);
DmSlice dm_proto_color_profile_mode_name(uint8_t v);
DmSlice dm_proto_dynamic_range_mode_name(uint8_t v);
DmSlice dm_proto_mic_control_command_name(uint8_t v);
DmSlice dm_proto_lan_fec_mode_name(uint8_t v);
DmSlice dm_proto_readiness_stage_name(uint8_t v);
DmSlice dm_proto_input_share_action_name(uint8_t v);
DmSlice dm_proto_work_mode_name(uint8_t v);
DmSlice dm_proto_host_os_name(uint8_t v);
DmSlice dm_proto_trackpad_backend_name(uint8_t v);
DmSlice dm_proto_session_failure_name(uint8_t v);
DmSlice dm_proto_session_state_name(uint8_t v);
bool dm_proto_should_restart_session_on_same_link(uint8_t failure, bool device_answered);

/* Capabilities / StreamProfile / RefreshHz / RecoveryID */
double dm_proto_decode_refresh_hz(uint16_t raw);
uint16_t dm_proto_encode_refresh_hz(double hz);
bool dm_proto_format_refresh_hz(uint16_t raw, DmOwnedBytes *out_text);
DmProtoError dm_proto_encode_capabilities(const DmCapabilitySetView *caps, DmOwnedBytes *out_bytes);
DmProtoError dm_proto_decode_capabilities(DmSlice bytes, void *ctx,
                                          void (*on_caps)(void *ctx, DmCapabilitySetView caps));
DmProtoError dm_proto_encode_stream_profile(const DmStreamProfile *profile, DmOwnedBytes *out_bytes);
DmProtoError dm_proto_decode_stream_profile(DmSlice bytes, DmStreamProfile *out_profile);
DmProtoError dm_proto_encode_stream_prepare_body(const DmStreamProfile *profile,
                                                 bool has_host_caps,
                                                 const DmHostCapabilities *host_caps,
                                                 DmOwnedBytes *out_bytes);
DmProtoError dm_proto_decode_stream_prepare_body(DmSlice bytes,
                                                 DmStreamProfile *out_profile,
                                                 bool *out_has_host_caps,
                                                 DmHostCapabilities *out_host_caps);
bool dm_proto_encode_recovery_id(uint32_t recovery_id, DmOwnedBytes *out_bytes);
DmProtoError dm_proto_decode_recovery_id(DmSlice bytes, uint32_t *out_recovery_id);

/* ClipboardSync */
DmProtoError dm_proto_encode_clipboard_sync_chunk(const DmClipboardSyncChunk *chunk, DmOwnedBytes *out_bytes);
DmProtoError dm_proto_decode_clipboard_sync_chunk(DmSlice body, DmClipboardSyncChunk *out_chunk, DmOwnedBytes *out_utf8);
DmProtoError dm_proto_split_clipboard_text(DmSlice utf8, uint32_t transfer_id, void *ctx,
                                           void (*on_chunk)(void *ctx, const DmClipboardSyncChunk *chunk));
DmClipboardSyncChunk dm_proto_make_clipboard_ack_chunk(uint32_t transfer_id,
                                                       uint32_t total_utf8_bytes,
                                                       uint32_t content_hash32);
DmClipboardReassembler *dm_clipboard_reassembler_new(void);
void dm_clipboard_reassembler_free(DmClipboardReassembler *ptr);
void dm_clipboard_reassembler_reset(DmClipboardReassembler *ptr);
void dm_clipboard_reassembler_feed(DmClipboardReassembler *ptr, const DmClipboardSyncChunk *chunk,
                                   void *ctx, void (*cb)(void *ctx, const DmClipboardFeedResult *res));
void dm_clipboard_reassembler_feed_encoded(DmClipboardReassembler *ptr, DmSlice body,
                                           void *ctx, void (*cb)(void *ctx, const DmClipboardFeedResult *res));

/* Clock sync */
DmProtoError dm_proto_encode_clock_message(const DmClockMessage *msg, DmOwnedBytes *out_bytes);
DmProtoError dm_proto_decode_clock_message(DmSlice bytes, DmClockMessage *out_msg);
DmClockSyncEstimator *dm_clock_sync_estimator_new(void);
void dm_clock_sync_estimator_free(DmClockSyncEstimator *ptr);
bool dm_clock_sync_estimator_observe(DmClockSyncEstimator *ptr, const DmClockSample *sample);
bool dm_clock_sync_estimator_estimate(const DmClockSyncEstimator *ptr, DmClockEstimate *out_est);

/* TouchBar codecs */
DmProtoError dm_proto_encode_touch_bar_subscribe(const DmTouchBarSubscribeMessage *msg, DmOwnedBytes *out_bytes);
DmProtoError dm_proto_decode_touch_bar_subscribe(DmSlice body, DmTouchBarSubscribeMessage *out_msg);
DmProtoError dm_proto_encode_touch_bar_system_state(const DmTouchBarSystemStateMessage *msg, DmOwnedBytes *out_bytes);
DmProtoError dm_proto_decode_touch_bar_system_state(DmSlice body, void *ctx,
                                                    void (*on_msg)(void *ctx, const DmTouchBarSystemStateMessage *msg));
DmProtoError dm_proto_encode_touch_bar_media_state(const DmTouchBarMediaStateMessage *msg, DmOwnedBytes *out_bytes);
DmProtoError dm_proto_decode_touch_bar_media_state(DmSlice body, void *ctx,
                                                   void (*on_msg)(void *ctx, const DmTouchBarMediaStateMessage *msg));
DmProtoError dm_proto_encode_touch_bar_lyric_state(const DmTouchBarLyricStateMessage *msg, DmOwnedBytes *out_bytes);
DmProtoError dm_proto_decode_touch_bar_lyric_state(DmSlice body, void *ctx,
                                                   void (*on_msg)(void *ctx, const DmTouchBarLyricStateMessage *msg));
DmProtoError dm_proto_encode_touch_bar_media_art(const DmTouchBarMediaArtMessage *msg, DmOwnedBytes *out_bytes);
DmProtoError dm_proto_decode_touch_bar_media_art(DmSlice body, void *ctx,
                                                 void (*on_msg)(void *ctx, const DmTouchBarMediaArtMessage *msg));
DmProtoError dm_proto_encode_touch_bar_spectrum(const DmTouchBarSpectrumMessage *msg, DmOwnedBytes *out_bytes);
DmProtoError dm_proto_decode_touch_bar_spectrum(DmSlice body, void *ctx,
                                                void (*on_msg)(void *ctx, const DmTouchBarSpectrumMessage *msg));
DmProtoError dm_proto_encode_touch_bar_action(const DmTouchBarActionMessage *msg, DmOwnedBytes *out_bytes);
DmProtoError dm_proto_decode_touch_bar_action(DmSlice body, void *ctx,
                                              void (*on_msg)(void *ctx, const DmTouchBarActionMessage *msg));
DmProtoError dm_proto_encode_touch_bar_app_list(const DmTouchBarAppEntry *apps, size_t apps_len, DmOwnedBytes *out_bytes);
DmProtoError dm_proto_decode_touch_bar_app_list(DmSlice body, void *ctx,
                                                void (*on_app)(void *ctx, const DmTouchBarAppEntry *app));

/* =========================================================================
 * Session & Surface C-ABI
 * ========================================================================= */

typedef struct DmIoResult {
  uint8_t status;
  size_t bytes;
} DmIoResult;

typedef struct DmWriteCompletion {
  uint8_t status;
  size_t requested_bytes;
  size_t completed_bytes;
} DmWriteCompletion;

typedef struct DmByteIoVTable {
  void *ctx;
  DmIoResult (*read)(void *ctx, uint8_t *dst, size_t len);
  DmIoResult (*write)(void *ctx, const uint8_t *src, size_t len);
  void (*cancel)(void *ctx);
} DmByteIoVTable;

typedef struct DmClockVTable {
  void *ctx;
  uint64_t (*now_ns)(void *ctx);
} DmClockVTable;

typedef struct DmHostBoundaryVTable {
  void *ctx;
  void (*set_capture_encoding_intent)(void *ctx, bool enabled);
  void (*set_input_injection_intent)(void *ctx, bool enabled);
  void (*destroy_extended_display)(void *ctx);
  void (*drain_callbacks)(void *ctx);
} DmHostBoundaryVTable;

typedef struct DmDeviceBoundaryVTable {
  void *ctx;
  uint8_t (*prepare_stream)(void *ctx, const DmStreamProfile *profile, uint32_t config_id);
  uint8_t (*commit_stream)(void *ctx, const DmStreamProfile *profile, uint32_t config_id, uint32_t video_stream_id);
  void (*discard_prepared_stream)(void *ctx, uint32_t config_id);
  void (*rollback_stream)(void *ctx, uint32_t config_id, uint32_t video_stream_id);
  void (*release_stream)(void *ctx, uint32_t config_id, uint32_t video_stream_id);
  void (*drain_callbacks)(void *ctx);
} DmDeviceBoundaryVTable;

typedef struct DmSurfaceRefOpsVTable {
  void *ctx;
  void (*add_reference)(void *ctx);
  void (*remove_reference)(void *ctx);
} DmSurfaceRefOpsVTable;

typedef struct DmSurfaceOwner DmSurfaceOwner;
typedef struct DmSurfaceLease DmSurfaceLease;
typedef struct DmHostSession DmHostSession;
typedef struct DmDeviceSession DmDeviceSession;

DmSurfaceOwner *dm_surface_owner_new(DmSurfaceRefOpsVTable ops);
void dm_surface_owner_free(DmSurfaceOwner *ptr);
uint64_t dm_surface_owner_attach(const DmSurfaceOwner *ptr);
void dm_surface_owner_invalidate(const DmSurfaceOwner *ptr);
bool dm_surface_owner_available(const DmSurfaceOwner *ptr);
uint64_t dm_surface_owner_generation(const DmSurfaceOwner *ptr);
size_t dm_surface_owner_reference_count(const DmSurfaceOwner *ptr);
bool dm_surface_owner_can_render(const DmSurfaceOwner *ptr, uint64_t generation);
DmSurfaceLease *dm_surface_owner_acquire(const DmSurfaceOwner *ptr);
void dm_surface_lease_free(DmSurfaceLease *ptr);
void dm_surface_lease_release(DmSurfaceLease *ptr);
bool dm_surface_lease_holds_reference(const DmSurfaceLease *ptr);
bool dm_surface_lease_can_render(const DmSurfaceLease *ptr);
uint64_t dm_surface_lease_generation(const DmSurfaceLease *ptr);

typedef struct DmNegotiatedStream {
  DmStreamProfile profile;
  uint32_t config_id;
  uint32_t video_stream_id;
} DmNegotiatedStream;

typedef struct DmSchedulerIdrRequest {
  uint32_t recovery_id;
  uint8_t reason;
  uint64_t requested_at_ns;
} DmSchedulerIdrRequest;

typedef struct DmSchedulerRecoveryCompletion {
  uint32_t recovery_id;
  uint8_t reason;
  uint64_t requested_at_ns;
  uint64_t first_write_at_ns;
  uint64_t completed_at_ns;
  uint64_t generation;
  uint64_t sequence_id;
  bool has_first_write;
  bool has_completed;
} DmSchedulerRecoveryCompletion;

typedef struct DmSchedulerRecoveryRecord {
  uint32_t recovery_id;
  uint8_t reason;
  uint64_t requested_at_ns;
  uint64_t first_write_at_ns;
  bool in_flight;
  uint64_t generation;
  uint64_t sequence_id;
  bool has_first_write;
} DmSchedulerRecoveryRecord;

typedef struct DmSchedulerRecoveryStats {
  uint64_t generation;
  uint64_t requests;
  uint64_t peer_requests;
  uint64_t congestion_requests;
  uint64_t local_mode_requests;
  uint64_t first_writes;
  uint64_t completed;
  uint64_t active_records;
  bool has_last_wait;
  uint64_t last_wait_ns;
  uint64_t max_wait_ns;
  uint8_t last_wait_source;
  uint32_t last_wait_recovery_id;
  uint64_t last_wait_sequence_id;
  bool has_last_completion;
  uint64_t last_completed_wait_ns;
  uint64_t last_completed_at_ns;
  uint8_t last_completed_source;
  uint32_t last_completed_recovery_id;
  uint64_t last_completed_sequence_id;
  bool has_last_request;
  uint8_t last_request_source;
  uint32_t last_request_recovery_id;
  uint64_t last_request_sequence_id;
} DmSchedulerRecoveryStats;

typedef struct DmSchedulerOutputStats {
  uint64_t video_frames_enqueued;
  uint64_t video_frames_submitted;
  uint64_t video_frames_completed;
  uint64_t video_frames_failed;
  uint64_t video_frames_dropped;
  uint64_t video_bytes_enqueued;
  uint64_t video_bytes_submitted;
  uint64_t video_bytes_completed;
  uint64_t video_bytes_partial;
} DmSchedulerOutputStats;

typedef struct DmReconfigurationStatus {
  uint32_t config_id;
  uint8_t phase;
  bool has_failure;
  uint8_t failure;
  bool resuming;
} DmReconfigurationStatus;

typedef struct DmSessionLimits {
  uint64_t stage_timeout_ns;
  uint64_t initial_idr_timeout_ns;
  uint64_t pause_grace_timeout_ns;
  size_t video_fragment_payload;
} DmSessionLimits;

typedef struct DmSendSchedulerConfig {
  size_t max_video_urbs;
  size_t max_pending_video_bytes;
  size_t max_pending_audio_packets;
  uint64_t max_oldest_unsent_frame_age_ns;
  uint64_t recovery_retry_ns;
  size_t max_pending_low_priority_packets;
} DmSendSchedulerConfig;

typedef struct DmHostSendScheduler DmHostSendScheduler;
DmHostSendScheduler *dm_host_send_scheduler_new(DmByteIoVTable io, DmClockVTable clock,
                                                DmSendSchedulerConfig config);
void dm_host_send_scheduler_free(DmHostSendScheduler *scheduler);
uint8_t dm_host_send_scheduler_enqueue_video(
    DmHostSendScheduler *scheduler, uint32_t session_nonce, uint32_t video_stream_id,
    uint32_t seq, uint64_t timestamp_us, uint16_t flags, bool has_recovery_id,
    uint32_t recovery_id, DmSlice payload, size_t max_fragment_payload);
void dm_host_send_scheduler_pump(DmHostSendScheduler *scheduler);
bool dm_host_send_scheduler_idle(const DmHostSendScheduler *scheduler);
bool dm_host_send_scheduler_idr_request(const DmHostSendScheduler *scheduler,
                                        DmSchedulerIdrRequest *out);

typedef struct DmHostSessionConfig {
  DmCapabilitySetView capabilities;
  uint32_t video_stream_id;
  uint32_t initial_config_id;
  uint32_t protocol_revision;
  DmSessionLimits limits;
  DmSendSchedulerConfig scheduler;
  bool accept_device_resolution;
  DmHostCapabilities host_capabilities;
} DmHostSessionConfig;

typedef struct DmDeviceSessionConfig {
  uint32_t session_nonce;
  DmCapabilitySetView capabilities;
  uint32_t protocol_revision;
  uint8_t client_platform;
  DmSessionLimits limits;
  uint64_t recovery_retry_ns;
  bool supports_clipboard_sync;
  bool supports_readiness_feedback;
  bool supports_input_share;
} DmDeviceSessionConfig;

typedef struct DmReceivedVideoFrame {
  dm_wire_header header;
  DmSlice payload;
  uint64_t surface_generation;
  bool has_recovery_id;
  uint32_t recovery_id;
} DmReceivedVideoFrame;

typedef struct DmReceivedAudioFrame {
  dm_wire_header header;
  DmAudioFrame frame;
} DmReceivedAudioFrame;

typedef struct DmReceivedTouchBarMessage {
  uint8_t opcode;
  DmSlice body;
} DmReceivedTouchBarMessage;

typedef struct DmReceivedClipboardText {
  uint32_t transfer_id;
  uint32_t content_hash32;
  DmSlice text;
} DmReceivedClipboardText;

typedef struct DmOrderedHostInputItem {
  uint64_t seq;
  bool is_text;
  DmInputEvent input;
  DmSlice text;
} DmOrderedHostInputItem;

/* HostSession */
DmHostSession *dm_host_session_new(DmByteIoVTable io, DmClockVTable clock,
                                   const DmHostSessionConfig *config,
                                   DmHostBoundaryVTable boundary);
void dm_host_session_free(DmHostSession *ptr);
void dm_host_session_start(DmHostSession *ptr);
void dm_host_session_pump(DmHostSession *ptr);
uint8_t dm_host_session_state(const DmHostSession *ptr);
bool dm_host_session_is_terminal(const DmHostSession *ptr);
bool dm_host_session_failure(const DmHostSession *ptr, uint8_t *out_failure);
DmSlice dm_host_session_failure_detail(const DmHostSession *ptr);
uint32_t dm_host_session_session_nonce(const DmHostSession *ptr);
bool dm_host_session_negotiated_stream(const DmHostSession *ptr, DmNegotiatedStream *out);
bool dm_host_session_active_video_stream(const DmHostSession *ptr, DmNegotiatedStream *out);
bool dm_host_session_peer_capabilities(const DmHostSession *ptr, void *ctx,
                                       void (*cb)(void *ctx, DmCapabilitySetView caps));
uint8_t dm_host_session_peer_platform(const DmHostSession *ptr);
bool dm_host_session_pending_idr_request(const DmHostSession *ptr, DmSchedulerIdrRequest *out);
bool dm_host_session_acknowledge_external_recovery_idr(DmHostSession *ptr, uint32_t recovery_id);
bool dm_host_session_last_recovery_completion(const DmHostSession *ptr, DmSchedulerRecoveryCompletion *out);
DmSchedulerRecoveryStats dm_host_session_recovery_stats(const DmHostSession *ptr);
DmSchedulerOutputStats dm_host_session_output_stats(const DmHostSession *ptr);
size_t dm_host_session_pending_recovery_count(const DmHostSession *ptr);
void dm_host_session_recovery_records(const DmHostSession *ptr, void *ctx,
                                      void (*cb)(void *ctx, const DmSchedulerRecoveryRecord *rec));
bool dm_host_session_has_pending_output(const DmHostSession *ptr);
size_t dm_host_session_pending_video_bytes(const DmHostSession *ptr);
bool dm_host_session_capture_encoding_intent(const DmHostSession *ptr);
bool dm_host_session_input_injection_intent(const DmHostSession *ptr);
bool dm_host_session_pause_acknowledged(const DmHostSession *ptr);
bool dm_host_session_extended_display_present(const DmHostSession *ptr);
uint8_t dm_host_session_work_mode(const DmHostSession *ptr);
void dm_host_session_set_mirror_available(DmHostSession *ptr, bool available);
bool dm_host_session_mirror_available(const DmHostSession *ptr);
void dm_host_session_set_input_share_available(DmHostSession *ptr, bool available);
bool dm_host_session_input_share_available(const DmHostSession *ptr);
uint8_t dm_host_session_set_work_mode(DmHostSession *ptr, uint8_t mode);
DmStreamQualityMessage dm_host_session_stream_quality(const DmHostSession *ptr);
uint64_t dm_host_session_stream_quality_revision(const DmHostSession *ptr);
void dm_host_session_set_host_capabilities(DmHostSession *ptr, DmHostCapabilities caps);
uint8_t dm_host_session_video_state(const DmHostSession *ptr);
uint8_t dm_host_session_input_state(const DmHostSession *ptr);
uint8_t dm_host_session_handle_host_event(DmHostSession *ptr, uint8_t event);
void dm_host_session_request_disconnect(DmHostSession *ptr);
void dm_host_session_request_stop(DmHostSession *ptr);
void dm_host_session_complete_stop(DmHostSession *ptr);
void dm_host_session_stop(DmHostSession *ptr);
uint8_t dm_host_session_pause(DmHostSession *ptr);
uint8_t dm_host_session_resume(DmHostSession *ptr, const DmStreamProfile *profile,
                               uint32_t config_id, uint32_t video_stream_id);
uint8_t dm_host_session_reconfigure(DmHostSession *ptr, const DmStreamProfile *profile,
                                    uint32_t config_id, uint32_t video_stream_id);
bool dm_host_session_cancel_pending_reconfiguration(DmHostSession *ptr);
uint8_t dm_host_session_request_clock_sync(DmHostSession *ptr);
bool dm_host_session_reconfiguration(const DmHostSession *ptr, DmReconfigurationStatus *out);
bool dm_host_session_clock_estimate(const DmHostSession *ptr, DmClockEstimate *out);
uint8_t dm_host_session_send_video_frame(DmHostSession *ptr, DmSlice payload,
                                         uint64_t timestamp_us, bool keyframe);
uint8_t dm_host_session_send_audio_frame(DmHostSession *ptr, const DmAudioFrame *frame,
                                         uint64_t timestamp_us);
void dm_host_session_take_uplink_audio_frames(DmHostSession *ptr, void *ctx,
                                              void (*cb)(void *ctx, const DmReceivedAudioFrame *item));
void dm_host_session_take_input_events(DmHostSession *ptr, void *ctx,
                                       void (*cb)(void *ctx, const DmInputEvent *ev));
void dm_host_session_take_pen_input_events(DmHostSession *ptr, void *ctx,
                                           void (*cb)(void *ctx, const DmPenInputEvent *ev));
void dm_host_session_take_text_input_messages(DmHostSession *ptr, void *ctx,
                                              void (*cb)(void *ctx, DmSlice text));
void dm_host_session_take_ordered_input_and_text(DmHostSession *ptr, void *ctx,
                                                 void (*cb)(void *ctx, const DmOrderedHostInputItem *item));
uint64_t dm_host_session_text_input_messages_dropped(const DmHostSession *ptr);
uint8_t dm_host_session_send_tablet_target_info(DmHostSession *ptr, const DmTabletTargetInfoMessage *info);
bool dm_host_session_tablet_target_info(const DmHostSession *ptr, DmTabletTargetInfoMessage *out);
uint8_t dm_host_session_send_touch_bar_message(DmHostSession *ptr, uint8_t opcode, DmSlice body);
void dm_host_session_take_touch_bar_messages(DmHostSession *ptr, void *ctx,
                                             void (*cb)(void *ctx, const DmReceivedTouchBarMessage *m));
bool dm_host_session_peer_supports_clipboard_sync(const DmHostSession *ptr);
bool dm_host_session_clipboard_sync_negotiated(const DmHostSession *ptr);
uint8_t dm_host_session_send_clipboard_text(DmHostSession *ptr, DmSlice utf8);
void dm_host_session_take_clipboard_texts(DmHostSession *ptr, void *ctx,
                                          void (*cb)(void *ctx, const DmReceivedClipboardText *t));
uint8_t dm_host_session_send_color_profile(DmHostSession *ptr, const DmColorProfileMessage *msg);
void dm_host_session_take_color_profile_messages(DmHostSession *ptr, void *ctx,
                                                 void (*cb)(void *ctx, const DmColorProfileMessage *m));
DmColorProfileMessage dm_host_session_color_profile(const DmHostSession *ptr);
uint64_t dm_host_session_color_profile_revision(const DmHostSession *ptr);
uint8_t dm_host_session_send_mic_control(DmHostSession *ptr, const DmMicControlMessage *msg);
void dm_host_session_take_mic_control_messages(DmHostSession *ptr, void *ctx,
                                               void (*cb)(void *ctx, const DmMicControlMessage *m));
uint8_t dm_host_session_send_lan_video_config(DmHostSession *ptr, const DmLanVideoConfigMessage *msg);
void dm_host_session_take_lan_video_config_messages(DmHostSession *ptr, void *ctx,
                                                    void (*cb)(void *ctx, const DmLanVideoConfigMessage *m));
bool dm_host_session_lan_video_config(const DmHostSession *ptr, DmLanVideoConfigMessage *out);
uint64_t dm_host_session_lan_video_config_revision(const DmHostSession *ptr);
uint8_t dm_host_session_send_lan_transport_feedback(DmHostSession *ptr, const DmLanTransportFeedbackMessage *msg);
void dm_host_session_take_lan_transport_feedback_messages(DmHostSession *ptr, void *ctx,
                                                          void (*cb)(void *ctx, const DmLanTransportFeedbackMessage *m));
bool dm_host_session_last_lan_transport_feedback(const DmHostSession *ptr, DmLanTransportFeedbackMessage *out);
bool dm_host_session_peer_supports_readiness_feedback(const DmHostSession *ptr);
bool dm_host_session_readiness_feedback_negotiated(const DmHostSession *ptr);
bool dm_host_session_peer_supports_input_share(const DmHostSession *ptr);
bool dm_host_session_input_share_negotiated(const DmHostSession *ptr);
uint8_t dm_host_session_send_session_readiness(DmHostSession *ptr, const DmSessionReadinessMessage *msg);
void dm_host_session_take_session_readiness_messages(DmHostSession *ptr, void *ctx,
                                                     void (*cb)(void *ctx, const DmSessionReadinessMessage *m));
uint8_t dm_host_session_send_input_share_control(DmHostSession *ptr, const DmInputShareControlMessage *msg);
void dm_host_session_take_input_share_control_messages(DmHostSession *ptr, void *ctx,
                                                       void (*cb)(void *ctx, const DmInputShareControlMessage *m));

/* DeviceSession */
DmDeviceSession *dm_device_session_new(DmByteIoVTable io, DmClockVTable clock,
                                       const DmDeviceSessionConfig *config,
                                       DmDeviceBoundaryVTable boundary,
                                       const DmSurfaceOwner *surface);
void dm_device_session_free(DmDeviceSession *ptr);
void dm_device_session_start(DmDeviceSession *ptr);
void dm_device_session_pump(DmDeviceSession *ptr);
uint8_t dm_device_session_state(const DmDeviceSession *ptr);
bool dm_device_session_is_terminal(const DmDeviceSession *ptr);
bool dm_device_session_failure(const DmDeviceSession *ptr, uint8_t *out_failure);
DmSlice dm_device_session_failure_detail(const DmDeviceSession *ptr);
uint32_t dm_device_session_session_nonce(const DmDeviceSession *ptr);
uint32_t dm_device_session_video_stream_id(const DmDeviceSession *ptr);
bool dm_device_session_negotiated_stream(const DmDeviceSession *ptr, DmNegotiatedStream *out);
bool dm_device_session_reconfiguration(const DmDeviceSession *ptr, DmReconfigurationStatus *out);
uint64_t dm_device_session_attach_surface(DmDeviceSession *ptr);
void dm_device_session_invalidate_surface(DmDeviceSession *ptr);
bool dm_device_session_surface_available(const DmDeviceSession *ptr);
void dm_device_session_request_reconnect(DmDeviceSession *ptr);
void dm_device_session_request_stop(DmDeviceSession *ptr);
void dm_device_session_complete_stop(DmDeviceSession *ptr);
void dm_device_session_stop(DmDeviceSession *ptr);
void dm_device_session_take_video_frames(DmDeviceSession *ptr, void *ctx,
                                         void (*cb)(void *ctx, const DmReceivedVideoFrame *f));
void dm_device_session_take_audio_frames(DmDeviceSession *ptr, void *ctx,
                                         void (*cb)(void *ctx, const DmReceivedAudioFrame *item));
uint8_t dm_device_session_send_uplink_audio_frame(DmDeviceSession *ptr, const DmAudioFrame *frame,
                                                  uint64_t timestamp_us);
size_t dm_device_session_pending_uplink_audio_packets(const DmDeviceSession *ptr);
uint8_t dm_device_session_send_input(DmDeviceSession *ptr, const DmInputEvent *event);
uint8_t dm_device_session_send_pen_input(DmDeviceSession *ptr, const DmPenInputEvent *event);
bool dm_device_session_peer_supports_text_input(const DmDeviceSession *ptr);
DmProtoError dm_device_session_send_text_input(DmDeviceSession *ptr, DmSlice utf8, bool *out_sent);
uint8_t dm_device_session_request_work_mode(DmDeviceSession *ptr, uint8_t mode);
bool dm_device_session_last_work_mode_rejected(const DmDeviceSession *ptr);
uint64_t dm_device_session_work_mode_rejection_count(const DmDeviceSession *ptr);
uint64_t dm_device_session_work_mode_ack_revision(const DmDeviceSession *ptr);
uint8_t dm_device_session_request_stream_quality(DmDeviceSession *ptr, const DmStreamQualityMessage *msg);
DmStreamQualityMessage dm_device_session_stream_quality(const DmDeviceSession *ptr);
bool dm_device_session_tablet_target_info(const DmDeviceSession *ptr, DmTabletTargetInfoMessage *out);
uint64_t dm_device_session_tablet_target_info_revision(const DmDeviceSession *ptr);
uint8_t dm_device_session_send_touch_bar_message(DmDeviceSession *ptr, uint8_t opcode, DmSlice body);
void dm_device_session_take_touch_bar_messages(DmDeviceSession *ptr, void *ctx,
                                               void (*cb)(void *ctx, const DmReceivedTouchBarMessage *m));
bool dm_device_session_peer_supports_clipboard_sync(const DmDeviceSession *ptr);
bool dm_device_session_clipboard_sync_negotiated(const DmDeviceSession *ptr);
uint8_t dm_device_session_send_clipboard_text(DmDeviceSession *ptr, DmSlice utf8);
void dm_device_session_take_clipboard_texts(DmDeviceSession *ptr, void *ctx,
                                            void (*cb)(void *ctx, const DmReceivedClipboardText *t));
uint8_t dm_device_session_send_color_profile(DmDeviceSession *ptr, const DmColorProfileMessage *msg);
void dm_device_session_take_color_profile_messages(DmDeviceSession *ptr, void *ctx,
                                                   void (*cb)(void *ctx, const DmColorProfileMessage *m));
DmColorProfileMessage dm_device_session_color_profile(const DmDeviceSession *ptr);
uint64_t dm_device_session_color_profile_revision(const DmDeviceSession *ptr);
uint8_t dm_device_session_send_mic_control(DmDeviceSession *ptr, const DmMicControlMessage *msg);
void dm_device_session_take_mic_control_messages(DmDeviceSession *ptr, void *ctx,
                                                 void (*cb)(void *ctx, const DmMicControlMessage *m));
uint8_t dm_device_session_send_lan_video_config(DmDeviceSession *ptr, const DmLanVideoConfigMessage *msg);
void dm_device_session_take_lan_video_config_messages(DmDeviceSession *ptr, void *ctx,
                                                      void (*cb)(void *ctx, const DmLanVideoConfigMessage *m));
bool dm_device_session_lan_video_config(const DmDeviceSession *ptr, DmLanVideoConfigMessage *out);
uint64_t dm_device_session_lan_video_config_revision(const DmDeviceSession *ptr);
uint8_t dm_device_session_send_lan_transport_feedback(DmDeviceSession *ptr, const DmLanTransportFeedbackMessage *msg);
void dm_device_session_take_lan_transport_feedback_messages(DmDeviceSession *ptr, void *ctx,
                                                            void (*cb)(void *ctx, const DmLanTransportFeedbackMessage *m));
bool dm_device_session_last_lan_transport_feedback(const DmDeviceSession *ptr, DmLanTransportFeedbackMessage *out);
bool dm_device_session_peer_supports_readiness_feedback(const DmDeviceSession *ptr);
bool dm_device_session_readiness_feedback_negotiated(const DmDeviceSession *ptr);
bool dm_device_session_peer_supports_input_share(const DmDeviceSession *ptr);
bool dm_device_session_input_share_negotiated(const DmDeviceSession *ptr);
uint8_t dm_device_session_send_session_readiness(DmDeviceSession *ptr, const DmSessionReadinessMessage *msg);
void dm_device_session_take_session_readiness_messages(DmDeviceSession *ptr, void *ctx,
                                                       void (*cb)(void *ctx, const DmSessionReadinessMessage *m));
uint8_t dm_device_session_send_input_share_control(DmDeviceSession *ptr, const DmInputShareControlMessage *msg);
void dm_device_session_take_input_share_control_messages(DmDeviceSession *ptr, void *ctx,
                                                         void (*cb)(void *ctx, const DmInputShareControlMessage *m));
uint8_t dm_device_session_work_mode(const DmDeviceSession *ptr);
DmHostCapabilities dm_device_session_host_capabilities(const DmDeviceSession *ptr);
uint8_t dm_device_session_request_idr(DmDeviceSession *ptr);
bool dm_device_session_acknowledge_external_recovery_idr(DmDeviceSession *ptr);
uint8_t dm_device_session_request_clock_sync(DmDeviceSession *ptr);
bool dm_device_session_clock_estimate(const DmDeviceSession *ptr, DmClockEstimate *out);
bool dm_device_session_recovery_gated(const DmDeviceSession *ptr);
bool dm_device_session_recovery_id(const DmDeviceSession *ptr, uint32_t *out_id);
bool dm_device_session_last_good_frame(const DmDeviceSession *ptr, void *ctx,
                                       void (*cb)(void *ctx, const DmReceivedVideoFrame *f));

/* =========================================================================
 * LAN Policy / Crypto / FEC / Transport / Video
 * ========================================================================= */

typedef struct DmLanPairingEndpoint {
  DmSlice ip;
  uint16_t port;
  DmSlice fingerprint_hex;
  uint8_t token[16];
  DmSlice name;
} DmLanPairingEndpoint;

DmSlice dm_lan_policy_error_name(uint8_t error);
uint8_t dm_lan_validate_address_full(DmSlice ip, bool allow_loopback,
                                     uint8_t *out_family,
                                     DmOwnedBytes *out_address,
                                     DmOwnedBytes *out_zone_id,
                                     bool *out_is_loopback);
bool dm_lan_is_cgnat_ipv4(DmSlice ip);
bool dm_lan_encode_pairing_uri(const DmLanPairingEndpoint *endpoint,
                               bool allow_loopback, DmOwnedBytes *out_uri);
uint8_t dm_lan_parse_pairing_uri(DmSlice uri, bool allow_loopback, void *ctx,
                                 void (*cb)(void *ctx, const DmLanPairingEndpoint *ep));

typedef struct DmSha256 DmSha256;
typedef struct DmSha512 DmSha512;

void dm_lan_secure_zero(uint8_t *ptr, size_t len);
bool dm_lan_constant_time_equal(DmSlice a, DmSlice b);
DmSha256 *dm_lan_sha256_new(void);
void dm_lan_sha256_free(DmSha256 *ptr);
void dm_lan_sha256_update(DmSha256 *ptr, DmSlice data);
bool dm_lan_sha256_finalize(DmSha256 *ptr, uint8_t *out_32);
DmSha512 *dm_lan_sha512_new(void);
void dm_lan_sha512_free(DmSha512 *ptr);
void dm_lan_sha512_update(DmSha512 *ptr, DmSlice data);
bool dm_lan_sha512_finalize(DmSha512 *ptr, uint8_t *out_64);
bool dm_lan_sha256_oneshot(DmSlice data, uint8_t *out_32);
bool dm_lan_sha512_oneshot(DmSlice data, uint8_t *out_64);
bool dm_lan_hmac_sha256(DmSlice key, DmSlice data, uint8_t *out_32);
bool dm_lan_hkdf_sha256_extract(DmSlice salt, DmSlice ikm, uint8_t *out_32);
bool dm_lan_hkdf_sha256_expand(const uint8_t *prk_32, DmSlice info, uint8_t *okm, size_t okm_len);
bool dm_lan_hkdf_sha256(DmSlice salt, DmSlice ikm, DmSlice info, uint8_t *okm, size_t okm_len);
bool dm_lan_pbkdf2_hmac_sha256(DmSlice password, DmSlice salt, uint32_t iterations,
                               uint8_t *derived_key, size_t derived_key_len);
bool dm_lan_chacha20_xor(const uint8_t *key_32, const uint8_t *nonce_12,
                         uint32_t initial_counter, DmSlice input,
                         uint8_t *output, size_t output_len);
bool dm_lan_x25519(const uint8_t *scalar_32, const uint8_t *peer_public_32, uint8_t *shared_secret_32);
bool dm_lan_x25519_public_key(const uint8_t *private_key_32, uint8_t *public_key_32);
bool dm_lan_ed25519_derive_public_key(const uint8_t *seed_32, uint8_t *public_key_32);
bool dm_lan_ed25519_sign(const uint8_t *seed_32, const uint8_t *public_key_32,
                         DmSlice message, uint8_t *signature_64);
bool dm_lan_ed25519_verify(const uint8_t *public_key_32, DmSlice message, const uint8_t *signature_64);
bool dm_lan_compute_device_fingerprint(const uint8_t *ed25519_pub_32, DmOwnedBytes *out_hex);
bool dm_lan_hex_encode(DmSlice bytes, DmOwnedBytes *out_hex);
bool dm_lan_hex_decode(DmSlice hex, DmOwnedBytes *out_bytes);
bool dm_lan_aead_seal(const uint8_t *key_32, const uint8_t *nonce_12, DmSlice aad,
                      DmSlice plaintext, uint8_t *ciphertext_out, uint8_t *tag_out_16);
bool dm_lan_aead_open(const uint8_t *key_32, const uint8_t *nonce_12, DmSlice aad,
                      DmSlice ciphertext, const uint8_t *tag_16, uint8_t *plaintext_out);

uint8_t dm_lan_gf256_mul(uint8_t a, uint8_t b);
uint8_t dm_lan_gf256_inv(uint8_t a);
bool dm_lan_fec_encode_parity(const uint8_t *const *data_ptrs, size_t k,
                              uint8_t *const *parity_ptrs, size_t m,
                              size_t shard_size);
bool dm_lan_fec_decode_missing(uint8_t *const *shard_ptrs, const bool *present_mask,
                               size_t k, size_t m, size_t shard_size,
                               bool *out_used_fast_path, size_t *out_recovered_shards);
uint8_t dm_lan_fec_compute_parity_shards(uint8_t data_shards, bool is_keyframe,
                                         uint32_t loss_ppm, uint8_t mode);

typedef struct DmPinAttemptGuard DmPinAttemptGuard;
typedef struct DmLanHandshake DmLanHandshake;
typedef struct DmEncryptedByteIo DmEncryptedByteIo;
typedef struct DmDeviceTransportArbiter DmDeviceTransportArbiter;

DmPinAttemptGuard *dm_lan_pin_guard_new(DmClockVTable clock, uint32_t max_failures, uint64_t cooldown_ns);
void dm_lan_pin_guard_free(DmPinAttemptGuard *ptr);
bool dm_lan_pin_guard_can_attempt(const DmPinAttemptGuard *ptr);
bool dm_lan_pin_guard_is_locked_out(const DmPinAttemptGuard *ptr);
bool dm_lan_pin_guard_pin_invalidated(const DmPinAttemptGuard *ptr);
uint32_t dm_lan_pin_guard_failed_attempts(const DmPinAttemptGuard *ptr);
uint64_t dm_lan_pin_guard_cooldown_remaining_ns(const DmPinAttemptGuard *ptr);
bool dm_lan_pin_guard_record_failure(const DmPinAttemptGuard *ptr);
void dm_lan_pin_guard_record_success(const DmPinAttemptGuard *ptr);
void dm_lan_pin_guard_reset_for_new_pin(const DmPinAttemptGuard *ptr);

typedef struct DmLanPeerIdentity {
  uint8_t ed25519_public[32];
  DmSlice fingerprint;
  DmSlice device_name;
  uint8_t platform;
} DmLanPeerIdentity;

typedef struct DmLanSessionKeys {
  uint8_t k_tcp_h2c[32];
  uint8_t k_tcp_c2h[32];
  uint8_t k_udp_video[32];
  uint32_t session_nonce;
  DmLanPeerIdentity peer;
} DmLanSessionKeys;

typedef struct DmLanHandshakeConfig {
  uint8_t role;
  uint8_t mode;
  uint8_t ed25519_seed[32];
  uint8_t ed25519_public[32];
  uint8_t ephemeral_x25519_private[32];
  uint8_t random_nonce[32];
  DmSlice device_name;
  uint8_t platform;
  DmSlice pin;
  uint32_t pbkdf2_iterations;
  const DmPinAttemptGuard *pin_guard;
  uint8_t qr_token[16];
  void *trust_ctx;
  bool (*trust_verifier)(void *ctx, const uint8_t *ed25519_pub_32);
} DmLanHandshakeConfig;

DmLanHandshake *dm_lan_handshake_new(DmByteIoVTable io, const DmLanHandshakeConfig *config);
void dm_lan_handshake_free(DmLanHandshake *ptr);
void dm_lan_handshake_start(DmLanHandshake *ptr);
void dm_lan_handshake_pump(DmLanHandshake *ptr);
void dm_lan_handshake_abort(DmLanHandshake *ptr, uint8_t err);
void dm_lan_handshake_cancel_pin_session(DmLanHandshake *ptr);
uint8_t dm_lan_handshake_state(const DmLanHandshake *ptr);
uint8_t dm_lan_handshake_error(const DmLanHandshake *ptr);
bool dm_lan_handshake_session_keys(const DmLanHandshake *ptr, void *ctx,
                                   void (*cb)(void *ctx, const DmLanSessionKeys *keys));

DmEncryptedByteIo *dm_lan_encrypted_io_new(DmByteIoVTable inner,
                                           const uint8_t *tx_key_32,
                                           const uint8_t *rx_key_32,
                                           uint32_t session_nonce);
void dm_lan_encrypted_io_free(DmEncryptedByteIo *ptr);
DmIoResult dm_lan_encrypted_io_read(DmEncryptedByteIo *ptr, uint8_t *dst, size_t len);
DmIoResult dm_lan_encrypted_io_write(DmEncryptedByteIo *ptr, DmSlice src);
DmIoResult dm_lan_encrypted_io_write_with_completion(
    DmEncryptedByteIo *ptr, DmSlice src, void *cb_ctx,
    void (*on_complete)(void *ctx, DmWriteCompletion completion),
    void (*on_drop)(void *ctx));
void dm_lan_encrypted_io_cancel(DmEncryptedByteIo *ptr);
uint8_t dm_lan_encrypted_io_flush_tx(DmEncryptedByteIo *ptr);
bool dm_lan_encrypted_io_has_pending_tx(const DmEncryptedByteIo *ptr);
bool dm_lan_encrypted_io_failed(const DmEncryptedByteIo *ptr);
uint64_t dm_lan_encrypted_io_tx_record_seq(const DmEncryptedByteIo *ptr);
uint64_t dm_lan_encrypted_io_rx_record_seq(const DmEncryptedByteIo *ptr);

typedef struct DmDeviceLinkState {
  bool usb_connected;
  bool lan_connected;
  bool lan_silenced;
  uint8_t active;
  uint8_t preference;
} DmDeviceLinkState;

DmDeviceTransportArbiter *dm_lan_arbiter_new(void);
void dm_lan_arbiter_free(DmDeviceTransportArbiter *ptr);
uint8_t dm_lan_arbiter_on_usb_connected(DmDeviceTransportArbiter *ptr, DmSlice device_id);
uint8_t dm_lan_arbiter_on_usb_disconnected(DmDeviceTransportArbiter *ptr, DmSlice device_id, bool auto_fallback_lan);
uint8_t dm_lan_arbiter_on_lan_connected(DmDeviceTransportArbiter *ptr, DmSlice device_id);
uint8_t dm_lan_arbiter_on_lan_disconnected(DmDeviceTransportArbiter *ptr, DmSlice device_id);
uint8_t dm_lan_arbiter_set_preference(DmDeviceTransportArbiter *ptr, DmSlice device_id, uint8_t preference);
uint8_t dm_lan_arbiter_active_transport(const DmDeviceTransportArbiter *ptr, DmSlice device_id);
bool dm_lan_arbiter_is_lan_silenced(const DmDeviceTransportArbiter *ptr, DmSlice device_id);
bool dm_lan_arbiter_link_state(const DmDeviceTransportArbiter *ptr, DmSlice device_id, DmDeviceLinkState *out);

typedef struct DmLanVideoShardHeader {
  uint8_t magic[2];
  uint8_t version;
  uint8_t flags;
  uint32_t session_nonce;
  uint32_t video_stream_id;
  uint32_t frame_seq;
  uint8_t shard_index;
  uint8_t data_shards;
  uint8_t parity_shards;
  uint8_t key_epoch;
  uint32_t frame_total_bytes;
  uint64_t timestamp_us;
  uint8_t block_index;
  uint8_t block_total;
  uint16_t block_payload_bytes;
} DmLanVideoShardHeader;

typedef struct DmLanFragmentMeta {
  uint8_t status;
  uint32_t pacing_interval_us;
  uint8_t data_shards;
  uint8_t parity_shards;
  uint16_t total_data_shards;
  uint16_t total_parity_shards;
  uint8_t block_count;
} DmLanFragmentMeta;

typedef struct DmLanReassembledFrame {
  uint32_t video_stream_id;
  uint32_t frame_seq;
  uint64_t timestamp_us;
  bool is_keyframe;
  bool is_recovery_idr;
  bool recovered_by_fec;
  DmSlice payload;
} DmLanReassembledFrame;

typedef struct DmLanTransportStats {
  uint64_t received_shards;
  uint64_t expected_shards;
  uint64_t duplicate_shards;
  uint64_t rejected_shards;
  uint64_t accepted_datagrams;
  uint64_t accepted_bytes;
  uint64_t accepted_data_bytes;
  uint64_t accepted_fec_bytes;
  uint64_t completed_frames;
  uint64_t fast_path_frames;
  uint64_t fec_recovered_frames;
  uint64_t unrecoverable_frames;
  uint32_t jitter_us;
} DmLanTransportStats;

typedef struct DmLanUdpAudioHeader {
  uint8_t magic[2];
  uint8_t version;
  uint8_t flags;
  uint8_t key_epoch;
  uint8_t channels;
  uint16_t reserved;
  uint32_t sample_rate_hz;
  uint32_t seq;
  uint64_t timestamp_us;
  uint16_t payload_bytes;
  uint16_t reserved2;
} DmLanUdpAudioHeader;

typedef struct DmLanUdpAudioStats {
  uint64_t accepted_datagrams;
  uint64_t rejected_datagrams;
  uint64_t emitted_frames;
  uint64_t duplicates_dropped;
  uint64_t recovered_frames;
  uint64_t timeout_flushes;
} DmLanUdpAudioStats;

typedef struct DmLanVideoFragmenter DmLanVideoFragmenter;
typedef struct DmLanVideoReassembler DmLanVideoReassembler;
typedef struct DmLanAbrController DmLanAbrController;
typedef struct DmLanUdpAudioReceiver DmLanUdpAudioReceiver;

bool dm_lan_video_encode_shard_header(const DmLanVideoShardHeader *header, uint8_t *out_32);
bool dm_lan_video_encode_shard_header_v2(const DmLanVideoShardHeader *header, uint8_t *out_36);
bool dm_lan_video_decode_shard_header(DmSlice bytes, DmLanVideoShardHeader *out);
bool dm_lan_video_build_shard_nonce(uint32_t session_nonce, uint8_t key_epoch,
                                    uint32_t frame_seq, uint8_t shard_index, uint8_t *out_12);
bool dm_lan_video_build_shard_nonce_v2(uint32_t session_nonce, uint8_t key_epoch,
                                       uint32_t frame_seq, uint8_t block_index,
                                       uint8_t shard_index, uint8_t *out_12);

DmLanVideoFragmenter *dm_lan_video_fragmenter_new(const uint8_t *udp_video_key_32,
                                                  uint32_t session_nonce,
                                                  uint32_t video_stream_id,
                                                  uint8_t key_epoch,
                                                  size_t max_shard_payload);
void dm_lan_video_fragmenter_free(DmLanVideoFragmenter *ptr);
void dm_lan_video_fragmenter_update_stream(DmLanVideoFragmenter *ptr, uint32_t video_stream_id, uint8_t key_epoch);
void dm_lan_video_fragmenter_set_max_shard_payload(DmLanVideoFragmenter *ptr, size_t max_shard_payload);
void dm_lan_video_fragmenter_set_multi_block_enabled(DmLanVideoFragmenter *ptr, bool enabled);
bool dm_lan_video_fragmenter_multi_block_enabled(const DmLanVideoFragmenter *ptr);
size_t dm_lan_video_fragmenter_max_udp_frame_bytes(const DmLanVideoFragmenter *ptr);
uint8_t dm_lan_video_fragmenter_fragment_and_encrypt(
    DmLanVideoFragmenter *ptr, DmSlice annex_b_frame, uint32_t frame_seq,
    uint64_t timestamp_us, bool is_keyframe, bool is_recovery_idr,
    uint32_t loss_ppm, uint8_t fec_mode, DmLanFragmentMeta *out_meta,
    void *ctx, void (*on_datagram)(void *ctx, DmSlice datagram));

DmLanVideoReassembler *dm_lan_video_reassembler_new(const uint8_t *udp_video_key_32,
                                                    uint32_t session_nonce,
                                                    uint32_t video_stream_id,
                                                    uint8_t key_epoch);
void dm_lan_video_reassembler_free(DmLanVideoReassembler *ptr);
void dm_lan_video_reassembler_reset_stream(DmLanVideoReassembler *ptr, uint32_t video_stream_id, uint8_t key_epoch);
void dm_lan_video_reassembler_set_reorder_grace_us(DmLanVideoReassembler *ptr, uint64_t grace_us);
uint64_t dm_lan_video_reassembler_reorder_grace_us(const DmLanVideoReassembler *ptr);
void dm_lan_video_reassembler_note_tcp_frame(DmLanVideoReassembler *ptr);
uint8_t dm_lan_video_reassembler_feed_datagram(
    DmLanVideoReassembler *ptr, DmSlice datagram, uint64_t now_us,
    bool *out_should_request_idr, bool *out_used_fast_path, void *ctx,
    void (*on_frame)(void *ctx, const DmLanReassembledFrame *frame, bool is_extra));
bool dm_lan_video_reassembler_expire_stale_frames(DmLanVideoReassembler *ptr, uint64_t now_us, uint64_t target_frame_interval_us);
void dm_lan_video_reassembler_drain_ready_held_frames(
    DmLanVideoReassembler *ptr, uint64_t now_us, bool *out_should_request_idr,
    void *ctx, void (*on_frame)(void *ctx, const DmLanReassembledFrame *frame));
DmLanTransportStats dm_lan_video_reassembler_stats(const DmLanVideoReassembler *ptr);
bool dm_lan_video_reassembler_has_window_samples(const DmLanVideoReassembler *ptr);
DmLanTransportFeedbackMessage dm_lan_video_reassembler_take_window_feedback(
    DmLanVideoReassembler *ptr, uint32_t rtt_us, uint32_t rx_bitrate_kbps);

DmLanAbrController *dm_lan_abr_new(uint32_t initial_bitrate_kbps, uint32_t max_bitrate_kbps, uint32_t min_bitrate_kbps);
void dm_lan_abr_free(DmLanAbrController *ptr);
uint32_t dm_lan_abr_update(DmLanAbrController *ptr, const DmLanTransportFeedbackMessage *feedback);
void dm_lan_abr_set_max_bitrate_kbps(DmLanAbrController *ptr, uint32_t max_bitrate_kbps);
uint32_t dm_lan_abr_target_bitrate_kbps(const DmLanAbrController *ptr);
uint32_t dm_lan_abr_min_bitrate_kbps(const DmLanAbrController *ptr);
uint32_t dm_lan_abr_max_bitrate_kbps(const DmLanAbrController *ptr);

bool dm_lan_audio_encode_header(const DmLanUdpAudioHeader *header, uint8_t *out_28);
bool dm_lan_audio_decode_header(DmSlice bytes, DmLanUdpAudioHeader *out);
bool dm_lan_audio_build_nonce(uint32_t session_nonce, uint8_t key_epoch, uint32_t seq, bool is_redundant, uint8_t *out_12);
bool dm_lan_audio_is_datagram(DmSlice datagram);
bool dm_lan_audio_encrypt_datagram(const uint8_t *key_32, uint32_t session_nonce, uint8_t key_epoch,
                                   uint32_t seq, bool is_redundant, uint64_t timestamp_us,
                                   const DmAudioFrame *frame, DmOwnedBytes *out_bytes);
DmLanUdpAudioReceiver *dm_lan_audio_receiver_new(const uint8_t *udp_key_32, uint32_t session_nonce, uint8_t key_epoch);
void dm_lan_audio_receiver_free(DmLanUdpAudioReceiver *ptr);
void dm_lan_audio_receiver_reset(DmLanUdpAudioReceiver *ptr, uint8_t key_epoch);
void dm_lan_audio_receiver_feed_datagram(DmLanUdpAudioReceiver *ptr, DmSlice datagram, uint64_t now_ns,
                                         void *ctx, void (*cb)(void *ctx, const DmReceivedAudioFrame *item));
void dm_lan_audio_receiver_feed_decoded_frame(DmLanUdpAudioReceiver *ptr, uint32_t seq, bool is_redundant,
                                              const dm_wire_header *header, const DmAudioFrame *frame,
                                              uint64_t now_ns, void *ctx,
                                              void (*cb)(void *ctx, const DmReceivedAudioFrame *item));
void dm_lan_audio_receiver_poll_timeout(DmLanUdpAudioReceiver *ptr, uint64_t now_ns,
                                        void *ctx, void (*cb)(void *ctx, const DmReceivedAudioFrame *item));
DmLanUdpAudioStats dm_lan_audio_receiver_stats(const DmLanUdpAudioReceiver *ptr);
uint8_t dm_lan_audio_receiver_key_epoch(const DmLanUdpAudioReceiver *ptr);

/* =========================================================================
 * Platform modules (deskmate-transport)
 * ========================================================================= */

typedef struct DmNalUnit {
  size_t offset;
  size_t size;
} DmNalUnit;

bool dm_platform_looks_like_annex_b(DmSlice bytes);
void dm_platform_split_annex_b(DmSlice bytes, void *ctx, void (*cb)(void *ctx, DmNalUnit unit));
bool dm_platform_collect_parameter_sets(DmSlice annex_b, bool hevc, DmOwnedBytes *out_bytes);
bool dm_platform_to_annex_b(DmSlice bytes, bool hevc, DmOwnedBytes *out_bytes);
bool dm_platform_is_parameter_set(uint8_t nal_header, bool hevc);
bool dm_platform_is_keyframe_nal(uint8_t nal_header, bool hevc);

typedef struct DmAoaIdentity {
  uint8_t bus;
  uint8_t address;
  DmSlice port_path;
  DmSlice serial;
  DmSlice manufacturer;
  DmSlice product;
} DmAoaIdentity;

typedef struct DmEndpointPair {
  uint8_t interface_number;
  uint8_t endpoint_in;
  uint8_t endpoint_out;
} DmEndpointPair;

typedef struct DmEndpointDescriptorView {
  uint8_t interface_number;
  uint8_t attributes;
  uint8_t address;
} DmEndpointDescriptorView;

bool dm_platform_is_aoa_hid_protocol_supported(uint16_t protocol_version);
bool dm_platform_is_aoa_accessory(uint16_t vendor_id, uint16_t product_id);
bool dm_platform_is_aoa_hdc_candidate(uint16_t vendor_id, uint16_t product_id);
bool dm_platform_is_known_mobile_vendor(uint16_t vendor_id);
bool dm_platform_aoa_device_id(const DmAoaIdentity *identity, DmOwnedBytes *out);
bool dm_platform_aoa_display_name(const DmAoaIdentity *identity, DmOwnedBytes *out);
bool dm_platform_aoa_identity_key(const DmAoaIdentity *identity, DmOwnedBytes *out);
bool dm_platform_select_bulk_endpoints(const DmEndpointDescriptorView *endpoints, size_t len, DmEndpointPair *out);
bool dm_platform_encode_aoa_string(DmSlice text, DmOwnedBytes *out);
bool dm_platform_format_aoa_host_serial(DmSlice os_tag, DmSlice stable_machine_id, DmOwnedBytes *out);
bool dm_platform_format_aoa_host_description(DmSlice host_name, DmOwnedBytes *out);

typedef struct DmClipboardOutgoingCheck {
  uint8_t decision;
  uint32_t content_hash32;
  size_t utf8_bytes;
} DmClipboardOutgoingCheck;

typedef struct DmClipboardLoopGuard DmClipboardLoopGuard;
DmClipboardLoopGuard *dm_platform_clipboard_guard_new(uint64_t suppression_window_ms);
void dm_platform_clipboard_guard_free(DmClipboardLoopGuard *ptr);
void dm_platform_clipboard_guard_reset(const DmClipboardLoopGuard *ptr);
void dm_platform_clipboard_guard_record_remote_write(const DmClipboardLoopGuard *ptr, DmSlice utf8, uint64_t now_ms);
void dm_platform_clipboard_guard_record_remote_write_hash(const DmClipboardLoopGuard *ptr, uint32_t content_hash32, uint64_t now_ms);
DmClipboardOutgoingCheck dm_platform_clipboard_guard_evaluate_local_change(const DmClipboardLoopGuard *ptr, DmSlice utf8, uint64_t now_ms);
uint64_t dm_platform_clipboard_guard_suppression_window_ms(const DmClipboardLoopGuard *ptr);
uint32_t dm_platform_clipboard_guard_last_remote_hash32(const DmClipboardLoopGuard *ptr);

typedef struct DmConnectionDiagnosticSignals {
  uint8_t platform;
  bool service_running;
  bool dry_run;
  bool system_sleeping;
  bool has_active_streaming_session;
  bool has_healthy_active_session;
  bool has_blocked_device;
  bool has_manually_disconnected_device;
  bool in_awaiting_client_hello;
  int64_t awaiting_client_hello_ms;
  int64_t waiting_elapsed_ms;
  bool has_enumerated_mobile_or_accessory;
  bool has_pnp_aoa_node;
  bool windows_missing_winusb;
  bool port_busy_error;
  const DmSlice *occupying_processes;
  size_t occupying_processes_len;
  uint32_t consecutive_aoa_protocol_failures;
  DmSlice suspected_device_label;
  DmSlice active_device_label;
  DmSlice last_usb_error;
  DmSlice host_os_version;
  DmSlice app_version;
} DmConnectionDiagnosticSignals;

typedef struct DmConnectionFaultAttribution {
  uint8_t kind;
  uint8_t action;
  bool is_warning;
  DmSlice kind_id;
  DmSlice title;
  DmSlice message;
  DmSlice action_label;
  DmSlice stop_command;
  DmSlice diagnostic_summary;
} DmConnectionFaultAttribution;

DmSlice dm_platform_connection_fault_kind_id(uint8_t kind);
bool dm_platform_format_connection_diagnostic_summary(
    const DmConnectionDiagnosticSignals *signals,
    const DmConnectionFaultAttribution *attribution,
    DmOwnedBytes *out);
bool dm_platform_classify_connection_fault(
    const DmConnectionDiagnosticSignals *signals, void *ctx,
    void (*cb)(void *ctx, const DmConnectionFaultAttribution *attr));

typedef struct DmCounterWindowSnapshot {
  uint64_t cumulative;
  uint64_t window_delta;
  uint64_t last_completed_window_delta;
  uint64_t epoch;
  uint64_t rollback_count;
  uint64_t window_started_ns;
  uint64_t window_elapsed_ns;
  uint64_t last_completed_window_elapsed_ns;
  bool rollback_detected;
} DmCounterWindowSnapshot;

typedef struct DmPerformanceStageSnapshot {
  uint8_t stage;
  DmSlice stage_id;
  uint64_t frames;
  uint64_t window_frames;
  uint64_t window_elapsed_ns;
  double window_fps;
  uint64_t epoch;
  uint64_t rollback_count;
  bool rollback_detected;
} DmPerformanceStageSnapshot;

typedef struct DmRecoveryRequestSnapshot {
  uint64_t requests;
  uint64_t peer_requests;
  uint64_t congestion_requests;
  uint64_t client_requests;
  uint64_t completed;
  uint64_t superseded;
  uint64_t pending;
  uint64_t last_wait_ns;
  uint64_t max_wait_ns;
  uint64_t epoch;
  DmSlice last_source;
} DmRecoveryRequestSnapshot;

typedef struct DmCounterWindow DmCounterWindow;
typedef struct DmRecoveryRequestTracker DmRecoveryRequestTracker;
typedef struct DmFrameIntervalWindow DmFrameIntervalWindow;

DmSlice dm_platform_performance_stage_id(uint8_t stage);
DmSlice dm_platform_recovery_request_source_id(uint8_t source);
double dm_platform_compute_window_fps(uint64_t frames, uint64_t elapsed_ns);
bool dm_platform_make_performance_stage_snapshot(uint8_t stage, const DmCounterWindowSnapshot *counter, DmPerformanceStageSnapshot *out);
bool dm_platform_format_performance_stage(const DmPerformanceStageSnapshot *stage, DmOwnedBytes *out);
bool dm_platform_compute_loss_pct(uint64_t lost, uint64_t total, double *out_pct);
DmSlice dm_platform_staged_presentation_label(bool has_system_present_fps, bool has_render_commit_fps);

DmCounterWindow *dm_platform_counter_window_new(uint64_t window_ns);
void dm_platform_counter_window_free(DmCounterWindow *ptr);
DmCounterWindowSnapshot dm_platform_counter_window_observe(DmCounterWindow *ptr, uint64_t cumulative, uint64_t now_ns);
DmCounterWindowSnapshot dm_platform_counter_window_sample(DmCounterWindow *ptr, uint64_t now_ns);
void dm_platform_counter_window_reset(DmCounterWindow *ptr, uint64_t now_ns);
void dm_platform_counter_window_rebase(DmCounterWindow *ptr, uint64_t cumulative, uint64_t now_ns);

DmRecoveryRequestTracker *dm_platform_recovery_tracker_new(void);
void dm_platform_recovery_tracker_free(DmRecoveryRequestTracker *ptr);
void dm_platform_recovery_tracker_observe_request(DmRecoveryRequestTracker *ptr, uint8_t source, uint32_t recovery_id, uint64_t now_ns);
void dm_platform_recovery_tracker_observe_completion(DmRecoveryRequestTracker *ptr, uint32_t recovery_id, uint64_t now_ns);
void dm_platform_recovery_tracker_reset(DmRecoveryRequestTracker *ptr, bool has_now_ns, uint64_t now_ns);
void dm_platform_recovery_tracker_snapshot(const DmRecoveryRequestTracker *ptr, void *ctx,
                                           void (*cb)(void *ctx, const DmRecoveryRequestSnapshot *snap));

DmFrameIntervalWindow *dm_platform_frame_interval_window_new(size_t capacity);
void dm_platform_frame_interval_window_free(DmFrameIntervalWindow *ptr);
void dm_platform_frame_interval_window_reset(DmFrameIntervalWindow *ptr, uint64_t video_stream_id, uint64_t session_generation, DmSlice device_id);
bool dm_platform_frame_interval_window_sync_stream(DmFrameIntervalWindow *ptr, uint64_t video_stream_id, uint64_t session_generation, DmSlice device_id);
void dm_platform_frame_interval_window_record_frame(DmFrameIntervalWindow *ptr, uint64_t timestamp_ns, bool is_static_frame);
void dm_platform_frame_interval_window_record_interval_ms(DmFrameIntervalWindow *ptr, double interval_ms, bool is_static_frame);
void dm_platform_frame_interval_window_percentiles(
    const DmFrameIntervalWindow *ptr,
    bool *has_active_p95, double *active_p95,
    bool *has_active_p99, double *active_p99,
    bool *has_static_p95, double *static_p95,
    bool *has_static_p99, double *static_p99);
void dm_platform_frame_interval_window_counts(
    const DmFrameIntervalWindow *ptr,
    size_t *out_active, size_t *out_static, size_t *out_capacity,
    uint64_t *out_video_stream_id, uint64_t *out_session_generation,
    DmOwnedBytes *out_device_id);

typedef struct DmHostSessionConfigOut {
  uint32_t video_stream_id;
  uint32_t initial_config_id;
  uint32_t protocol_revision;
  DmSessionLimits limits;
  DmSendSchedulerConfig scheduler;
  bool accept_device_resolution;
  DmHostCapabilities host_capabilities;
} DmHostSessionConfigOut;

typedef struct DmDeviceSessionConfigOut {
  uint32_t session_nonce;
  uint32_t protocol_revision;
  uint8_t client_platform;
  DmSessionLimits limits;
  uint64_t recovery_retry_ns;
  bool supports_clipboard_sync;
  bool supports_readiness_feedback;
  bool supports_input_share;
} DmDeviceSessionConfigOut;

void dm_platform_make_host_capabilities(uint16_t width, uint16_t height, uint16_t refresh_hz, bool allow_hevc,
                                        void *ctx, void (*cb)(void *ctx, DmCapabilitySetView caps));
void dm_platform_make_device_capabilities(uint16_t width, uint16_t height, uint16_t refresh_hz, bool prefer_hevc,
                                          void *ctx, void (*cb)(void *ctx, DmCapabilitySetView caps));
bool dm_platform_make_host_session_config(uint32_t video_stream_id, uint32_t config_id,
                                          uint16_t width, uint16_t height, uint16_t refresh_hz,
                                          bool allow_hevc, bool accept_device_resolution,
                                          DmHostSessionConfigOut *out, void *ctx,
                                          void (*on_caps)(void *ctx, DmCapabilitySetView caps));
bool dm_platform_make_device_session_config(uint32_t session_nonce,
                                            uint16_t width, uint16_t height, uint16_t refresh_hz,
                                            bool prefer_hevc, uint8_t client_platform,
                                            DmDeviceSessionConfigOut *out, void *ctx,
                                            void (*on_caps)(void *ctx, DmCapabilitySetView caps));

typedef struct DmUpdateSha256Hasher DmUpdateSha256Hasher;
DmUpdateSha256Hasher *dm_platform_sha256_hasher_new(void);
void dm_platform_sha256_hasher_free(DmUpdateSha256Hasher *ptr);
void dm_platform_sha256_hasher_update(DmUpdateSha256Hasher *ptr, DmSlice data);
bool dm_platform_sha256_hasher_finalize(DmUpdateSha256Hasher *ptr, uint8_t *out_32);
bool dm_platform_sha256(DmSlice data, uint8_t *out_32);
bool dm_platform_sha256_file(DmSlice path, uint8_t *out_32, uint64_t *out_size);
bool dm_platform_sha512(DmSlice data, uint8_t *out_64);
bool dm_platform_ed25519_verify(const uint8_t *pubkey_32, DmSlice message, const uint8_t *signature_64);
bool dm_platform_hex_encode(DmSlice bytes, DmOwnedBytes *out);
bool dm_platform_hex_decode(DmSlice hex, DmOwnedBytes *out);

typedef struct DmSemVer {
  int32_t major;
  int32_t minor;
  int32_t patch;
  DmSlice prerelease;
} DmSemVer;

typedef struct DmUpdateArtifact {
  DmSlice url;
  DmSlice sha256;
  uint64_t size;
  DmSlice signature;
} DmUpdateArtifact;

typedef struct DmUpdateManifest {
  int32_t schema;
  DmSlice version;
  DmSlice tag;
  DmSlice published_at;
  DmSlice release_url;
  DmSlice notes;
  bool has_artifact;
  DmUpdateArtifact artifact;
} DmUpdateManifest;

bool dm_platform_parse_semver(DmSlice text, void *ctx, void (*cb)(void *ctx, const DmSemVer *sv));
int32_t dm_platform_compare_semver_struct(const DmSemVer *a, const DmSemVer *b);
bool dm_platform_is_newer_version(DmSlice candidate, DmSlice current);
bool dm_platform_canonical_update_message(DmSlice version, DmSlice platform, DmSlice sha256_hex, uint64_t size, DmOwnedBytes *out);
bool dm_platform_parse_update_manifest(DmSlice json, DmSlice platform_key, DmOwnedBytes *out_error,
                                       void *ctx, void (*cb)(void *ctx, const DmUpdateManifest *m));
bool dm_platform_verify_artifact_signature(DmSlice version, DmSlice platform, const DmUpdateArtifact *artifact, DmSlice pubkey_hex);
bool dm_platform_apply_mirror_prefix(DmSlice url, DmSlice mirror_prefix, DmOwnedBytes *out);

bool dm_platform_utf8_path_normalize(DmSlice path, DmOwnedBytes *out);
bool dm_platform_utf8_path_append_suffix(DmSlice path, DmSlice suffix, DmOwnedBytes *out);

/* LAN sockets, pairing, discovery, and host transport. */

typedef struct DmTcpByteIo DmTcpByteIo;
typedef struct DmTcpListener DmTcpListener;
typedef struct DmUdpSocket DmUdpSocket;
typedef struct DmLanIdentityStore DmLanIdentityStore;
typedef struct DmLanPairingSessionManager DmLanPairingSessionManager;
typedef struct DmLanDiscoveryResponder DmLanDiscoveryResponder;
typedef struct DmLanUdpVideoSender DmLanUdpVideoSender;
typedef struct DmLanHostServer DmLanHostServer;
typedef struct DmLanHostService DmLanHostService;

typedef struct DmLocalLanInterface {
  DmSlice name;
  DmSlice ipv4;
  DmSlice ipv4_mask;
  int32_t priority;
  bool is_usb_tether;
  bool is_tailscale_cgnat;
  bool is_loopback;
} DmLocalLanInterface;

typedef struct DmTrustedLanDevice {
  DmSlice fingerprint;
  uint8_t ed25519_public[32];
  DmSlice device_name;
  uint8_t platform;
  int64_t last_seen_epoch_s;
} DmTrustedLanDevice;

typedef struct DmPrevStreamLanSummary {
  bool valid;
  uint32_t stream_id;
  uint64_t udp_sent_frames;
  uint64_t udp_bytes;
  uint64_t fallback_tcp_queued;
  uint64_t fallback_frame_too_large;
  uint64_t fallback_no_bind;
  uint64_t fallback_session_gate;
  uint64_t fallback_session_pending_tcp_bytes;
  uint64_t cfg_rx;
  uint64_t bind_ok;
  int64_t first_cfg_ms;
  int64_t bind_ms;
} DmPrevStreamLanSummary;

typedef struct DmLanLinkMetrics {
  uint32_t rtt_us;
  uint32_t jitter_us;
  uint32_t loss_ppm;
  uint32_t fec_recovered_frames;
  uint32_t unrecoverable_frames;
  uint32_t rx_bitrate_kbps;
  uint32_t target_bitrate_kbps;
  bool udp_bound;
  bool fallback_tcp;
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
  uint64_t fallback_session_not_streaming;
  uint64_t fallback_session_pending_idr;
  uint64_t fallback_session_pending_tcp_bytes;
  uint64_t fallback_stream_mismatch_frames;
  uint64_t fallback_send_error_frames;
  uint64_t fallback_attempts;
  uint64_t fallback_tcp_queued_frames;
  uint64_t fallback_tcp_rejected_frames;
  uint64_t fallback_tcp_sent_frames;
  uint64_t fallback_resolved_attempts;
  bool udp_open;
  uint8_t udp_state;
  uint8_t first_fallback_reason;
  uint8_t active_fallback_reason;
  uint8_t latest_fallback_reason;
  uint8_t host_bind_timeout_path;
  uint64_t udp_open_failed_events;
  uint64_t client_fallback_flag_events;
  uint64_t client_fallback_flag_after_fallback_events;
  uint64_t host_bind_timeout_events;
  uint64_t late_bind_events;
  uint64_t config_received_events;
  uint64_t config_ack_events;
  uint64_t config_ack_send_failed_events;
  uint64_t bind_verified_events;
  uint64_t fallback_udp_open_failed_frames;
  uint64_t fallback_client_flag_frames;
  uint64_t fallback_host_bind_timeout_frames;
  bool has_diag_origin_ns;
  uint64_t diag_origin_ns;
  bool has_first_config_received_ns;
  uint64_t first_config_received_ns;
  bool has_config_received_ns;
  uint64_t last_config_received_ns;
  bool has_first_config_ack_generated_ns;
  uint64_t first_config_ack_generated_ns;
  bool has_config_ack_ns;
  uint64_t last_config_ack_ns;
  bool has_bind_verified_ns;
  uint64_t bind_verified_ns;
  bool has_late_bind_ns;
  uint64_t late_bind_ns;
  bool has_first_udp_sent_ns;
  uint64_t first_udp_sent_ns;
  bool has_first_fallback_ns;
  uint64_t first_fallback_ns;
  bool has_latest_fallback_ns;
  uint64_t latest_fallback_ns;
  bool has_host_bind_timeout_ns;
  uint64_t host_bind_timeout_ns;
  uint32_t diag_video_stream_id;
  uint8_t diag_key_epoch;
  DmPrevStreamLanSummary prev_stream;
  bool udp_audio_active;
  uint64_t udp_audio_sent;
} DmLanLinkMetrics;

typedef struct DmLanUdpFrameSendAccounting {
  uint64_t sent_bytes;
  uint64_t sent_data_bytes;
  uint64_t sent_fec_bytes;
  uint64_t sent_datagrams;
  uint64_t partial_bytes;
  size_t failed_shard_index;
  bool failed;
  bool has_failed_is_parity;
  bool failed_is_parity;
} DmLanUdpFrameSendAccounting;

typedef struct DmLanUdpPacingPlan {
  bool enabled;
  uint32_t interval_us;
} DmLanUdpPacingPlan;

typedef struct DmAcceptedLanPeer {
  /* The callback takes ownership of these two handles. */
  DmTcpByteIo *tcp_io;
  DmLanUdpVideoSender *udp_video;
  /* Keys and borrowed strings are valid only during the callback. */
  uint8_t k_tcp_h2c[32];
  uint8_t k_tcp_c2h[32];
  DmLanPeerIdentity peer;
  DmSlice peer_ip;
  uint32_t session_nonce;
  uint8_t handshake_mode;
} DmAcceptedLanPeer;

typedef struct DmLanHostServerConfig {
  uint16_t tcp_port;
  uint16_t udp_video_port;
  DmSlice host_name;
  uint8_t host_platform;
  bool allow_loopback;
  DmSlice bind_ip;
  uint32_t pbkdf2_iterations;
  uint32_t initial_bitrate_kbps;
  uint32_t max_bitrate_kbps;
  uint32_t min_bitrate_kbps;
} DmLanHostServerConfig;

typedef struct DmLanHostConfig {
  DmSlice host_name;
  DmSlice host_os;
  uint8_t host_platform;
  uint16_t tcp_port;
  uint16_t udp_port;
  uint16_t discovery_port;
  DmSlice identity_store_path;
  bool allow_loopback;
  DmSlice bind_ip;
  uint64_t qr_ttl_ns;
  uint32_t max_pin_failures;
  uint64_t pin_cooldown_ns;
  uint32_t pbkdf2_iterations;
  uint32_t initial_bitrate_kbps;
  uint32_t max_bitrate_kbps;
  uint32_t min_bitrate_kbps;
  bool spawn_discovery_thread;
} DmLanHostConfig;

typedef struct DmLanHostStatus {
  bool running;
  uint16_t tcp_port;
  uint16_t udp_port;
  uint16_t discovery_port;
  DmSlice host_name;
  DmSlice host_fingerprint;
  DmSlice preferred_ip;
  DmSlice current_pin;
  DmSlice pairing_qr_uri;
  uint64_t qr_remaining_seconds;
  bool pin_locked;
  uint64_t pin_lock_remaining_seconds;
  uint64_t pairing_generation;
  size_t pending_handshakes;
  size_t trusted_count;
} DmLanHostStatus;

bool dm_lan_fill_os_random(uint8_t *out, size_t len);
void dm_lan_enumerate_local_ipv4(
    void *ctx,
    void (*cb)(void *, const DmLocalLanInterface *, size_t));
void dm_lan_all_local_ipv4_interfaces(
    void *ctx,
    void (*cb)(void *, const DmLocalLanInterface *, size_t));
int32_t dm_lan_ipv4_priority(DmSlice ipv4);
bool dm_lan_is_usb_network_interface(DmSlice if_name, DmSlice ipv4);
bool dm_lan_is_tailscale_cgnat_ipv4(DmSlice ipv4);
bool dm_lan_is_peer_on_usb_network(
    DmSlice peer_ip,
    const DmLocalLanInterface *ifaces,
    size_t count);
void dm_lan_parse_proc_net_arp_usb_peers(
    DmSlice arp_text,
    const DmLocalLanInterface *ifaces,
    size_t count,
    void *ctx,
    void (*cb)(void *, const DmSlice *, size_t));
void dm_lan_enumerate_active_usb_arp_peers(
    const DmLocalLanInterface *ifaces,
    size_t count,
    void *ctx,
    void (*cb)(void *, const DmSlice *, size_t));
bool dm_lan_is_local_usb_tunnel_peer(DmSlice peer_ip);
bool dm_lan_format_tcp_connect_error(int32_t os_error, DmOwnedBytes *out);
void dm_lan_shutdown_raw_socket_for_interrupt(int64_t handle);
DmTcpByteIo *dm_lan_tcp_connect(
    DmSlice peer_ip,
    uint16_t peer_port,
    bool allow_loopback,
    int32_t timeout_ms,
    /* Non-null cancellation storage must be a live one-byte atomic bool. */
    const bool *cancel_flag,
    const bool *secondary_cancel_flag,
    DmOwnedBytes *out_error_detail);
void dm_lan_tcp_free(DmTcpByteIo *io);
DmIoResult dm_lan_tcp_read(DmTcpByteIo *io, uint8_t *dst, size_t len);
DmIoResult dm_lan_tcp_write(DmTcpByteIo *io, DmSlice src);
void dm_lan_tcp_cancel(DmTcpByteIo *io);
void dm_lan_tcp_shutdown_for_interrupt(const DmTcpByteIo *io);
void dm_lan_tcp_close(DmTcpByteIo *io);
bool dm_lan_tcp_is_open(const DmTcpByteIo *io);
int64_t dm_lan_tcp_native_handle(const DmTcpByteIo *io);
bool dm_lan_tcp_peer_ip(const DmTcpByteIo *io, DmOwnedBytes *out);
uint16_t dm_lan_tcp_peer_port(const DmTcpByteIo *io);
uint64_t dm_lan_tcp_rx_bytes(const DmTcpByteIo *io);
uint64_t dm_lan_tcp_tx_bytes(const DmTcpByteIo *io);
DmTcpListener *dm_lan_tcp_listener_new(void);
void dm_lan_tcp_listener_free(DmTcpListener *listener);
bool dm_lan_tcp_listener_listen(
    DmTcpListener *listener,
    uint16_t port,
    DmSlice bind_ip,
    bool allow_loopback);
void dm_lan_tcp_listener_close(DmTcpListener *listener);
bool dm_lan_tcp_listener_is_open(const DmTcpListener *listener);
uint16_t dm_lan_tcp_listener_local_port(const DmTcpListener *listener);
DmTcpByteIo *dm_lan_tcp_listener_accept(DmTcpListener *listener);
DmUdpSocket *dm_lan_udp_socket_new(void);
void dm_lan_udp_socket_free(DmUdpSocket *sock);
bool dm_lan_udp_socket_bind(
    DmUdpSocket *sock,
    uint16_t port,
    bool allow_broadcast,
    DmSlice bind_ip,
    bool enlarge_buffers,
    bool allow_loopback);
void dm_lan_udp_socket_close(DmUdpSocket *sock);
void dm_lan_udp_socket_shutdown_for_interrupt(const DmUdpSocket *sock);
bool dm_lan_udp_socket_is_open(const DmUdpSocket *sock);
int64_t dm_lan_udp_socket_native_handle(const DmUdpSocket *sock);
uint16_t dm_lan_udp_socket_local_port(const DmUdpSocket *sock);
DmIoResult dm_lan_udp_socket_send_to(
    const DmUdpSocket *sock,
    DmSlice data,
    DmSlice peer_ip,
    uint16_t peer_port,
    bool allow_loopback);
DmIoResult dm_lan_udp_socket_send_limited_broadcast(
    const DmUdpSocket *sock,
    DmSlice data,
    uint16_t port);
DmIoResult dm_lan_udp_socket_recv_from(
    const DmUdpSocket *sock,
    uint8_t *out,
    size_t out_len,
    DmOwnedBytes *out_peer_ip,
    uint16_t *out_peer_port,
    bool allow_loopback);
DmLanIdentityStore *dm_lan_identity_store_new(void);
void dm_lan_identity_store_free(DmLanIdentityStore *store);
bool dm_lan_identity_store_load_or_create(DmLanIdentityStore *store, DmSlice path);
bool dm_lan_identity_store_save(const DmLanIdentityStore *store);
bool dm_lan_identity_store_is_loaded(const DmLanIdentityStore *store);
bool dm_lan_identity_store_storage_path(const DmLanIdentityStore *store, DmOwnedBytes *out);
bool dm_lan_identity_store_last_error(const DmLanIdentityStore *store, DmOwnedBytes *out);
bool dm_lan_identity_store_host_seed(const DmLanIdentityStore *store, uint8_t *out_seed);
bool dm_lan_identity_store_host_public_key(const DmLanIdentityStore *store, uint8_t *out_pub);
bool dm_lan_identity_store_host_fingerprint(const DmLanIdentityStore *store, DmOwnedBytes *out);
bool dm_lan_identity_store_is_trusted(const DmLanIdentityStore *store, const uint8_t *ed25519_pub);
void dm_lan_identity_store_trusted_devices(
    const DmLanIdentityStore *store,
    void *ctx,
    void (*cb)(void *, const DmTrustedLanDevice *, size_t));
size_t dm_lan_identity_store_trusted_count(const DmLanIdentityStore *store);
bool dm_lan_identity_store_trust_device(
    DmLanIdentityStore *store,
    const DmLanPeerIdentity *peer,
    int64_t last_seen_epoch_s);
bool dm_lan_identity_store_revoke_device(DmLanIdentityStore *store, DmSlice fingerprint);
bool dm_lan_identity_store_clear_trusted_devices(DmLanIdentityStore *store);
DmLanPairingSessionManager *dm_lan_pairing_manager_new(
    DmClockVTable clock,
    uint64_t qr_ttl_ns,
    uint32_t max_pin_failures,
    uint64_t pin_cooldown_ns);
void dm_lan_pairing_manager_free(DmLanPairingSessionManager *mgr);
bool dm_lan_pairing_manager_refresh_pairing(DmLanPairingSessionManager *mgr);
bool dm_lan_pairing_manager_current_pin(const DmLanPairingSessionManager *mgr, DmOwnedBytes *out);
bool dm_lan_pairing_manager_current_pin_if_valid(
    const DmLanPairingSessionManager *mgr,
    DmOwnedBytes *out_pin,
    uint64_t *out_generation);
uint64_t dm_lan_pairing_manager_pairing_generation(const DmLanPairingSessionManager *mgr);
bool dm_lan_pairing_manager_current_qr_token(
    const DmLanPairingSessionManager *mgr,
    uint8_t *out_token);
bool dm_lan_pairing_manager_current_qr_token_hex(
    const DmLanPairingSessionManager *mgr,
    DmOwnedBytes *out);
bool dm_lan_pairing_manager_is_pin_valid(const DmLanPairingSessionManager *mgr);
bool dm_lan_pairing_manager_is_pin_locked_out(const DmLanPairingSessionManager *mgr);
uint64_t dm_lan_pairing_manager_pin_cooldown_remaining_ns(const DmLanPairingSessionManager *mgr);
bool dm_lan_pairing_manager_is_qr_token_valid(const DmLanPairingSessionManager *mgr);
uint64_t dm_lan_pairing_manager_qr_remaining_seconds(const DmLanPairingSessionManager *mgr);
bool dm_lan_pairing_manager_try_acquire_qr_token(
    DmLanPairingSessionManager *mgr,
    uint8_t *out_token,
    uint64_t *out_generation);
void dm_lan_pairing_manager_release_qr_token(DmLanPairingSessionManager *mgr, uint64_t generation);
void dm_lan_pairing_manager_consume_qr_token(DmLanPairingSessionManager *mgr, uint64_t generation);
bool dm_lan_pairing_manager_build_qr_uri(
    const DmLanPairingSessionManager *mgr,
    DmSlice local_ip,
    uint16_t tcp_port,
    DmSlice host_name,
    DmSlice host_fingerprint,
    bool allow_loopback,
    DmOwnedBytes *out);
DmLanDiscoveryResponder *dm_lan_discovery_responder_new(void);
void dm_lan_discovery_responder_free(DmLanDiscoveryResponder *r);
bool dm_lan_discovery_responder_start(
    DmLanDiscoveryResponder *r,
    uint16_t udp_port,
    DmSlice host_name,
    DmSlice fingerprint,
    DmSlice os_tag,
    uint16_t tcp_port,
    bool allow_loopback,
    DmSlice bind_ip);
void dm_lan_discovery_responder_stop(DmLanDiscoveryResponder *r);
void dm_lan_discovery_responder_update_advertisement(
    DmLanDiscoveryResponder *r,
    DmSlice host_name,
    DmSlice fingerprint,
    uint16_t tcp_port);
void dm_lan_discovery_responder_set_usb_ips(
    DmLanDiscoveryResponder *r,
    const DmSlice *usb_ips,
    size_t count);
size_t dm_lan_discovery_responder_pump(DmLanDiscoveryResponder *r);
bool dm_lan_discovery_responder_is_running(const DmLanDiscoveryResponder *r);
uint16_t dm_lan_discovery_responder_local_port(const DmLanDiscoveryResponder *r);
bool dm_lan_build_udp_bind_packet(
    const uint8_t *udp_video_key,
    uint32_t session_nonce,
    uint8_t *out_packet);
bool dm_lan_verify_udp_bind_packet(
    const uint8_t *udp_video_key,
    uint32_t session_nonce,
    DmSlice datagram);
DmSlice dm_lan_udp_fallback_reason_name(uint8_t reason);
DmSlice dm_lan_udp_bind_timeout_path_name(uint8_t path);
DmSlice dm_lan_udp_state_name(uint8_t state);
bool dm_lan_format_udp_diagnostics(
    const DmLanLinkMetrics *metrics,
    bool has_external_origin_ns,
    uint64_t external_origin_ns,
    DmOwnedBytes *out);
bool dm_lan_udp_datagram_is_parity(DmSlice datagram, bool *out_is_parity);
bool dm_lan_udp_record_shard_result(
    DmLanUdpFrameSendAccounting *acc,
    size_t shard_index,
    size_t data_shards,
    DmSlice datagram,
    DmIoResult result);
uint8_t dm_lan_udp_finalize_frame_send_accounting(
    DmLanLinkMetrics *metrics,
    const DmLanUdpFrameSendAccounting *acc,
    size_t _data_shards);
DmLanUdpPacingPlan dm_lan_udp_compute_pacing_plan(size_t total_shards, uint32_t pacing_interval_us);
DmLanUdpVideoSender *dm_lan_udp_sender_new(
    const uint8_t *udp_video_key,
    uint32_t session_nonce,
    uint32_t initial_bitrate_kbps,
    uint32_t max_bitrate_kbps,
    uint32_t min_bitrate_kbps);
void dm_lan_udp_sender_free(DmLanUdpVideoSender *sender);
bool dm_lan_udp_sender_start(
    DmLanUdpVideoSender *sender,
    uint16_t preferred_udp_port,
    bool allow_loopback,
    DmSlice bind_ip);
void dm_lan_udp_sender_stop(DmLanUdpVideoSender *sender);
bool dm_lan_udp_sender_is_open(const DmLanUdpVideoSender *sender);
uint16_t dm_lan_udp_sender_local_port(const DmLanUdpVideoSender *sender);
void dm_lan_udp_sender_set_expected_peer_ip(DmLanUdpVideoSender *sender, DmSlice peer_ip);
void dm_lan_udp_sender_reset_binding(DmLanUdpVideoSender *sender);
bool dm_lan_udp_sender_handle_video_config(
    DmLanUdpVideoSender *sender,
    const DmLanVideoConfigMessage *request,
    uint64_t now_ns,
    DmLanVideoConfigMessage *out_ack);
bool dm_lan_udp_sender_pump_bind_packets(DmLanUdpVideoSender *sender, uint64_t now_ns);
bool dm_lan_udp_sender_take_pending_fallback_config(
    const DmLanUdpVideoSender *sender, DmLanVideoConfigMessage *out_ack);
uint32_t dm_lan_udp_sender_on_transport_feedback(
    DmLanUdpVideoSender *sender,
    const DmLanTransportFeedbackMessage *feedback);
void dm_lan_udp_sender_set_max_bitrate_kbps(DmLanUdpVideoSender *sender, uint32_t max_bitrate_kbps);
void dm_lan_udp_sender_set_stream_bitrate_limit_mbps(
    DmLanUdpVideoSender *sender,
    uint16_t max_mbps);
uint8_t dm_lan_udp_sender_try_send_session_frame(
    DmLanUdpVideoSender *sender,
    const DmHostSession *session,
    DmSlice annex_b_frame,
    uint64_t timestamp_us,
    bool is_keyframe,
    uint64_t now_ns);
uint8_t dm_lan_udp_sender_send_video_frame(
    DmLanUdpVideoSender *sender,
    DmSlice annex_b_frame,
    uint64_t timestamp_us,
    bool is_keyframe,
    bool is_recovery_idr,
    uint64_t now_ns);
bool dm_lan_udp_sender_udp_audio_active(const DmLanUdpVideoSender *sender);
bool dm_lan_udp_sender_send_audio_frame(
    DmLanUdpVideoSender *sender,
    const DmAudioFrame *frame,
    uint64_t timestamp_us,
    uint64_t now_ns);
bool dm_lan_udp_sender_is_udp_bound(const DmLanUdpVideoSender *sender);
bool dm_lan_udp_sender_is_fallback_tcp(const DmLanUdpVideoSender *sender);
bool dm_lan_udp_sender_metrics(const DmLanUdpVideoSender *sender, DmLanLinkMetrics *out);
void dm_lan_udp_sender_reset_stream_metrics(DmLanUdpVideoSender *sender);
void dm_lan_udp_sender_record_config_ack_send_failed(DmLanUdpVideoSender *sender);
void dm_lan_udp_sender_record_tcp_fallback_queued(DmLanUdpVideoSender *sender, bool queued);
DmLanHostServer *dm_lan_host_server_new(
    const DmLanIdentityStore *identity_store,
    const DmLanPairingSessionManager *pairing_manager,
    DmClockVTable clock);
void dm_lan_host_server_free(DmLanHostServer *server);
bool dm_lan_host_server_start(DmLanHostServer *server, const DmLanHostServerConfig *config);
void dm_lan_host_server_stop(DmLanHostServer *server);
void dm_lan_host_server_set_host_name(DmLanHostServer *server, DmSlice host_name);
void dm_lan_host_server_pump(DmLanHostServer *server);
bool dm_lan_host_server_is_running(const DmLanHostServer *server);
uint16_t dm_lan_host_server_local_tcp_port(const DmLanHostServer *server);
size_t dm_lan_host_server_pending_handshake_count(const DmLanHostServer *server);
void dm_lan_host_server_take_accepted_peers(
    DmLanHostServer *server,
    void *ctx,
    void (*cb)(void *, DmAcceptedLanPeer *));
DmLanHostService *dm_lan_host_service_new(const DmLanHostConfig *config);
void dm_lan_host_service_free(DmLanHostService *svc);
bool dm_lan_host_service_start(DmLanHostService *svc);
void dm_lan_host_service_stop(DmLanHostService *svc);
void dm_lan_host_service_pump(DmLanHostService *svc);
bool dm_lan_host_service_is_running(const DmLanHostService *svc);
uint16_t dm_lan_host_service_tcp_port(const DmLanHostService *svc);
uint16_t dm_lan_host_service_udp_port(const DmLanHostService *svc);
uint16_t dm_lan_host_service_discovery_port(const DmLanHostService *svc);
bool dm_lan_host_service_refresh_pairing(DmLanHostService *svc);
void dm_lan_host_service_set_host_name(DmLanHostService *svc, DmSlice host_name);
void dm_lan_host_service_set_usb_ips(DmLanHostService *svc, const DmSlice *usb_ips, size_t count);
bool dm_lan_host_service_revoke_device(DmLanHostService *svc, DmSlice fingerprint);
bool dm_lan_host_service_clear_trusted_devices(DmLanHostService *svc);
void dm_lan_host_service_trusted_devices(
    const DmLanHostService *svc,
    void *ctx,
    void (*cb)(void *, const DmTrustedLanDevice *, size_t));
void dm_lan_host_service_take_accepted_peers(
    DmLanHostService *svc,
    void *ctx,
    void (*cb)(void *, DmAcceptedLanPeer *));
void dm_lan_host_service_status(
    const DmLanHostService *svc,
    void *ctx,
    void (*cb)(void *, const DmLanHostStatus *));
bool dm_lan_host_service_last_error(const DmLanHostService *svc, DmOwnedBytes *out);

#ifdef __cplusplus
}
#endif
