#pragma once

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* ============================================================================
 * ABI version
 * ============================================================================ */

#define DM_DESKTOP_CORE_ABI_VERSION 1u

/** Returns the compiled desktop-core C-ABI version number. */
uint32_t dm_desktop_core_abi_version(void);

/* ============================================================================
 * Window Snapback Planner (dm_snapback_*)
 * ============================================================================ */

#define DM_SNAPBACK_MAX_WINDOWS_PER_DEVICE 32u
#define DM_SNAPBACK_EMPTY_CLEAR_CONFIRMATIONS 2u
#define DM_SNAPBACK_MIN_CLAMP_WIDTH 200.0
#define DM_SNAPBACK_MIN_CLAMP_HEIGHT 150.0

#define DM_SNAPBACK_ACTION_IGNORE 0
#define DM_SNAPBACK_ACTION_STORE_NON_EMPTY 1
#define DM_SNAPBACK_ACTION_CLEAR_SNAPSHOT 2

typedef struct DmSnapbackRect {
    double x;
    double y;
    double width;
    double height;
} DmSnapbackRect;

typedef struct DmSavedWindow {
    const uint8_t* app_id_ptr;
    size_t app_id_len;
    const uint8_t* title_ptr;
    size_t title_len;
    uint64_t window_handle;
    double rel_x;
    double rel_y;
    double rel_w;
    double rel_h;
    uint8_t was_zoomed;
} DmSavedWindow;

typedef struct DmLiveWindow {
    uint64_t candidate_id;
    uint64_t window_handle;
    const uint8_t* app_id_ptr;
    size_t app_id_len;
    const uint8_t* title_ptr;
    size_t title_len;
    uint8_t on_target_display;
} DmLiveWindow;

typedef struct DmSnapbackMove {
    uint32_t candidate_index;
    uint32_t match_tier;
    uint64_t candidate_id;
    uint64_t window_handle;
    DmSnapbackRect target_frame;
    uint8_t was_zoomed;
} DmSnapbackMove;

/**
 * Normalizes an application identifier or executable path:
 * strips any directory prefix up to the last '/' or '\\', trims ASCII
 * whitespace, and lowercases ASCII characters.
 *
 * Returns the full normalized byte length. Writes up to `out_cap` bytes
 * into `out_ptr` when `out_ptr != NULL`.
 */
size_t dm_snapback_normalize_app_id(
    const uint8_t* in_ptr,
    size_t in_len,
    uint8_t* out_ptr,
    size_t out_cap
);

/**
 * Normalizes a window frame into work-area-relative coordinates.
 *
 * Returns 1 when inputs are valid and outputs were written, 0 otherwise.
 * When `infer_zoomed_if_unset != 0`, sets `*out_was_zoomed = 1` when
 * `rel_w >= 0.98 && rel_h >= 0.98` (otherwise 0). When
 * `infer_zoomed_if_unset == 0`, clamps `rel_w` and `rel_h` to >= 0.01 and
 * sets `*out_was_zoomed = 0`.
 */
int32_t dm_snapback_normalize_window(
    DmSnapbackRect frame,
    DmSnapbackRect work_area,
    double min_dim,
    int32_t infer_zoomed_if_unset,
    double* out_rel_x,
    double* out_rel_y,
    double* out_rel_w,
    double* out_rel_h,
    uint8_t* out_was_zoomed
);

/**
 * Computes a clamped target frame inside `work_area` from normalized relative
 * coordinates. Non-finite inputs default to (0.05, 0.05, 0.6, 0.6).
 * When `was_zoomed != 0 && snap_zoomed_to_work_area != 0`, returns `work_area`.
 */
DmSnapbackRect dm_snapback_restore_rect(
    double rel_x,
    double rel_y,
    double rel_w,
    double rel_h,
    uint8_t was_zoomed,
    uint8_t snap_zoomed_to_work_area,
    DmSnapbackRect work_area
);

