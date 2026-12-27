#ifndef DESKMATE_MOBILE_CORE_ABI_H
#define DESKMATE_MOBILE_CORE_ABI_H

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* ============================================================================
 * ABI version & status codes
 * ============================================================================ */

#define DM_MOBILE_CORE_ABI_VERSION 1u

#define DM_MC_OK                   0
#define DM_MC_ERR_INVALID_ARG     (-1)
#define DM_MC_ERR_INTERNAL        (-2)
#define DM_MC_ERR_BUFFER_TOO_SMALL (-3)

/* Pressure curve modes */
#define DM_PRESSURE_MODE_SOFT   0u
#define DM_PRESSURE_MODE_LINEAR 1u
#define DM_PRESSURE_MODE_FIRM   2u
#define DM_PRESSURE_MODE_CUSTOM 3u

/* Pen phases */
#define DM_PEN_PHASE_HOVER_ENTER 1
#define DM_PEN_PHASE_HOVER_MOVE  2
#define DM_PEN_PHASE_HOVER_EXIT  3
#define DM_PEN_PHASE_DOWN        4
#define DM_PEN_PHASE_MOVE        5
#define DM_PEN_PHASE_UP          6
#define DM_PEN_PHASE_CANCEL      7

/* Gesture output kinds */
#define DM_GESTURE_OUT_SHORTCUT        0u
#define DM_GESTURE_OUT_TRACKPAD_EVENT  1u
#define DM_GESTURE_OUT_TRACKPAD_CANCEL 2u
#define DM_GESTURE_OUT_DISPLAY_POINT   3u

/* Gesture activation modes */
#define DM_GESTURE_ACTIVATION_STYLUS_WINDOW 0u
#define DM_GESTURE_ACTIVATION_ALWAYS        1u

/* PTT event kinds */
#define DM_PTT_EVENT_START              0u
#define DM_PTT_EVENT_MOVE               1u
#define DM_PTT_EVENT_END                2u
#define DM_PTT_EVENT_CANCEL             3u
#define DM_PTT_EVENT_TICK               4u
#define DM_PTT_EVENT_FINISH_LOCKED      5u
#define DM_PTT_EVENT_ABORT_SAFETY       6u
#define DM_PTT_EVENT_SET_DOUBLE_TAP_GAP 7u

/* PTT trigger modes */
#define DM_PTT_TRIGGER_HOLD              0u
#define DM_PTT_TRIGGER_TAP_TOGGLE        1u
#define DM_PTT_TRIGGER_DOUBLE_TAP_TOGGLE 2u

/* PTT states */
#define DM_PTT_STATE_IDLE         0u
#define DM_PTT_STATE_HOLDING      1u
#define DM_PTT_STATE_LOCKED       2u
#define DM_PTT_STATE_TAIL_HOLD    3u
#define DM_PTT_STATE_STOPPING     4u
#define DM_PTT_STATE_AUTO_SENDING 5u

/* PTT swipe zones */
#define DM_PTT_ZONE_NORMAL 0u
#define DM_PTT_ZONE_CANCEL 1u
#define DM_PTT_ZONE_LOCK   2u
#define DM_PTT_ZONE_SEND   3u

/* PTT action kinds */
#define DM_PTT_ACT_KEY_DOWN       0u
#define DM_PTT_ACT_KEY_UP         1u
#define DM_PTT_ACT_RELEASE_ALL    2u
#define DM_PTT_ACT_SET_MIC_MUTED  3u
#define DM_PTT_ACT_SCHEDULE_TIMER 4u
#define DM_PTT_ACT_CANCEL_TIMER   5u
#define DM_PTT_ACT_STATE_CHANGED  6u

/* PTT timer kinds */
#define DM_PTT_TIMER_PRE_KEY_START    0u
#define DM_PTT_TIMER_START_DOUBLE_TAP 1u
#define DM_PTT_TIMER_TAIL_HOLD        2u
#define DM_PTT_TIMER_STOP_DOUBLE_TAP  3u
#define DM_PTT_TIMER_AUTO_SEND        4u

/* Mic gate op codes */
#define DM_MIC_OP_HOST_SNAPSHOT            0u
#define DM_MIC_OP_BEGIN_PERMISSION_REQUEST 1u
#define DM_MIC_OP_PERMISSION_RESULT        2u
#define DM_MIC_OP_CAN_START_CAPTURE_NOW    3u
#define DM_MIC_OP_CAPTURE_STARTED          4u
#define DM_MIC_OP_CAPTURE_STOPPED          5u
#define DM_MIC_OP_TRUE_BACKGROUND          6u
#define DM_MIC_OP_FOREGROUND               7u
#define DM_MIC_OP_TRANSIENT_PAUSE          8u
#define DM_MIC_OP_WORK_MODE_CHANGED        9u
#define DM_MIC_OP_DISCONNECT_OR_STOP       10u
#define DM_MIC_OP_SET_LOCAL_MUTED          11u

