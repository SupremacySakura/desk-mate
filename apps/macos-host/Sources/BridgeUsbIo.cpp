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

UsbByteIo::UsbByteIo(libusb_device_handle *handle, std::uint8_t endpoint_in,
                     std::uint8_t endpoint_out,
                     std::atomic<std::uint64_t> *rx_bytes,
                     std::atomic<std::uint64_t> *tx_bytes,
                     std::atomic<std::uint64_t> *bulk_errors,
                     std::atomic<std::uint64_t> *write_timeouts,
                     std::atomic<std::uint64_t> *write_timeout_bytes,
                     std::function<void()> on_rx_ready, libusb_context *context)
    : handle_(handle),
      context_(context),
      endpoint_in_(endpoint_in),
      endpoint_out_(endpoint_out),
      rx_bytes_(rx_bytes),
      tx_bytes_(tx_bytes),
      bulk_errors_(bulk_errors),
      write_timeouts_(write_timeouts),
      write_timeout_bytes_(write_timeout_bytes),
      on_rx_ready_(std::move(on_rx_ready)) {
  if (handle_ != nullptr) {
    for (std::size_t i = 0; i < kInTransferCount; ++i) {
      in_transfers_[i] = libusb_alloc_transfer(0);
    }
    for (auto &slot : out_slots_) {
      slot.transfer = libusb_alloc_transfer(0);
      slot.buffer.resize(kMaxOutTransferBytes);
    }
    events_thread_ = std::thread([this] { event_loop(); });
    for (std::size_t i = 0; i < kInTransferCount; ++i) {
      submit_in_transfer(i);
    }
  }
}

UsbByteIo::~UsbByteIo() {
  cancel();
  if (events_thread_.joinable()) {
    events_thread_.join();
  }
  if (active_transfers_.load(std::memory_order_acquire) <= 0) {
    free_transfers();
  }
}

deskmate::protocol::IoResult UsbByteIo::read(
    std::span<std::uint8_t> destination) {
  if (handle_ != nullptr) {
    std::lock_guard lock(rx_mutex_);
    if (!rx_buffer_.empty()) {
      const std::size_t take = std::min(destination.size(), rx_buffer_.size());
      std::copy_n(rx_buffer_.begin(), take, destination.data());
      rx_buffer_.erase(rx_buffer_.begin(),
                       rx_buffer_.begin() + static_cast<std::ptrdiff_t>(take));
      return {deskmate::protocol::IoStatus::Ok, take};
    }
    if (closed_.load(std::memory_order_acquire)) {
      return {deskmate::protocol::IoStatus::Closed, 0};
    }
    if (in_failed_.load(std::memory_order_acquire) ||
        out_failed_.load(std::memory_order_acquire)) {
      return {deskmate::protocol::IoStatus::Error, 0};
    }
    return {deskmate::protocol::IoStatus::WouldBlock, 0};
  }

  int transferred = 0;
  const int rc = libusb_bulk_transfer(
      handle_, endpoint_in_, destination.data(),
      static_cast<int>(destination.size()), &transferred, kReadTimeoutMs);
  if (rc == LIBUSB_SUCCESS || rc == LIBUSB_ERROR_TIMEOUT) {
    if (transferred == 0) {
      return {deskmate::protocol::IoStatus::WouldBlock, 0};
    }
    rx_bytes_->fetch_add(static_cast<std::uint64_t>(transferred));
    return {deskmate::protocol::IoStatus::Ok,
            static_cast<std::size_t>(transferred)};
  }
  if (rc == LIBUSB_ERROR_NO_DEVICE) {
    return {deskmate::protocol::IoStatus::Closed, 0};
  }
  bulk_errors_->fetch_add(1);
  return {deskmate::protocol::IoStatus::Error, 0};
}

