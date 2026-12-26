#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <winsock2.h>
#include <windows.h>
#include <avrt.h>
#endif

#include "libusb_aoa_internal.hpp"

#if DESKMATE_HAVE_LIBUSB

#include <algorithm>
#include <chrono>
#include <cstring>
#include <thread>

namespace deskmate::windows {

LibusbBulkTransport::LibusbBulkTransport(
    libusb_device_handle* handle, std::uint8_t endpoint_in,
    std::uint8_t endpoint_out, std::string device_id, int interface_number,
    libusb_context* context, bool owns_context, UsbLinkSpeed link_speed,
    std::size_t initial_out_slots, std::function<void()> on_out_slot_fallback,
    std::uint16_t usb_bcd, std::uint16_t bulk_out_max_packet)
    : handle_(handle),
      endpoint_in_(endpoint_in),
      endpoint_out_(endpoint_out),
      interface_number_(interface_number),
      context_(context),
      owns_context_(owns_context),
      device_id_(std::move(device_id)),
      link_speed_(link_speed),
      usb_bcd_(usb_bcd),
      bulk_out_max_packet_(bulk_out_max_packet),
      active_out_slots_(
          std::clamp(initial_out_slots, kSafeOutSlotCount, kMaxOutSlotCount)),
      on_out_slot_fallback_(std::move(on_out_slot_fallback)) {
  for (std::size_t i = 0; i < kInTransferCount; ++i) {
    in_transfers_[i] = libusb_alloc_transfer(0);
  }
  for (auto& slot : out_slots_) {
    slot.transfer = libusb_alloc_transfer(0);
    slot.buffer.resize(kMaxOutTransferBytes);
  }
  events_ = std::thread([this] { event_loop(); });
  // Pre-post every IN URB so the device's replies never wait for a new
  // submit() round trip; the completion handler re-arms them immediately.
  for (std::size_t i = 0; i < kInTransferCount; ++i) {
    submit_in_transfer(i);
  }
}

LibusbBulkTransport::~LibusbBulkTransport() {
  cancel();
  if (events_.joinable()) {
    events_.join();
  }
  if (active_transfers_.load(std::memory_order_acquire) > 0 &&
      context_ != nullptr) {
    cancel_all_transfers();
    const auto hard_deadline =
        std::chrono::steady_clock::now() + std::chrono::seconds(2);
    while (active_transfers_.load(std::memory_order_acquire) > 0 &&
           std::chrono::steady_clock::now() < hard_deadline) {
      timeval tv{};
      tv.tv_sec = 0;
      tv.tv_usec = 50'000;
      const int rc =
          libusb_handle_events_timeout_completed(context_, &tv, nullptr);
      if (rc != LIBUSB_SUCCESS && rc != LIBUSB_ERROR_INTERRUPTED &&
          rc != LIBUSB_ERROR_TIMEOUT) {
        std::this_thread::sleep_for(std::chrono::milliseconds(5));
      }
    }
  }
  const bool drained = active_transfers_.load(std::memory_order_acquire) <= 0;
  if (drained) {
    free_transfers();
  }
  if (handle_ != nullptr) {
    if (drained) {
      if (interface_number_ >= 0) {
        libusb_release_interface(handle_, interface_number_);
        interface_number_ = -1;
      }
      libusb_close(handle_);
    }
    handle_ = nullptr;
  }
  if (owns_context_ && context_ != nullptr) {
    if (drained) {
      libusb_exit(context_);
    }
    context_ = nullptr;
    owns_context_ = false;
  }
}

void LibusbBulkTransport::submit_in_transfer(std::size_t index) {
  libusb_transfer* transfer = in_transfers_[index];
  if (transfer == nullptr || handle_ == nullptr ||
      stop_.load(std::memory_order_acquire)) {
    return;
  }
  libusb_fill_bulk_transfer(
      transfer, handle_, endpoint_in_, in_buffers_[index].data(),
      static_cast<int>(kInTransferBytes), &LibusbBulkTransport::on_in_complete,
      this, 0U);
  // Count before submitting: libusb may complete the URB on the event thread
  // before submit_transfer() returns to us.
  active_transfers_.fetch_add(1, std::memory_order_acq_rel);
  const int rc = libusb_submit_transfer(transfer);
  if (rc != LIBUSB_SUCCESS && rc != LIBUSB_ERROR_BUSY) {
    active_transfers_.fetch_sub(1, std::memory_order_acq_rel);
    report_error("bulk IN submit failed: " + detail::libusb_text(rc));
    if (rc == LIBUSB_ERROR_NO_DEVICE) {
      closed_.store(true, std::memory_order_release);
      cv_.notify_all();
      notify_rx();
    }
  }
}

void LIBUSB_CALL LibusbBulkTransport::on_in_complete(
    libusb_transfer* transfer) {
  if (transfer == nullptr || transfer->user_data == nullptr) {
    return;
  }
  static_cast<LibusbBulkTransport*>(transfer->user_data)
      ->handle_in_complete(transfer);
}

void LIBUSB_CALL LibusbBulkTransport::on_out_complete(
    libusb_transfer* transfer) {
  if (transfer == nullptr || transfer->user_data == nullptr) {
    return;
  }
  static_cast<LibusbBulkTransport*>(transfer->user_data)
      ->handle_out_complete(transfer);
}

void LibusbBulkTransport::handle_in_complete(libusb_transfer* transfer) {
  // Decremented at scope exit, never at entry: the destructor must not free a
  // transfer whose callback is still running.
  struct ActiveGuard {
    std::atomic<int>& counter;
    ~ActiveGuard() { counter.fetch_sub(1, std::memory_order_acq_rel); }
  } guard{active_transfers_};
  const auto found =
      std::find(in_transfers_.begin(), in_transfers_.end(), transfer);
  if (found == in_transfers_.end()) {
    return;
  }
  const std::size_t index =
      static_cast<std::size_t>(found - in_transfers_.begin());
  if (stop_.load(std::memory_order_acquire)) {
    return;
  }
  if (transfer->status == LIBUSB_TRANSFER_COMPLETED) {
    consecutive_in_errors_.store(0, std::memory_order_relaxed);
    const int transferred = transfer->actual_length;
    if (transferred > 0) {
      rx_bytes_.fetch_add(static_cast<std::uint64_t>(transferred),
                          std::memory_order_relaxed);
      {
        std::lock_guard lock(mutex_);
        if (rx_buffer_.size() + static_cast<std::size_t>(transferred) >
            detail::kMaxRxBufferBytes) {
          const std::size_t drop =
              rx_buffer_.size() + static_cast<std::size_t>(transferred) -
              detail::kMaxRxBufferBytes;
          rx_buffer_.erase(
              rx_buffer_.begin(),
              rx_buffer_.begin() + static_cast<std::ptrdiff_t>(
                                       std::min(drop, rx_buffer_.size())));
        }
        rx_buffer_.insert(rx_buffer_.end(),
                          transfer->buffer,
                          transfer->buffer + transferred);
      }
      cv_.notify_all();
      notify_rx();
    }
    submit_in_transfer(index);
    return;
  }
  if (transfer->status == LIBUSB_TRANSFER_CANCELLED ||
      transfer->status == LIBUSB_TRANSFER_NO_DEVICE) {
    if (transfer->status == LIBUSB_TRANSFER_NO_DEVICE) {
      closed_.store(true, std::memory_order_release);
      cv_.notify_all();
      notify_rx();
    } else if (!stop_.load(std::memory_order_acquire)) {
      // WinUSB aborts every queued URB on an endpoint when one transfer is
      // cancelled, so a cancellation that did not come from cancel() must
      // re-arm or the read side silently loses a slot each time.
      submit_in_transfer(index);
    }
    return;
  }
  // STALL / ERROR: fail the transport and let the host reconnect cleanly.
  // libusb_clear_halt() is a synchronous EP0 control transfer and must never
  // run from this callback: it re-enters the libusb event handler and resets
  // the device's DATA0/DATA1 toggle, which makes the Android AOA driver drop
  // the pipe. Re-arming a stalled endpoint would only spin here.
  bulk_errors_.fetch_add(1, std::memory_order_relaxed);
  const bool transient_error = transfer->status == LIBUSB_TRANSFER_ERROR &&
                               consecutive_in_errors_.fetch_add(
                                   1, std::memory_order_relaxed) + 1 < 3;
  if (transient_error && !stop_.load(std::memory_order_acquire)) {
    // IN URBs use an infinite timeout, so a stray error is usually a one-off
    // glitch; re-arm and let the next completion decide.
    submit_in_transfer(index);
    return;
  }
  report_error("bulk IN failed: " +
               std::string(libusb_error_name(transfer->status)));
  failed_.store(true, std::memory_order_release);
  notify_rx();
}

void LibusbBulkTransport::handle_out_complete(libusb_transfer* transfer) {
  struct ActiveGuard {
    std::atomic<int>& counter;
    ~ActiveGuard() { counter.fetch_sub(1, std::memory_order_acq_rel); }
  } guard{active_transfers_};
  OutSlot* slot = nullptr;
  for (auto& candidate : out_slots_) {
    if (candidate.transfer == transfer) {
      slot = &candidate;
      break;
    }
  }
  if (slot == nullptr) {
    return;
  }
  switch (transfer->status) {
    case LIBUSB_TRANSFER_COMPLETED: {
      const auto now_us = std::chrono::duration_cast<std::chrono::microseconds>(
                              std::chrono::steady_clock::now().time_since_epoch())
                              .count();
      const auto submit_us = slot->submit_us.load(std::memory_order_relaxed);
      const std::uint64_t urb_us =
          (submit_us > 0 && now_us >= submit_us)
              ? static_cast<std::uint64_t>(now_us - submit_us)
              : 0ULL;
      const std::uint64_t gap_us =
          (last_out_complete_us_ > 0 && now_us >= last_out_complete_us_)
              ? static_cast<std::uint64_t>(now_us - last_out_complete_us_)
              : 0ULL;
      last_out_complete_us_ = now_us;
      if (out_win_start_us_ == 0 || (now_us - out_win_start_us_) >= 5'000'000LL) {
        usb_urb_max_us_.store(std::max(out_win_urb_max_us_, urb_us),
                              std::memory_order_relaxed);
        usb_gap_max_us_.store(std::max(out_win_gap_max_us_, gap_us),
                              std::memory_order_relaxed);
        out_win_start_us_ = now_us;
        out_win_urb_max_us_ = urb_us;
        out_win_gap_max_us_ = gap_us;
      } else {
        if (urb_us > out_win_urb_max_us_) {
          out_win_urb_max_us_ = urb_us;
          if (urb_us > usb_urb_max_us_.load(std::memory_order_relaxed)) {
            usb_urb_max_us_.store(urb_us, std::memory_order_relaxed);
          }
        }
        if (gap_us > out_win_gap_max_us_) {
          out_win_gap_max_us_ = gap_us;
          if (gap_us > usb_gap_max_us_.load(std::memory_order_relaxed)) {
            usb_gap_max_us_.store(gap_us, std::memory_order_relaxed);
          }
        }
      }
      if (transfer->actual_length > 0) {
        tx_bytes_.fetch_add(static_cast<std::uint64_t>(transfer->actual_length),
                            std::memory_order_relaxed);
      }
      if (transfer->actual_length < transfer->length) {
        // Bytes already handed to the URB cannot be rewound, so a short write
        // would leave a hole in the framed stream. Fail the link instead: the
        // session then tears down and re-handshakes from a clean offset.
        bulk_errors_.fetch_add(1, std::memory_order_relaxed);
        write_blocked_.store(true, std::memory_order_relaxed);
        failed_.store(true, std::memory_order_release);
        notify_rx();
        report_error("bulk OUT short write: " +
                     std::to_string(transfer->actual_length) + "/" +
                     std::to_string(transfer->length));
      } else {
        consecutive_write_errors_.store(0, std::memory_order_relaxed);
      }
      break;
    }
    case LIBUSB_TRANSFER_TIMED_OUT:
      // write() already reported the full packet as accepted, so core has
      // popped it. A timed-out URB therefore leaves a hole in the framed
      // stream that no retry can fill: fail the link and re-handshake.
      // With the 2 s timeout this only fires on a genuinely wedged pipe.
      trigger_out_slot_fallback();
      write_timeouts_.fetch_add(1, std::memory_order_relaxed);
      write_blocked_.store(true, std::memory_order_relaxed);
      failed_.store(true, std::memory_order_release);
      notify_rx();
      report_error("bulk OUT timed out after " +
                   std::to_string(write_timeout_ms_.load(
                       std::memory_order_relaxed)) +
                   "ms");
      break;
    case LIBUSB_TRANSFER_NO_DEVICE:
      closed_.store(true, std::memory_order_release);
      cv_.notify_all();
      notify_rx();
      break;
    case LIBUSB_TRANSFER_CANCELLED:
      break;
    default:
      trigger_out_slot_fallback();
      bulk_errors_.fetch_add(1, std::memory_order_relaxed);
      write_blocked_.store(true, std::memory_order_relaxed);
      failed_.store(true, std::memory_order_release);
      notify_rx();
      report_error("bulk OUT failed: " +
                   std::string(libusb_error_name(transfer->status)));
      break;
  }
  slot->busy.store(false, std::memory_order_release);
  out_complete_seq_.fetch_add(1, std::memory_order_acq_rel);
  // A queued frame was refused for lack of a free URB; now that one retired,
  // wake the link worker instead of letting it poll every 1 ms.
  if (out_wake_needed_.exchange(false, std::memory_order_acq_rel) ||
      write_blocked_.load(std::memory_order_acquire)) {
    notify_rx();
  }
}

void LibusbBulkTransport::event_loop() {
#ifdef _WIN32
  SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_HIGHEST);
  DWORD task_index = 0;
  HANDLE mmcs = AvSetMmThreadCharacteristicsW(L"Pro Audio", &task_index);
  if (mmcs != nullptr) {
    (void)AvSetMmThreadPriority(mmcs, AVRT_PRIORITY_HIGH);
  }
  struct MmcsGuard {
    HANDLE handle;
    ~MmcsGuard() {
      if (handle != nullptr) {
        (void)AvRevertMmThreadCharacteristics(handle);
      }
    }
  } mmcs_guard{mmcs};
#endif
  auto drain_deadline = std::chrono::steady_clock::time_point{};
  while (true) {
    const bool stopping = stop_.load(std::memory_order_acquire);
    if (stopping) {
      if (active_transfers_.load(std::memory_order_acquire) <= 0) {
        return;
      }
      if (drain_deadline.time_since_epoch().count() == 0) {
        drain_deadline =
            std::chrono::steady_clock::now() + std::chrono::seconds(1);
      } else if (std::chrono::steady_clock::now() > drain_deadline) {
        return;
      }
    }
    timeval tv{};
    tv.tv_sec = 0;
    tv.tv_usec = 5'000;
    const int rc =
        libusb_handle_events_timeout_completed(context_, &tv, nullptr);
    if (rc != LIBUSB_SUCCESS && rc != LIBUSB_ERROR_INTERRUPTED &&
        rc != LIBUSB_ERROR_TIMEOUT) {
      report_error("libusb_handle_events failed: " + detail::libusb_text(rc));
      if (rc == LIBUSB_ERROR_NO_DEVICE || rc == LIBUSB_ERROR_IO) {
        // Keep draining: in-flight URBs still have to complete their
        // callbacks before the transport is destroyed.
        closed_.store(true, std::memory_order_release);
        notify_rx();
        // handle_events() returns immediately once the device is gone; sleep
        // rather than spin until the outstanding callbacks drain.
        std::this_thread::sleep_for(std::chrono::milliseconds(5));
      }
    }
  }
}

