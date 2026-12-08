#pragma once

#include "deskmate/byte_io.hpp"

#include <atomic>
#include <condition_variable>
#include <cstddef>
#include <cstdint>
#include <deque>
#include <mutex>
#include <thread>
#include <vector>

namespace deskmate::android {

// ByteIo over Android's UsbManager.openAccessory() descriptor.
//
// Java owns the ParcelFileDescriptor and closes it after requestStop(); this
// class only borrows the integer fd.
//
// Two read modes are supported:
//   1. Default synchronous mode (used by host POSIX pipe contract tests):
//      reads are gated by poll(POLLIN) via note_poll().
//   2. Async reader mode (start_async_reader(), used by ClientEngine on
//      Android): a dedicated reader thread polls /dev/usb_accessory for POLLIN
//      (plus a private stop eventfd/pipe) before each single read(), then
//      pushes chunks into a bounded queue while waking wake_fd(). HarmonyOS'
//      f_accessory driver (used by Huawei's ZhuoYiTong container) ignores
//      O_NONBLOCK and blocks inside read() when no data is pending, so read()
//      must never be issued without a POLLIN gate. Isolating read() on its own
//      thread also ensures outbound keyboard/trackpad writes are never stalled.
class AccessoryIo final : public deskmate::protocol::ByteIo {
 public:
  explicit AccessoryIo(int descriptor);
  ~AccessoryIo() override;

  AccessoryIo(const AccessoryIo&) = delete;
  AccessoryIo& operator=(const AccessoryIo&) = delete;

  void start_async_reader();
  void stop_async_reader();
  [[nodiscard]] bool async_reader_active() const {
    return async_reader_.load(std::memory_order_acquire);
  }
  [[nodiscard]] bool has_queued_read() const;

  [[nodiscard]] deskmate::protocol::IoResult read(
      std::span<std::uint8_t> destination) override;
  [[nodiscard]] deskmate::protocol::IoResult write(
      std::span<const std::uint8_t> source) override;
  void cancel() override;
  void reset_for_new_session() noexcept;
  void wake();

  // Called by the worker after poll() reports readiness.
  void note_poll(int revents);
  [[nodiscard]] bool valid() const { return descriptor_ >= 0; }
  [[nodiscard]] bool hung_up() const { return hung_up_.load(std::memory_order_acquire); }
  [[nodiscard]] int wake_fd() const { return wake_fd_; }

  struct Stats {
    std::uint64_t bytes_read{};
    std::uint64_t bytes_written{};
    std::uint64_t read_errors{};
    std::uint64_t write_errors{};
    std::uint64_t read_would_block{};
    std::uint64_t write_would_block{};
    std::uint64_t partial_writes{};
    std::size_t read_buffer_bytes{};
  };
  [[nodiscard]] Stats stats() const;

 private:
  void reader_loop();
  void drain_reader_stop();
  void signal_reader_stop();

  int descriptor_ = -1;
  int wake_fd_ = -1;
  // eventfd is Linux-only; the host contract test and any POSIX fallback use a
  // pipe, so the write side is tracked separately.
  int wake_write_fd_ = -1;
  // Wakes the async reader out of poll() on stop_async_reader().
  int reader_stop_fd_ = -1;
  int reader_stop_write_fd_ = -1;
  std::atomic<bool> cancelled_{false};
  std::atomic<bool> hung_up_{false};
  std::atomic<bool> async_reader_{false};
  std::atomic<bool> stop_reader_{false};
  std::atomic<bool> reader_exited_{false};
  std::atomic<int> read_permits_{0};
  std::atomic<std::size_t> read_size_{16U * 1024U};
  std::atomic<std::uint64_t> bytes_read_{0};
  std::atomic<std::uint64_t> bytes_written_{0};
  std::atomic<std::uint64_t> read_errors_{0};
  std::atomic<std::uint64_t> write_errors_{0};
  std::atomic<std::uint64_t> read_would_block_{0};
  std::atomic<std::uint64_t> write_would_block_{0};
  std::atomic<std::uint64_t> partial_writes_{0};

  // Synchronous-mode staging buffer.
  mutable std::mutex mutex_;
  std::vector<std::uint8_t> staging_;
  std::size_t staged_offset_{};
  std::size_t staged_length_{};

  // Async reader queue (full-duplex isolation from write()).
  mutable std::mutex rx_mutex_;
  std::condition_variable rx_cv_;
  std::deque<std::vector<std::uint8_t>> rx_queue_;
  std::size_t rx_head_offset_{};
  std::size_t rx_buffered_bytes_{};
  bool rx_fatal_error_{false};
  std::thread reader_thread_;
};

}  // namespace deskmate::android