deskmate::protocol::IoResult UsbByteIo::write(
    std::span<const std::uint8_t> source) {
  if (handle_ != nullptr) {
    if (closed_.load(std::memory_order_acquire)) {
      return {deskmate::protocol::IoStatus::Closed, 0};
    }
    if (in_failed_.load(std::memory_order_acquire) ||
        out_failed_.load(std::memory_order_acquire)) {
      return {deskmate::protocol::IoStatus::Error, 0};
    }
    if (source.empty()) {
      return {deskmate::protocol::IoStatus::Ok, 0};
    }
    const std::size_t chunk =
        select_bulk_out_chunk_bytes(source.size(), kMaxOutTransferBytes);
    out_wake_needed_.store(true, std::memory_order_release);
    OutSlot *slot = nullptr;
    for (auto &candidate : out_slots_) {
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
      write_blocked_.store(true, std::memory_order_relaxed);
      return {deskmate::protocol::IoStatus::WouldBlock, 0};
    }
    out_wake_needed_.store(false, std::memory_order_release);
    std::memcpy(slot->buffer.data(), source.data(), chunk);
    libusb_fill_bulk_transfer(
        slot->transfer, handle_, endpoint_out_, slot->buffer.data(),
        static_cast<int>(chunk), &UsbByteIo::on_out_complete, this,
        kAsyncWriteTimeoutMs);
    active_transfers_.fetch_add(1, std::memory_order_acq_rel);
    const int rc = libusb_submit_transfer(slot->transfer);
    if (rc != LIBUSB_SUCCESS) {
      active_transfers_.fetch_sub(1, std::memory_order_acq_rel);
      slot->busy.store(false, std::memory_order_release);
      out_wake_needed_.store(true, std::memory_order_release);
      bulk_errors_->fetch_add(1, std::memory_order_relaxed);
      write_blocked_.store(true, std::memory_order_relaxed);
      if (rc == LIBUSB_ERROR_NO_DEVICE) {
        closed_.store(true, std::memory_order_release);
        notify_wake();
        return {deskmate::protocol::IoStatus::Closed, 0};
      }
      return {deskmate::protocol::IoStatus::WouldBlock, 0};
    }
    return {deskmate::protocol::IoStatus::Ok, chunk};
  }

  int transferred = 0;
  const int rc = libusb_bulk_transfer(
      handle_, endpoint_out_, const_cast<unsigned char *>(source.data()),
      static_cast<int>(source.size()), &transferred, kWriteTimeoutMs);
  if (rc == LIBUSB_ERROR_TIMEOUT && write_timeouts_ != nullptr) {
    write_timeouts_->fetch_add(1, std::memory_order_relaxed);
    if (transferred > 0 && write_timeout_bytes_ != nullptr) {
      write_timeout_bytes_->fetch_add(static_cast<std::uint64_t>(transferred),
                                      std::memory_order_relaxed);
    }
  }
  // A timed-out bulk write may have sent a prefix; retry only its suffix.
  if (rc == LIBUSB_SUCCESS || rc == LIBUSB_ERROR_TIMEOUT) {
    if (transferred == 0) {
      write_blocked_.store(true, std::memory_order_relaxed);
      return {deskmate::protocol::IoStatus::WouldBlock, 0};
    }
    tx_bytes_->fetch_add(static_cast<std::uint64_t>(transferred));
    return {deskmate::protocol::IoStatus::Ok,
            static_cast<std::size_t>(transferred)};
  }
  if (rc == LIBUSB_ERROR_NO_DEVICE) {
    return {deskmate::protocol::IoStatus::Closed, 0};
  }
  bulk_errors_->fetch_add(1);
  return {deskmate::protocol::IoStatus::Error, 0};
}

bool UsbByteIo::has_pending_writes() const noexcept {
  return std::any_of(out_slots_.begin(), out_slots_.end(), [](const OutSlot &slot) {
    return slot.busy.load(std::memory_order_acquire);
  });
}

bool UsbByteIo::consume_write_blocked() noexcept {
  return write_blocked_.exchange(false, std::memory_order_relaxed);
}