void LibusbBulkTransport::free_transfers() {
  for (auto*& transfer : in_transfers_) {
    if (transfer != nullptr) {
      libusb_free_transfer(transfer);
      transfer = nullptr;
    }
  }
  for (auto& slot : out_slots_) {
    if (slot.transfer != nullptr) {
      libusb_free_transfer(slot.transfer);
      slot.transfer = nullptr;
    }
  }
}

void LibusbBulkTransport::cancel_all_transfers() {
  for (auto* transfer : in_transfers_) {
    if (transfer != nullptr) {
      (void)libusb_cancel_transfer(transfer);
    }
  }
  for (auto& slot : out_slots_) {
    if (slot.transfer != nullptr) {
      (void)libusb_cancel_transfer(slot.transfer);
    }
  }
}

void LibusbBulkTransport::report_error(const std::string& message) {
  {
    std::lock_guard lock(mutex_);
    last_error_ = message;
  }
}

void LibusbBulkTransport::set_stream_fps(int fps) {
  // Async URBs do not block the sender, so scaling the timeout by frame rate
  // is counter-productive: at 120 Hz it used to become 25 ms, and every URB
  // in a 6-slot pipeline started counting down at submit time. On WinUSB one
  // expired URB calls WinUsb_AbortPipe() and cancels the whole endpoint, which
  // is exactly what made the link drop mid-stream. Keep a generous bound and
  // let the session heartbeat decide whether the device is gone.
  (void)fps;
  write_timeout_ms_.store(2000, std::memory_order_release);
}