/* Mic gate host actions */
#define DM_MIC_ACTION_NONE                        0u
#define DM_MIC_ACTION_START_OR_REQUEST_PERMISSION 1u
#define DM_MIC_ACTION_UPDATE_MUTE                 2u
#define DM_MIC_ACTION_STOP_AND_CLEAR              3u
#define DM_MIC_ACTION_REJECT_BACKGROUND_START     4u

/* Mic gate permission decisions */
#define DM_MIC_PERM_IGNORE_STALE  0u
#define DM_MIC_PERM_START_CAPTURE 1u
#define DM_MIC_PERM_REPORT_DENIED 2u

/* Display transition op codes */
#define DM_DT_OP_SESSION_SAMPLE           0u
#define DM_DT_OP_BEGIN_MODE_SWITCH        1u
#define DM_DT_OP_BEGIN_ORIENTATION_SWITCH 2u
#define DM_DT_OP_SURFACE_GEN_CHANGED      3u
#define DM_DT_OP_PACKETS_RECEIVED         4u
#define DM_DT_OP_DECODED_OUTPUT           5u
#define DM_DT_OP_FRAME_RENDER_COMMITTED   6u
#define DM_DT_OP_SYSTEM_PRESENTED         7u
#define DM_DT_OP_WORK_MODE_REJECTED       8u
#define DM_DT_OP_CLEAR                    9u

/* Display transition reasons */
#define DM_DT_REASON_NONE               0u
#define DM_DT_REASON_MODE_SWITCH        1u
#define DM_DT_REASON_ORIENTATION_SWITCH 2u
#define DM_DT_REASON_FIRST_FRAME        3u
#define DM_DT_REASON_RECONFIGURE        4u
#define DM_DT_REASON_STALL_RECOVERY     5u

/* ============================================================================
 * Opaque thread-safe handle types
 * ============================================================================ */

typedef struct DmPenRouter DmPenRouter;
typedef struct DmCanvasGesture DmCanvasGesture;
typedef struct DmVibePtt DmVibePtt;
typedef struct DmMicGate DmMicGate;
typedef struct DmDisplayTransition DmDisplayTransition;
typedef struct DmDisplayWatchdog DmDisplayWatchdog;

/* ============================================================================
 * Flat C-ABI structs
 * ============================================================================ */

typedef struct DmSurfaceRect {
    float left;
    float top;
    float width;
    float height;
} DmSurfaceRect;

typedef struct DmPenConfig {
    uint8_t software_eraser;
    uint8_t software_barrel_secondary;
    uint8_t pressure_mode;
    double pressure_x1;
    double pressure_y1;
    double pressure_x2;
    double pressure_y2;
} DmPenConfig;

typedef struct DmPenPacket {
    int32_t phase;
    int32_t flags;
    float nx;
    float ny;
    float pressure;
    float tilt_x;
    float tilt_y;
    float twist;
} DmPenPacket;

typedef struct DmPenRouteInput {
    int32_t phase;
    int64_t now_ms;
    float raw_x;
    float raw_y;
    float raw_pressure;
    float tilt_x;
    float tilt_y;
    float twist_deg;
    DmSurfaceRect surface;
    uint8_t use_surface_rect;
    uint8_t tilt_is_android_rad;
    uint8_t is_drawing_tablet_surface;
    uint8_t hardware_barrel_primary;
    uint8_t hardware_barrel_secondary;
    uint8_t hardware_eraser;
    uint8_t cancel_active;
} DmPenRouteInput;

typedef struct DmPenRouteOutput {
    uint32_t packet_count;
    DmPenPacket packets[2];
    uint8_t reused_last_norm;
    uint8_t pen_in_range;
    uint8_t pen_down;
    uint8_t suppress_single_finger;
    uint8_t suppress_multi_finger;
} DmPenRouteOutput;

typedef struct DmGesturePointerInput {
    int32_t id;
    int32_t phase;
    float x_dp;
    float y_dp;
    float major_dp;
    float normalized_size;
    uint8_t canceled;
} DmGesturePointerInput;

typedef struct DmGestureFrameInput {
    int64_t now_ms;
    float surface_width_dp;
    float surface_height_dp;
    const DmGesturePointerInput* inputs;
    size_t input_count;
    uint8_t is_drawing_tablet_surface;
    uint8_t pen_in_range;
    uint8_t pen_tip_down;
    int64_t pen_last_inactive_at_ms;
    uint8_t global_cancel;
} DmGestureFrameInput;

