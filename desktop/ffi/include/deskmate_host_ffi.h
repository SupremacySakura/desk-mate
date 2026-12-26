#pragma once

/*
 * DeskMate Desktop Host Native Shim C-ABI Contract (Phase 1 — ABI v2)
 *
 * Pure C99 header shared symmetrically by:
 *   - macOS native shim (Swift @_cdecl / Obj-C / C++ backend static library)
 *   - Windows native shim (C++20 backend static library, MSVC)
 *   - Rust deskmate-platform FFI bindings
 *
 * Design rules (aligned with desktop-core/include/deskmate_desktop_core.h):
 *   - Strictly C99: no C++, Objective-C, or platform-specific headers.
 *   - Opaque handles + fixed-size POD structs + plain C function pointers.
 *   - Never throw across ABI boundary; never free memory allocated by peer.
 *   - Callback invocations may occur on backend threads; Rust must guard
 *     trampolines with catch_unwind and marshal events safely into a bounded
 *     queue before updating GPUI state.
 */

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* ============================================================================
 * ABI version & fixed buffer capacities
 * ============================================================================ */

#define DM_HOST_FFI_ABI_VERSION 2u

#define DM_HOST_DISPLAY_NAME_CAP 128u
#define DM_HOST_DEVICE_NAME_CAP 128u
#define DM_HOST_MESSAGE_CAP 256u

/* ============================================================================
 * Status / error codes
 * ============================================================================ */

typedef int32_t DmHostStatus;

#define DM_HOST_OK 0
#define DM_HOST_ERR_INVALID_ARG -1
#define DM_HOST_ERR_NOT_SUPPORTED -2
#define DM_HOST_ERR_INTERNAL -3
#define DM_HOST_ERR_BUFFER_TOO_SMALL -4
#define DM_HOST_ERR_CLOSED -5

/* ============================================================================
 * Opaque host backend handle
 * ============================================================================ */

typedef struct DmHostHandle DmHostHandle;

/* ============================================================================
 * Display metadata & placement PODs
 * ============================================================================ */

typedef struct DmDisplayInfo {
    uint32_t id;
    uint8_t is_primary;
    uint8_t is_virtual;
    uint8_t is_deskmate_virtual;
    uint8_t _reserved;
    double x;
    double y;
    double width;
    double height;
    double scale;
    char name[DM_HOST_DISPLAY_NAME_CAP];
} DmDisplayInfo;

typedef struct DmDisplayPlacement {
    uint32_t display_id;
    int32_t origin_x;
    int32_t origin_y;
    uint8_t is_primary;
    uint8_t _reserved[7];
} DmDisplayPlacement;

/* ============================================================================
 * Telemetry / performance sample POD
 * ============================================================================ */

typedef struct DmPerfSample {
    uint64_t timestamp_ms;
    float fps;
    float bitrate_mbps;
    float encode_ms;
    float rtt_ms;
    float loss_pct;
    uint32_t _reserved;
} DmPerfSample;

/* ============================================================================
 * Event stream POD
 * ============================================================================ */

typedef uint32_t DmHostEventKind;

#define DM_HOST_EVENT_DISPLAYS_CHANGED 1u
#define DM_HOST_EVENT_PERF_SAMPLE 2u
#define DM_HOST_EVENT_SESSION_STATE_CHANGED 3u
#define DM_HOST_EVENT_SYSTEM_APPEARANCE_CHANGED 4u
#define DM_HOST_EVENT_POWER_STATE_CHANGED 5u
#define DM_HOST_EVENT_LOG_LINE 6u
#define DM_HOST_EVENT_STATE_DIRTY 7u
#define DM_HOST_EVENT_CLIPBOARD_TOAST 8u
#define DM_HOST_EVENT_OPEN_UPDATE 9u

#ifdef _WIN32
/* Real Windows backend only. Run before host creation. -1 starts GPUI, other
 * values are the exit status of a fully handled command. argv is UTF-8. */
int32_t dm_host_windows_prepare(int argc, const char* const* argv);
#endif