void LibusbBulkTransport::wake_reader() { cv_.notify_all(); }

void LibusbBulkTransport::set_rx_callback(std::function<void()> callback) {
  std::lock_guard lock(rx_cb_mutex_);
  rx_callback_ = std::move(callback);
}

bool LibusbBulkTransport::consume_until_client_hello() {
  std::lock_guard lock(mutex_);
  while (rx_buffer_.size() >= 33U) {
    if (rx_buffer_[0] != 'D' || rx_buffer_[1] != 'M') {
      rx_buffer_.pop_front();
      continue;
    }
    const std::uint8_t version = rx_buffer_[2];
    const std::uint8_t type = rx_buffer_[3];
    const std::uint32_t payload_len =
        static_cast<std::uint32_t>(rx_buffer_[20]) |
        (static_cast<std::uint32_t>(rx_buffer_[21]) << 8U) |
        (static_cast<std::uint32_t>(rx_buffer_[22]) << 16U) |
        (static_cast<std::uint32_t>(rx_buffer_[23]) << 24U);
    if (version != 1U || payload_len > 65536U) {
      rx_buffer_.pop_front();
      continue;
    }
    const std::size_t total_len = 32U + static_cast<std::size_t>(payload_len);
    if (rx_buffer_.size() < total_len) {
      return false;
    }
    if (type == 0x04U && payload_len >= 1U && rx_buffer_[32] == 0x01U) {
      return true;
    }
    rx_buffer_.erase(
        rx_buffer_.begin(),
        rx_buffer_.begin() + static_cast<std::ptrdiff_t>(total_len));
  }
  return false;
}