typedef struct DmGestureOutputEvent {
    uint8_t kind;
    uint8_t action;
    uint8_t cancel;
    uint8_t commit;
    int32_t tp_kind;
    int32_t pointer_id;
    int32_t mod_mask;
    int32_t hid_usage;
    int32_t active_count;
    float norm_x;
    float norm_y;
    float x_dp;
    float y_dp;
    float aspect;
} DmGestureOutputEvent;

typedef struct DmPttEvent {
    uint8_t kind;
    uint8_t trigger_mode;
    uint8_t using_phone_mic;
    uint8_t cancel_sends_esc;
    uint8_t auto_send_enter;
    uint8_t emit_toggle_stop;
    uint8_t use_explicit_zone;
    uint8_t explicit_zone;
    int32_t mod_mask;
    int32_t hid_usage;
    int64_t tail_hold_ms;
    int64_t auto_send_delay_ms;
    float dx;
    float dy;
    uint64_t timer_id;
} DmPttEvent;

typedef struct DmPttAction {
    uint8_t kind;
    uint8_t timer_kind;
    uint8_t muted;
    uint8_t state;
    uint8_t zone;
    int32_t mod_mask;
    int32_t hid_usage;
    uint64_t timer_id;
    int64_t delay_ms;
} DmPttAction;

typedef struct DmPttStateSnapshot {
    uint8_t state;
    uint8_t zone;
    uint8_t is_active;
    uint8_t is_dictation_started;
    uint8_t zone_changed;
} DmPttStateSnapshot;

typedef struct DmMicGateInput {
    uint8_t op;
    uint8_t streaming;
    uint8_t host_requested;
    uint8_t remote_muted;
    uint8_t granted;
    uint8_t has_token;
    uint8_t local_muted;
    int64_t live_session_gen;
    int64_t live_host_request_gen;
    int64_t control_seq;
    int64_t token_local_gen;
    int64_t token_session_gen;
    int64_t token_host_request_gen;
} DmMicGateInput;

typedef struct DmMicGateOutput {
    uint8_t host_action;
    uint8_t permission_decision;
    uint8_t has_token;
    uint8_t bool_result;
    uint8_t in_foreground;
    uint8_t capture_active;
    uint8_t local_muted;
    uint8_t permission_pending;
    uint8_t remote_muted;
    int64_t session_gen;
    int64_t host_request_gen;
    int64_t local_request_gen;
    int64_t token_local_gen;
    int64_t token_session_gen;
    int64_t token_host_request_gen;
} DmMicGateOutput;

typedef struct DmDisplayTransitionInput {
    uint8_t op;
    uint8_t is_display_page;
    uint8_t connected;
    uint8_t target_portrait;
    uint8_t has_health;
    uint8_t has_surface_gen;
    uint8_t in_foreground_with_surface;
    uint8_t waiting_for_keyframe;
    uint8_t reconnect_pending;
    uint8_t session_stage_code;
    const uint8_t* session_stage_ptr;
    size_t session_stage_len;
    int32_t current_work_mode;
    int32_t target_work_mode;
    int32_t health_work_mode;
    int64_t keyframes_rendered;
    int64_t decoder_opens;
    int64_t work_mode_ack_revision;
    int64_t now_ms;
    int64_t surface_generation;
    int64_t frames_received;
    int64_t frames_rendered;
    int64_t frames_dropped_waiting_keyframe;
    int64_t lan_unrecoverable;
    int64_t decoder_recoveries;
} DmDisplayTransitionInput;

/* NOTE: title_ptr / subtitle_ptr / readiness_label_ptr point to static UTF-8
 * slices (NOT NUL-terminated) valid for the lifetime of the process. */
typedef struct DmDisplayTransitionOutput {
    uint8_t visible;
    uint8_t reason;
    int32_t readiness_stage;
    int64_t surface_generation;
    const uint8_t* title_ptr;
    size_t title_len;
    const uint8_t* subtitle_ptr;
    size_t subtitle_len;
    const uint8_t* readiness_label_ptr;
    size_t readiness_label_len;
} DmDisplayTransitionOutput;