bool UsbByteIo::consume_until_client_hello() {
  std::lock_guard lock(rx_mutex_);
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

void UsbByteIo::drain_rx() {
  std::lock_guard lock(rx_mutex_);
  rx_buffer_.clear();
}

bool UsbByteIo::is_device_gone() const noexcept {
  return stop_.load(std::memory_order_acquire) ||
         closed_.load(std::memory_order_acquire);
}

bool UsbByteIo::is_in_failed() const noexcept {
  return in_failed_.load(std::memory_order_acquire);
}

void UsbByteIo::clear_out_failure() noexcept {
  out_failed_.store(false, std::memory_order_release);
  write_blocked_.store(false, std::memory_order_release);
}

void UsbByteIo::cancel() {
  if (stop_.exchange(true, std::memory_order_acq_rel)) {
    notify_wake();
    return;
  }
  for (auto *transfer : in_transfers_) {
    if (transfer != nullptr) {
      (void)libusb_cancel_transfer(transfer);
    }
  }
  for (auto &slot : out_slots_) {
    if (slot.transfer != nullptr) {
      (void)libusb_cancel_transfer(slot.transfer);
    }
  }
  notify_wake();
}

void LIBUSB_CALL UsbByteIo::on_in_complete(libusb_transfer *transfer) {
  if (transfer == nullptr || transfer->user_data == nullptr) {
    return;
  }
  static_cast<UsbByteIo *>(transfer->user_data)->handle_in_complete(transfer);
}

void LIBUSB_CALL UsbByteIo::on_out_complete(libusb_transfer *transfer) {
  if (transfer == nullptr || transfer->user_data == nullptr) {
    return;
  }
  static_cast<UsbByteIo *>(transfer->user_data)->handle_out_complete(transfer);
}

void UsbByteIo::notify_wake() {
  if (on_rx_ready_) {
    on_rx_ready_();
  }
}

void UsbByteIo::submit_in_transfer(std::size_t index) {
  libusb_transfer *transfer = in_transfers_[index];
  if (transfer == nullptr || handle_ == nullptr ||
      stop_.load(std::memory_order_acquire)) {
    return;
  }
  libusb_fill_bulk_transfer(
      transfer, handle_, endpoint_in_, in_buffers_[index].data(),
      static_cast<int>(kInTransferBytes), &UsbByteIo::on_in_complete, this, 0U);
  active_transfers_.fetch_add(1, std::memory_order_acq_rel);
  const int rc = libusb_submit_transfer(transfer);
  if (rc != LIBUSB_SUCCESS && rc != LIBUSB_ERROR_BUSY) {
    active_transfers_.fetch_sub(1, std::memory_order_acq_rel);
    if (rc == LIBUSB_ERROR_NO_DEVICE) {
      closed_.store(true, std::memory_order_release);
    } else {
      bulk_errors_->fetch_add(1, std::memory_order_relaxed);
      in_failed_.store(true, std::memory_order_release);
    }
    notify_wake();
  }
}

void UsbByteIo::handle_in_complete(libusb_transfer *transfer) {
  struct ActiveGuard {
    std::atomic<int> &counter;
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
      rx_bytes_->fetch_add(static_cast<std::uint64_t>(transferred),
                           std::memory_order_relaxed);
      {
        std::lock_guard lock(rx_mutex_);
        const std::size_t count = static_cast<std::size_t>(transferred);
        if (rx_buffer_.size() + count > kMaxRxBufferBytes) {
          const std::size_t drop =
              std::min(rx_buffer_.size(),
                       rx_buffer_.size() + count - kMaxRxBufferBytes);
          rx_buffer_.erase(rx_buffer_.begin(),
                           rx_buffer_.begin() +
                               static_cast<std::ptrdiff_t>(drop));
        }
        rx_buffer_.insert(rx_buffer_.end(), transfer->buffer,
                          transfer->buffer + transferred);
      }
      notify_wake();
    }
    submit_in_transfer(index);
    return;
  }
  if (transfer->status == LIBUSB_TRANSFER_NO_DEVICE) {
    closed_.store(true, std::memory_order_release);
    notify_wake();
    return;
  }
  if (transfer->status == LIBUSB_TRANSFER_CANCELLED) {
    if (!stop_.load(std::memory_order_acquire)) {
      submit_in_transfer(index);
    }
    return;
  }
  bulk_errors_->fetch_add(1, std::memory_order_relaxed);
  const bool transient =
      transfer->status == LIBUSB_TRANSFER_ERROR &&
      consecutive_in_errors_.fetch_add(1, std::memory_order_relaxed) + 1 < 3;
  if (transient && !stop_.load(std::memory_order_acquire)) {
    submit_in_transfer(index);
    return;
  }
  in_failed_.store(true, std::memory_order_release);
  notify_wake();
}

