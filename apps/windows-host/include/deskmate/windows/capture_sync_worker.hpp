#pragma once

#include <atomic>
#include <condition_variable>
#include <functional>
#include <mutex>
#include <thread>
#include <utility>

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <objbase.h>
#endif

namespace deskmate::windows {

// Dedicated per-link async coordinator that runs slow display/encoder setup
// (Parsec VDD creation, DXGI duplication, Media Foundation startup) off the
// USB heartbeat/pump thread, coalesces concurrent change requests, and
// provides clean suspend/stop barriers before teardown.
class CaptureSyncWorker {
 public:
  CaptureSyncWorker() = default;
  ~CaptureSyncWorker() { stop_and_join(); }

  CaptureSyncWorker(const CaptureSyncWorker&) = delete;
  CaptureSyncWorker& operator=(const CaptureSyncWorker&) = delete;

  void start(std::function<void()> sync_fn) {
    std::unique_lock lock(mutex_);
    join_cv_.wait(lock, [this] { return !joining_; });
    if (worker_.joinable()) {
      return;
    }
    stop_requested_ = false;
    sync_requested_ = false;
    suspended_ = false;
    running_ = false;
    joined_ = false;
    in_flight_.store(false, std::memory_order_release);
    sync_fn_ = std::move(sync_fn);
    worker_ = std::thread([this] { run(); });
  }

  // Non-blocking wakeup from link_worker_loop / UI threads.
  // When force_even_if_in_flight is false (e.g., periodic mismatch polling
  // while capture creation is already running), avoids queueing a duplicate run.
  void request_sync(bool force_even_if_in_flight = true) {
    if (!force_even_if_in_flight &&
        in_flight_.load(std::memory_order_acquire)) {
      return;
    }
    {
      std::lock_guard lock(mutex_);
      if (stop_requested_ || suspended_) {
        return;
      }
      sync_requested_ = true;
    }
    cv_.notify_one();
  }

  [[nodiscard]] bool in_flight() const noexcept {
    return in_flight_.load(std::memory_order_acquire);
  }

  // Blocks until any currently running sync_fn() finishes and prevents new
  // sync_fn() runs until resume() is called (used by standby / same-link
  // restart before tearing down capture and virtual displays).
  void suspend_and_wait() {
    std::unique_lock lock(mutex_);
    suspended_ = true;
    sync_requested_ = false;
    idle_cv_.wait(lock, [this] { return !running_; });
  }

  void resume(bool trigger_sync = false) {
    {
      std::lock_guard lock(mutex_);
      suspended_ = false;
      if (trigger_sync && !stop_requested_) {
        sync_requested_ = true;
      }
    }
    cv_.notify_one();
  }

  void request_stop() {
    {
      std::lock_guard lock(mutex_);
      stop_requested_ = true;
      sync_requested_ = false;
    }
    cv_.notify_all();
  }

  void stop_and_join() {
    std::thread to_join;
    {
      std::unique_lock lock(mutex_);
      stop_requested_ = true;
      sync_requested_ = false;
      cv_.notify_all();
      if (worker_.joinable() && !joining_) {
        joining_ = true;
        to_join = std::move(worker_);
      } else if (joining_) {
        join_cv_.wait(lock, [this] { return !joining_; });
        return;
      } else if (joined_) {
        return;
      } else {
        return;
      }
    }
    to_join.join();
    {
      std::lock_guard lock(mutex_);
      joining_ = false;
      joined_ = true;
    }
    join_cv_.notify_all();
  }

 private:
  void run() {
#ifdef _WIN32
    const HRESULT com_hr = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    const bool com_owned = SUCCEEDED(com_hr);
#endif
    for (;;) {
      std::function<void()> fn;
      {
        std::unique_lock lock(mutex_);
        cv_.wait(lock, [this] {
          return stop_requested_ || (!suspended_ && sync_requested_);
        });
        if (stop_requested_) {
          break;
        }
        sync_requested_ = false;
        running_ = true;
        in_flight_.store(true, std::memory_order_release);
        fn = sync_fn_;
      }
      if (fn) {
        fn();
      }
      {
        std::lock_guard lock(mutex_);
        running_ = false;
        in_flight_.store(false, std::memory_order_release);
      }
      idle_cv_.notify_all();
    }
#ifdef _WIN32
    if (com_owned) {
      CoUninitialize();
    }
#endif
  }

  mutable std::mutex mutex_;
  std::condition_variable cv_;
  std::condition_variable idle_cv_;
  std::condition_variable join_cv_;
  std::thread worker_;
  std::function<void()> sync_fn_;
  bool stop_requested_{false};
  bool sync_requested_{false};
  bool suspended_{false};
  bool running_{false};
  bool joining_{false};
  bool joined_{false};
  std::atomic<bool> in_flight_{false};
};

}  // namespace deskmate::windows
