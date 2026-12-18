#pragma once

#include <algorithm>
#include <atomic>
#include <cctype>
#include <chrono>
#include <cmath>
#include <condition_variable>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <functional>
#include <memory>
#include <mutex>
#include <optional>
#include <sstream>
#include <string>
#include <string_view>
#include <thread>
#include <unordered_map>
#include <utility>
#include <vector>

namespace deskmate::windows {

struct SnapbackRect {
  int left{0};
  int top{0};
  int width{0};
  int height{0};

  [[nodiscard]] int right() const noexcept { return left + width; }
  [[nodiscard]] int bottom() const noexcept { return top + height; }
  [[nodiscard]] bool valid() const noexcept { return width > 0 && height > 0; }
  [[nodiscard]] bool contains_center_of(const SnapbackRect& other) const noexcept {
    if (!valid() || !other.valid()) {
      return false;
    }
    const int cx = other.left + other.width / 2;
    const int cy = other.top + other.height / 2;
    return cx >= left && cx < right() && cy >= top && cy < bottom();
  }
  [[nodiscard]] bool operator==(const SnapbackRect& other) const noexcept = default;
};

struct SavedDisplayWindow {
  std::string app_id;
  std::string title;
  std::uint64_t window_handle{0};
  double rel_x{0.0};
  double rel_y{0.0};
  double rel_w{0.0};
  double rel_h{0.0};
  bool was_maximized{false};

  [[nodiscard]] bool operator==(const SavedDisplayWindow& other) const noexcept {
    return app_id == other.app_id && title == other.title &&
           window_handle == other.window_handle &&
           was_maximized == other.was_maximized &&
           std::abs(rel_x - other.rel_x) < 1e-6 &&
           std::abs(rel_y - other.rel_y) < 1e-6 &&
           std::abs(rel_w - other.rel_w) < 1e-6 &&
           std::abs(rel_h - other.rel_h) < 1e-6;
  }
};

struct WindowSnapbackSnapshot {
  std::string device_id;
  std::int64_t updated_epoch_s{0};
  std::vector<SavedDisplayWindow> windows;
};

struct LiveWindowCandidate {
  std::uint64_t window_handle{0};
  std::string app_id;
  std::string title;
  SnapbackRect normal_rect;
  SnapbackRect current_rect;
  bool is_maximized{false};
  bool is_on_target_display{false};
};

struct WindowSnapbackMove {
  std::uint64_t window_handle{0};
  std::string app_id;
  std::string title;
  SnapbackRect target_rect;
  bool should_maximize{false};
  int match_tier{0};
};

inline constexpr std::size_t kMaxSnapbackWindowsPerDevice = 32;
inline constexpr int kSnapbackEmptyClearConfirmations = 2;

[[nodiscard]] std::string snapback_ascii_lower(std::string_view input);

[[nodiscard]] std::string snapback_trim(std::string_view input);

[[nodiscard]] std::string normalize_snapback_app_id(
    std::string_view path_or_name);

[[nodiscard]] bool is_snapback_excluded_window_class(
    std::string_view class_name);

[[nodiscard]] SnapbackRect workspace_rect_to_screen_rect(
    const SnapbackRect& workspace_rect, const SnapbackRect& monitor_bounds,
    const SnapbackRect& monitor_work_area) noexcept;

[[nodiscard]] SnapbackRect fallback_normal_rect_in_work_area(
    const SnapbackRect& target_work_area) noexcept;

[[nodiscard]] SnapbackRect resolve_maximized_normal_rect_for_target(
    const SnapbackRect& workspace_normal_rect,
    const SnapbackRect& normal_monitor_bounds,
    const SnapbackRect& normal_monitor_work_area,
    const SnapbackRect& target_bounds,
    const SnapbackRect& target_work_area) noexcept;

[[nodiscard]] SavedDisplayWindow normalize_window_to_work_area(
    const LiveWindowCandidate& candidate, const SnapbackRect& work_area);

[[nodiscard]] SnapbackRect restore_rect_in_work_area(
    double rel_x, double rel_y, double rel_w, double rel_h,
    const SnapbackRect& work_area);

[[nodiscard]] std::vector<WindowSnapbackMove> plan_window_snapback_moves(
    const WindowSnapbackSnapshot& snapshot,
    const std::vector<LiveWindowCandidate>& candidates,
    const SnapbackRect& target_work_area);

class WindowSnapbackStore {
 public:
  explicit WindowSnapbackStore(std::string storage_path = {});