typedef struct DmDisplayWatchdogInput {
    int64_t now_ms;
    uint8_t is_lan_transport;
    uint8_t is_streaming;
    uint8_t in_foreground_with_surface;
    uint8_t waiting_for_keyframe;
    uint8_t reconnect_pending;
    uint8_t render_active;
    uint8_t auto_reconnect_enabled;
    uint8_t consume_reconnect_if_dead;
    uint8_t reset_reconnect_quota;
    int32_t work_mode;
    int32_t fps;
    int64_t frames_received;
    int64_t frames_dropped_waiting_keyframe;
    int64_t frames_submitted;
    int64_t frames_rendered;
    int64_t lan_unrecoverable;
    int64_t decoder_recoveries;
} DmDisplayWatchdogInput;

typedef struct DmDisplayWatchdogOutput {
    uint8_t render_dead;
    uint8_t in_local_recovery_grace;
    uint8_t can_auto_reconnect;
    uint8_t consumed_auto_reconnect;
    uint8_t healthy_quota_reset;
    int32_t auto_reconnect_attempts;
    int64_t last_render_progress_at_ms;
    int64_t last_rendered_observed;
} DmDisplayWatchdogOutput;

/* ============================================================================
 * Versioned function table
 * ============================================================================ */

typedef struct MobileCoreApi {
    uint32_t abi_version;
    uint32_t struct_size;

    float (*pressure_eval)(uint8_t mode, float gamma, float p0, float p1, float p2, float p3, float raw);

    DmPenRouter* (*pen_router_create)(void);
    void (*pen_router_destroy)(DmPenRouter* handle);
    int32_t (*pen_router_reset)(DmPenRouter* handle);
    int32_t (*pen_router_set_config)(DmPenRouter* handle, const DmPenConfig* config);
    int32_t (*pen_router_route)(DmPenRouter* handle, const DmPenRouteInput* input, DmPenRouteOutput* output);
    int32_t (*pen_compute_active_rect)(
        float canvas_width,
        float canvas_height,
        int32_t target_width_px,
        int32_t target_height_px,
        uint8_t force_proportions,
        float inset,
        DmSurfaceRect* out_rect
    );

    DmCanvasGesture* (*canvas_gesture_create)(void);
    void (*canvas_gesture_destroy)(DmCanvasGesture* handle);
    int32_t (*canvas_gesture_reset)(
        DmCanvasGesture* handle,
        uint8_t emit_cancel,
        DmGestureOutputEvent* out_buf,
        size_t out_cap,
        size_t* out_count
    );
    int32_t (*canvas_gesture_set_activation_mode)(
        DmCanvasGesture* handle,
        uint8_t mode,
        uint8_t enabled,
        uint8_t is_mac_host,
        uint8_t pen_only_mode
    );
    int32_t (*canvas_gesture_record_stylus)(
        DmCanvasGesture* handle,
        int64_t now_ms,
        float norm_x,
        float norm_y
    );
    int32_t (*canvas_gesture_process)(
        DmCanvasGesture* handle,
        const DmGestureFrameInput* frame,
        DmGestureOutputEvent* out_buf,
        size_t out_cap,
        size_t* out_count
    );

    DmVibePtt* (*vibe_ptt_create)(int64_t double_tap_gap_ms);
    void (*vibe_ptt_destroy)(DmVibePtt* handle);
    int32_t (*vibe_ptt_reset)(
        DmVibePtt* handle,
        uint8_t emit_toggle_stop,
        DmPttStateSnapshot* out_state,
        DmPttAction* out_actions,
        size_t out_cap,
        size_t* out_count
    );
    int32_t (*vibe_ptt_step)(
        DmVibePtt* handle,
        const DmPttEvent* event,
        DmPttStateSnapshot* out_state,
        DmPttAction* out_actions,
        size_t out_cap,
        size_t* out_count
    );

    DmMicGate* (*mic_gate_create)(void);
    void (*mic_gate_destroy)(DmMicGate* handle);
    int32_t (*mic_gate_reset)(DmMicGate* handle);
    int32_t (*mic_gate_step)(DmMicGate* handle, const DmMicGateInput* input, DmMicGateOutput* output);

    DmDisplayTransition* (*display_transition_create)(void);
    void (*display_transition_destroy)(DmDisplayTransition* handle);
    int32_t (*display_transition_reset)(DmDisplayTransition* handle);
    int32_t (*display_transition_step)(
        DmDisplayTransition* handle,
        const DmDisplayTransitionInput* input,
        DmDisplayTransitionOutput* output
    );

    DmDisplayWatchdog* (*display_watchdog_create)(void);
    void (*display_watchdog_destroy)(DmDisplayWatchdog* handle);
    int32_t (*display_watchdog_reset)(DmDisplayWatchdog* handle, int64_t now_ms);
    int32_t (*display_watchdog_evaluate)(
        DmDisplayWatchdog* handle,
        const DmDisplayWatchdogInput* input,
        DmDisplayWatchdogOutput* output
    );

    uint8_t* (*invoke_json)(
        const uint8_t* op,
        size_t op_len,
        const uint8_t* req,
        size_t req_len,
        size_t* out_len
    );
    void (*free_string)(uint8_t* ptr, size_t len);
} MobileCoreApi;