void LibusbBulkTransport::drain_rx() {
  std::lock_guard lock(mutex_);
  rx_buffer_.clear();
}

bool LibusbBulkTransport::consume_write_blocked() noexcept {
  return write_blocked_.exchange(false, std::memory_order_relaxed);
}

void LibusbBulkTransport::notify_rx() {
  std::function<void()> cb;
  {
    std::lock_guard lock(rx_cb_mutex_);
    cb = rx_callback_;
  }
  if (cb) {
    cb();
  }
}

void LibusbBulkTransport::trigger_out_slot_fallback() {
  const std::size_t previous =
      active_out_slots_.exchange(kSafeOutSlotCount, std::memory_order_acq_rel);
  if (previous > kSafeOutSlotCount &&
      !out_slot_fallback_notified_.exchange(true, std::memory_order_acq_rel) &&
      on_out_slot_fallback_) {
    on_out_slot_fallback_();
  }
}

deskmate::protocol::IoResult LibusbBulkTransport::read(
    std::span<std::uint8_t> destination) {
  std::lock_guard lock(mutex_);
  if (!rx_buffer_.empty()) {
    const std::size_t take = std::min(destination.size(), rx_buffer_.size());
    std::copy_n(rx_buffer_.begin(), take, destination.begin());
    rx_buffer_.erase(rx_buffer_.begin(),
                     rx_buffer_.begin() + static_cast<std::ptrdiff_t>(take));
    return {deskmate::protocol::IoStatus::Ok, take};
  }
  if (closed_.load(std::memory_order_acquire)) {
    return {deskmate::protocol::IoStatus::Closed, 0};
  }
  if (failed_.load(std::memory_order_acquire)) {
    return {deskmate::protocol::IoStatus::Error, 0};
  }
  return {deskmate::protocol::IoStatus::WouldBlock, 0};
}