  [[nodiscard]] const std::string& path() const noexcept {
    return storage_path_;
  }

  void set_storage_path(std::string path);

  [[nodiscard]] std::optional<WindowSnapbackSnapshot> snapshot_for(
      const std::string& device_id) const;

  // Records a window sample for `device_id` with empty-overwrite protection:
  // - Never overwrites an existing snapshot with an empty list when the
  //   virtual display is offline/tearing down.
  // - When online & extended, requires `kSnapbackEmptyClearConfirmations`
  //   consecutive empty reads before clearing a previously valid snapshot.
  bool record_sample(const std::string& device_id,
                     std::vector<SavedDisplayWindow> windows,
                     bool display_online_and_extended,
                     std::int64_t epoch_s = 0);

  void clear_device(const std::string& device_id);

  bool load();

  bool save() const;

 private:
  std::string storage_path_;
  std::unordered_map<std::string, WindowSnapbackSnapshot> snapshots_;
  std::unordered_map<std::string, int> consecutive_empty_;
};

// System-level Win32 integration manager (implemented in src/window_snapback.cpp).
// All Win32 window enumeration & move APIs execute strictly outside core locks
// and on a dedicated background worker thread (or synchronous pre-destroy call
// from unlocked context).
class WindowSnapbackManager {
 public:
  using LogCallback = std::function<void(std::string)>;

  explicit WindowSnapbackManager(std::string storage_path = {});
  ~WindowSnapbackManager();

  WindowSnapbackManager(const WindowSnapbackManager&) = delete;
  WindowSnapbackManager& operator=(const WindowSnapbackManager&) = delete;

  void set_storage_path(std::string path);
  void set_log_callback(LogCallback cb);
  void set_enabled(bool enabled) noexcept;
  [[nodiscard]] bool enabled() const noexcept;

  // Synchronous capture used right before destroying a virtual display.
  // MUST NOT be called while holding HostController::mutex_ or injector_mutex.
  void capture_before_destroy(const std::string& device_id,
                              std::uintptr_t monitor_handle,
                              SnapbackRect monitor_rect);

  // Non-blocking throttled (~4s) periodic sample dispatched to worker thread.
  void request_periodic_sample(const std::string& device_id,
                               std::uintptr_t monitor_handle,
                               SnapbackRect monitor_rect);

  // Schedules a debounced (~700ms) restore on the worker thread, cancellable
  // by generation/device/link when disconnect or mode change occurs.
  void schedule_restore(const std::string& device_id, std::uint64_t link_id,
                        std::uintptr_t monitor_handle,
                        SnapbackRect monitor_rect, int delay_ms = 700);

  void cancel_for_device(const std::string& device_id);
  void cancel_for_link(std::uint64_t link_id);
  void cancel_all();
  void shutdown();

  [[nodiscard]] static std::string default_storage_path_for_settings(
      const std::string& settings_path);

 private:
  struct PendingSample {
    std::string device_id;
    std::uintptr_t monitor_handle{0};
    SnapbackRect monitor_rect;
  };

  struct PendingRestore {
    std::string device_id;
    std::uint64_t link_id{0};
    std::uint64_t generation{0};
    std::uintptr_t monitor_handle{0};
    SnapbackRect monitor_rect;
    std::chrono::steady_clock::time_point run_at{};
  };

  void ensure_worker_started_locked();
  void worker_loop();
  void run_sample(const std::string& device_id, std::uintptr_t monitor_handle,
                  SnapbackRect monitor_rect, bool display_online_and_extended);
  void run_restore(const PendingRestore& job);
  void log(std::string line);

  std::atomic<bool> enabled_{true};
  mutable std::mutex store_mutex_;
  WindowSnapbackStore store_;

  mutable std::mutex log_mutex_;
  LogCallback log_cb_;

  std::mutex worker_mutex_;
  std::condition_variable worker_cv_;
  std::thread worker_;
  bool worker_started_{false};
  bool worker_stop_{false};
  std::uint64_t next_generation_{1};
  std::unordered_map<std::string, std::chrono::steady_clock::time_point>
      last_periodic_sample_at_;
  std::vector<PendingSample> pending_samples_;
  std::unordered_map<std::string, PendingRestore> pending_restores_;
};

}  // namespace deskmate::windows
