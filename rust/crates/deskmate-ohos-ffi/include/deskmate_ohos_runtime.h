#ifndef DESKMATE_OHOS_RUNTIME_H
#define DESKMATE_OHOS_RUNTIME_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef void (*DmOhosClipboardCallbackFn)(void *user_data, const uint8_t *utf8,
                                          size_t len);

/* Rust-owned UTF-8 buffer returned by single-call *_owned helpers.
 * Free non-empty values via `dm_ohos_string_free`. */
typedef struct DmOhosOwnedString {
  char *ptr;
  size_t len;
  size_t cap;
} DmOhosOwnedString;

void dm_ohos_string_free(DmOhosOwnedString value);

void *dm_ohos_runtime_create(void);
void dm_ohos_runtime_destroy(void *handle);
uint32_t dm_ohos_runtime_abi_version(void);
const void *dm_ohos_runtime_v1(void);

bool dm_ohos_rt_start_usb(void *handle, int fd);
bool dm_ohos_rt_start_lan_json(void *handle, const char *config_json);
bool dm_ohos_rt_is_running(const void *handle);
bool dm_ohos_rt_is_lan_running(const void *handle);
bool dm_ohos_rt_reconnect_session(const void *handle);
bool dm_ohos_rt_request_stop(const void *handle);
bool dm_ohos_rt_stop_session(void *handle);
bool dm_ohos_rt_stop_lan(void *handle);

void dm_ohos_rt_set_surface(const void *handle, void *window);
void dm_ohos_rt_set_viewport(const void *handle, uint32_t width, uint32_t height);
void dm_ohos_rt_set_display_metrics(const void *handle, uint32_t width,
                                   uint32_t height, uint32_t refresh_hz);
bool dm_ohos_rt_set_preferred_codec(const void *handle, const char *codec);
bool dm_ohos_rt_set_preferred_refresh_hz(const void *handle, uint32_t encoded_hz);
bool dm_ohos_rt_set_preferred_resolution(const void *handle, uint32_t width,
                                         uint32_t height);
bool dm_ohos_rt_set_touch_enabled(const void *handle, bool enabled);
void dm_ohos_rt_set_auto_reconnect(void *handle, bool enabled);
bool dm_ohos_rt_set_audio_playback_enabled(const void *handle, bool enabled);
bool dm_ohos_rt_set_display_gesture_gate(const void *handle, bool gated);
bool dm_ohos_rt_set_display_multi_finger_config(const void *handle,
                                                bool three_enabled,
                                                bool four_enabled);
uint32_t dm_ohos_rt_set_display_trackpad_tuning(const void *handle,
                                                float pointer_speed,
                                                float scroll_speed);
bool dm_ohos_rt_set_work_mode(const void *handle, uint8_t mode);
bool dm_ohos_rt_set_stream_quality(const void *handle, uint8_t preset,
                                  uint16_t max_bitrate_mbps);
bool dm_ohos_rt_set_color_profile(const void *handle, uint8_t mode);
bool dm_ohos_rt_set_dynamic_range_mode(const void *handle, uint8_t mode);
bool dm_ohos_rt_note_lifecycle(const void *handle, const char *event);

bool dm_ohos_rt_send_input(const void *handle, uint8_t kind, uint8_t pointer_id,
                           uint16_t flags, float x, float y, float dx, float dy,
                           uint32_t keycode);
bool dm_ohos_rt_send_pen_input(const void *handle, uint8_t phase, uint16_t flags,
                              float x, float y, float pressure, float tilt_x,
                              float tilt_y, float twist);
int32_t dm_ohos_rt_send_text_input(const void *handle, const uint8_t *utf8,
                                   size_t len);
bool dm_ohos_rt_touchbar_subscribe(const void *handle, uint16_t feature_mask,
                                  uint8_t flags, uint8_t spectrum_hz,
                                  uint8_t spectrum_bands);
bool dm_ohos_rt_touchbar_action(const void *handle, uint8_t action_kind,
                               int32_t param_i32, const uint8_t *payload,
                               size_t payload_len);
size_t dm_ohos_rt_touchbar_state_json(const void *handle, char *out_buf,
                                     size_t out_cap);
DmOhosOwnedString dm_ohos_rt_touchbar_state_json_owned(const void *handle);

int32_t dm_ohos_rt_send_clipboard_text(const void *handle, const uint8_t *utf8,
                                       size_t len);
void dm_ohos_rt_set_clipboard_callback(const void *handle,
                                       DmOhosClipboardCallbackFn callback,
                                       void *user_data);
/* Legacy buffer-fill helper: does NOT dequeue when out_buf == NULL or out_cap == 0.
 * Prefer dm_ohos_rt_take_clipboard_text_owned for atomic single-call dequeue. */
size_t dm_ohos_rt_take_clipboard_text(const void *handle, char *out_buf,
                                     size_t out_cap);
DmOhosOwnedString dm_ohos_rt_take_clipboard_text_owned(const void *handle);

bool dm_ohos_rt_start_mic_capture(const void *handle,
                                 uint64_t expected_session_gen,
                                 uint64_t expected_request_gen, int32_t aec_override);
bool dm_ohos_rt_stop_mic_capture(const void *handle);
bool dm_ohos_rt_set_mic_aec_enabled(const void *handle, bool enabled);
bool dm_ohos_rt_set_mic_local_muted(const void *handle, bool muted);
bool dm_ohos_rt_request_mic_hot_standby(const void *handle, bool enabled);
float dm_ohos_rt_mic_rms_level(const void *handle);
bool dm_ohos_rt_report_mic_permission_denied(const void *handle);
bool dm_ohos_rt_report_mic_permission_denied_for_request(
    const void *handle, uint64_t expected_session_gen,
    uint64_t expected_request_gen);

size_t dm_ohos_rt_snapshot_json(const void *handle, char *out_buf, size_t out_cap);
DmOhosOwnedString dm_ohos_rt_snapshot_json_owned(const void *handle);

size_t dm_ohos_lan_discover_json(uint32_t timeout_ms,
                                 const char *extra_ifaces_json, char *out_buf,
                                 size_t out_cap);
DmOhosOwnedString dm_ohos_lan_discover_json_owned(uint32_t timeout_ms,
                                                  const char *extra_ifaces_json);
size_t dm_ohos_lan_probe_json(const char *host_ip, uint16_t tcp_port,
                              uint32_t timeout_ms, char *out_buf, size_t out_cap);
DmOhosOwnedString dm_ohos_lan_probe_json_owned(const char *host_ip,
                                               uint16_t tcp_port,
                                               uint32_t timeout_ms);
size_t dm_ohos_lan_trusted_hosts_json(const char *trust_store_path, char *out_buf,
                                      size_t out_cap);
DmOhosOwnedString dm_ohos_lan_trusted_hosts_json_owned(const char *trust_store_path);
bool dm_ohos_lan_forget_host(const char *trust_store_path,
                            const char *fingerprint);
size_t dm_ohos_lan_parse_pairing_uri(const char *uri, char *out_buf, size_t out_cap);
DmOhosOwnedString dm_ohos_lan_parse_pairing_uri_owned(const char *uri);

#ifdef __cplusplus
}
#endif

#endif