typedef struct DmHostEvent {
    DmHostEventKind kind;
    uint32_t code;
    uint64_t timestamp_ms;
    DmPerfSample perf;
    char message[DM_HOST_MESSAGE_CAP];
} DmHostEvent;

/**
 * Callback invoked by the native shim when backend state changes.
 *
 * `event` is only valid for the duration of the call; the callee must copy any
 * data it retains. `user_data` is the opaque pointer registered via
 * `dm_host_set_event_callback`.
 */
typedef void (*DmHostEventCallback)(const DmHostEvent* event, void* user_data);

/* ============================================================================
 * Lifecycle & version
 * ============================================================================ */

/** Returns DM_HOST_FFI_ABI_VERSION compiled into the native shim library. */
uint32_t dm_host_abi_version(void);

/**
 * Creates a native host backend handle.
 *
 * Returns DM_HOST_OK and stores a non-null handle in `*out_handle` on success.
 */
DmHostStatus dm_host_create(DmHostHandle** out_handle);

/**
 * Destroys a host handle previously returned by `dm_host_create`.
 *
 * Safe to call with NULL. After destruction completes, no further callbacks
 * will be emitted for this handle.
 */
void dm_host_destroy(DmHostHandle* handle);

/* ============================================================================
 * Events & refresh
 * ============================================================================ */

/**
 * Registers (or clears when `callback == NULL`) the backend event callback.
 *
 * Passing NULL waits for or guarantees no in-flight callbacks remain on
 * implementations that emit asynchronously.
 */
DmHostStatus dm_host_set_event_callback(
    DmHostHandle* handle,
    DmHostEventCallback callback,
    void* user_data
);

/**
 * Requests an asynchronous refresh of displays, session state, and telemetry.
 */
DmHostStatus dm_host_request_refresh(DmHostHandle* handle);

/* ============================================================================
 * Display enumeration & layout application
 * ============================================================================ */

/**
 * Enumerates currently known physical and virtual displays.
 *
 * Always writes the total available display count into `*out_len` when
 * `out_len != NULL`. Copies up to `out_cap` entries into `out_items` when
 * `out_items != NULL && out_cap > 0`.
 *
 * Returns DM_HOST_OK when all entries fit, or DM_HOST_ERR_BUFFER_TOO_SMALL
 * when `out_items != NULL` and `out_cap < total_count` (still writing the
 * required count to `*out_len`).
 */
DmHostStatus dm_host_enumerate_displays(
    DmHostHandle* handle,
    DmDisplayInfo* out_items,
    size_t out_cap,
    size_t* out_len
);

/**
 * Applies a display layout array directly without JSON serialization overhead.
 */
DmHostStatus dm_host_apply_display_layout(
    DmHostHandle* handle,
    const DmDisplayPlacement* items,
    size_t count
);

/* ============================================================================
 * ABI v2: State snapshot JSON & unified command execution
 * ============================================================================ */

/**
 * Writes a NUL-terminated UTF-8 JSON snapshot (schema_version = 2) into
 * `out_buf` using a two-phase sizing protocol:
 *   - If `out_buf == NULL || out_cap == 0`: writes required byte count
 *     (including trailing '\0') to `*out_len` and returns DM_HOST_OK.
 *   - If `out_cap < required`: writes required byte count to `*out_len` and
 *     returns DM_HOST_ERR_BUFFER_TOO_SMALL.
 *   - Always writes `*out_revision` when non-NULL.
 */
DmHostStatus dm_host_get_state_json(
    DmHostHandle* handle,
    char* out_buf,
    size_t out_cap,
    size_t* out_len,
    uint64_t* out_revision
);

/**
 * Dispatches a unified command with NUL-terminated ASCII `command_id` and
 * optional NUL-terminated UTF-8 JSON `args_json` (may be NULL or "{}").
 */
DmHostStatus dm_host_exec_command(
    DmHostHandle* handle,
    const char* command_id,
    const char* args_json
);

#ifdef __cplusplus
}
#endif