/**
 * Plans one-to-one window snapback moves using the 4-tier matching strategy:
 *   Tier 1: non-zero window_handle + normalized app_id
 *   Tier 2: normalized app_id + trimmed case-insensitive exact title
 *   Tier 3: normalized app_id + prefix/substring/common-prefix (>= 6 bytes)
 *   Tier 4: sole remaining unmatched window for the same app_id
 *
 * Candidates with `on_target_display != 0` still claim their matching saved
 * entry without emitting a move.
 *
 * Returns the total number of planned moves. Writes up to `out_cap` moves into
 * `out_moves` when `out_moves != NULL`.
 */
size_t dm_snapback_plan_moves(
    const DmSavedWindow* saved,
    size_t saved_len,
    const DmLiveWindow* candidates,
    size_t cand_len,
    DmSnapbackRect target_work_area,
    uint8_t snap_zoomed_to_work_area,
    DmSnapbackMove* out_moves,
    size_t out_cap
);

/**
 * Computes the next snapshot store action given sampling state and updates
 * `*consecutive_empty_io` in place when appropriate.
 *
 * Returns:
 *   DM_SNAPBACK_ACTION_IGNORE (0)
 *   DM_SNAPBACK_ACTION_STORE_NON_EMPTY (1)
 *   DM_SNAPBACK_ACTION_CLEAR_SNAPSHOT (2)
 */
int32_t dm_snapback_next_empty_action(
    uint8_t has_existing,
    uint8_t is_empty,
    uint8_t display_online_and_active,
    uint8_t allow_empty_clear,
    uint32_t* consecutive_empty_io
);

/* ============================================================================
 * Display Topology Solver (dm_topology_*)
 * ============================================================================ */

#define DM_TOPO_GHOST_DISPLAY_ID 0xFFFFFFFEu

#define DM_TOPO_CARDINAL_RIGHT 0
#define DM_TOPO_CARDINAL_LEFT 1
#define DM_TOPO_CARDINAL_TOP 2
#define DM_TOPO_CARDINAL_BOTTOM 3

#define DM_TOPO_ANCHOR_KEY_MAX 256u

typedef struct DmTopologyItem {
    uint32_t id;
    double x;
    double y;
    double width;
    double height;
    uint8_t is_primary;
    uint8_t is_virtual;
    uint8_t is_deskmate_virtual;
    uint8_t is_ghost_preview;
    const uint8_t* anchor_key_ptr;
    size_t anchor_key_len;
} DmTopologyItem;

typedef struct DmTopologyPos {
    uint32_t id;
    double x;
    double y;
} DmTopologyPos;

typedef struct DmTopologyGuideLine {
    uint8_t is_horizontal;
    double pos;
    double start;
    double end;
} DmTopologyGuideLine;

typedef struct DmTopologyViewport {
    double scale;
    double origin_x;
    double origin_y;
    double offset_x;
    double offset_y;
} DmTopologyViewport;

typedef struct DmSavedPlacement {
    uint8_t anchor_key[DM_TOPO_ANCHOR_KEY_MAX];
    size_t anchor_key_len;
    double offset_x;
    double offset_y;
    double anchor_width;
    double anchor_height;
    double target_width;
    double target_height;
    int32_t cardinal_fallback;
} DmSavedPlacement;

typedef struct DmPlacementRequest {
    uint32_t id;
    double width;
    double height;
    int32_t fallback_cardinal;
    uint8_t has_saved_placement;
    DmSavedPlacement saved_placement;
} DmPlacementRequest;

/** Computes the fit-to-canvas viewport transform for a display topology. */
DmTopologyViewport dm_topology_compute_viewport(
    const DmTopologyItem* items,
    size_t len,
    double canvas_w,
    double canvas_h,
    double padding
);

/**
 * Translates all items so the first primary display (or first item if none is
 * primary) sits at (0, 0). Returns `len` and writes up to `out_cap` positions.
 */
size_t dm_topology_normalize_primary_origin(
    const DmTopologyItem* items,
    size_t len,
    DmTopologyPos* out_pos,
    size_t out_cap
);

/** Returns the cardinal position code (DM_TOPO_CARDINAL_*) of `target` relative to `primary`. */
int32_t dm_topology_infer_cardinal(
    DmTopologyItem primary,
    DmTopologyItem target
);

