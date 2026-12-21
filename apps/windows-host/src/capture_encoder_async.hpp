#pragma once

#include "deskmate/windows/capture_encoder.hpp"

#include <array>
#include <thread>

namespace deskmate::windows::capture_detail {

template <typename Handle, typename WaitFn>
bool wait_for_encoder_events(const std::atomic<bool>& running, Handle work,
                             Handle wake, std::uint32_t timeout_ms,
                             WaitFn&& wait) {
  if (!running.load(std::memory_order_acquire)) {
    return false;
  }
  const std::array handles{work, wake};
  const auto count = wake != Handle{} ? 2U : 1U;
  return wait(std::span<const Handle>(handles.data(), count), timeout_ms) &&
         running.load(std::memory_order_acquire);
}

#ifdef _WIN32
void signal_win32_encoder_event(void* handle);
bool wait_for_win32_encoder_events(std::span<void* const> handles,
                                   std::uint32_t timeout_ms);
#endif

template <typename Encoder, typename Callback, typename Activation,
          typename EndStreaming, typename ReleaseSubInterfaces,
          typename QueryShutdown, typename ReleaseEventState>
void shutdown_mft_resources(
    Encoder& encoder, Callback& callback, Activation& activation,
    EndStreaming&& end_streaming, ReleaseSubInterfaces&& release_subinterfaces,
    QueryShutdown&& query_shutdown, ReleaseEventState&& release_event_state) {
  if (encoder) {
    end_streaming();
  }
  release_subinterfaces();
  if (encoder) {
    if (auto shutdown = query_shutdown()) {
      (void)shutdown->Shutdown();
    }
  }
  encoder.Reset();
  callback.Reset();
  release_event_state();
  if (activation) {
    (void)activation->ShutdownObject();
    activation.Reset();
  }
}

using MftShutdownAction = std::function<void()>;
inline constexpr auto kForegroundMftDrainTimeout = std::chrono::seconds(2);

[[nodiscard]] bool finish_retired_mft_resources(
    MftEventLifecycle* lifecycle, std::chrono::milliseconds drain_timeout,
    const MftShutdownAction& action,
    const std::atomic<bool>* stopping = nullptr);

// Once queued, an item stays owned through any number of drain timeouts.
class MftReaper {
 public:
  explicit MftReaper(
      std::chrono::milliseconds drain_timeout = std::chrono::seconds(30),
      std::chrono::milliseconds retry_delay = std::chrono::milliseconds(250));
  ~MftReaper();

  void retire(std::shared_ptr<MftEventLifecycle> lifecycle,
              MftShutdownAction action);
  [[nodiscard]] bool wait_until_idle(std::chrono::milliseconds timeout);

 private:
  struct Item {
    std::shared_ptr<MftEventLifecycle> lifecycle;
    MftShutdownAction action;
  };

  void run();

  const std::chrono::milliseconds drain_timeout_;
  const std::chrono::milliseconds retry_delay_;
  std::atomic<bool> stopping_{false};
  std::mutex mutex_;
  std::condition_variable cv_;
  std::deque<Item> queue_;
  std::shared_ptr<MftEventLifecycle> active_;
  std::thread thread_;
};

}  // namespace deskmate::windows::capture_detail