deskmate::protocol::IoResult LibusbBulkTransport::write(
    std::span<const std::uint8_t> source) {
  if (handle_ == nullptr || closed_.load(std::memory_order_acquire)) {
    return {deskmate::protocol::IoStatus::Closed, 0};
  }
  if (failed_.load(std::memory_order_acquire)) {
    // An async URB that died mid-packet already left a hole in the framed
    // stream, so no later write can repair it: report a hard error and let the
    // session re-handshake from a clean offset.
    return {deskmate::protocol::IoStatus::Error, 0};
  }
  if (source.empty()) {
    return {deskmate::protocol::IoStatus::Ok, 0};
  }
  // ByteIo allows partial writes, and core already advances its offset by the
  // returned byte count. A large keyframe must therefore be split into
  // <= kMaxOutTransferBytes chunks, avoiding exact 512/1024B multiples so
  // HarmonyOS f_accessory never coalesces adjacent transfers across 16 KiB.
  const std::size_t chunk =
      select_bulk_out_chunk_bytes(source.size(), kMaxOutTransferBytes);
  // Find a free slot; the whole point of the pool is that a submit never
  // blocks the pump thread waiting for the previous URB to retire.
  // Re-check out_complete_seq_ once on contention so a completion racing with
  // the scan retries immediately instead of sleeping on a coalesced wakeup.
  const std::size_t slot_limit = std::clamp(
      active_out_slots_.load(std::memory_order_acquire), kSafeOutSlotCount,
      kMaxOutSlotCount);
  OutSlot* slot = nullptr;
  for (int attempt = 0; attempt < 2 && slot == nullptr; ++attempt) {
    const std::uint64_t seq_before =
        out_complete_seq_.load(std::memory_order_acquire);
    for (std::size_t i = 0; i < slot_limit; ++i) {
      auto& candidate = out_slots_[i];
      if (candidate.transfer == nullptr) {
        continue;
      }
      bool expected = false;
      if (candidate.busy.compare_exchange_strong(
              expected, true, std::memory_order_acq_rel)) {
        slot = &candidate;
        break;
      }
    }
    if (slot == nullptr) {
      out_wake_needed_.store(true, std::memory_order_release);
      if (out_complete_seq_.load(std::memory_order_acquire) != seq_before) {
        continue;
      }
      usb_blocked_count_.fetch_add(1, std::memory_order_relaxed);
      write_blocked_.store(true, std::memory_order_release);
      return {deskmate::protocol::IoStatus::WouldBlock, 0};
    }
  }
  out_wake_needed_.store(false, std::memory_order_release);
  std::memcpy(slot->buffer.data(), source.data(), chunk);
  slot->submit_us.store(
      std::chrono::duration_cast<std::chrono::microseconds>(
          std::chrono::steady_clock::now().time_since_epoch())
          .count(),
      std::memory_order_relaxed);
  libusb_fill_bulk_transfer(
      slot->transfer, handle_, endpoint_out_, slot->buffer.data(),
      static_cast<int>(chunk),
      &LibusbBulkTransport::on_out_complete, this,
      static_cast<unsigned>(write_timeout_ms_.load(std::memory_order_relaxed)));
  active_transfers_.fetch_add(1, std::memory_order_acq_rel);
  const int rc = libusb_submit_transfer(slot->transfer);
  if (rc != LIBUSB_SUCCESS) {
    active_transfers_.fetch_sub(1, std::memory_order_acq_rel);
    slot->busy.store(false, std::memory_order_release);
    out_wake_needed_.store(true, std::memory_order_release);
    report_error("bulk OUT submit failed: " + detail::libusb_text(rc));
    write_blocked_.store(true, std::memory_order_release);
    if (rc == LIBUSB_ERROR_NO_DEVICE) {
      bulk_errors_.fetch_add(1, std::memory_order_relaxed);
      closed_.store(true, std::memory_order_release);
      notify_rx();
      return {deskmate::protocol::IoStatus::Closed, 0};
    }
    if (rc != LIBUSB_ERROR_NO_MEM && rc != LIBUSB_ERROR_BUSY) {
      bulk_errors_.fetch_add(1, std::memory_order_relaxed);
      trigger_out_slot_fallback();
    }
    return {deskmate::protocol::IoStatus::WouldBlock, 0};
  }
  return {deskmate::protocol::IoStatus::Ok, chunk};
}