/* ============================================================================
 * Table accessor & direct exported symbols
 * ============================================================================ */

const MobileCoreApi* dm_mobile_core_v1(void);

float dm_mc_pressure_eval(uint8_t mode, float gamma, float p0, float p1, float p2, float p3, float raw);

DmPenRouter* dm_mc_pen_router_create(void);
void dm_mc_pen_router_destroy(DmPenRouter* handle);
int32_t dm_mc_pen_router_reset(DmPenRouter* handle);
int32_t dm_mc_pen_router_set_config(DmPenRouter* handle, const DmPenConfig* config);
int32_t dm_mc_pen_router_route(DmPenRouter* handle, const DmPenRouteInput* input, DmPenRouteOutput* output);
int32_t dm_mc_pen_compute_active_rect(
    float canvas_width,
    float canvas_height,
    int32_t target_width_px,
    int32_t target_height_px,
    uint8_t force_proportions,
    float inset,
    DmSurfaceRect* out_rect
);

DmCanvasGesture* dm_mc_canvas_gesture_create(void);
void dm_mc_canvas_gesture_destroy(DmCanvasGesture* handle);
int32_t dm_mc_canvas_gesture_reset(
    DmCanvasGesture* handle,
    uint8_t emit_cancel,
    DmGestureOutputEvent* out_buf,
    size_t out_cap,
    size_t* out_count
);
int32_t dm_mc_canvas_gesture_set_activation_mode(
    DmCanvasGesture* handle,
    uint8_t mode,
    uint8_t enabled,
    uint8_t is_mac_host,
    uint8_t pen_only_mode
);
int32_t dm_mc_canvas_gesture_record_stylus(
    DmCanvasGesture* handle,
    int64_t now_ms,
    float norm_x,
    float norm_y
);
int32_t dm_mc_canvas_gesture_process(
    DmCanvasGesture* handle,
    const DmGestureFrameInput* frame,
    DmGestureOutputEvent* out_buf,
    size_t out_cap,
    size_t* out_count
);

DmVibePtt* dm_mc_vibe_ptt_create(int64_t double_tap_gap_ms);
void dm_mc_vibe_ptt_destroy(DmVibePtt* handle);
int32_t dm_mc_vibe_ptt_reset(
    DmVibePtt* handle,
    uint8_t emit_toggle_stop,
    DmPttStateSnapshot* out_state,
    DmPttAction* out_actions,
    size_t out_cap,
    size_t* out_count
);
int32_t dm_mc_vibe_ptt_step(
    DmVibePtt* handle,
    const DmPttEvent* event,
    DmPttStateSnapshot* out_state,
    DmPttAction* out_actions,
    size_t out_cap,
    size_t* out_count
);

DmMicGate* dm_mc_mic_gate_create(void);
void dm_mc_mic_gate_destroy(DmMicGate* handle);
int32_t dm_mc_mic_gate_reset(DmMicGate* handle);
int32_t dm_mc_mic_gate_step(DmMicGate* handle, const DmMicGateInput* input, DmMicGateOutput* output);

DmDisplayTransition* dm_mc_display_transition_create(void);
void dm_mc_display_transition_destroy(DmDisplayTransition* handle);
int32_t dm_mc_display_transition_reset(DmDisplayTransition* handle);
int32_t dm_mc_display_transition_step(
    DmDisplayTransition* handle,
    const DmDisplayTransitionInput* input,
    DmDisplayTransitionOutput* output
);

DmDisplayWatchdog* dm_mc_display_watchdog_create(void);
void dm_mc_display_watchdog_destroy(DmDisplayWatchdog* handle);
int32_t dm_mc_display_watchdog_reset(DmDisplayWatchdog* handle, int64_t now_ms);
int32_t dm_mc_display_watchdog_evaluate(
    DmDisplayWatchdog* handle,
    const DmDisplayWatchdogInput* input,
    DmDisplayWatchdogOutput* output
);

uint8_t* dm_mc_invoke_json(
    const uint8_t* op,
    size_t op_len,
    const uint8_t* req,
    size_t req_len,
    size_t* out_len
);
void dm_mc_free_string(uint8_t* ptr, size_t len);

#ifdef __cplusplus
}
#endif

#endif /* DESKMATE_MOBILE_CORE_ABI_H */
