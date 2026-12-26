#include "BridgeInternal.hpp"
#include "deskmate/platform/aoa.hpp"

#ifdef __APPLE__
#include <pthread/qos.h>
#endif

#include <algorithm>
#include <cstring>

namespace deskmate::macos_bridge {

bool is_accessory(std::uint16_t vendor_id, std::uint16_t product_id) {
  return vendor_id == kAccessoryVendorId &&
         product_id >= kAccessoryProductIdMin &&
         product_id <= kAccessoryProductIdMax;
}

bool is_hdc_device(std::uint16_t vendor_id, std::uint16_t product_id) {
  return vendor_id == kHdcVendorId && product_id == kHdcProductId;
}

bool is_known_mobile_vendor(std::uint16_t vendor_id) noexcept {
  return deskmate::platform::is_known_mobile_vendor(vendor_id);
}

bool has_adb_or_hdc_interface_info(
    std::span<const InterfaceInfo> ifaces) noexcept {
  for (const auto &iface : ifaces) {
    // ADB: FF/42/01, Fastboot: FF/42/03, HDC: FF/50/01
    if (iface.cls == 0xFF &&
        ((iface.sub_cls == 0x42 &&
          (iface.proto == 0x01 || iface.proto == 0x03)) ||
         (iface.sub_cls == 0x50 && iface.proto == 0x01))) {
      return true;
    }
  }
  return false;
}

bool has_rndis_interface_info(
    std::span<const InterfaceInfo> ifaces) noexcept {
  for (const auto &iface : ifaces) {
    // RNDIS over Communications (02/02/FF), Wireless Controller (E0/01/03),
    // Miscellaneous (EF/04/01), or Huawei/HiSilicon vendor RNDIS (FF/01/03,
    // FF/02/03).
    if ((iface.cls == 0x02 && iface.sub_cls == 0x02 && iface.proto == 0xFF) ||
        (iface.cls == 0xE0 && iface.sub_cls == 0x01 && iface.proto == 0x03) ||
        (iface.cls == 0xEF && iface.sub_cls == 0x04 && iface.proto == 0x01) ||
        (iface.cls == 0xFF && (iface.sub_cls == 0x01 || iface.sub_cls == 0x02) &&
         iface.proto == 0x03)) {
      return true;
    }
  }
  return false;
}

bool has_usb_network_interface_info(
    std::span<const InterfaceInfo> ifaces) noexcept {
  if (has_rndis_interface_info(ifaces)) {
    return true;
  }
  for (const auto &iface : ifaces) {
    // CDC NCM: 02/0D
    if (iface.cls == 0x02 && iface.sub_cls == 0x0D) {
      return true;
    }
    // CDC ECM: 02/06
    if (iface.cls == 0x02 && iface.sub_cls == 0x06) {
      return true;
    }
    // CDC EEM: 02/0C (typically proto 0x07)
    if (iface.cls == 0x02 && iface.sub_cls == 0x0C) {
      return true;
    }
    // Huawei/HiSilicon vendor-specific USB tethering interfaces (FF/02/16,
    // FF/03/16). Does not collide with ADB (FF/42/01), Fastboot (FF/42/03),
    // HDC (FF/50/01), or AOA (FF/FF/00).
    if (iface.cls == 0xFF &&
        (iface.sub_cls == 0x02 || iface.sub_cls == 0x03) &&
        iface.proto == 0x16) {
      return true;
    }
  }
  return false;
}

bool has_aoa_bulk_interface_info(
    std::span<const InterfaceInfo> ifaces) noexcept {
  for (const auto &iface : ifaces) {
    if (iface.cls == 0xFF && iface.sub_cls == 0xFF && iface.proto == 0x00 &&
        iface.bulk_in >= 0 && iface.bulk_out >= 0) {
      return true;
    }
  }
  return false;
}

bool is_non_mobile_peripheral_info(
    std::uint8_t device_class, std::span<const InterfaceInfo> ifaces) noexcept {
  if (device_class == LIBUSB_CLASS_HUB) {
    return true;
  }
  // Charging-only phones may expose zero interfaces; never exclude those.
  if (ifaces.empty()) {
    return false;
  }
  // Do NOT exclude Audio/MIDI (0x01): Android devices (e.g. OPPO 18D1:4EE8)
  // can expose Audio/MIDI-only configurations while still supporting AOA EP0.
  for (const auto &iface : ifaces) {
    switch (iface.cls) {
      case LIBUSB_CLASS_HID:
      case LIBUSB_CLASS_HUB:
      case LIBUSB_CLASS_MASS_STORAGE:
      case LIBUSB_CLASS_PRINTER:
      case LIBUSB_CLASS_SMART_CARD:
        break;
      default:
        return false;
    }
  }
  return true;
}

bool is_accessory_info(std::uint16_t vendor_id, std::uint16_t product_id,
                       std::span<const InterfaceInfo> ifaces) noexcept {
  if (has_usb_network_interface_info(ifaces)) {
    return false;
  }
  return is_accessory(vendor_id, product_id) ||
         (vendor_id == kHdcVendorId && has_aoa_bulk_interface_info(ifaces));
}

bool is_aoa_switch_candidate_info(
    std::uint16_t vendor_id, std::uint16_t product_id,
    std::uint8_t device_class, std::span<const InterfaceInfo> ifaces) noexcept {
  if (is_accessory_info(vendor_id, product_id, ifaces)) {
    return false;
  }
  if (has_usb_network_interface_info(ifaces)) {
    return false;
  }
  if (is_hdc_device(vendor_id, product_id)) {
    return true;
  }
  if (has_adb_or_hdc_interface_info(ifaces)) {
    return true;
  }
  if (is_non_mobile_peripheral_info(device_class, ifaces)) {
    return false;
  }
  return is_known_mobile_vendor(vendor_id);
}

std::string libusb_text(int rc) { return libusb_error_name(rc); }

UsbByteIo::AsyncState::~AsyncState() {
  if (active_transfers.load(std::memory_order_acquire) > 0) {
    return;
  }
  for (auto *&transfer : in_transfers) {
    if (transfer != nullptr) {
      libusb_free_transfer(transfer);
      transfer = nullptr;
    }
  }
  for (auto &slot : out_slots) {
    if (slot.transfer != nullptr) {
      libusb_free_transfer(slot.transfer);
      slot.transfer = nullptr;
    }
  }
}

UsbByteIo::UsbByteIo(libusb_device_handle *handle, std::uint8_t endpoint_in,
                     std::uint8_t endpoint_out,
                     std::atomic<std::uint64_t> *rx_bytes,
                     std::atomic<std::uint64_t> *tx_bytes,
                     std::atomic<std::uint64_t> *bulk_errors,
                     std::atomic<std::uint64_t> *write_timeouts,
                     std::atomic<std::uint64_t> *write_timeout_bytes,
                     std::function<void()> on_rx_ready, libusb_context *context)
    : state_(std::make_shared<AsyncState>()) {
  state_->handle = handle;
  state_->context = context;
  state_->endpoint_in = endpoint_in;
  state_->endpoint_out = endpoint_out;
  state_->rx_bytes = rx_bytes;
  state_->tx_bytes = tx_bytes;
  state_->bulk_errors = bulk_errors;
  state_->write_timeouts = write_timeouts;
  state_->write_timeout_bytes = write_timeout_bytes;
  state_->on_rx_ready = std::move(on_rx_ready);
  if (state_->handle != nullptr) {
    for (std::size_t i = 0; i < kInTransferCount; ++i) {
      state_->in_transfers[i] = libusb_alloc_transfer(0);
      state_->in_cookies[i].index = i;
    }
    for (std::size_t i = 0; i < kOutSlotCount; ++i) {
      state_->out_slots[i].transfer = libusb_alloc_transfer(0);
      state_->out_slots[i].buffer.resize(kMaxOutTransferBytes);
      state_->out_slots[i].cookie.index = i;
    }
    events_thread_ = std::thread([this] { event_loop(); });
    for (std::size_t i = 0; i < kInTransferCount; ++i) {
      submit_in_transfer(state_, i);
    }
  }
}

UsbByteIo::~UsbByteIo() {
  cancel();
  if (events_thread_.joinable()) {
    events_thread_.join();
  }
  // Detach raw pointers to owner DeviceLink atomics and callback before returning,
  // so any transfer callback that completes after the drain deadline cannot UAF.
  {
    std::lock_guard lock(state_->callback_mutex);
    state_->rx_bytes = nullptr;
    state_->tx_bytes = nullptr;
    state_->bulk_errors = nullptr;
    state_->write_timeouts = nullptr;
    state_->write_timeout_bytes = nullptr;
    state_->on_rx_ready = nullptr;
  }
}

deskmate::protocol::IoResult UsbByteIo::read(
    std::span<std::uint8_t> destination) {
  auto &state = *state_;
  if (state.handle != nullptr) {
    std::lock_guard lock(state.rx_mutex);
    if (!state.rx_buffer.empty()) {
      const std::size_t take =
          std::min(destination.size(), state.rx_buffer.size());
      std::copy_n(state.rx_buffer.begin(), take, destination.data());
      state.rx_buffer.erase(
          state.rx_buffer.begin(),
          state.rx_buffer.begin() + static_cast<std::ptrdiff_t>(take));
      return {deskmate::protocol::IoStatus::Ok, take};
    }
    if (state.closed.load(std::memory_order_acquire)) {
      return {deskmate::protocol::IoStatus::Closed, 0};
    }
    if (state.in_failed.load(std::memory_order_acquire) ||
        state.out_failed.load(std::memory_order_acquire)) {
      return {deskmate::protocol::IoStatus::Error, 0};
    }
    return {deskmate::protocol::IoStatus::WouldBlock, 0};
  }

  int transferred = 0;
  const int rc = libusb_bulk_transfer(
      state.handle, state.endpoint_in, destination.data(),
      static_cast<int>(destination.size()), &transferred, kReadTimeoutMs);
  if (rc == LIBUSB_SUCCESS || rc == LIBUSB_ERROR_TIMEOUT) {
    if (transferred == 0) {
      return {deskmate::protocol::IoStatus::WouldBlock, 0};
    }
    std::lock_guard lock(state.callback_mutex);
    if (state.rx_bytes != nullptr) {
      state.rx_bytes->fetch_add(static_cast<std::uint64_t>(transferred));
    }
    return {deskmate::protocol::IoStatus::Ok,
            static_cast<std::size_t>(transferred)};
  }
  if (rc == LIBUSB_ERROR_NO_DEVICE) {
    return {deskmate::protocol::IoStatus::Closed, 0};
  }
  {
    std::lock_guard lock(state.callback_mutex);
    if (state.bulk_errors != nullptr) {
      state.bulk_errors->fetch_add(1);
    }
  }
  return {deskmate::protocol::IoStatus::Error, 0};
}

deskmate::protocol::IoResult UsbByteIo::write(
    std::span<const std::uint8_t> source) {
  auto &state = *state_;
  if (state.handle != nullptr) {
    if (state.closed.load(std::memory_order_acquire)) {
      return {deskmate::protocol::IoStatus::Closed, 0};
    }
    if (state.in_failed.load(std::memory_order_acquire) ||
        state.out_failed.load(std::memory_order_acquire)) {
      return {deskmate::protocol::IoStatus::Error, 0};
    }
    if (source.empty()) {
      return {deskmate::protocol::IoStatus::Ok, 0};
    }
    const std::size_t chunk =
        select_bulk_out_chunk_bytes(source.size(), kMaxOutTransferBytes);
    OutSlot *slot = nullptr;
    for (int attempt = 0; attempt < 2 && slot == nullptr; ++attempt) {
      const std::uint64_t seq_before =
          state.out_complete_seq.load(std::memory_order_acquire);
      for (auto &candidate : state.out_slots) {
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
        state.out_wake_needed.store(true, std::memory_order_release);
        if (state.out_complete_seq.load(std::memory_order_acquire) !=
            seq_before) {
          // A transfer completed while scanning slots; retry immediately
          // instead of sleeping on a coalesced wait_for timer.
          continue;
        }
        state.write_blocked.store(true, std::memory_order_release);
        return {deskmate::protocol::IoStatus::WouldBlock, 0};
      }
    }
    state.out_wake_needed.store(false, std::memory_order_release);
    std::memcpy(slot->buffer.data(), source.data(), chunk);
    bool wake_after_submit = false;
    bool no_device = false;
    {
      std::lock_guard lock(state.transfer_mutex);
      if (state.stop.load(std::memory_order_acquire) ||
          state.closed.load(std::memory_order_acquire)) {
        slot->busy.store(false, std::memory_order_release);
        return {deskmate::protocol::IoStatus::Closed, 0};
      }
      slot->cookie.owner = state_;
      libusb_fill_bulk_transfer(
          slot->transfer, state.handle, state.endpoint_out,
          slot->buffer.data(), static_cast<int>(chunk),
          &UsbByteIo::on_out_complete, &slot->cookie, kAsyncWriteTimeoutMs);
      state.active_transfers.fetch_add(1, std::memory_order_acq_rel);
      const int rc = libusb_submit_transfer(slot->transfer);
      if (rc != LIBUSB_SUCCESS) {
        slot->cookie.owner.reset();
        state.active_transfers.fetch_sub(1, std::memory_order_acq_rel);
        slot->busy.store(false, std::memory_order_release);
        state.out_wake_needed.store(true, std::memory_order_release);
        state.write_blocked.store(true, std::memory_order_release);
        if (rc != LIBUSB_ERROR_NO_MEM && rc != LIBUSB_ERROR_BUSY) {
          std::lock_guard cb_lock(state.callback_mutex);
          if (state.bulk_errors != nullptr) {
            state.bulk_errors->fetch_add(1, std::memory_order_relaxed);
          }
        }
        if (rc == LIBUSB_ERROR_NO_DEVICE) {
          state.closed.store(true, std::memory_order_release);
          wake_after_submit = true;
          no_device = true;
        } else {
          return {deskmate::protocol::IoStatus::WouldBlock, 0};
        }
      }
    }
    if (wake_after_submit) {
      notify_wake(state_);
    }
    if (no_device) {
      return {deskmate::protocol::IoStatus::Closed, 0};
    }
    return {deskmate::protocol::IoStatus::Ok, chunk};
  }

  int transferred = 0;
  const int rc = libusb_bulk_transfer(
      state.handle, state.endpoint_out,
      const_cast<unsigned char *>(source.data()),
      static_cast<int>(source.size()), &transferred, kWriteTimeoutMs);
  if (rc == LIBUSB_ERROR_TIMEOUT) {
    std::lock_guard cb_lock(state.callback_mutex);
    if (state.write_timeouts != nullptr) {
      state.write_timeouts->fetch_add(1, std::memory_order_relaxed);
    }
    if (transferred > 0 && state.write_timeout_bytes != nullptr) {
      state.write_timeout_bytes->fetch_add(
          static_cast<std::uint64_t>(transferred), std::memory_order_relaxed);
    }
  }
  // A timed-out bulk write may have sent a prefix; retry only its suffix.
  if (rc == LIBUSB_SUCCESS || rc == LIBUSB_ERROR_TIMEOUT) {
    if (transferred == 0) {
      state.write_blocked.store(true, std::memory_order_relaxed);
      return {deskmate::protocol::IoStatus::WouldBlock, 0};
    }
    {
      std::lock_guard cb_lock(state.callback_mutex);
      if (state.tx_bytes != nullptr) {
        state.tx_bytes->fetch_add(static_cast<std::uint64_t>(transferred));
      }
    }
    return {deskmate::protocol::IoStatus::Ok,
            static_cast<std::size_t>(transferred)};
  }
  if (rc == LIBUSB_ERROR_NO_DEVICE) {
    return {deskmate::protocol::IoStatus::Closed, 0};
  }
  {
    std::lock_guard cb_lock(state.callback_mutex);
    if (state.bulk_errors != nullptr) {
      state.bulk_errors->fetch_add(1);
    }
  }
  return {deskmate::protocol::IoStatus::Error, 0};
}

bool UsbByteIo::has_pending_writes() const noexcept {
  return std::any_of(state_->out_slots.begin(), state_->out_slots.end(),
                     [](const OutSlot &slot) {
                       return slot.busy.load(std::memory_order_acquire);
                     });
}

bool UsbByteIo::consume_write_blocked() noexcept {
  return state_->write_blocked.exchange(false, std::memory_order_relaxed);
}

bool UsbByteIo::consume_until_client_hello() {
  std::lock_guard lock(state_->rx_mutex);
  auto &rx_buffer = state_->rx_buffer;
  while (rx_buffer.size() >= 33U) {
    if (rx_buffer[0] != 'D' || rx_buffer[1] != 'M') {
      rx_buffer.pop_front();
      continue;
    }
    const std::uint8_t version = rx_buffer[2];
    const std::uint8_t type = rx_buffer[3];
    const std::uint32_t payload_len =
        static_cast<std::uint32_t>(rx_buffer[20]) |
        (static_cast<std::uint32_t>(rx_buffer[21]) << 8U) |
        (static_cast<std::uint32_t>(rx_buffer[22]) << 16U) |
        (static_cast<std::uint32_t>(rx_buffer[23]) << 24U);
    if (version != 1U || payload_len > 65536U) {
      rx_buffer.pop_front();
      continue;
    }
    const std::size_t total_len = 32U + static_cast<std::size_t>(payload_len);
    if (rx_buffer.size() < total_len) {
      return false;
    }
    if (type == 0x04U && payload_len >= 1U && rx_buffer[32] == 0x01U) {
      return true;
    }
    rx_buffer.erase(
        rx_buffer.begin(),
        rx_buffer.begin() + static_cast<std::ptrdiff_t>(total_len));
  }
  return false;
}

void UsbByteIo::drain_rx() {
  std::lock_guard lock(state_->rx_mutex);
  state_->rx_buffer.clear();
}

bool UsbByteIo::is_device_gone() const noexcept {
  return state_->stop.load(std::memory_order_acquire) ||
         state_->closed.load(std::memory_order_acquire);
}

bool UsbByteIo::is_in_failed() const noexcept {
  return state_->in_failed.load(std::memory_order_acquire);
}

void UsbByteIo::clear_out_failure() noexcept {
  state_->out_failed.store(false, std::memory_order_release);
  state_->write_blocked.store(false, std::memory_order_release);
}

void UsbByteIo::cancel_active_transfers_locked(AsyncState &state) {
  for (std::size_t i = 0; i < kInTransferCount; ++i) {
    if (state.in_transfers[i] != nullptr && state.in_cookies[i].owner != nullptr) {
      (void)libusb_cancel_transfer(state.in_transfers[i]);
    }
  }
  for (auto &slot : state.out_slots) {
    if (slot.transfer != nullptr && slot.cookie.owner != nullptr) {
      (void)libusb_cancel_transfer(slot.transfer);
    }
  }
}

void UsbByteIo::cancel() {
  {
    std::lock_guard lock(state_->transfer_mutex);
    const bool already_stopping =
        state_->stop.exchange(true, std::memory_order_acq_rel);
    if (!already_stopping) {
      cancel_active_transfers_locked(*state_);
    }
  }
  notify_wake(state_);
}

void LIBUSB_CALL UsbByteIo::on_in_complete(libusb_transfer *transfer) {
  if (transfer == nullptr || transfer->user_data == nullptr) {
    return;
  }
  auto *cookie = static_cast<TransferCookie *>(transfer->user_data);
  std::shared_ptr<AsyncState> state = std::move(cookie->owner);
  if (!state) {
    return;
  }
  handle_in_complete(state, transfer);
}

void LIBUSB_CALL UsbByteIo::on_out_complete(libusb_transfer *transfer) {
  if (transfer == nullptr || transfer->user_data == nullptr) {
    return;
  }
  auto *cookie = static_cast<TransferCookie *>(transfer->user_data);
  std::shared_ptr<AsyncState> state = std::move(cookie->owner);
  if (!state) {
    return;
  }
  handle_out_complete(state, transfer);
}

void UsbByteIo::notify_wake(const std::shared_ptr<AsyncState> &state) {
  std::function<void()> cb;
  {
    std::lock_guard lock(state->callback_mutex);
    cb = state->on_rx_ready;
  }
  if (cb) {
    cb();
  }
}

void UsbByteIo::submit_in_transfer(const std::shared_ptr<AsyncState> &state,
                                   std::size_t index) {
  bool should_wake = false;
  {
    std::lock_guard lock(state->transfer_mutex);
    libusb_transfer *transfer = state->in_transfers[index];
    if (transfer == nullptr || state->handle == nullptr ||
        state->stop.load(std::memory_order_acquire)) {
      return;
    }
    state->in_cookies[index].owner = state;
    libusb_fill_bulk_transfer(
        transfer, state->handle, state->endpoint_in,
        state->in_buffers[index].data(), static_cast<int>(kInTransferBytes),
        &UsbByteIo::on_in_complete, &state->in_cookies[index], 0U);
    state->active_transfers.fetch_add(1, std::memory_order_acq_rel);
    const int rc = libusb_submit_transfer(transfer);
    if (rc != LIBUSB_SUCCESS && rc != LIBUSB_ERROR_BUSY) {
      state->in_cookies[index].owner.reset();
      state->active_transfers.fetch_sub(1, std::memory_order_acq_rel);
      if (rc == LIBUSB_ERROR_NO_DEVICE) {
        state->closed.store(true, std::memory_order_release);
      } else {
        {
          std::lock_guard cb_lock(state->callback_mutex);
          if (state->bulk_errors != nullptr) {
            state->bulk_errors->fetch_add(1, std::memory_order_relaxed);
          }
        }
        state->in_failed.store(true, std::memory_order_release);
      }
      should_wake = true;
    }
  }
  if (should_wake) {
    notify_wake(state);
  }
}

void UsbByteIo::handle_in_complete(const std::shared_ptr<AsyncState> &state,
                                   libusb_transfer *transfer) {
  struct ActiveGuard {
    std::atomic<int> &counter;
    ~ActiveGuard() { counter.fetch_sub(1, std::memory_order_acq_rel); }
  } guard{state->active_transfers};
  const auto found = std::find(state->in_transfers.begin(),
                               state->in_transfers.end(), transfer);
  if (found == state->in_transfers.end()) {
    return;
  }
  const std::size_t index =
      static_cast<std::size_t>(found - state->in_transfers.begin());
  if (state->stop.load(std::memory_order_acquire)) {
    return;
  }
  if (transfer->status == LIBUSB_TRANSFER_COMPLETED) {
    state->consecutive_in_errors.store(0, std::memory_order_relaxed);
    const int transferred = transfer->actual_length;
    if (transferred > 0) {
      {
        std::lock_guard cb_lock(state->callback_mutex);
        if (state->rx_bytes != nullptr) {
          state->rx_bytes->fetch_add(static_cast<std::uint64_t>(transferred),
                                     std::memory_order_relaxed);
        }
      }
      {
        std::lock_guard lock(state->rx_mutex);
        auto &rx_buffer = state->rx_buffer;
        const std::size_t count = static_cast<std::size_t>(transferred);
        if (rx_buffer.size() + count > kMaxRxBufferBytes) {
          const std::size_t drop =
              std::min(rx_buffer.size(),
                       rx_buffer.size() + count - kMaxRxBufferBytes);
          rx_buffer.erase(
              rx_buffer.begin(),
              rx_buffer.begin() + static_cast<std::ptrdiff_t>(drop));
        }
        rx_buffer.insert(rx_buffer.end(), transfer->buffer,
                         transfer->buffer + transferred);
      }
      notify_wake(state);
    }
    submit_in_transfer(state, index);
    return;
  }
  if (transfer->status == LIBUSB_TRANSFER_NO_DEVICE) {
    state->closed.store(true, std::memory_order_release);
    notify_wake(state);
    return;
  }
  if (transfer->status == LIBUSB_TRANSFER_CANCELLED) {
    if (!state->stop.load(std::memory_order_acquire)) {
      submit_in_transfer(state, index);
    }
    return;
  }
  {
    std::lock_guard cb_lock(state->callback_mutex);
    if (state->bulk_errors != nullptr) {
      state->bulk_errors->fetch_add(1, std::memory_order_relaxed);
    }
  }
  const bool transient =
      transfer->status == LIBUSB_TRANSFER_ERROR &&
      state->consecutive_in_errors.fetch_add(1, std::memory_order_relaxed) + 1 <
          3;
  if (transient && !state->stop.load(std::memory_order_acquire)) {
    submit_in_transfer(state, index);
    return;
  }
  state->in_failed.store(true, std::memory_order_release);
  notify_wake(state);
}

void UsbByteIo::handle_out_complete(const std::shared_ptr<AsyncState> &state,
                                    libusb_transfer *transfer) {
  struct ActiveGuard {
    std::atomic<int> &counter;
    ~ActiveGuard() { counter.fetch_sub(1, std::memory_order_acq_rel); }
  } guard{state->active_transfers};
  OutSlot *slot = nullptr;
  for (auto &candidate : state->out_slots) {
    if (candidate.transfer == transfer) {
      slot = &candidate;
      break;
    }
  }
  if (slot == nullptr) {
    return;
  }
  bool should_wake = false;
  switch (transfer->status) {
    case LIBUSB_TRANSFER_COMPLETED:
      if (transfer->actual_length > 0) {
        std::lock_guard cb_lock(state->callback_mutex);
        if (state->tx_bytes != nullptr) {
          state->tx_bytes->fetch_add(
              static_cast<std::uint64_t>(transfer->actual_length),
              std::memory_order_relaxed);
        }
      }
      if (transfer->actual_length < transfer->length) {
        {
          std::lock_guard cb_lock(state->callback_mutex);
          if (state->bulk_errors != nullptr) {
            state->bulk_errors->fetch_add(1, std::memory_order_relaxed);
          }
        }
        state->write_blocked.store(true, std::memory_order_relaxed);
        state->out_failed.store(true, std::memory_order_release);
        should_wake = true;
      }
      break;
    case LIBUSB_TRANSFER_TIMED_OUT:
      {
        std::lock_guard cb_lock(state->callback_mutex);
        if (state->write_timeouts != nullptr) {
          state->write_timeouts->fetch_add(1, std::memory_order_relaxed);
        }
        if (transfer->actual_length > 0 &&
            state->write_timeout_bytes != nullptr) {
          state->write_timeout_bytes->fetch_add(
              static_cast<std::uint64_t>(transfer->actual_length),
              std::memory_order_relaxed);
        }
      }
      state->write_blocked.store(true, std::memory_order_relaxed);
      state->out_failed.store(true, std::memory_order_release);
      should_wake = true;
      break;
    case LIBUSB_TRANSFER_NO_DEVICE:
      state->closed.store(true, std::memory_order_release);
      should_wake = true;
      break;
    case LIBUSB_TRANSFER_CANCELLED:
      break;
    default:
      {
        std::lock_guard cb_lock(state->callback_mutex);
        if (state->bulk_errors != nullptr) {
          state->bulk_errors->fetch_add(1, std::memory_order_relaxed);
        }
      }
      state->write_blocked.store(true, std::memory_order_relaxed);
      state->out_failed.store(true, std::memory_order_release);
      should_wake = true;
      break;
  }
  slot->busy.store(false, std::memory_order_release);
  state->out_complete_seq.fetch_add(1, std::memory_order_acq_rel);
  if (state->out_wake_needed.exchange(false, std::memory_order_acq_rel) ||
      state->write_blocked.load(std::memory_order_acquire)) {
    should_wake = true;
  }
  if (should_wake) {
    notify_wake(state);
  }
}

void UsbByteIo::event_loop() {
#ifdef __APPLE__
  pthread_set_qos_class_self_np(QOS_CLASS_USER_INTERACTIVE, 0);
#endif
  auto state = state_;
  auto drain_deadline = std::chrono::steady_clock::time_point{};
  auto last_recancel = std::chrono::steady_clock::time_point{};
  while (true) {
    const bool stopping = state->stop.load(std::memory_order_acquire);
    if (stopping) {
      if (state->active_transfers.load(std::memory_order_acquire) <= 0) {
        return;
      }
      const auto now = std::chrono::steady_clock::now();
      if (drain_deadline.time_since_epoch().count() == 0) {
        drain_deadline = now + std::chrono::seconds(1);
        last_recancel = now;
      } else if (now > drain_deadline) {
        return;
      } else if (now - last_recancel >= std::chrono::milliseconds(100)) {
        last_recancel = now;
        std::lock_guard lock(state->transfer_mutex);
        cancel_active_transfers_locked(*state);
      }
    }
    timeval tv{};
    tv.tv_sec = 0;
    tv.tv_usec = 5'000;
    const int rc =
        libusb_handle_events_timeout_completed(state->context, &tv, nullptr);
    if (rc != LIBUSB_SUCCESS && rc != LIBUSB_ERROR_INTERRUPTED &&
        rc != LIBUSB_ERROR_TIMEOUT) {
      if (rc == LIBUSB_ERROR_NO_DEVICE || rc == LIBUSB_ERROR_IO) {
        state->closed.store(true, std::memory_order_release);
        notify_wake(state);
        std::this_thread::sleep_for(std::chrono::milliseconds(5));
      }
    }
  }
}

std::vector<InterfaceInfo> read_interface_infos(libusb_device *device) {
  std::vector<InterfaceInfo> out;
  if (device == nullptr) {
    return out;
  }
  libusb_config_descriptor *config = nullptr;
  int rc = libusb_get_active_config_descriptor(device, &config);
  if (rc != LIBUSB_SUCCESS) {
    rc = libusb_get_config_descriptor(device, 0, &config);
  }
  if (rc != LIBUSB_SUCCESS || config == nullptr) {
    return out;
  }
  for (uint8_t index = 0; index < config->bNumInterfaces; ++index) {
    const libusb_interface &iface = config->interface[index];
    for (int alt = 0; alt < iface.num_altsetting; ++alt) {
      const libusb_interface_descriptor &descriptor = iface.altsetting[alt];
      InterfaceInfo info;
      info.interface_number = descriptor.bInterfaceNumber;
      info.cls = descriptor.bInterfaceClass;
      info.sub_cls = descriptor.bInterfaceSubClass;
      info.proto = descriptor.bInterfaceProtocol;
      for (uint8_t endpoint_index = 0;
           endpoint_index < descriptor.bNumEndpoints; ++endpoint_index) {
        const libusb_endpoint_descriptor &endpoint =
            descriptor.endpoint[endpoint_index];
        if ((endpoint.bmAttributes & 0x03U) != LIBUSB_TRANSFER_TYPE_BULK) {
          continue;
        }
        if ((endpoint.bEndpointAddress & LIBUSB_ENDPOINT_DIR_MASK) != 0) {
          if (info.bulk_in < 0) {
            info.bulk_in = endpoint.bEndpointAddress;
          }
        } else if (info.bulk_out < 0) {
          info.bulk_out = endpoint.bEndpointAddress;
        }
      }
      out.push_back(info);
    }
  }
  libusb_free_config_descriptor(config);
  return out;
}

bool select_bulk_endpoints_info(std::span<const InterfaceInfo> ifaces,
                                BulkEndpoints &out) {
  // Pass 1: prefer the AOA vendor-specific interface (FF/FF/00) so composite
  // devices such as 18D1:2D01 (AOA + ADB) never claim ADB by mistake.
  for (const auto &iface : ifaces) {
    if (iface.cls == 0xFF && iface.sub_cls == 0xFF && iface.proto == 0x00 &&
        iface.bulk_in >= 0 && iface.bulk_out >= 0) {
      out.interface_number = iface.interface_number;
      out.endpoint_in = static_cast<std::uint8_t>(iface.bulk_in);
      out.endpoint_out = static_cast<std::uint8_t>(iface.bulk_out);
      return true;
    }
  }
  // Pass 2: fall back to the first interface with paired bulk IN/OUT endpoints.
  for (const auto &iface : ifaces) {
    if (iface.bulk_in >= 0 && iface.bulk_out >= 0) {
      out.interface_number = iface.interface_number;
      out.endpoint_in = static_cast<std::uint8_t>(iface.bulk_in);
      out.endpoint_out = static_cast<std::uint8_t>(iface.bulk_out);
      return true;
    }
  }
  return false;
}

bool is_accessory_device(libusb_device *device,
                         const libusb_device_descriptor &desc) {
  const auto ifaces = read_interface_infos(device);
  return is_accessory_info(desc.idVendor, desc.idProduct, ifaces);
}

bool is_aoa_switch_candidate(libusb_device *device,
                             const libusb_device_descriptor &desc) {
  const auto ifaces = read_interface_infos(device);
  return is_aoa_switch_candidate_info(desc.idVendor, desc.idProduct,
                                      desc.bDeviceClass, ifaces);
}

bool find_bulk_endpoints(libusb_device *device, BulkEndpoints &out,
                         std::string &error) {
  const auto ifaces = read_interface_infos(device);
  if (ifaces.empty()) {
    error = "cannot read accessory configuration or no interfaces present";
    return false;
  }
  if (!select_bulk_endpoints_info(ifaces, out)) {
    error = "accessory interface has no paired bulk IN/OUT endpoints";
    return false;
  }
  return true;
}

bool is_accessory_present_at(libusb_context *context, std::uint8_t bus,
                             std::uint8_t address) {
  if (context == nullptr || bus == 0 || address == 0) {
    return false;
  }
  libusb_device **devices = nullptr;
  const ssize_t count = libusb_get_device_list(context, &devices);
  if (count < 0) {
    return false;
  }
  bool found = false;
  for (ssize_t index = 0; index < count; ++index) {
    if (libusb_get_bus_number(devices[index]) != bus ||
        libusb_get_device_address(devices[index]) != address) {
      continue;
    }
    libusb_device_descriptor descriptor{};
    if (libusb_get_device_descriptor(devices[index], &descriptor) ==
            LIBUSB_SUCCESS &&
        is_accessory_device(devices[index], descriptor)) {
      found = true;
    }
    break;
  }
  libusb_free_device_list(devices, 1);
  return found;
}

bool send_aoa_string(libusb_device_handle *handle, std::uint16_t index,
                     const std::string &value, std::string &error) {
  std::vector<std::uint8_t> bytes(value.begin(), value.end());
  bytes.push_back(0);
  if (bytes.size() > 256) {
    error = "AOA string exceeds 256 bytes";
    return false;
  }
  const int rc = libusb_control_transfer(
      handle,
      LIBUSB_REQUEST_TYPE_VENDOR | LIBUSB_RECIPIENT_DEVICE |
          LIBUSB_ENDPOINT_OUT,
      52, 0, index, bytes.data(), static_cast<std::uint16_t>(bytes.size()),
      kControlTimeoutMs);
  if (rc < 0) {
    error = "AOA SEND_STRING failed: " + libusb_text(rc);
    return false;
  }
  return true;
}

}  // namespace deskmate::macos_bridge