void UsbByteIo::handle_out_complete(libusb_transfer *transfer) {
  struct ActiveGuard {
    std::atomic<int> &counter;
    ~ActiveGuard() { counter.fetch_sub(1, std::memory_order_acq_rel); }
  } guard{active_transfers_};
  OutSlot *slot = nullptr;
  for (auto &candidate : out_slots_) {
    if (candidate.transfer == transfer) {
      slot = &candidate;
      break;
    }
  }
  if (slot == nullptr) {
    return;
  }
  switch (transfer->status) {
    case LIBUSB_TRANSFER_COMPLETED:
      if (transfer->actual_length > 0) {
        tx_bytes_->fetch_add(
            static_cast<std::uint64_t>(transfer->actual_length),
            std::memory_order_relaxed);
      }
      if (transfer->actual_length < transfer->length) {
        bulk_errors_->fetch_add(1, std::memory_order_relaxed);
        write_blocked_.store(true, std::memory_order_relaxed);
        out_failed_.store(true, std::memory_order_release);
        notify_wake();
      }
      break;
    case LIBUSB_TRANSFER_TIMED_OUT:
      if (write_timeouts_ != nullptr) {
        write_timeouts_->fetch_add(1, std::memory_order_relaxed);
      }
      if (transfer->actual_length > 0 && write_timeout_bytes_ != nullptr) {
        write_timeout_bytes_->fetch_add(
            static_cast<std::uint64_t>(transfer->actual_length),
            std::memory_order_relaxed);
      }
      write_blocked_.store(true, std::memory_order_relaxed);
      out_failed_.store(true, std::memory_order_release);
      notify_wake();
      break;
    case LIBUSB_TRANSFER_NO_DEVICE:
      closed_.store(true, std::memory_order_release);
      notify_wake();
      break;
    case LIBUSB_TRANSFER_CANCELLED:
      break;
    default:
      bulk_errors_->fetch_add(1, std::memory_order_relaxed);
      write_blocked_.store(true, std::memory_order_relaxed);
      out_failed_.store(true, std::memory_order_release);
      notify_wake();
      break;
  }
  slot->busy.store(false, std::memory_order_release);
  if (out_wake_needed_.exchange(false, std::memory_order_acq_rel)) {
    notify_wake();
  }
}

void UsbByteIo::event_loop() {
#ifdef __APPLE__
  pthread_set_qos_class_self_np(QOS_CLASS_USER_INTERACTIVE, 0);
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
    tv.tv_usec = 25'000;
    const int rc =
        libusb_handle_events_timeout_completed(context_, &tv, nullptr);
    if (rc != LIBUSB_SUCCESS && rc != LIBUSB_ERROR_INTERRUPTED &&
        rc != LIBUSB_ERROR_TIMEOUT) {
      if (rc == LIBUSB_ERROR_NO_DEVICE || rc == LIBUSB_ERROR_IO) {
        closed_.store(true, std::memory_order_release);
        notify_wake();
        std::this_thread::sleep_for(std::chrono::milliseconds(5));
      }
    }
  }
}

void UsbByteIo::free_transfers() {
  for (auto *&transfer : in_transfers_) {
    if (transfer != nullptr) {
      libusb_free_transfer(transfer);
      transfer = nullptr;
    }
  }
  for (auto &slot : out_slots_) {
    if (slot.transfer != nullptr) {
      libusb_free_transfer(slot.transfer);
      slot.transfer = nullptr;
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