/**
 * Snaps a dragged display to adjacent edges or swaps it with another display
 * if its center enters the central 60% of the target display.
 *
 * Returns 1 if a swap occurred, 0 otherwise. Writes final positions to
 * `out_pos` (up to `pos_cap`), alignment guides to `out_guides` (up to
 * `guides_cap`), and the full guide count to `*out_guides_len` if non-NULL.
 */
uint8_t dm_topology_snap_dragged(
    const DmTopologyItem* items,
    size_t len,
    uint32_t dragged_id,
    double cand_x,
    double cand_y,
    double snap_tol,
    DmTopologyPos* out_pos,
    size_t pos_cap,
    DmTopologyGuideLine* out_guides,
    size_t guides_cap,
    size_t* out_guides_len
);

/**
 * Snaps a rigid group of displays by `(delta_x, delta_y)` using per-member
 * collision checking against non-group displays.
 *
 * Returns 1 if a swap occurred (single-item delegation), 0 otherwise.
 */
uint8_t dm_topology_snap_group(
    const DmTopologyItem* items,
    size_t len,
    const uint32_t* dragged_ids,
    size_t dragged_len,
    double delta_x,
    double delta_y,
    double snap_tol,
    DmTopologyPos* out_pos,
    size_t pos_cap,
    DmTopologyGuideLine* out_guides,
    size_t guides_cap,
    size_t* out_guides_len
);

/**
 * Captures `target_id`'s anchor-relative placement. Prefers non-DeskMate-virtual,
 * non-ghost anchors with maximum shared edge length (+ primary bonus), falling
 * back to nearest center.
 *
 * Returns 1 if captured into `*out_placement`, 0 otherwise.
 */
uint8_t dm_topology_capture_placement(
    const DmTopologyItem* items,
    size_t len,
    uint32_t target_id,
    DmSavedPlacement* out_placement
);

/**
 * Resolves non-overlapping, edge-snapped origins for virtual displays against
 * `fixed`. Returns total resolved count and writes up to `out_cap` positions.
 */
size_t dm_topology_resolve_virtual_placements(
    const DmTopologyItem* fixed,
    size_t fixed_len,
    const DmPlacementRequest* reqs,
    size_t req_len,
    DmTopologyPos* out_pos,
    size_t out_cap
);

/* ============================================================================
 * Multi-Finger Gesture Router (dm_gesture_*)
 * ============================================================================ */

#define DM_GESTURE_MODE_THREE_OR_FOUR 0
#define DM_GESTURE_MODE_THREE_ONLY 1
#define DM_GESTURE_MODE_FOUR_ONLY 2

#define DM_GESTURE_DIR_NONE 0
#define DM_GESTURE_DIR_UP 1
#define DM_GESTURE_DIR_DOWN 2
#define DM_GESTURE_DIR_LEFT 3
#define DM_GESTURE_DIR_RIGHT 4

#define DM_GESTURE_ACTION_NONE 0
#define DM_GESTURE_ACTION_PENDING 1
#define DM_GESTURE_ACTION_COOLDOWN 2
#define DM_GESTURE_ACTION_THREE_FINGER_DRAG_BEGIN 3
#define DM_GESTURE_ACTION_THREE_FINGER_DRAG_MOVE 4
#define DM_GESTURE_ACTION_THREE_FINGER_DRAG_END 5
#define DM_GESTURE_ACTION_SHORTCUT 6
#define DM_GESTURE_ACTION_THREE_FINGER_TAP 7

#define DM_GESTURE_SHORTCUT_NONE 0
#define DM_GESTURE_SHORTCUT_OVERVIEW 1
#define DM_GESTURE_SHORTCUT_EXPOSE_OR_DESKTOP 2
#define DM_GESTURE_SHORTCUT_PREV_WORKSPACE 3
#define DM_GESTURE_SHORTCUT_NEXT_WORKSPACE 4
#define DM_GESTURE_SHORTCUT_ALT_TAB_NEXT 5
#define DM_GESTURE_SHORTCUT_ALT_TAB_PREV 6

typedef struct DmMultiFingerRouter DmMultiFingerRouter;