void LibusbBulkTransport::cancel() {
  if (stop_.exchange(true, std::memory_order_acq_rel)) {
    return;
  }
  cancel_all_transfers();
  wake_reader();
  notify_rx();
}

bool LibusbBulkTransport::alive() const {
  return handle_ != nullptr && !stop_.load(std::memory_order_acquire) &&
         !closed_.load(std::memory_order_acquire) &&
         !failed_.load(std::memory_order_acquire);
}

bool LibusbBulkTransport::rearm_after_cancel() {
  if (handle_ == nullptr || closed_.load(std::memory_order_acquire) ||
      failed_.load(std::memory_order_acquire)) {
    return false;
  }
  if (!stop_.load(std::memory_order_acquire)) {
    return true;
  }
  if (events_.joinable()) {
    events_.join();
  }
  if (closed_.load(std::memory_order_acquire) ||
      failed_.load(std::memory_order_acquire) ||
      active_transfers_.load(std::memory_order_acquire) != 0) {
    return false;
  }
  {
    std::lock_guard lock(mutex_);
    rx_buffer_.clear();
    last_error_.clear();
  }
  for (auto& slot : out_slots_) {
    slot.busy.store(false, std::memory_order_release);
  }
  write_blocked_.store(false, std::memory_order_release);
  out_wake_needed_.store(false, std::memory_order_release);
  consecutive_in_errors_.store(0, std::memory_order_relaxed);
  consecutive_write_errors_.store(0, std::memory_order_relaxed);
  stop_.store(false, std::memory_order_release);
  events_ = std::thread([this] { event_loop(); });
  for (std::size_t i = 0; i < kInTransferCount; ++i) {
    submit_in_transfer(i);
  }
  return alive();
}

}  // namespace deskmate::windows

