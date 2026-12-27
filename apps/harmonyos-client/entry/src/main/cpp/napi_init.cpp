#include "ace/xcomponent/native_interface_xcomponent.h"
#include "deskmate_ohos_runtime.h"
#include "napi/native_api.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <memory>
#include <mutex>
#include <string>
#include <tuple>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <vector>

#undef LOG_DOMAIN
#undef LOG_TAG
#define LOG_DOMAIN 0x3210
#define LOG_TAG "DeskMateSurface"

#include <hilog/log.h>

#include "deskmate_mobile_core_abi.h"
extern "C" bool dm_ohos_rs_set_expected_frame_rate(
    OH_NativeXComponent *component, std::int32_t hz, std::int32_t *result);

namespace {

// Wire protocol constants (mirror deskmate_protocol::protocol; no C++ core headers).
constexpr std::uint8_t kInputKindTouchDown = 1;
constexpr std::uint8_t kInputKindTouchMove = 2;
constexpr std::uint8_t kInputKindTouchUp = 3;
constexpr std::uint8_t kInputKindTouchCancel = 4;
constexpr std::uint8_t kPenPhaseHoverEnter = 1;
constexpr std::uint8_t kPenPhaseHoverMove = 2;
constexpr std::uint8_t kPenPhaseDown = 4;
constexpr std::uint8_t kPenPhaseMove = 5;
constexpr std::uint16_t kInputFlagPrimaryButton = 0x0001;
constexpr std::uint16_t kInputFlagMultiTouchFrame = 0x0002;
constexpr std::uint16_t kInputFlagFrameCommit = 0x0004;
constexpr std::uint16_t kInputFlagContactCountShift = 8;
constexpr std::size_t kMaxTextInputBytes = 4000;

std::mutex g_runtime_mutex;
void *g_runtime = nullptr;

void *EnsureRuntime()
{
    std::lock_guard lock(g_runtime_mutex);
    if (g_runtime == nullptr) {
        g_runtime = dm_ohos_runtime_create();
    }
    return g_runtime;
}

// Invokes a Rust write_utf8_to_buf-style function into an exact std::string buffer.
template <typename FillFn>
std::string ReadRustUtf8(FillFn &&fill)
{
    const std::size_t len = fill(nullptr, 0);
    std::vector<char> buf(len + 1, '\0');
    const std::size_t written = fill(buf.data(), buf.size());
    return std::string(buf.data(), std::min(written, buf.size() - 1));
}

std::string SnapshotJsonString()
{
    return ReadRustUtf8([](char *buf, std::size_t cap) {
        return dm_ohos_rt_snapshot_json(EnsureRuntime(), buf, cap);
    });
}

std::string TouchBarStateJsonString()
{
    return ReadRustUtf8([](char *buf, std::size_t cap) {
        return dm_ohos_rt_touchbar_state_json(EnsureRuntime(), buf, cap);
    });
}

std::string TakeClipboardTextString()
{
    return ReadRustUtf8([](char *buf, std::size_t cap) {
        return dm_ohos_rt_take_clipboard_text(EnsureRuntime(), buf, cap);
    });
}

std::mutex g_surface_mutex;
std::string g_surface_key;
OH_NativeXComponent *g_xcomponent = nullptr;
std::atomic<int> g_expected_refresh_hz{120};
int g_last_applied_refresh_hz = 0;

void ApplyExpectedFrameRateLocked(OH_NativeXComponent *component, int hz,
                                  bool force)
{
#if defined(__OHOS__)
    if (component == nullptr || g_surface_key.empty()) {
        return;
    }
    const int clamped = std::clamp(hz, 60, 120);
    if (!force && clamped == g_last_applied_refresh_hz) {
        return;
    }
    g_last_applied_refresh_hz = clamped;
    std::int32_t rc = 0;
    if (!dm_ohos_rs_set_expected_frame_rate(component, clamped, &rc)) {
        return;
    }
    OH_LOG_INFO(LOG_APP,
                "expected frame rate range set to %{public}d Hz result=%{public}d",
                clamped, rc);
#else
    (void)component;
    (void)hz;
    (void)force;
#endif
}

void ApplyExpectedFrameRate(int hz, bool force)
{
    const int clamped = std::clamp(hz, 60, 120);
    g_expected_refresh_hz.store(clamped, std::memory_order_release);
    std::lock_guard lock(g_surface_mutex);
    ApplyExpectedFrameRateLocked(g_xcomponent, clamped, force);
}

std::string SurfaceKey(void *window)
{
    return window == nullptr
               ? std::string()
               : std::to_string(reinterpret_cast<std::uintptr_t>(window));
}

bool UpdateSurface(OH_NativeXComponent *component, void *window)
{
    const std::string key = SurfaceKey(window);
    if (key.empty()) {
        OH_LOG_ERROR(LOG_APP, "surface callback carried a null window");
        return false;
    }
    void *runtime = EnsureRuntime();
    if (runtime == nullptr) {
        return false;
    }
    std::lock_guard lock(g_surface_mutex);
    uint64_t surf_w = 0;
    uint64_t surf_h = 0;
    if (component != nullptr) {
        (void)OH_NativeXComponent_GetXComponentSize(component, window, &surf_w, &surf_h);
    }
    if (key == g_surface_key) {
        if (component != nullptr) {
            g_xcomponent = component;
        }
        if (surf_w > 0 && surf_h > 0) {
            dm_ohos_rt_set_viewport(runtime, static_cast<std::uint32_t>(surf_w),
                                    static_cast<std::uint32_t>(surf_h));
        }
        ApplyExpectedFrameRateLocked(
            g_xcomponent,
            g_expected_refresh_hz.load(std::memory_order_acquire),
            /*force=*/true);
        return true;
    }
    OH_LOG_INFO(LOG_APP, "surface created key=%{public}s", key.c_str());
    if (!g_surface_key.empty()) {
        dm_ohos_rt_set_surface(runtime, nullptr);
        g_surface_key.clear();
        g_xcomponent = nullptr;
        g_last_applied_refresh_hz = 0;
    }
    dm_ohos_rt_set_surface(runtime, window);
    if (surf_w > 0 && surf_h > 0) {
        dm_ohos_rt_set_viewport(runtime, static_cast<std::uint32_t>(surf_w),
                                static_cast<std::uint32_t>(surf_h));
    }
    g_surface_key = key;
    g_xcomponent = component;
    g_last_applied_refresh_hz = 0;
    ApplyExpectedFrameRateLocked(
        g_xcomponent,
        g_expected_refresh_hz.load(std::memory_order_acquire),
        /*force=*/true);
    OH_LOG_INFO(LOG_APP, "surface attached key=%{public}s", key.c_str());
    return true;
}

void RemoveSurface(void *window)
{
    const std::string key = SurfaceKey(window);
    std::lock_guard lock(g_surface_mutex);
    if (key.empty() || key != g_surface_key) {
        return;
    }
    OH_LOG_INFO(LOG_APP, "surface destroyed key=%{public}s", key.c_str());
    g_surface_key.clear();
    g_xcomponent = nullptr;
    g_last_applied_refresh_hz = 0;
    void *runtime = EnsureRuntime();
    if (runtime != nullptr) {
        dm_ohos_rt_set_surface(runtime, nullptr);
    }
}

struct QueuedNativeTouch {
    std::uint8_t kind{0};
    std::uint8_t slot{0};
    std::uint16_t flags{0};
    float x{0.0F};
    float y{0.0F};
    float dx{0.0F};
    float dy{0.0F};
};

struct NativeTouchTracker {
    bool enabled{false};
    bool multi_finger_suppressed{false};
    std::uint64_t width{0};
    std::uint64_t height{0};
    std::unordered_map<std::int32_t, std::uint8_t> slots;
    std::unordered_map<std::uint8_t, std::pair<float, float>> positions;
    int primary_slot{-1};
    int log_budget{12};
};

std::mutex g_touch_mutex;
NativeTouchTracker g_touch_tracker;
std::atomic<std::uint32_t> g_display_trackpad_tuning{0};
std::atomic<bool> g_pen_active{false};
std::atomic<bool> g_pen_tip_down{false};
std::atomic<std::int64_t> g_pen_suppress_touch_until_ns{0};
std::atomic<bool> g_display_gesture_gate{false};
std::atomic<bool> g_three_finger_gesture_enabled{true};
std::atomic<bool> g_four_finger_mission_control_enabled{true};

std::int64_t MonotonicNowNs()
{
    return std::chrono::duration_cast<std::chrono::nanoseconds>(
               std::chrono::steady_clock::now().time_since_epoch())
        .count();
}

void OnSurfaceCreated(OH_NativeXComponent *component, void *window)
{
    OH_LOG_INFO(LOG_APP, "OnSurfaceCreated");
    (void)UpdateSurface(component, window);
    uint64_t width = 0;
    uint64_t height = 0;
    if (component != nullptr && window != nullptr &&
        OH_NativeXComponent_GetXComponentSize(component, window, &width, &height) ==
            OH_NATIVEXCOMPONENT_RESULT_SUCCESS &&
        width > 0 && height > 0) {
        std::lock_guard lock(g_touch_mutex);
        g_touch_tracker.width = width;
        g_touch_tracker.height = height;
    }
}

void OnSurfaceChanged(OH_NativeXComponent *component, void *window)
{
    OH_LOG_INFO(LOG_APP, "OnSurfaceChanged");
    (void)UpdateSurface(component, window);
    uint64_t width = 0;
    uint64_t height = 0;
    if (component != nullptr && window != nullptr &&
        OH_NativeXComponent_GetXComponentSize(component, window, &width, &height) ==
            OH_NATIVEXCOMPONENT_RESULT_SUCCESS &&
        width > 0 && height > 0) {
        std::lock_guard lock(g_touch_mutex);
        g_touch_tracker.width = width;
        g_touch_tracker.height = height;
    }
}

float ClampUnit(float value)
{
    if (!std::isfinite(value)) {
        return 0.0F;
    }
    return std::min(1.0F, std::max(0.0F, value));
}

int AllocateNativeSlotLocked(std::int32_t touch_id)
{
    if (const auto existing = g_touch_tracker.slots.find(touch_id);
        existing != g_touch_tracker.slots.end()) {
        return existing->second;
    }
    bool used[OH_NATIVE_XCOMPONENT_MAX_TOUCH_POINTS_NUMBER] = {};
    for (const auto &entry : g_touch_tracker.slots) {
        if (entry.second < OH_NATIVE_XCOMPONENT_MAX_TOUCH_POINTS_NUMBER) {
            used[entry.second] = true;
        }
    }
    for (std::uint8_t slot = 0;
         slot < OH_NATIVE_XCOMPONENT_MAX_TOUCH_POINTS_NUMBER; ++slot) {
        if (!used[slot]) {
            g_touch_tracker.slots[touch_id] = slot;
            return slot;
        }
    }
    return -1;
}

std::vector<QueuedNativeTouch> BuildReleaseAllTouchesLocked(bool cancel)
{
    std::vector<QueuedNativeTouch> packets;
    const std::uint8_t kind = static_cast<std::uint8_t>(
        cancel ? kInputKindTouchCancel : kInputKindTouchUp);
    for (const auto &entry : g_touch_tracker.slots) {
        const std::uint8_t slot = entry.second;
        float x = 0.5F;
        float y = 0.5F;
        if (const auto pos = g_touch_tracker.positions.find(slot);
            pos != g_touch_tracker.positions.end()) {
            x = pos->second.first;
            y = pos->second.second;
        }
        packets.push_back(QueuedNativeTouch{kind, slot, 0, x, y, 0.0F, 0.0F});
    }
    g_touch_tracker.slots.clear();
    g_touch_tracker.positions.clear();
    g_touch_tracker.primary_slot = -1;
    for (std::size_t i = 0; i < packets.size(); ++i) {
        std::uint16_t flags = kInputFlagMultiTouchFrame;
        if (i + 1 == packets.size()) {
            flags = static_cast<std::uint16_t>(
                flags | kInputFlagFrameCommit);
        }
        packets[i].flags = flags;
    }
    return packets;
}

void FlushNativeTouchPackets(const std::vector<QueuedNativeTouch> &packets)
{
    void *runtime = EnsureRuntime();
    if (runtime == nullptr) {
        return;
    }
    const std::uint32_t tuning =
        g_display_trackpad_tuning.load(std::memory_order_relaxed);
    for (const auto &pkt : packets) {
        (void)dm_ohos_rt_send_input(runtime, pkt.kind, pkt.slot, pkt.flags,
                                    pkt.x, pkt.y, pkt.dx, pkt.dy, tuning);
    }
}

void ReleaseActiveNativeTouchesIfNeeded()
{
    std::vector<QueuedNativeTouch> release;
    {
        std::lock_guard lock(g_touch_mutex);
        if (!g_touch_tracker.slots.empty()) {
            release = BuildReleaseAllTouchesLocked(true);
        }
    }
    if (!release.empty()) {
        FlushNativeTouchPackets(release);
    }
}

void OnSurfaceDestroyed(OH_NativeXComponent *, void *window)
{
    OH_LOG_INFO(LOG_APP, "OnSurfaceDestroyed");
    std::vector<QueuedNativeTouch> release;
    {
        std::lock_guard lock(g_touch_mutex);
        release = BuildReleaseAllTouchesLocked(true);
        g_touch_tracker.multi_finger_suppressed = false;
        g_touch_tracker.width = 0;
        g_touch_tracker.height = 0;
    }
    FlushNativeTouchPackets(release);
    RemoveSurface(window);
}

void DispatchTouchEvent(OH_NativeXComponent *component, void *window)
{
    if (component == nullptr || window == nullptr) {
        return;
    }
    OH_NativeXComponent_TouchEvent event{};
    if (OH_NativeXComponent_GetTouchEvent(component, window, &event) !=
        OH_NATIVEXCOMPONENT_RESULT_SUCCESS) {
        return;
    }
    // When the ArkTS CanvasGestureRecognizer owns display touch (stylus window active
    // or "always" gesture mode enabled), C++ XComponent forwarding yields cleanly to
    // avoid duplicate touch streams while keeping any active slots released.
    if (g_display_gesture_gate.load(std::memory_order_acquire)) {
        ReleaseActiveNativeTouchesIfNeeded();
        return;
    }

    // Stylus events are handled in ArkTS PenInputRouter (with pressure/tilt/hover).
    // Reject finger/palm touches during pen tipDown; during hover or 450ms post-pen
    // window, block single-finger palm contacts while permitting multi-finger gestures.
    // Scan every touch point (not just index 0) so co-existing palm + pen never misroutes.
    const std::uint32_t raw_count = std::min<std::uint32_t>(
        event.numPoints, OH_NATIVE_XCOMPONENT_MAX_TOUCH_POINTS_NUMBER);
    std::array<bool, OH_NATIVE_XCOMPONENT_MAX_TOUCH_POINTS_NUMBER> is_stylus_point{};
    std::uint32_t non_stylus_count = 0;
    bool has_stylus_point = false;
    if (raw_count > 0) {
        for (std::uint32_t i = 0; i < raw_count; ++i) {
            OH_NativeXComponent_TouchPointToolType pt_tool = OH_NATIVEXCOMPONENT_TOOL_TYPE_UNKNOWN;
            const bool is_pen =
                OH_NativeXComponent_GetTouchPointToolType(component, i, &pt_tool) ==
                    OH_NATIVEXCOMPONENT_RESULT_SUCCESS &&
                (pt_tool == OH_NATIVEXCOMPONENT_TOOL_TYPE_PEN ||
                 pt_tool == OH_NATIVEXCOMPONENT_TOOL_TYPE_RUBBER);
            is_stylus_point[i] = is_pen;
            if (is_pen) {
                has_stylus_point = true;
                if (event.touchPoints[i].id == event.id) {
                    return;
                }
            } else {
                ++non_stylus_count;
            }
        }
        if (has_stylus_point && non_stylus_count == 0) {
            return;
        }
    } else {
        OH_NativeXComponent_TouchPointToolType tool_type = OH_NATIVEXCOMPONENT_TOOL_TYPE_UNKNOWN;
        if (OH_NativeXComponent_GetTouchPointToolType(component, 0, &tool_type) ==
                OH_NATIVEXCOMPONENT_RESULT_SUCCESS &&
            (tool_type == OH_NATIVEXCOMPONENT_TOOL_TYPE_PEN ||
             tool_type == OH_NATIVEXCOMPONENT_TOOL_TYPE_RUBBER)) {
            return;
        }
        non_stylus_count = 1U;
    }
    if (g_pen_tip_down.load(std::memory_order_acquire) || has_stylus_point) {
        return;
    }
    if (non_stylus_count <= 1U &&
        (g_pen_active.load(std::memory_order_acquire) ||
         MonotonicNowNs() < g_pen_suppress_touch_until_ns.load(std::memory_order_acquire))) {
        ReleaseActiveNativeTouchesIfNeeded();
        return;
    }

    uint64_t width = 0;
    uint64_t height = 0;
    const bool got_size =
        OH_NativeXComponent_GetXComponentSize(component, window, &width, &height) ==
        OH_NATIVEXCOMPONENT_RESULT_SUCCESS;

    std::vector<QueuedNativeTouch> packets;
    bool should_log = false;
    std::size_t active_contacts_after = 0;
    {
        std::lock_guard lock(g_touch_mutex);
        if (got_size && width > 0 && height > 0) {
            g_touch_tracker.width = width;
            g_touch_tracker.height = height;
        }
        if (!g_touch_tracker.enabled || g_touch_tracker.width == 0 ||
            g_touch_tracker.height == 0) {
            return;
        }

        if (event.type == OH_NATIVEXCOMPONENT_CANCEL) {
            g_touch_tracker.multi_finger_suppressed = false;
            packets = BuildReleaseAllTouchesLocked(true);
        } else {
            const float inv_w =
                1.0F / static_cast<float>(g_touch_tracker.width);
            const float inv_h =
                1.0F / static_cast<float>(g_touch_tracker.height);

            struct RawPoint {
                std::int32_t id;
                float x;
                float y;
                OH_NativeXComponent_TouchEventType type;
                bool pressed;
            };
            std::vector<RawPoint> points;
            if (raw_count > 0) {
                points.reserve(non_stylus_count);
                for (std::uint32_t i = 0; i < raw_count; ++i) {
                    if (is_stylus_point[i]) {
                        continue;
                    }
                    const auto &tp = event.touchPoints[i];
                    points.push_back(RawPoint{tp.id, tp.x, tp.y, tp.type, tp.isPressed});
                }
            } else {
                points.push_back(RawPoint{
                    event.id, event.x, event.y, event.type,
                    event.type == OH_NATIVEXCOMPONENT_DOWN ||
                        event.type == OH_NATIVEXCOMPONENT_MOVE});
            }

            std::unordered_map<std::int32_t,
                               std::tuple<std::uint8_t, float, float>>
                lifted;
            std::unordered_set<std::int32_t> present_ids;
            for (const auto &pt : points) {
                present_ids.insert(pt.id);
                // Some HarmonyOS builds report touchPoints[i].isPressed=false
                // during OH_NATIVEXCOMPONENT_MOVE; classify lift by event/point
                // type rather than letting !pressed turn MOVE into TouchUp.
                const bool is_lifted_point =
                    pt.type == OH_NATIVEXCOMPONENT_UP ||
                    pt.type == OH_NATIVEXCOMPONENT_CANCEL ||
                    (event.type == OH_NATIVEXCOMPONENT_UP && pt.id == event.id) ||
                    (pt.type == OH_NATIVEXCOMPONENT_UNKNOWN &&
                     event.type != OH_NATIVEXCOMPONENT_DOWN &&
                     event.type != OH_NATIVEXCOMPONENT_MOVE && !pt.pressed);
                if (is_lifted_point) {
                    const std::uint8_t kind = static_cast<std::uint8_t>(
                        pt.type == OH_NATIVEXCOMPONENT_CANCEL
                            ? kInputKindTouchCancel
                            : kInputKindTouchUp);
                    lifted[pt.id] = {kind, ClampUnit(pt.x * inv_w),
                                     ClampUnit(pt.y * inv_h)};
                }
            }
            if ((raw_count > 0 && event.type == OH_NATIVEXCOMPONENT_DOWN) ||
                event.type == OH_NATIVEXCOMPONENT_UP ||
                event.type == OH_NATIVEXCOMPONENT_MOVE) {
                for (const auto &entry : g_touch_tracker.slots) {
                    if (!present_ids.contains(entry.first) &&
                        !lifted.contains(entry.first)) {
                        float x = 0.5F;
                        float y = 0.5F;
                        if (const auto pos =
                                g_touch_tracker.positions.find(entry.second);
                            pos != g_touch_tracker.positions.end()) {
                            x = pos->second.first;
                            y = pos->second.second;
                        }
                        lifted[entry.first] = {
                            kInputKindTouchUp,
                            x, y};
                    }
                }
            }

            std::size_t active_after = 0;
            for (const auto &pt : points) {
                if (!lifted.contains(pt.id)) {
                    ++active_after;
                }
            }
            const bool three_enabled =
                g_three_finger_gesture_enabled.load(std::memory_order_acquire);
            const bool four_enabled =
                g_four_finger_mission_control_enabled.load(
                    std::memory_order_acquire);
            const bool gated_multi_finger =
                (active_after == 3 && !three_enabled) ||
                (active_after >= 4 && !four_enabled);
            if (gated_multi_finger) {
                if (!g_touch_tracker.multi_finger_suppressed) {
                    g_touch_tracker.multi_finger_suppressed = true;
                    packets = BuildReleaseAllTouchesLocked(true);
                }
            } else if (g_touch_tracker.multi_finger_suppressed) {
                if (active_after == 0) {
                    g_touch_tracker.multi_finger_suppressed = false;
                }
            } else {
                for (const auto &pt : points) {
                    if (lifted.contains(pt.id)) {
                        continue;
                    }
                    const int slot_int = AllocateNativeSlotLocked(pt.id);
                    if (slot_int < 0) {
                        continue;
                    }
                    const auto slot = static_cast<std::uint8_t>(slot_int);
                    const float nx = ClampUnit(pt.x * inv_w);
                    const float ny = ClampUnit(pt.y * inv_h);
                    const auto prev = g_touch_tracker.positions.find(slot);
                    if (prev == g_touch_tracker.positions.end()) {
                        g_touch_tracker.positions[slot] = {nx, ny};
                        if (g_touch_tracker.primary_slot < 0) {
                            g_touch_tracker.primary_slot = slot;
                        }
                        packets.push_back(QueuedNativeTouch{
                            kInputKindTouchDown,
                            slot, 0, nx, ny, 0.0F, 0.0F});
                    } else {
                        const float dx = nx - prev->second.first;
                        const float dy = ny - prev->second.second;
                        g_touch_tracker.positions[slot] = {nx, ny};
                        packets.push_back(QueuedNativeTouch{
                            kInputKindTouchMove,
                            slot, 0, nx, ny, dx, dy});
                    }
                }

                for (const auto &[touch_id, info] : lifted) {
                    const auto slot_it = g_touch_tracker.slots.find(touch_id);
                    if (slot_it == g_touch_tracker.slots.end()) {
                        continue;
                    }
                    const std::uint8_t slot = slot_it->second;
                    g_touch_tracker.slots.erase(slot_it);
                    g_touch_tracker.positions.erase(slot);
                    if (g_touch_tracker.primary_slot == slot) {
                        int next_primary = -1;
                        for (const auto &pos_entry : g_touch_tracker.positions) {
                            if (next_primary < 0 || pos_entry.first < next_primary) {
                                next_primary = pos_entry.first;
                            }
                        }
                        g_touch_tracker.primary_slot = next_primary;
                    }
                    packets.push_back(QueuedNativeTouch{
                        std::get<0>(info), slot, 0, std::get<1>(info),
                        std::get<2>(info), 0.0F, 0.0F});
                }

                if (!packets.empty()) {
                    const std::size_t active_count = std::min<std::size_t>(
                        OH_NATIVE_XCOMPONENT_MAX_TOUCH_POINTS_NUMBER,
                        g_touch_tracker.positions.size());
                    active_contacts_after = active_count;
                    for (std::size_t i = 0; i < packets.size(); ++i) {
                        const auto up_kind = kInputKindTouchUp;
                        const auto cancel_kind = kInputKindTouchCancel;
                        const bool is_up =
                            packets[i].kind == up_kind ||
                            packets[i].kind == cancel_kind;
                        const bool is_primary =
                            !is_up &&
                            packets[i].slot == g_touch_tracker.primary_slot;
                        std::uint16_t flags = static_cast<std::uint16_t>(
                            kInputFlagMultiTouchFrame |
                            ((active_count & 0x0FU)
                             << kInputFlagContactCountShift));
                        if (is_primary) {
                            flags = static_cast<std::uint16_t>(
                                flags | kInputFlagPrimaryButton);
                        }
                        if (i + 1 == packets.size()) {
                            flags = static_cast<std::uint16_t>(
                                flags | kInputFlagFrameCommit);
                        }
                        packets[i].flags = flags;
                    }
                }
            }
        }
        if (!packets.empty() && g_touch_tracker.log_budget > 0) {
            --g_touch_tracker.log_budget;
            should_log = true;
        }
    }

    if (should_log && !packets.empty()) {
        const int tp0_type =
            event.numPoints > 0 ? static_cast<int>(event.touchPoints[0].type) : -1;
        const int tp0_pressed =
            event.numPoints > 0 ? (event.touchPoints[0].isPressed ? 1 : 0) : -1;
        OH_LOG_INFO(LOG_APP,
                    "native touch evType=%{public}d numPts=%{public}u "
                    "tp0=(type=%{public}d pressed=%{public}d) "
                    "batch=%{public}zu active=%{public}zu "
                    "first=(kind=%{public}u slot=%{public}u x=%{public}.3f "
                    "y=%{public}.3f)",
                    static_cast<int>(event.type), event.numPoints, tp0_type,
                    tp0_pressed, packets.size(), active_contacts_after,
                    packets[0].kind, packets[0].slot, packets[0].x,
                    packets[0].y);
    }
    FlushNativeTouchPackets(packets);
}

OH_NativeXComponent_Callback g_xComponentCallback = {
    OnSurfaceCreated,
    OnSurfaceChanged,
    OnSurfaceDestroyed,
    DispatchTouchEvent,
};

napi_value Boolean(napi_env env, bool value)
{
    napi_value result = nullptr;
    if (napi_get_boolean(env, value, &result) != napi_ok) {
        return nullptr;
    }
    return result;
}

napi_value Int32(napi_env env, std::int32_t value)
{
    napi_value result = nullptr;
    if (napi_create_int32(env, value, &result) != napi_ok) {
        return nullptr;
    }
    return result;
}

napi_value Double(napi_env env, double value)
{
    napi_value result = nullptr;
    if (napi_create_double(env, value, &result) != napi_ok) {
        return nullptr;
    }
    return result;
}

napi_value String(napi_env env, const std::string &value)
{
    napi_value result = nullptr;
    if (napi_create_string_utf8(env, value.data(), value.size(), &result) !=
        napi_ok) {
        return nullptr;
    }
    return result;
}

bool ReadString(napi_env env, napi_value value, std::string &output)
{
    napi_valuetype type = napi_undefined;
    if (napi_typeof(env, value, &type) != napi_ok || type != napi_string) {
        return false;
    }
    std::size_t length = 0;
    if (napi_get_value_string_utf8(env, value, nullptr, 0, &length) != napi_ok) {
        return false;
    }
    std::vector<char> buffer(length + 1);
    std::size_t copied = 0;
    if (napi_get_value_string_utf8(env, value, buffer.data(), buffer.size(),
                                   &copied) != napi_ok) {
        return false;
    }
    output.assign(buffer.data(), copied);
    return true;
}

napi_value StartSession(napi_env env, napi_callback_info info)
{
    std::size_t argc = 1;
    napi_value argv[1] = {nullptr};
    std::int32_t fd = -1;
    if (napi_get_cb_info(env, info, &argc, argv, nullptr, nullptr) != napi_ok ||
        argc < 1 || napi_get_value_int32(env, argv[0], &fd) != napi_ok) {
        return Boolean(env, false);
    }
    return Boolean(env, dm_ohos_rt_start_usb(EnsureRuntime(), fd));
}

napi_value StopSession(napi_env env, napi_callback_info)
{
    return Boolean(env, dm_ohos_rt_stop_session(EnsureRuntime()));
}

napi_value RequestStop(napi_env env, napi_callback_info)
{
    dm_ohos_rt_request_stop(EnsureRuntime());
    return Boolean(env, true);
}

napi_value ReconnectSession(napi_env env, napi_callback_info)
{
    return Boolean(env, dm_ohos_rt_reconnect_session(EnsureRuntime()));
}

napi_value IsRunning(napi_env env, napi_callback_info)
{
    return Boolean(env, dm_ohos_rt_is_running(EnsureRuntime()));
}

napi_value SurfaceCreated(napi_env env, napi_callback_info info)
{
    std::size_t argc = 1;
    napi_value argv[1] = {nullptr};
    std::string surface_id;
    if (napi_get_cb_info(env, info, &argc, argv, nullptr, nullptr) != napi_ok ||
        argc < 1 || !ReadString(env, argv[0], surface_id)) {
        return Boolean(env, false);
    }
    (void)surface_id;
    return Boolean(env, EnsureRuntime() != nullptr);
}

napi_value SurfaceDestroyed(napi_env env, napi_callback_info info)
{
    std::size_t argc = 1;
    napi_value argv[1] = {nullptr};
    std::string surface_id;
    if (napi_get_cb_info(env, info, &argc, argv, nullptr, nullptr) != napi_ok ||
        argc < 1 || !ReadString(env, argv[0], surface_id)) {
        return Boolean(env, false);
    }
    if (!surface_id.empty() && surface_id == g_surface_key) {
        void *runtime = EnsureRuntime();
        if (runtime != nullptr) {
            dm_ohos_rt_set_surface(runtime, nullptr);
        }
        g_surface_key.clear();
    }
    return Boolean(env, true);
}

napi_value SendInput(napi_env env, napi_callback_info info)
{
    std::size_t argc = 8;
    napi_value argv[8] = {nullptr};
    if (napi_get_cb_info(env, info, &argc, argv, nullptr, nullptr) != napi_ok ||
        argc < 8) {
        return Boolean(env, false);
    }
    std::int32_t kind = 0;
    std::int32_t pointer_id = 0;
    std::int32_t flags = 0;
    double x = 0;
    double y = 0;
    double dx = 0;
    double dy = 0;
    std::int64_t keycode = 0;
    if (napi_get_value_int32(env, argv[0], &kind) != napi_ok ||
        napi_get_value_int32(env, argv[1], &pointer_id) != napi_ok ||
        napi_get_value_int32(env, argv[2], &flags) != napi_ok ||
        napi_get_value_double(env, argv[3], &x) != napi_ok ||
        napi_get_value_double(env, argv[4], &y) != napi_ok ||
        napi_get_value_double(env, argv[5], &dx) != napi_ok ||
        napi_get_value_double(env, argv[6], &dy) != napi_ok ||
        napi_get_value_int64(env, argv[7], &keycode) != napi_ok) {
        return Boolean(env, false);
    }
    return Boolean(
        env, dm_ohos_rt_send_input(EnsureRuntime(), static_cast<std::uint8_t>(kind),
                                   static_cast<std::uint8_t>(pointer_id),
                                   static_cast<std::uint16_t>(flags),
                                   static_cast<float>(x), static_cast<float>(y),
                                   static_cast<float>(dx), static_cast<float>(dy),
                                   static_cast<std::uint32_t>(keycode)));
}

napi_value SendPenInput(napi_env env, napi_callback_info info)
{
    std::size_t argc = 8;
    napi_value argv[8] = {nullptr};
    if (napi_get_cb_info(env, info, &argc, argv, nullptr, nullptr) != napi_ok ||
        argc < 8) {
        return Boolean(env, false);
    }
    std::int32_t phase = 0;
    std::int32_t flags = 0;
    double x = 0;
    double y = 0;
    double pressure = 0;
    double tilt_x = 0;
    double tilt_y = 0;
    double twist = 0;
    if (napi_get_value_int32(env, argv[0], &phase) != napi_ok ||
        napi_get_value_int32(env, argv[1], &flags) != napi_ok ||
        napi_get_value_double(env, argv[2], &x) != napi_ok ||
        napi_get_value_double(env, argv[3], &y) != napi_ok ||
        napi_get_value_double(env, argv[4], &pressure) != napi_ok ||
        napi_get_value_double(env, argv[5], &tilt_x) != napi_ok ||
        napi_get_value_double(env, argv[6], &tilt_y) != napi_ok ||
        napi_get_value_double(env, argv[7], &twist) != napi_ok) {
        return Boolean(env, false);
    }
    const auto phase_u8 = static_cast<std::uint8_t>(phase);
    const bool tip_down_phase =
        phase_u8 == kPenPhaseDown ||
        phase_u8 == kPenPhaseMove;
    const bool active_phase =
        phase_u8 == kPenPhaseHoverEnter ||
        phase_u8 == kPenPhaseHoverMove ||
        tip_down_phase;
    g_pen_tip_down.store(tip_down_phase, std::memory_order_release);
    g_pen_active.store(active_phase, std::memory_order_release);
    g_pen_suppress_touch_until_ns.store(
        MonotonicNowNs() + 450'000'000LL, std::memory_order_release);
    if (active_phase) {
        std::vector<QueuedNativeTouch> cancel_touches;
        {
            std::lock_guard lock(g_touch_mutex);
            if (!g_touch_tracker.slots.empty() &&
                (tip_down_phase || g_touch_tracker.slots.size() <= 1)) {
                cancel_touches = BuildReleaseAllTouchesLocked(true);
            }
        }
        if (!cancel_touches.empty()) {
            FlushNativeTouchPackets(cancel_touches);
        }
    }
    return Boolean(
        env, dm_ohos_rt_send_pen_input(EnsureRuntime(),
                 phase_u8, static_cast<std::uint16_t>(flags),
                 static_cast<float>(x), static_cast<float>(y),
                 static_cast<float>(pressure), static_cast<float>(tilt_x),
                 static_cast<float>(tilt_y), static_cast<float>(twist)));
}

napi_value NoteLifecycle(napi_env env, napi_callback_info info)
{
    std::size_t argc = 1;
    napi_value argv[1] = {nullptr};
    std::string event;
    if (napi_get_cb_info(env, info, &argc, argv, nullptr, nullptr) != napi_ok ||
        argc < 1 || !ReadString(env, argv[0], event)) {
        return Boolean(env, false);
    }
    return Boolean(
        env, dm_ohos_rt_note_lifecycle(EnsureRuntime(), event.c_str()));
}

napi_value SetWorkMode(napi_env env, napi_callback_info info)
{
    std::size_t argc = 1;
    napi_value argv[1] = {nullptr};
    std::int32_t mode = 0;
    if (napi_get_cb_info(env, info, &argc, argv, nullptr, nullptr) != napi_ok ||
        argc < 1 || napi_get_value_int32(env, argv[0], &mode) != napi_ok) {
        return Boolean(env, false);
    }
    return Boolean(
        env, dm_ohos_rt_set_work_mode(EnsureRuntime(), static_cast<std::uint8_t>(mode)));
}

napi_value SetStreamQuality(napi_env env, napi_callback_info info)
{
    std::size_t argc = 2;
    napi_value argv[2] = {nullptr};
    std::int32_t preset = 0;
    std::int32_t max_bitrate_mbps = 0;
    if (napi_get_cb_info(env, info, &argc, argv, nullptr, nullptr) != napi_ok ||
        argc < 2 || napi_get_value_int32(env, argv[0], &preset) != napi_ok ||
        napi_get_value_int32(env, argv[1], &max_bitrate_mbps) != napi_ok) {
        return Boolean(env, false);
    }
    const bool ok = dm_ohos_rt_set_stream_quality(
        EnsureRuntime(), static_cast<std::uint8_t>(preset),
        static_cast<std::uint16_t>(max_bitrate_mbps));
    if (ok) {
        ApplyExpectedFrameRate(g_expected_refresh_hz.load(std::memory_order_acquire),
                               /*force=*/false);
    }
    return Boolean(env, ok);
}

napi_value SetColorProfile(napi_env env, napi_callback_info info)
{
    std::size_t argc = 1;
    napi_value argv[1] = {nullptr};
    std::int32_t color_mode = 0;
    if (napi_get_cb_info(env, info, &argc, argv, nullptr, nullptr) != napi_ok ||
        argc < 1 || napi_get_value_int32(env, argv[0], &color_mode) != napi_ok) {
        return Boolean(env, false);
    }
    return Boolean(
        env, dm_ohos_rt_set_color_profile(EnsureRuntime(), static_cast<std::uint8_t>(color_mode)));
}

napi_value SetDynamicRangeMode(napi_env env, napi_callback_info info)
{
    std::size_t argc = 1;
    napi_value argv[1] = {nullptr};
    std::int32_t dynamic_range_mode = 0;
    if (napi_get_cb_info(env, info, &argc, argv, nullptr, nullptr) != napi_ok ||
        argc < 1 || napi_get_value_int32(env, argv[0], &dynamic_range_mode) != napi_ok) {
        return Boolean(env, false);
    }
    return Boolean(
        env, dm_ohos_rt_set_dynamic_range_mode(
                 EnsureRuntime(), static_cast<std::uint8_t>(dynamic_range_mode)));
}

napi_value SetAudioPlaybackEnabled(napi_env env, napi_callback_info info)
{
    std::size_t argc = 1;
    napi_value argv[1] = {nullptr};
    bool enabled = true;
    if (napi_get_cb_info(env, info, &argc, argv, nullptr, nullptr) == napi_ok &&
        argc >= 1 && argv[0] != nullptr) {
        (void)napi_get_value_bool(env, argv[0], &enabled);
    }
    dm_ohos_rt_set_audio_playback_enabled(EnsureRuntime(), enabled);
    napi_value undef = nullptr;
    (void)napi_get_undefined(env, &undef);
    return undef;
}

napi_value SetMicAecEnabled(napi_env env, napi_callback_info info)
{
    std::size_t argc = 1;
    napi_value argv[1] = {nullptr};
    bool enabled = true;
    if (napi_get_cb_info(env, info, &argc, argv, nullptr, nullptr) != napi_ok ||
        argc < 1 || napi_get_value_bool(env, argv[0], &enabled) != napi_ok) {
        return Boolean(env, false);
    }
    return Boolean(
        env, dm_ohos_rt_set_mic_aec_enabled(EnsureRuntime(), enabled));
}

napi_value StartMicCapture(napi_env env, napi_callback_info info)
{
    std::size_t argc = 3;
    napi_value argv[3] = {nullptr, nullptr, nullptr};
    std::uint64_t expected_session_gen = 0;
    std::uint64_t expected_request_gen = 0;
    std::optional<bool> aec_enabled_override;
    if (napi_get_cb_info(env, info, &argc, argv, nullptr, nullptr) == napi_ok) {
        if (argc >= 1 && argv[0] != nullptr) {
            std::int64_t val = 0;
            if (napi_get_value_int64(env, argv[0], &val) == napi_ok && val > 0) {
                expected_session_gen = static_cast<std::uint64_t>(val);
            }
        }
        if (argc >= 2 && argv[1] != nullptr) {
            std::int64_t val = 0;
            if (napi_get_value_int64(env, argv[1], &val) == napi_ok && val > 0) {
                expected_request_gen = static_cast<std::uint64_t>(val);
            }
        }
        if (argc >= 3 && argv[2] != nullptr) {
            bool aec_val = true;
            if (napi_get_value_bool(env, argv[2], &aec_val) == napi_ok) {
                aec_enabled_override = aec_val;
            }
        }
    }
    const std::int32_t aec_override =
        aec_enabled_override.has_value() ? (*aec_enabled_override ? 1 : 0) : -1;
    return Boolean(env, dm_ohos_rt_start_mic_capture(
                           EnsureRuntime(), expected_session_gen,
                           expected_request_gen, aec_override));
}

napi_value StopMicCapture(napi_env env, napi_callback_info)
{
    return Boolean(env,
                   dm_ohos_rt_stop_mic_capture(EnsureRuntime()));
}

napi_value SetMicLocalMuted(napi_env env, napi_callback_info info)
{
    std::size_t argc = 1;
    napi_value argv[1] = {nullptr};
    bool muted = false;
    if (napi_get_cb_info(env, info, &argc, argv, nullptr, nullptr) != napi_ok ||
        argc < 1 || napi_get_value_bool(env, argv[0], &muted) != napi_ok) {
        return Boolean(env, false);
    }
    return Boolean(
        env, dm_ohos_rt_set_mic_local_muted(EnsureRuntime(), muted));
}

napi_value SetMicMuted(napi_env env, napi_callback_info info)
{
    std::size_t argc = 1;
    napi_value argv[1] = {nullptr};
    bool muted = false;
    if (napi_get_cb_info(env, info, &argc, argv, nullptr, nullptr) != napi_ok ||
        argc < 1 || napi_get_value_bool(env, argv[0], &muted) != napi_ok) {
        return Boolean(env, false);
    }
    return Boolean(
        env, dm_ohos_rt_set_mic_local_muted(EnsureRuntime(), muted));
}

napi_value RequestMicHotStandby(napi_env env, napi_callback_info info)
{
    std::size_t argc = 1;
    napi_value argv[1] = {nullptr};
    bool enabled = false;
    if (napi_get_cb_info(env, info, &argc, argv, nullptr, nullptr) != napi_ok ||
        argc < 1 || napi_get_value_bool(env, argv[0], &enabled) != napi_ok) {
        return Boolean(env, false);
    }
    return Boolean(
        env, dm_ohos_rt_request_mic_hot_standby(EnsureRuntime(), enabled));
}

napi_value MicRmsLevel(napi_env env, napi_callback_info)
{
    napi_value result = nullptr;
    const double level = static_cast<double>(
        dm_ohos_rt_mic_rms_level(EnsureRuntime()));
    if (napi_create_double(env, level, &result) != napi_ok) {
        return nullptr;
    }
    return result;
}

napi_value ReportMicPermissionDenied(napi_env env, napi_callback_info)
{
    return Boolean(
        env,
        dm_ohos_rt_report_mic_permission_denied(EnsureRuntime()));
}

napi_value SetPreferredCodec(napi_env env, napi_callback_info info)
{
    std::size_t argc = 1;
    napi_value argv[1] = {nullptr};
    std::string codec;
    if (napi_get_cb_info(env, info, &argc, argv, nullptr, nullptr) != napi_ok ||
        argc < 1 || !ReadString(env, argv[0], codec)) {
        return Boolean(env, false);
    }
    dm_ohos_rt_set_preferred_codec(EnsureRuntime(), codec.c_str());
    return Boolean(env, true);
}

napi_value SetPreferredRefreshHz(napi_env env, napi_callback_info info)
{
    std::size_t argc = 1;
    napi_value argv[1] = {nullptr};
    std::int32_t encoded_hz = 0;
    if (napi_get_cb_info(env, info, &argc, argv, nullptr, nullptr) != napi_ok ||
        argc < 1 || napi_get_value_int32(env, argv[0], &encoded_hz) != napi_ok) {
        return Boolean(env, false);
    }
    const bool ok = dm_ohos_rt_set_preferred_refresh_hz(
        EnsureRuntime(), static_cast<std::uint32_t>(encoded_hz));
    if (ok) {
        int target_hz = 120;
        switch (encoded_hz) {
            case 60:
            case 5994:
                target_hz = 60;
                break;
            case 90:
                target_hz = 90;
                break;
            case 120:
            case 11988:
                target_hz = 120;
                break;
            case 144:
                target_hz = 144;
                break;
            default:
                target_hz = g_expected_refresh_hz.load(std::memory_order_acquire);
                break;
        }
        ApplyExpectedFrameRate(target_hz, /*force=*/false);
    }
    return Boolean(env, ok);
}

napi_value SetPreferredResolution(napi_env env, napi_callback_info info)
{
    std::size_t argc = 2;
    napi_value argv[2] = {nullptr};
    std::int32_t width = 0;
    std::int32_t height = 0;
    if (napi_get_cb_info(env, info, &argc, argv, nullptr, nullptr) != napi_ok ||
        argc < 2 || napi_get_value_int32(env, argv[0], &width) != napi_ok ||
        napi_get_value_int32(env, argv[1], &height) != napi_ok) {
        return Boolean(env, false);
    }
    dm_ohos_rt_set_preferred_resolution(EnsureRuntime(), static_cast<std::uint32_t>(width),
                                              static_cast<std::uint32_t>(height));
    return Boolean(env, true);
}

napi_value SetDisplayMetrics(napi_env env, napi_callback_info info)
{
    std::size_t argc = 3;
    napi_value argv[3] = {nullptr};
    if (napi_get_cb_info(env, info, &argc, argv, nullptr, nullptr) != napi_ok ||
        argc < 3) {
        return Boolean(env, false);
    }
    std::int32_t width = 0;
    std::int32_t height = 0;
    std::int32_t refresh_hz = 0;
    if (napi_get_value_int32(env, argv[0], &width) != napi_ok ||
        napi_get_value_int32(env, argv[1], &height) != napi_ok ||
        napi_get_value_int32(env, argv[2], &refresh_hz) != napi_ok) {
        return Boolean(env, false);
    }
    int hz = 60;
    if (refresh_hz >= 140) {
        hz = 144;
    } else if (refresh_hz >= 115) {
        hz = 120;
    } else if (refresh_hz >= 85) {
        hz = 90;
    }
    void *runtime = EnsureRuntime();
    if (runtime == nullptr) {
        return Boolean(env, false);
    }
    dm_ohos_rt_set_display_metrics(
        runtime, static_cast<std::uint32_t>(width),
        static_cast<std::uint32_t>(height), static_cast<std::uint32_t>(hz));
    ApplyExpectedFrameRate(hz, /*force=*/false);
    return Boolean(env, true);
}

napi_value SetDisplayTrackpadTuning(napi_env env, napi_callback_info info)
{
    std::size_t argc = 2;
    napi_value argv[2] = {nullptr};
    if (napi_get_cb_info(env, info, &argc, argv, nullptr, nullptr) != napi_ok ||
        argc < 2) {
        return Boolean(env, false);
    }
    double pointer_speed = 0.0;
    double scroll_speed = 0.0;
    if (napi_get_value_double(env, argv[0], &pointer_speed) != napi_ok ||
        napi_get_value_double(env, argv[1], &scroll_speed) != napi_ok) {
        return Boolean(env, false);
    }
    const double clamped_ptr = std::clamp(pointer_speed, 0.4, 4.0);
    const double clamped_scroll = std::clamp(scroll_speed, 0.25, 4.0);
    const auto ptr_u16 = static_cast<std::uint32_t>(std::lround(clamped_ptr * 1000.0));
    const auto scroll_u16 = static_cast<std::uint32_t>(std::lround(clamped_scroll * 1000.0));
    g_display_trackpad_tuning.store((ptr_u16 << 16) | (scroll_u16 & 0xFFFFU),
                                    std::memory_order_relaxed);
    (void)dm_ohos_rt_set_display_trackpad_tuning(EnsureRuntime(), static_cast<float>(clamped_ptr),
                                                static_cast<float>(clamped_scroll));
    return Boolean(env, true);
}

napi_value SnapshotJson(napi_env env, napi_callback_info)
{
    return String(env, SnapshotJsonString());
}

napi_value TouchBarSubscribe(napi_env env, napi_callback_info info)
{
    std::size_t argc = 4;
    napi_value argv[4] = {nullptr};
    if (napi_get_cb_info(env, info, &argc, argv, nullptr, nullptr) != napi_ok ||
        argc < 4) {
        return Boolean(env, false);
    }
    std::int32_t feature_mask = 0;
    std::int32_t flags = 0;
    std::int32_t spectrum_hz = 24;
    std::int32_t spectrum_bands = 16;
    if (napi_get_value_int32(env, argv[0], &feature_mask) != napi_ok ||
        napi_get_value_int32(env, argv[1], &flags) != napi_ok ||
        napi_get_value_int32(env, argv[2], &spectrum_hz) != napi_ok ||
        napi_get_value_int32(env, argv[3], &spectrum_bands) != napi_ok) {
        return Boolean(env, false);
    }
    return Boolean(env, dm_ohos_rt_touchbar_subscribe(
                            EnsureRuntime(), static_cast<std::uint16_t>(feature_mask),
                            static_cast<std::uint8_t>(flags),
                            static_cast<std::uint8_t>(spectrum_hz),
                            static_cast<std::uint8_t>(spectrum_bands)));
}

napi_value TouchBarAction(napi_env env, napi_callback_info info)
{
    std::size_t argc = 3;
    napi_value argv[3] = {nullptr};
    if (napi_get_cb_info(env, info, &argc, argv, nullptr, nullptr) != napi_ok ||
        argc < 3) {
        return Boolean(env, false);
    }
    std::int32_t action_kind = 0;
    std::int32_t param_i32 = 0;
    std::string payload;
    if (napi_get_value_int32(env, argv[0], &action_kind) != napi_ok ||
        napi_get_value_int32(env, argv[1], &param_i32) != napi_ok ||
        !ReadString(env, argv[2], payload)) {
        return Boolean(env, false);
    }
    return Boolean(env, dm_ohos_rt_touchbar_action(
                            EnsureRuntime(), static_cast<std::uint8_t>(action_kind),
                            param_i32,
                            reinterpret_cast<const std::uint8_t *>(payload.data()),
                            payload.size()));
}

napi_value TouchBarStateJson(napi_env env, napi_callback_info)
{
    return String(env, TouchBarStateJsonString());
}

std::mutex g_clipboard_tsfn_mutex;
napi_threadsafe_function g_clipboard_tsfn = nullptr;
napi_env g_clipboard_hook_env = nullptr;

void ReleaseClipboardTsfnLocked(napi_threadsafe_function_release_mode mode)
{
    if (g_clipboard_tsfn != nullptr) {
        napi_threadsafe_function stale = g_clipboard_tsfn;
        g_clipboard_tsfn = nullptr;
        (void)napi_release_threadsafe_function(stale, mode);
    }
}

void OnRustClipboardText(void *, const std::uint8_t *utf8, std::size_t len)
{
    if (utf8 == nullptr || len == 0) {
        return;
    }
    std::lock_guard lock(g_clipboard_tsfn_mutex);
    if (g_clipboard_tsfn == nullptr) {
        return;
    }
    auto *copy = new std::string(reinterpret_cast<const char *>(utf8), len);
    if (napi_call_threadsafe_function(g_clipboard_tsfn, copy,
                                      napi_tsfn_nonblocking) != napi_ok) {
        delete copy;
    }
}

void CleanupClipboardTsfn(void *)
{
    {
        std::lock_guard lock(g_runtime_mutex);
        if (g_runtime != nullptr) {
            dm_ohos_rt_set_clipboard_callback(g_runtime, nullptr, nullptr);
        }
    }
    std::lock_guard lock(g_clipboard_tsfn_mutex);
    ReleaseClipboardTsfnLocked(napi_tsfn_abort);
    g_clipboard_hook_env = nullptr;
}

void CleanupRuntime(void *)
{
    std::lock_guard lock(g_runtime_mutex);
    if (g_runtime != nullptr) {
        dm_ohos_rt_set_clipboard_callback(g_runtime, nullptr, nullptr);
        dm_ohos_runtime_destroy(g_runtime);
        g_runtime = nullptr;
    }
}

void CallClipboardJsCallback(napi_env env, napi_value js_cb, void *, void *data)
{
    std::unique_ptr<std::string> text(static_cast<std::string *>(data));
    if (env == nullptr || js_cb == nullptr || !text) {
        return;
    }
    napi_value arg = nullptr;
    if (napi_create_string_utf8(env, text->data(), text->size(), &arg) != napi_ok) {
        return;
    }
    napi_value undefined = nullptr;
    if (napi_get_undefined(env, &undefined) != napi_ok) {
        return;
    }
    napi_value ignored = nullptr;
    (void)napi_call_function(env, undefined, js_cb, 1, &arg, &ignored);
}

napi_value SendClipboardText(napi_env env, napi_callback_info info)
{
    std::size_t argc = 1;
    napi_value argv[1] = {nullptr};
    std::string text;
    if (napi_get_cb_info(env, info, &argc, argv, nullptr, nullptr) != napi_ok ||
        argc < 1 || !ReadString(env, argv[0], text)) {
        return Int32(env, 3);  // EmptyPayload
    }
    return Int32(env, dm_ohos_rt_send_clipboard_text(
                         EnsureRuntime(),
                         reinterpret_cast<const std::uint8_t *>(text.data()),
                         text.size()));
}

napi_value SendTextInput(napi_env env, napi_callback_info info)
{
    std::size_t argc = 1;
    napi_value argv[1] = {nullptr};
    std::string text;
    if (napi_get_cb_info(env, info, &argc, argv, nullptr, nullptr) != napi_ok ||
        argc < 1 || !ReadString(env, argv[0], text) || text.empty() ||
        text.size() > kMaxTextInputBytes) {
        return Int32(env, -1);
    }
    return Int32(env, dm_ohos_rt_send_text_input(
                         EnsureRuntime(),
                         reinterpret_cast<const std::uint8_t *>(text.data()),
                         text.size()));
}

napi_value SetClipboardCallback(napi_env env, napi_callback_info info)
{
    std::size_t argc = 1;
    napi_value argv[1] = {nullptr};
    if (napi_get_cb_info(env, info, &argc, argv, nullptr, nullptr) != napi_ok) {
        return Boolean(env, false);
    }
    napi_valuetype type = napi_undefined;
    if (argc >= 1 && argv[0] != nullptr) {
        if (napi_typeof(env, argv[0], &type) != napi_ok) {
            return Boolean(env, false);
        }
    }
    void *runtime = EnsureRuntime();
    if (runtime == nullptr) {
        return Boolean(env, false);
    }
    if (argc < 1 || type == napi_null || type == napi_undefined) {
        dm_ohos_rt_set_clipboard_callback(runtime, nullptr, nullptr);
        std::lock_guard lock(g_clipboard_tsfn_mutex);
        ReleaseClipboardTsfnLocked(napi_tsfn_abort);
        return Boolean(env, true);
    }
    if (type != napi_function) {
        return Boolean(env, false);
    }
    napi_value resource_name = nullptr;
    if (napi_create_string_utf8(env, "DeskMateClipboardCb", NAPI_AUTO_LENGTH,
                                &resource_name) != napi_ok) {
        return Boolean(env, false);
    }
    napi_threadsafe_function tsfn = nullptr;
    if (napi_create_threadsafe_function(env, argv[0], nullptr, resource_name, 0,
                                        1, nullptr, nullptr, nullptr,
                                        CallClipboardJsCallback,
                                        &tsfn) != napi_ok ||
        tsfn == nullptr) {
        return Boolean(env, false);
    }
    dm_ohos_rt_set_clipboard_callback(runtime, nullptr, nullptr);
    {
        std::lock_guard lock(g_clipboard_tsfn_mutex);
        ReleaseClipboardTsfnLocked(napi_tsfn_abort);
        g_clipboard_tsfn = tsfn;
        if (g_clipboard_hook_env != env) {
            if (g_clipboard_hook_env != nullptr) {
                (void)napi_remove_env_cleanup_hook(g_clipboard_hook_env,
                                                   CleanupClipboardTsfn, nullptr);
            }
            (void)napi_add_env_cleanup_hook(env, CleanupClipboardTsfn, nullptr);
            g_clipboard_hook_env = env;
        }
    }
    dm_ohos_rt_set_clipboard_callback(runtime, OnRustClipboardText, nullptr);
    return Boolean(env, true);
}

napi_value TakeClipboardText(napi_env env, napi_callback_info)
{
    return String(env, TakeClipboardTextString());
}

napi_value StartLan(napi_env env, napi_callback_info info)
{
    std::size_t argc = 1;
    napi_value argv[1] = {nullptr};
    std::string config_json;
    if (napi_get_cb_info(env, info, &argc, argv, nullptr, nullptr) != napi_ok ||
        argc < 1 || !ReadString(env, argv[0], config_json)) {
        return Boolean(env, false);
    }
    return Boolean(
        env, dm_ohos_rt_start_lan_json(EnsureRuntime(), config_json.c_str()));
}

napi_value StopLan(napi_env env, napi_callback_info)
{
    return Boolean(env, dm_ohos_rt_stop_lan(EnsureRuntime()));
}

napi_value DiscoverLanHosts(napi_env env, napi_callback_info info)
{
    std::size_t argc = 2;
    napi_value argv[2] = {nullptr, nullptr};
    std::int32_t timeout_ms = 600;
    std::string extra_ifaces_json;
    if (napi_get_cb_info(env, info, &argc, argv, nullptr, nullptr) == napi_ok) {
        if (argc >= 1 && argv[0] != nullptr) {
            (void)napi_get_value_int32(env, argv[0], &timeout_ms);
        }
        if (argc >= 2 && argv[1] != nullptr) {
            (void)ReadString(env, argv[1], extra_ifaces_json);
        }
    }
    const auto clamped = static_cast<std::uint32_t>(std::clamp(timeout_ms, 0, 10000));
    return String(env, ReadRustUtf8([&](char *buf, std::size_t cap) {
        return dm_ohos_lan_discover_json(
            clamped, extra_ifaces_json.empty() ? nullptr : extra_ifaces_json.c_str(),
            buf, cap);
    }));
}

struct DiscoverLanHostsAsyncCtx {
    napi_async_work work = nullptr;
    napi_deferred deferred = nullptr;
    std::int32_t timeout_ms = 600;
    std::string extra_ifaces_json;
    std::string result_json;
};

void DiscoverLanHostsExecute(napi_env, void *data)
{
    auto *ctx = static_cast<DiscoverLanHostsAsyncCtx *>(data);
    if (ctx == nullptr) {
        return;
    }
    const auto clamped =
        static_cast<std::uint32_t>(std::clamp(ctx->timeout_ms, 0, 10000));
    ctx->result_json = ReadRustUtf8([&](char *buf, std::size_t cap) {
        return dm_ohos_lan_discover_json(
            clamped, ctx->extra_ifaces_json.empty()
                         ? nullptr
                         : ctx->extra_ifaces_json.c_str(),
            buf, cap);
    });
}

void DiscoverLanHostsComplete(napi_env env, napi_status status, void *data)
{
    auto *ctx = static_cast<DiscoverLanHostsAsyncCtx *>(data);
    if (ctx == nullptr) {
        return;
    }
    if (ctx->deferred != nullptr) {
        if (status == napi_ok) {
            napi_resolve_deferred(env, ctx->deferred, String(env, ctx->result_json));
        } else {
            napi_resolve_deferred(env, ctx->deferred, String(env, "[]"));
        }
    }
    if (ctx->work != nullptr) {
        napi_delete_async_work(env, ctx->work);
    }
    delete ctx;
}

napi_value DiscoverLanHostsAsync(napi_env env, napi_callback_info info)
{
    std::size_t argc = 2;
    napi_value argv[2] = {nullptr, nullptr};
    std::int32_t timeout_ms = 600;
    std::string extra_ifaces_json;
    if (napi_get_cb_info(env, info, &argc, argv, nullptr, nullptr) == napi_ok) {
        if (argc >= 1 && argv[0] != nullptr) {
            (void)napi_get_value_int32(env, argv[0], &timeout_ms);
        }
        if (argc >= 2 && argv[1] != nullptr) {
            (void)ReadString(env, argv[1], extra_ifaces_json);
        }
    }
    auto *ctx = new DiscoverLanHostsAsyncCtx();
    ctx->timeout_ms = timeout_ms;
    ctx->extra_ifaces_json = std::move(extra_ifaces_json);
    napi_value promise = nullptr;
    if (napi_create_promise(env, &ctx->deferred, &promise) != napi_ok) {
        delete ctx;
        return nullptr;
    }
    napi_value resource_name = String(env, "DiscoverLanHostsAsync");
    if (napi_create_async_work(env, nullptr, resource_name,
                               DiscoverLanHostsExecute,
                               DiscoverLanHostsComplete, ctx,
                               &ctx->work) != napi_ok ||
        napi_queue_async_work(env, ctx->work) != napi_ok) {
        napi_resolve_deferred(env, ctx->deferred, String(env, "[]"));
        if (ctx->work != nullptr) {
            napi_delete_async_work(env, ctx->work);
        }
        delete ctx;
        return promise;
    }
    return promise;
}

struct ProbeLanHostAsyncCtx {
    napi_async_work work = nullptr;
    napi_deferred deferred = nullptr;
    std::string target_ip;
    std::int32_t timeout_ms = 1500;
    std::string result_json;
};

void ProbeLanHostExecute(napi_env, void *data)
{
    auto *ctx = static_cast<ProbeLanHostAsyncCtx *>(data);
    if (ctx == nullptr) {
        return;
    }
    ctx->result_json = ReadRustUtf8([&](char *buf, std::size_t cap) {
        return dm_ohos_lan_probe_json(
            ctx->target_ip.c_str(), static_cast<std::uint16_t>(19820),
            static_cast<std::uint32_t>(std::clamp(ctx->timeout_ms, 150, 3000)), buf,
            cap);
    });
}

void ProbeLanHostComplete(napi_env env, napi_status status, void *data)
{
    auto *ctx = static_cast<ProbeLanHostAsyncCtx *>(data);
    if (ctx == nullptr) {
        return;
    }
    if (ctx->deferred != nullptr) {
        if (status == napi_ok) {
            napi_resolve_deferred(env, ctx->deferred, String(env, ctx->result_json));
        } else {
            napi_resolve_deferred(env, ctx->deferred, String(env, "[]"));
        }
    }
    if (ctx->work != nullptr) {
        napi_delete_async_work(env, ctx->work);
    }
    delete ctx;
}

napi_value ProbeLanHostAsync(napi_env env, napi_callback_info info)
{
    std::size_t argc = 2;
    napi_value argv[2] = {nullptr, nullptr};
    std::string target_ip;
    std::int32_t timeout_ms = 1500;
    if (napi_get_cb_info(env, info, &argc, argv, nullptr, nullptr) == napi_ok) {
        if (argc >= 1 && argv[0] != nullptr) {
            (void)ReadString(env, argv[0], target_ip);
        }
        if (argc >= 2 && argv[1] != nullptr) {
            (void)napi_get_value_int32(env, argv[1], &timeout_ms);
        }
    }
    auto *ctx = new ProbeLanHostAsyncCtx();
    ctx->target_ip = std::move(target_ip);
    ctx->timeout_ms = timeout_ms;
    napi_value promise = nullptr;
    if (napi_create_promise(env, &ctx->deferred, &promise) != napi_ok) {
        delete ctx;
        return nullptr;
    }
    napi_value resource_name = String(env, "ProbeLanHostAsync");
    if (napi_create_async_work(env, nullptr, resource_name,
                               ProbeLanHostExecute,
                               ProbeLanHostComplete, ctx,
                               &ctx->work) != napi_ok ||
        napi_queue_async_work(env, ctx->work) != napi_ok) {
        napi_resolve_deferred(env, ctx->deferred, String(env, "[]"));
        if (ctx->work != nullptr) {
            napi_delete_async_work(env, ctx->work);
        }
        delete ctx;
        return promise;
    }
    return promise;
}

napi_value GetLanTrustedHosts(napi_env env, napi_callback_info info)
{
    std::size_t argc = 1;
    napi_value argv[1] = {nullptr};
    std::string store_path;
    if (napi_get_cb_info(env, info, &argc, argv, nullptr, nullptr) != napi_ok ||
        argc < 1 || !ReadString(env, argv[0], store_path)) {
        return String(env, "[]");
    }
    return String(env, ReadRustUtf8([&](char *buf, std::size_t cap) {
        return dm_ohos_lan_trusted_hosts_json(store_path.c_str(), buf, cap);
    }));
}

napi_value ForgetLanHost(napi_env env, napi_callback_info info)
{
    std::size_t argc = 2;
    napi_value argv[2] = {nullptr, nullptr};
    std::string store_path;
    std::string fingerprint;
    if (napi_get_cb_info(env, info, &argc, argv, nullptr, nullptr) != napi_ok ||
        argc < 2 || !ReadString(env, argv[0], store_path) ||
        !ReadString(env, argv[1], fingerprint)) {
        return Boolean(env, false);
    }
    return Boolean(env,
                   dm_ohos_lan_forget_host(store_path.c_str(), fingerprint.c_str()));
}

napi_value ParseLanPairingUri(napi_env env, napi_callback_info info)
{
    std::size_t argc = 1;
    napi_value argv[1] = {nullptr};
    std::string uri;
    if (napi_get_cb_info(env, info, &argc, argv, nullptr, nullptr) != napi_ok ||
        argc < 1 || !ReadString(env, argv[0], uri)) {
        return String(env, "{\"valid\":false,\"error\":\"invalid_arg\"}");
    }
    return String(
        env, ReadRustUtf8([&](char *buf, std::size_t cap) { return dm_ohos_lan_parse_pairing_uri(uri.c_str(), buf, cap); }));
}

napi_value IsRustCoreAvailable(napi_env env, napi_callback_info)
{
    return Boolean(env, dm_mobile_core_v1() != nullptr);
}

napi_value EvalPressureCurveRust(napi_env env, napi_callback_info info)
{
    std::size_t argc = 7;
    napi_value argv[7] = {nullptr};
    if (napi_get_cb_info(env, info, &argc, argv, nullptr, nullptr) != napi_ok ||
        argc < 7) {
        return Double(env, 0.0);
    }
    std::int32_t mode = 1;
    double gamma = 1.0;
    double p0 = 0.0;
    double p1 = 0.0;
    double p2 = 0.0;
    double p3 = 0.0;
    double raw = 0.0;
    if (napi_get_value_int32(env, argv[0], &mode) != napi_ok ||
        napi_get_value_double(env, argv[1], &gamma) != napi_ok ||
        napi_get_value_double(env, argv[2], &p0) != napi_ok ||
        napi_get_value_double(env, argv[3], &p1) != napi_ok ||
        napi_get_value_double(env, argv[4], &p2) != napi_ok ||
        napi_get_value_double(env, argv[5], &p3) != napi_ok ||
        napi_get_value_double(env, argv[6], &raw) != napi_ok) {
        return Double(env, 0.0);
    }
    const MobileCoreApi *api = dm_mobile_core_v1();
    if (api == nullptr || api->pressure_eval == nullptr) {
        return Double(env, std::isfinite(raw) ? std::clamp(raw, 0.0, 1.0) : 0.0);
    }
    const float out = api->pressure_eval(
        static_cast<std::uint8_t>(std::clamp(mode, 0, 255)),
        static_cast<float>(gamma),
        static_cast<float>(p0),
        static_cast<float>(p1),
        static_cast<float>(p2),
        static_cast<float>(p3),
        static_cast<float>(raw));
    return Double(env, static_cast<double>(out));
}

napi_value InvokeMobileCoreJson(napi_env env, napi_callback_info info)
{
    std::size_t argc = 2;
    napi_value argv[2] = {nullptr, nullptr};
    std::string op;
    std::string req_json;
    if (napi_get_cb_info(env, info, &argc, argv, nullptr, nullptr) != napi_ok ||
        argc < 2 || !ReadString(env, argv[0], op) ||
        !ReadString(env, argv[1], req_json)) {
        return String(env, "");
    }
    const MobileCoreApi *api = dm_mobile_core_v1();
    if (api == nullptr || api->invoke_json == nullptr ||
        api->free_string == nullptr) {
        return String(env, "");
    }
    std::size_t out_len = 0;
    std::uint8_t *out_ptr = api->invoke_json(
        reinterpret_cast<const std::uint8_t *>(op.data()), op.size(),
        reinterpret_cast<const std::uint8_t *>(req_json.data()), req_json.size(),
        &out_len);
    if (out_ptr == nullptr) {
        return String(env, "");
    }
    const std::string response(reinterpret_cast<const char *>(out_ptr), out_len);
    api->free_string(out_ptr, out_len);
    return String(env, response);
}

napi_value SetTouchEnabled(napi_env env, napi_callback_info info)
{
    std::size_t argc = 1;
    napi_value argv[1] = {nullptr};
    bool enabled = false;
    if (napi_get_cb_info(env, info, &argc, argv, nullptr, nullptr) != napi_ok ||
        argc < 1 || napi_get_value_bool(env, argv[0], &enabled) != napi_ok) {
        return Boolean(env, false);
    }
    std::vector<QueuedNativeTouch> release;
    {
        std::lock_guard lock(g_touch_mutex);
        g_touch_tracker.enabled = enabled;
        if (!enabled) {
            g_touch_tracker.multi_finger_suppressed = false;
            release = BuildReleaseAllTouchesLocked(true);
        } else {
            g_touch_tracker.log_budget = 12;
        }
    }
    FlushNativeTouchPackets(release);
    (void)dm_ohos_rt_set_touch_enabled(EnsureRuntime(), enabled);
    OH_LOG_INFO(LOG_APP, "native touch capture enabled=%{public}d",
                enabled ? 1 : 0);
    return Boolean(env, true);
}

napi_value SetDisplayMultiFingerConfig(napi_env env, napi_callback_info info)
{
    std::size_t argc = 2;
    napi_value argv[2] = {nullptr, nullptr};
    bool three_enabled = true;
    bool four_enabled = true;
    if (napi_get_cb_info(env, info, &argc, argv, nullptr, nullptr) != napi_ok ||
        argc < 2 ||
        napi_get_value_bool(env, argv[0], &three_enabled) != napi_ok ||
        napi_get_value_bool(env, argv[1], &four_enabled) != napi_ok) {
        return Boolean(env, false);
    }
    g_three_finger_gesture_enabled.store(three_enabled,
                                         std::memory_order_release);
    g_four_finger_mission_control_enabled.store(four_enabled,
                                                std::memory_order_release);
    (void)dm_ohos_rt_set_display_multi_finger_config(EnsureRuntime(), three_enabled,
                                                     four_enabled);
    std::vector<QueuedNativeTouch> release;
    {
        std::lock_guard lock(g_touch_mutex);
        const std::size_t active_now = g_touch_tracker.positions.size();
        const bool should_suppress =
            (active_now == 3 && !three_enabled) ||
            (active_now >= 4 && !four_enabled);
        if (should_suppress && !g_touch_tracker.multi_finger_suppressed) {
            g_touch_tracker.multi_finger_suppressed = true;
            release = BuildReleaseAllTouchesLocked(true);
        }
    }
    if (!release.empty()) {
        FlushNativeTouchPackets(release);
    }
    return Boolean(env, true);
}

napi_value SetDisplayGestureGate(napi_env env, napi_callback_info info)
{
    std::size_t argc = 1;
    napi_value argv[1] = {nullptr};
    bool gated = false;
    if (napi_get_cb_info(env, info, &argc, argv, nullptr, nullptr) != napi_ok ||
        argc < 1 || napi_get_value_bool(env, argv[0], &gated) != napi_ok) {
        return Boolean(env, false);
    }
    (void)dm_ohos_rt_set_display_gesture_gate(EnsureRuntime(), gated);
    const bool prev = g_display_gesture_gate.exchange(gated, std::memory_order_acq_rel);
    if (gated && !prev) {
        std::vector<QueuedNativeTouch> release;
        {
            std::lock_guard lock(g_touch_mutex);
            if (!g_touch_tracker.slots.empty()) {
                release = BuildReleaseAllTouchesLocked(true);
            }
        }
        if (!release.empty()) {
            FlushNativeTouchPackets(release);
        }
    }
    return Boolean(env, true);
}

void RegisterXComponent(napi_env env, napi_value exports)
{
    napi_value export_instance = nullptr;
    if (napi_get_named_property(env, exports, OH_NATIVE_XCOMPONENT_OBJ,
                                &export_instance) != napi_ok) {
        OH_LOG_ERROR(LOG_APP, "XComponent export object is missing");
        return;
    }
    napi_valuetype type = napi_undefined;
    if (napi_typeof(env, export_instance, &type) != napi_ok ||
        type != napi_object) {
        return;
    }
    OH_NativeXComponent *component = nullptr;
    if (napi_unwrap(env, export_instance, reinterpret_cast<void **>(&component)) !=
            napi_ok ||
        component == nullptr) {
        OH_LOG_ERROR(LOG_APP, "XComponent unwrap failed");
        return;
    }
    const int32_t result =
        OH_NativeXComponent_RegisterCallback(component, &g_xComponentCallback);
    OH_LOG_INFO(LOG_APP, "XComponent callback registration result=%{public}d",
                result);
}

napi_value Init(napi_env env, napi_value exports)
{
    napi_property_descriptor properties[] = {
        {"startSession", nullptr, StartSession, nullptr, nullptr, nullptr,
         napi_default, nullptr},
        {"stopSession", nullptr, StopSession, nullptr, nullptr, nullptr,
         napi_default, nullptr},
        {"requestStop", nullptr, RequestStop, nullptr, nullptr, nullptr,
         napi_default, nullptr},
        {"reconnectSession", nullptr, ReconnectSession, nullptr, nullptr, nullptr,
         napi_default, nullptr},
        {"isRunning", nullptr, IsRunning, nullptr, nullptr, nullptr,
         napi_default, nullptr},
        {"surfaceCreated", nullptr, SurfaceCreated, nullptr, nullptr, nullptr,
         napi_default, nullptr},
        {"surfaceDestroyed", nullptr, SurfaceDestroyed, nullptr, nullptr,
         nullptr, napi_default, nullptr},
        {"sendInput", nullptr, SendInput, nullptr, nullptr, nullptr,
         napi_default, nullptr},
        {"sendPenInput", nullptr, SendPenInput, nullptr, nullptr, nullptr,
         napi_default, nullptr},
        {"noteLifecycle", nullptr, NoteLifecycle, nullptr, nullptr, nullptr,
         napi_default, nullptr},
        {"setWorkMode", nullptr, SetWorkMode, nullptr, nullptr, nullptr,
         napi_default, nullptr},
        {"setStreamQuality", nullptr, SetStreamQuality, nullptr, nullptr, nullptr,
         napi_default, nullptr},
        {"setColorProfile", nullptr, SetColorProfile, nullptr, nullptr, nullptr,
         napi_default, nullptr},
        {"setDynamicRangeMode", nullptr, SetDynamicRangeMode, nullptr, nullptr,
         nullptr, napi_default, nullptr},
        {"setAudioPlaybackEnabled", nullptr, SetAudioPlaybackEnabled, nullptr,
         nullptr, nullptr, napi_default, nullptr},
        {"setMicAecEnabled", nullptr, SetMicAecEnabled, nullptr, nullptr,
         nullptr, napi_default, nullptr},
        {"startMicCapture", nullptr, StartMicCapture, nullptr, nullptr, nullptr,
         napi_default, nullptr},
        {"stopMicCapture", nullptr, StopMicCapture, nullptr, nullptr, nullptr,
         napi_default, nullptr},
        {"setMicLocalMuted", nullptr, SetMicLocalMuted, nullptr, nullptr, nullptr,
         napi_default, nullptr},
        {"setMicMuted", nullptr, SetMicMuted, nullptr, nullptr, nullptr,
         napi_default, nullptr},
        {"requestMicHotStandby", nullptr, RequestMicHotStandby, nullptr, nullptr,
         nullptr, napi_default, nullptr},
        {"micRmsLevel", nullptr, MicRmsLevel, nullptr, nullptr, nullptr,
         napi_default, nullptr},
        {"reportMicPermissionDenied", nullptr, ReportMicPermissionDenied, nullptr,
         nullptr, nullptr, napi_default, nullptr},
        {"setPreferredCodec", nullptr, SetPreferredCodec, nullptr, nullptr,
         nullptr, napi_default, nullptr},
        {"setPreferredRefreshHz", nullptr, SetPreferredRefreshHz, nullptr,
         nullptr, nullptr, napi_default, nullptr},
        {"setPreferredResolution", nullptr, SetPreferredResolution, nullptr,
         nullptr, nullptr, napi_default, nullptr},
        {"setDisplayMetrics", nullptr, SetDisplayMetrics, nullptr, nullptr,
         nullptr, napi_default, nullptr},
        {"setTouchEnabled", nullptr, SetTouchEnabled, nullptr, nullptr, nullptr,
         napi_default, nullptr},
        {"setDisplayGestureGate", nullptr, SetDisplayGestureGate, nullptr,
         nullptr, nullptr, napi_default, nullptr},
        {"setDisplayMultiFingerConfig", nullptr, SetDisplayMultiFingerConfig,
         nullptr, nullptr, nullptr, napi_default, nullptr},
        {"setDisplayTrackpadTuning", nullptr, SetDisplayTrackpadTuning, nullptr,
         nullptr, nullptr, napi_default, nullptr},
        {"snapshotJson", nullptr, SnapshotJson, nullptr, nullptr, nullptr,
         napi_default, nullptr},
        {"touchBarSubscribe", nullptr, TouchBarSubscribe, nullptr, nullptr,
         nullptr, napi_default, nullptr},
        {"touchBarAction", nullptr, TouchBarAction, nullptr, nullptr, nullptr,
         napi_default, nullptr},
        {"touchBarStateJson", nullptr, TouchBarStateJson, nullptr, nullptr,
         nullptr, napi_default, nullptr},
        {"sendClipboardText", nullptr, SendClipboardText, nullptr, nullptr,
         nullptr, napi_default, nullptr},
        {"sendTextInput", nullptr, SendTextInput, nullptr, nullptr,
         nullptr, napi_default, nullptr},
        {"setClipboardCallback", nullptr, SetClipboardCallback, nullptr,
         nullptr, nullptr, napi_default, nullptr},
        {"takeClipboardText", nullptr, TakeClipboardText, nullptr, nullptr,
         nullptr, napi_default, nullptr},
        {"startLan", nullptr, StartLan, nullptr, nullptr, nullptr,
         napi_default, nullptr},
        {"stopLan", nullptr, StopLan, nullptr, nullptr, nullptr,
         napi_default, nullptr},
        {"discoverLanHosts", nullptr, DiscoverLanHosts, nullptr, nullptr,
         nullptr, napi_default, nullptr},
        {"discoverLanHostsAsync", nullptr, DiscoverLanHostsAsync, nullptr,
         nullptr, nullptr, napi_default, nullptr},
        {"probeLanHostAsync", nullptr, ProbeLanHostAsync, nullptr,
         nullptr, nullptr, napi_default, nullptr},
        {"getLanTrustedHosts", nullptr, GetLanTrustedHosts, nullptr, nullptr,
         nullptr, napi_default, nullptr},
        {"forgetLanHost", nullptr, ForgetLanHost, nullptr, nullptr, nullptr,
         napi_default, nullptr},
        {"parseLanPairingUri", nullptr, ParseLanPairingUri, nullptr, nullptr,
         nullptr, napi_default, nullptr},
        {"isRustCoreAvailable", nullptr, IsRustCoreAvailable, nullptr, nullptr,
         nullptr, napi_default, nullptr},
        {"evalPressureCurveRust", nullptr, EvalPressureCurveRust, nullptr,
         nullptr, nullptr, napi_default, nullptr},
        {"invokeMobileCoreJson", nullptr, InvokeMobileCoreJson, nullptr,
         nullptr, nullptr, napi_default, nullptr},
    };
    if (napi_define_properties(env, exports,
                               sizeof(properties) / sizeof(properties[0]),
                               properties) != napi_ok) {
        return exports;
    }
    void *runtime = EnsureRuntime();
    if (runtime == nullptr) {
        OH_LOG_ERROR(LOG_APP, "Failed to create Rust MobileSessionRuntime");
        return exports;
    }
    (void)napi_add_env_cleanup_hook(env, CleanupRuntime, nullptr);
    RegisterXComponent(env, exports);
    return exports;
}

}  // namespace

static napi_module g_deviceModule = {
    .nm_version = 1,
    .nm_flags = 0,
    .nm_filename = nullptr,
    .nm_register_func = Init,
    .nm_modname = "deskmate_device",
    .nm_priv = nullptr,
    .reserved = {0},
};

extern "C" __attribute__((constructor)) void RegisterDeskMateDeviceModule(void)
{
    napi_module_register(&g_deviceModule);
}