typedef struct DmGestureConfig {
    int32_t mode;
    uint8_t enable_three_finger_drag;
    uint8_t implicit_three_finger_drag_in_four_mode;
    uint8_t three_finger_alt_tab;
    uint8_t use_physical_mm;
    uint8_t invert_horizontal_swipe;
    uint8_t stabilize_three_finger_swipes;
    uint8_t reject_four_finger_into_cooldown;
    uint8_t enable_three_finger_tap;
    uint64_t stabilization_window_us;
    double norm_swipe_threshold;
    double norm_drag_start_threshold;
    double norm_axis_dominance_ratio;
    double mm_vertical_threshold;
    double mm_horizontal_threshold;
    double mm_drag_start_threshold;
} DmGestureConfig;

typedef struct DmGestureTouchEvent {
    int32_t contact_count;
    uint8_t allow_three_finger_drag;
    uint8_t suppressed;
    uint8_t _reserved[2];
    double centroid_x;
    double centroid_y;
    double width_mm;
    double height_mm;
    uint64_t timestamp_us;
} DmGestureTouchEvent;

typedef struct DmGestureAction {
    int32_t kind;
    int32_t direction;
    int32_t shortcut;
    int32_t finger_count;
    double drag_dx_norm;
    double drag_dy_norm;
    double drag_dx_mm;
    double drag_dy_mm;
    double dt_s;
    uint8_t entered_cooldown;
    uint8_t _reserved[7];
} DmGestureAction;

DmGestureConfig dm_gesture_config_default(void);

void dm_gesture_resolve_mac_auto(
    uint8_t three_finger_drag,
    int32_t three_finger_vert_swipe,
    int32_t four_finger_vert_swipe,
    int32_t three_finger_horiz_swipe,
    int32_t four_finger_horiz_swipe,
    int32_t* out_mode,
    uint8_t* out_three_finger_drag
);

DmMultiFingerRouter* dm_gesture_router_create(const DmGestureConfig* cfg);
void dm_gesture_router_destroy(DmMultiFingerRouter* router);
void dm_gesture_router_set_config(DmMultiFingerRouter* router, const DmGestureConfig* cfg);
uint8_t dm_gesture_router_reset(DmMultiFingerRouter* router);
uint8_t dm_gesture_router_should_intercept(const DmMultiFingerRouter* router, int32_t finger_count);
uint8_t dm_gesture_router_is_active(const DmMultiFingerRouter* router);
uint8_t dm_gesture_router_is_dragging(const DmMultiFingerRouter* router);
uint8_t dm_gesture_router_is_cooldown(const DmMultiFingerRouter* router);

size_t dm_gesture_router_process_event(
    DmMultiFingerRouter* router,
    const DmGestureTouchEvent* ev,
    DmGestureAction* out_actions,
    size_t out_cap
);

size_t dm_gesture_router_end_or_drop(
    DmMultiFingerRouter* router,
    int32_t remaining_fingers,
    DmGestureAction* out_actions,
    size_t out_cap
);

/* ============================================================================
 * Trackpad Physics Engine (dm_trackpad_*)
 * ============================================================================ */

#define DM_TP_TOUCH_DOWN 0
#define DM_TP_TOUCH_MOVE 1
#define DM_TP_TOUCH_UP 2
#define DM_TP_TOUCH_CANCEL 3

#define DM_TP_FLAG_MULTI_TOUCH_FRAME (1u << 0)
#define DM_TP_FLAG_FRAME_COMMIT (1u << 1)
#define DM_TP_FLAG_PHYSICAL_BUTTON (1u << 2)
#define DM_TP_FLAG_HAS_CONTACT_COUNT (1u << 3)
#define DM_TP_FLAG_CONTACT_COUNT_SHIFT 8u
#define DM_TP_FLAG_CONTACT_COUNT_MASK (0x0Fu << 8)

#define DM_SCROLL_PHASE_NONE 0
#define DM_SCROLL_PHASE_BEGAN 1
#define DM_SCROLL_PHASE_CHANGED 2
#define DM_SCROLL_PHASE_ENDED 3
#define DM_SCROLL_PHASE_CANCELLED 4