#else  // !DESKMATE_HAVE_LIBUSB

namespace deskmate::windows {

// Stub build: link/session logic still compiles and is testable, but there is
// no USB backend until libusb is provided (vcpkg or portable build on Windows).
LibusbBulkTransport::LibusbBulkTransport(
    libusb_device_handle* handle, std::uint8_t endpoint_in,
    std::uint8_t endpoint_out, std::string device_id, int interface_number,
    libusb_context* context, bool owns_context, UsbLinkSpeed link_speed,
    std::size_t initial_out_slots, std::function<void()> on_out_slot_fallback,
    std::uint16_t usb_bcd, std::uint16_t bulk_out_max_packet)
    : handle_(handle),
      endpoint_in_(endpoint_in),
      endpoint_out_(endpoint_out),
      interface_number_(interface_number),
      context_(context),
      owns_context_(owns_context),
      device_id_(std::move(device_id)),
      link_speed_(link_speed),
      usb_bcd_(usb_bcd),
      bulk_out_max_packet_(bulk_out_max_packet),
      active_out_slots_(
          initial_out_slots < kSafeOutSlotCount
              ? kSafeOutSlotCount
              : (initial_out_slots > kMaxOutSlotCount ? kMaxOutSlotCount
                                                      : initial_out_slots)),
      on_out_slot_fallback_(std::move(on_out_slot_fallback)) {}

LibusbBulkTransport::~LibusbBulkTransport() = default;

deskmate::protocol::IoResult LibusbBulkTransport::read(
    std::span<std::uint8_t>) {
  return {deskmate::protocol::IoStatus::Closed, 0};
}

deskmate::protocol::IoResult LibusbBulkTransport::write(
    std::span<const std::uint8_t>) {
  return {deskmate::protocol::IoStatus::Closed, 0};
}

void LibusbBulkTransport::cancel() {}
void LibusbBulkTransport::wake_reader() {}
void LibusbBulkTransport::notify_rx() {}
void LibusbBulkTransport::trigger_out_slot_fallback() {}
void LibusbBulkTransport::set_rx_callback(std::function<void()>) {}
bool LibusbBulkTransport::consume_until_client_hello() { return false; }
void LibusbBulkTransport::drain_rx() {}
void LibusbBulkTransport::set_stream_fps(int) {}
bool LibusbBulkTransport::consume_write_blocked() noexcept { return false; }
bool LibusbBulkTransport::alive() const { return false; }
bool LibusbBulkTransport::rearm_after_cancel() { return false; }
void LIBUSB_CALL LibusbBulkTransport::on_in_complete(libusb_transfer*) {}
void LIBUSB_CALL LibusbBulkTransport::on_out_complete(libusb_transfer*) {}
void LibusbBulkTransport::event_loop() {}
void LibusbBulkTransport::submit_in_transfer(std::size_t) {}
void LibusbBulkTransport::handle_in_complete(libusb_transfer*) {}
void LibusbBulkTransport::handle_out_complete(libusb_transfer*) {}
void LibusbBulkTransport::cancel_all_transfers() {}
void LibusbBulkTransport::free_transfers() {}
void LibusbBulkTransport::report_error(const std::string&) {}

}  // namespace deskmate::windows

#endif  // DESKMATE_HAVE_LIBUSB