#define DM_MOMENTUM_PHASE_NONE 0
#define DM_MOMENTUM_PHASE_BEGAN 1
#define DM_MOMENTUM_PHASE_CHANGED 2
#define DM_MOMENTUM_PHASE_ENDED 3

#define DM_TP_ACTION_NONE 0
#define DM_TP_ACTION_MOVE 1
#define DM_TP_ACTION_LEFT_DOWN 2
#define DM_TP_ACTION_LEFT_UP 3
#define DM_TP_ACTION_RIGHT_CLICK 4
#define DM_TP_ACTION_RIGHT_DOWN 5
#define DM_TP_ACTION_RIGHT_UP 6
#define DM_TP_ACTION_SCROLL 7
#define DM_TP_ACTION_PINCH_ZOOM 8
#define DM_TP_ACTION_PINCH_BEGIN 9
#define DM_TP_ACTION_PINCH_END 10
#define DM_TP_ACTION_THREE_FINGER_SWIPE 11
#define DM_TP_ACTION_FOUR_FINGER_SWIPE 12
#define DM_TP_ACTION_CANCEL_DRAG 13
#define DM_TP_ACTION_RELEASE_ALL 14
#define DM_TP_ACTION_MIDDLE_CLICK 15

typedef struct DmTrackpadEngine DmTrackpadEngine;

typedef struct DmTrackpadConfig {
    double width_mm;
    double height_mm;
    double one_euro_min_cutoff;
    double one_euro_beta;
    double one_euro_d_cutoff;
    double base_counts_per_mm;
    double pointer_speed_multiplier;
    double host_pointer_speed_gain;
    double scroll_speed_multiplier;
    double scroll_units_per_mm;
    double momentum_start_threshold;
    double momentum_stop_threshold;
    double momentum_decay_per_step;
    double pinch_step_mm;
    uint8_t invert_scroll_x;
    uint8_t enable_hold_drag;
    uint8_t suppress_tap_and_system_gestures;
    uint8_t _reserved[5];
    DmGestureConfig gesture_config;
} DmTrackpadConfig;

typedef struct DmTrackpadTouchInput {
    int32_t kind;
    int32_t pointer_id;
    uint32_t flags;
    uint32_t scroll_speed_milli;
    float norm_x;
    float norm_y;
    float aspect_ratio;
    float pointer_speed_override;
    uint64_t client_timestamp_us;
    uint64_t host_timestamp_us;
} DmTrackpadTouchInput;

typedef struct DmTrackpadAction {
    int32_t kind;
    int32_t dx;
    int32_t dy;
    int32_t scroll_phase;
    int32_t momentum_phase;
    int32_t direction;
    int32_t shortcut;
    uint8_t dragging;
    uint8_t _reserved[3];
    double dx_f;
    double dy_f;
    double pinch_delta_f;
} DmTrackpadAction;

DmTrackpadConfig dm_trackpad_config_default(void);
double dm_trackpad_pointer_gain_for_speed(double speed_mm_s);

DmTrackpadEngine* dm_trackpad_create(const DmTrackpadConfig* cfg);
void dm_trackpad_destroy(DmTrackpadEngine* engine);
void dm_trackpad_set_config(DmTrackpadEngine* engine, const DmTrackpadConfig* cfg);
void dm_trackpad_set_gesture_config(DmTrackpadEngine* engine, const DmGestureConfig* cfg);

size_t dm_trackpad_reset(
    DmTrackpadEngine* engine,
    DmTrackpadAction* out_actions,
    size_t out_cap
);

size_t dm_trackpad_process_touch(
    DmTrackpadEngine* engine,
    const DmTrackpadTouchInput* input,
    DmTrackpadAction* out_actions,
    size_t out_cap
);

size_t dm_trackpad_tick_momentum(
    DmTrackpadEngine* engine,
    uint64_t now_us,
    DmTrackpadAction* out_actions,
    size_t out_cap
);

uint8_t dm_trackpad_is_momentum_active(const DmTrackpadEngine* engine);
uint8_t dm_trackpad_has_pending_timers(const DmTrackpadEngine* engine);
uint8_t dm_trackpad_has_active_state(const DmTrackpadEngine* engine);

#ifdef __cplusplus
}
#endif
