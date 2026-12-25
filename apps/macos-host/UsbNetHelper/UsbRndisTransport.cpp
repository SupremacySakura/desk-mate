#include "UsbRndisTransport.hpp"

#include <libusb-1.0/libusb.h>

#ifdef __APPLE__
#include <libproc.h>
#include <unistd.h>
#endif

#include <algorithm>
#include <cctype>
#include <chrono>
#include <cstdio>
#include <cstring>
#include <ctime>
#include <deque>
#include <random>

namespace deskmate::usbnet {

namespace {

constexpr std::uint8_t kUsbReqSendEncapsulated = 0x00u;
constexpr std::uint8_t kUsbReqGetEncapsulated = 0x01u;
constexpr std::uint8_t kUsbDescIad = 0x0Bu;
constexpr std::uint8_t kBmReqClassIfaceOut =
    static_cast<std::uint8_t>(LIBUSB_REQUEST_TYPE_CLASS) |
    static_cast<std::uint8_t>(LIBUSB_RECIPIENT_INTERFACE) |
    static_cast<std::uint8_t>(LIBUSB_ENDPOINT_OUT);
constexpr std::uint8_t kBmReqClassIfaceIn =
    static_cast<std::uint8_t>(LIBUSB_REQUEST_TYPE_CLASS) |
    static_cast<std::uint8_t>(LIBUSB_RECIPIENT_INTERFACE) |
    static_cast<std::uint8_t>(LIBUSB_ENDPOINT_IN);
constexpr unsigned int kControlTimeoutMs = 2000u;
constexpr std::size_t kBulkInPoolSize = 16u;
constexpr std::size_t kBulkOutPoolSize = 8u;
constexpr std::size_t kMaxTxQueueFrames = 512u;
constexpr std::size_t kMaxPendingDhcpRxFrames = 16u;

std::uint64_t steady_now_ms() {
  using namespace std::chrono;
  return static_cast<std::uint64_t>(
      duration_cast<milliseconds>(steady_clock::now().time_since_epoch())
          .count());
}

std::uint64_t wall_now_ms() {
  using namespace std::chrono;
  return static_cast<std::uint64_t>(
      duration_cast<milliseconds>(system_clock::now().time_since_epoch())
          .count());
}

std::string libusb_err_str(int rc) {
  const char *name = libusb_error_name(rc);
  return name != nullptr ? std::string(name) : std::to_string(rc);
}

std::string read_ascii_string(libusb_device_handle *handle,
                              std::uint8_t index) {
  if (handle == nullptr || index == 0u) {
    return {};
  }
  unsigned char buf[128] = {};
  const int rc = libusb_get_string_descriptor_ascii(
      handle, index, buf, static_cast<int>(sizeof(buf) - 1));
  if (rc <= 0) {
    return {};
  }
  std::string s(reinterpret_cast<const char *>(buf),
                static_cast<std::size_t>(rc));
  while (!s.empty() && std::isspace(static_cast<unsigned char>(s.back()))) {
    s.pop_back();
  }
  return s;
}

std::string make_device_key(libusb_device *device,
                            const libusb_device_descriptor &desc) {
  char buf[64] = {};
  std::snprintf(buf, sizeof(buf), "bus%u-addr%u-%04x:%04x",
                static_cast<unsigned>(libusb_get_bus_number(device)),
                static_cast<unsigned>(libusb_get_device_address(device)),
                desc.idVendor, desc.idProduct);
  return std::string(buf);
}

bool find_bulk_endpoints(const libusb_interface_descriptor &alt,
                         std::uint8_t &in_ep, std::uint8_t &out_ep) {
  in_ep = 0u;
  out_ep = 0u;
  for (int i = 0; i < alt.bNumEndpoints; ++i) {
    const auto &ep = alt.endpoint[i];
    if ((ep.bmAttributes & LIBUSB_TRANSFER_TYPE_MASK) !=
        LIBUSB_TRANSFER_TYPE_BULK) {
      continue;
    }
    if ((ep.bEndpointAddress & LIBUSB_ENDPOINT_DIR_MASK) ==
        LIBUSB_ENDPOINT_IN) {
      if (in_ep == 0u) {
        in_ep = ep.bEndpointAddress;
      }
    } else {
      if (out_ep == 0u) {
        out_ep = ep.bEndpointAddress;
      }
    }
  }
  return in_ep != 0u && out_ep != 0u;
}

// Walks raw descriptor bytes to collect IAD (0x0B) ranges covering control_if.
bool find_iad_group_for_interface(const unsigned char *extra, int extra_len,
                                  std::uint8_t ctrl_if,
                                  std::uint8_t &first_if_out,
                                  std::uint8_t &count_out) {
  if (extra == nullptr || extra_len < 8) {
    return false;
  }
  int off = 0;
  while (off + 2 <= extra_len) {
    const int dlen = extra[off];
    const int dtype = extra[off + 1];
    if (dlen < 2 || off + dlen > extra_len) {
      break;
    }
    if (dtype == kUsbDescIad && dlen >= 8) {
      const std::uint8_t first = extra[off + 2];
      const std::uint8_t count = extra[off + 3];
      if (ctrl_if >= first &&
          static_cast<unsigned>(ctrl_if) <
              static_cast<unsigned>(first) + static_cast<unsigned>(count)) {
        first_if_out = first;
        count_out = count;
        return true;
      }
    }
    off += dlen;
  }
  return false;
}

std::uint32_t random_u32() {
  static thread_local std::mt19937 rng{std::random_device{}()};
  return rng();
}

}  // namespace

bool is_rndis_control_class(std::uint8_t cls, std::uint8_t sub_cls,
                            std::uint8_t proto) {
  return (cls == 0x02u && sub_cls == 0x02u && proto == 0xFFu) ||
         (cls == 0xE0u && sub_cls == 0x01u && proto == 0x03u) ||
         (cls == 0xEFu && sub_cls == 0x04u && proto == 0x01u) ||
         (cls == 0xFFu && (sub_cls == 0x01u || sub_cls == 0x02u) &&
          proto == 0x03u);
}

std::string detect_tether_kit_process() {
#ifdef __APPLE__
  int capacity = proc_listallpids(nullptr, 0);
  if (capacity <= 0) {
    return {};
  }
  capacity += 64;
  std::vector<pid_t> pids(static_cast<std::size_t>(capacity), 0);
  const int count = proc_listallpids(
      pids.data(), static_cast<int>(pids.size() * sizeof(pid_t)));
  if (count <= 0) {
    return {};
  }
  const pid_t self_pid = getpid();
  for (int i = 0; i < count && i < static_cast<int>(pids.size()); ++i) {
    const pid_t pid = pids[static_cast<std::size_t>(i)];
    if (pid <= 0 || pid == self_pid) {
      continue;
    }
    char name_buf[256] = {};
    if (proc_name(pid, name_buf, static_cast<std::uint32_t>(sizeof(name_buf))) <=
        0) {
      continue;
    }
    std::string raw(name_buf);
    std::string lower = raw;
    std::transform(lower.begin(), lower.end(), lower.begin(),
                   [](unsigned char ch) {
                     return static_cast<char>(std::tolower(ch));
                   });
    if (lower == "tetherkit" || lower == "tetherkit-helper" ||
        lower == "tetherkit-cli") {
      return raw;
    }
  }
#endif
  return {};
}

struct UsbRndisManager::Session
    : public std::enable_shared_from_this<UsbRndisManager::Session> {
  std::string device_key;
  std::string device_label;
  std::uint16_t vendor_id = 0;
  std::uint16_t product_id = 0;

  libusb_device_handle *handle = nullptr;
  DiscoveredRndisInterface ifaces{};
  bool ctrl_claimed = false;
  bool data_claimed = false;

  std::uint32_t request_id = 1;
  std::uint32_t max_transfer_size = 16384u;
  std::uint32_t max_packets_per_transfer = 1u;
  std::uint32_t alignment_factor = 0u;
  std::array<std::uint8_t, 6> device_mac{};
  std::array<std::uint8_t, 6> host_mac{};

  FethBpfBridge bridge;
  DhcpClient dhcp;

  std::atomic<bool> stop_requested{false};
  std::atomic<bool> finished{false};
  std::atomic<bool> fatal_usb_error{false};
  std::atomic<int> active_in_transfers{0};
  std::atomic<int> active_out_transfers{0};
  std::atomic<std::uint64_t> rx_bytes{0};
  std::atomic<std::uint64_t> tx_bytes{0};

  std::mutex mode_mutex;
  RoutingMode routing_mode = RoutingMode::DirectOnly;
  bool mode_change_pending = false;

  std::mutex dhcp_mutex;
  std::deque<std::vector<std::uint8_t>> pending_dhcp_rx_frames;

  std::mutex status_mutex;
  std::string cached_interface_name;
  std::string cached_peer_name;
  std::string ip;
  std::string netmask;
  std::string gateway;
  std::string state = "initializing";
  std::string last_error;

  std::mutex tx_mutex;
  bool transfers_stopping = false;
  std::deque<std::vector<std::uint8_t>> tx_queue;
  std::vector<bool> out_slot_busy;
  std::vector<std::vector<std::uint8_t>> out_buffers;
  std::vector<libusb_transfer *> out_transfers;

  std::vector<bool> in_slot_busy;
  std::vector<std::vector<std::uint8_t>> in_buffers;
  std::vector<libusb_transfer *> in_transfers;

  std::thread io_thread;

  Session(std::string key, std::string managed_path, RoutingMode mode,
          std::uint32_t seed)
      : device_key(std::move(key)),
        bridge(std::move(managed_path)),
        dhcp(std::array<std::uint8_t, 6>{0x02, 0x44, 0x4D, 0x00, 0x00, 0x01},
             seed),
        routing_mode(mode) {}

  void cache_bridge_names() {
    std::lock_guard lock(status_mutex);
    cached_interface_name = bridge.interface_name();
    cached_peer_name = bridge.peer_name();
  }

  void clear_cached_bridge_names() {
    std::lock_guard lock(status_mutex);
    cached_interface_name.clear();
    cached_peer_name.clear();
  }

  void set_status_state(const std::string &new_state,
                        const std::string &err = {}) {
    std::lock_guard lock(status_mutex);
    state = new_state;
    if (!err.empty()) {
      last_error = err;
    }
  }

  void apply_routing_mode_request(RoutingMode next) {
    std::lock_guard lock(mode_mutex);
    if (routing_mode != next) {
      routing_mode = next;
      mode_change_pending = true;
    }
  }

  ActiveInterfaceStatus snapshot() {
    ActiveInterfaceStatus s;
    s.mac = format_mac_address(host_mac);
    s.device_label = device_label;
    s.rx_bytes = rx_bytes.load(std::memory_order_relaxed);
    s.tx_bytes = tx_bytes.load(std::memory_order_relaxed);
    {
      std::lock_guard lock(mode_mutex);
      s.routing_mode = routing_mode;
    }
    {
      std::lock_guard lock(status_mutex);
      s.interface_name = cached_interface_name;
      s.peer_name = cached_peer_name;
      s.ip = ip;
      s.netmask = netmask;
      s.gateway = gateway;
      s.state = state;
    }
    return s;
  }

  void enqueue_tx_frame(std::vector<std::uint8_t> frame) {
    if (stop_requested.load(std::memory_order_acquire) ||
        frame.size() < kMinEthernetFrameSize ||
        frame.size() > kMaxEthernetFrameSize) {
      return;
    }
    std::lock_guard lock(tx_mutex);
    if (transfers_stopping || stop_requested.load(std::memory_order_acquire)) {
      return;
    }
    if (tx_queue.size() >= kMaxTxQueueFrames) {
      tx_queue.pop_front();
    }
    tx_queue.push_back(std::move(frame));
    pump_tx_locked();
  }

  void pump_tx_locked() {
    if (transfers_stopping || stop_requested.load(std::memory_order_acquire) ||
        handle == nullptr) {
      return;
    }
    for (std::size_t slot = 0; slot < out_transfers.size(); ++slot) {
      if (tx_queue.empty()) {
        break;
      }
      if (out_slot_busy[slot] || out_transfers[slot] == nullptr) {
        continue;
      }
      std::vector<std::vector<std::uint8_t>> batch;
      const std::size_t max_batch = std::min<std::size_t>(
          std::max<std::uint32_t>(1u, max_packets_per_transfer), 16u);
      while (!tx_queue.empty() && batch.size() < max_batch) {
        batch.push_back(std::move(tx_queue.front()));
        tx_queue.pop_front();
      }
      std::size_t encoded = 0;
      std::vector<std::uint8_t> bulk = encode_rndis_aggregated_packets(
          batch, max_transfer_size, max_packets_per_transfer, alignment_factor,
          encoded);
      // Put back any frames that did not fit this transfer.
      for (std::size_t i = batch.size(); i > encoded; --i) {
        tx_queue.push_front(std::move(batch[i - 1]));
      }
      if (bulk.empty()) {
        continue;
      }
      // Per MS-RNDIS (and Linux f_rndis / rndis_host), a Bulk OUT transfer
      // whose length is an exact multiple of USB wMaxPacketSize (512B HS /
      // 1024B SS) requires a trailing short packet or 1-byte zero pad so the
      // gadget immediately commits the frame instead of waiting for more data.
      if ((bulk.size() % 512u) == 0u) {
        bulk.push_back(0u);
      }

      out_buffers[slot] = std::move(bulk);
      auto *xfer = out_transfers[slot];
      auto *ctx = new OutCtx{shared_from_this(), slot};
      libusb_fill_bulk_transfer(
          xfer, handle, ifaces.bulk_out_ep, out_buffers[slot].data(),
          static_cast<int>(out_buffers[slot].size()), &Session::on_bulk_out,
          ctx, 2000u);
      out_slot_busy[slot] = true;
      active_out_transfers.fetch_add(1, std::memory_order_acq_rel);
      const int rc = libusb_submit_transfer(xfer);
      if (rc != LIBUSB_SUCCESS) {
        out_slot_busy[slot] = false;
        xfer->user_data = nullptr;
        active_out_transfers.fetch_sub(1, std::memory_order_acq_rel);
        delete ctx;
        if (rc == LIBUSB_ERROR_NO_DEVICE) {
          fatal_usb_error.store(true, std::memory_order_release);
          stop_requested.store(true, std::memory_order_release);
          transfers_stopping = true;
        }
        break;
      }
    }
  }

  struct InCtx {
    std::shared_ptr<Session> owner;
    std::size_t slot = 0;
  };
  struct OutCtx {
    std::shared_ptr<Session> owner;
    std::size_t slot = 0;
  };

  static void LIBUSB_CALL on_bulk_in(libusb_transfer *xfer) {
    auto *ctx = static_cast<InCtx *>(xfer->user_data);
    std::shared_ptr<Session> self = ctx->owner;
    const std::size_t slot = ctx->slot;
    if (xfer->status == LIBUSB_TRANSFER_COMPLETED && xfer->actual_length > 0) {
      const std::span<const std::uint8_t> bulk(
          xfer->buffer, static_cast<std::size_t>(xfer->actual_length));
      const auto decoded = decode_rndis_packet_msgs(bulk);
      if (decoded.status == RndisDecodeStatus::Ok || !decoded.frames.empty()) {
        for (const auto &frame : decoded.frames) {
          self->rx_bytes.fetch_add(frame.size(), std::memory_order_relaxed);
          self->handle_rx_ethernet_frame(frame);
        }
      }
    } else if (xfer->status == LIBUSB_TRANSFER_NO_DEVICE) {
      self->fatal_usb_error.store(true, std::memory_order_release);
      self->stop_requested.store(true, std::memory_order_release);
    }

    bool released = false;
    {
      std::lock_guard lock(self->tx_mutex);
      if (!self->transfers_stopping &&
          !self->stop_requested.load(std::memory_order_acquire) &&
          self->handle != nullptr) {
        const int rc = libusb_submit_transfer(xfer);
        if (rc == LIBUSB_SUCCESS) {
          return;
        }
        if (rc == LIBUSB_ERROR_NO_DEVICE) {
          self->fatal_usb_error.store(true, std::memory_order_release);
          self->stop_requested.store(true, std::memory_order_release);
          self->transfers_stopping = true;
        }
      }
      self->in_slot_busy[slot] = false;
      xfer->user_data = nullptr;
      released = true;
    }
    if (released) {
      self->active_in_transfers.fetch_sub(1, std::memory_order_acq_rel);
      delete ctx;
    }
  }

  static void LIBUSB_CALL on_bulk_out(libusb_transfer *xfer) {
    auto *ctx = static_cast<OutCtx *>(xfer->user_data);
    std::shared_ptr<Session> self = ctx->owner;
    const std::size_t slot = ctx->slot;
    if (xfer->status == LIBUSB_TRANSFER_COMPLETED && xfer->actual_length > 0) {
      self->tx_bytes.fetch_add(static_cast<std::uint64_t>(xfer->actual_length),
                               std::memory_order_relaxed);
    } else if (xfer->status == LIBUSB_TRANSFER_NO_DEVICE) {
      self->fatal_usb_error.store(true, std::memory_order_release);
      self->stop_requested.store(true, std::memory_order_release);
    }

    {
      std::lock_guard lock(self->tx_mutex);
      xfer->user_data = nullptr;
      self->out_slot_busy[slot] = false;
      self->pump_tx_locked();
    }
    // Decrement active count strictly after releasing tx_mutex and finishing
    // pump_tx_locked(), so shutdown never observes zero in-flight transfers
    // while this callback still holds session locks.
    self->active_out_transfers.fetch_sub(1, std::memory_order_acq_rel);
    delete ctx;
  }

  void handle_rx_ethernet_frame(std::span<const std::uint8_t> frame) {
    RoutingMode mode;
    {
      std::lock_guard lock(mode_mutex);
      mode = routing_mode;
    }

    if (mode == RoutingMode::DirectOnly) {
      if (is_dhcp_ethernet_frame(frame)) {
        // Queue DHCP frames for processing on io_thread so usb_event_thread_
        // never blocks on posix_spawn/waitpid inside apply_dhcp_action().
        std::lock_guard dlock(dhcp_mutex);
        if (pending_dhcp_rx_frames.size() >= kMaxPendingDhcpRxFrames) {
          pending_dhcp_rx_frames.pop_front();
        }
        pending_dhcp_rx_frames.emplace_back(frame.begin(), frame.end());
        return;
      }
      std::uint32_t leased_ip = 0;
      {
        std::lock_guard dlock(dhcp_mutex);
        if (dhcp.lease().valid) {
          leased_ip = dhcp.lease().ip_be;
        }
      }
      if (leased_ip != 0u) {
        auto arp_reply = handle_arp_request_for_ip(frame, host_mac, leased_ip);
        if (!arp_reply.empty()) {
          enqueue_tx_frame(std::move(arp_reply));
        }
      }
    }
    (void)bridge.write_frame(frame);
  }

  void apply_dhcp_action(const DhcpAction &action) {
    if (!action.tx_ethernet_frame.empty()) {
      enqueue_tx_frame(action.tx_ethernet_frame);
    }
    if (action.lease_lost) {
      std::string prev_ip;
      {
        std::lock_guard lock(status_mutex);
        prev_ip = ip;
        ip.clear();
        netmask.clear();
        gateway.clear();
        state = "dhcp_renewing";
      }
      bridge.clear_ip_config(prev_ip);
    }
    if (action.lease_acquired) {
      const std::string ip_s = action.lease.ip_string();
      const std::string mask_s = action.lease.netmask_string();
      const std::string gw_s = action.lease.gateway_string();
      std::string err;
      if (bridge.configure_direct_ipv4(ip_s, mask_s, err)) {
        std::lock_guard lock(status_mutex);
        ip = ip_s;
        netmask = mask_s;
        gateway = gw_s;
        state = "connected";
        last_error.clear();
      } else {
        set_status_state("ip_config_error", err);
      }
      // Immediately announce ourselves so phone/tablet /proc/net/arp learns
      // the Mac IPv4 address right away.
      if (!action.arp_frame.empty()) {
        enqueue_tx_frame(action.arp_frame);
      }
      enqueue_tx_frame(build_gratuitous_arp_frame(host_mac, action.lease.ip_be));
    }
  }

  bool start_usb_transfers() {
    std::lock_guard lock(tx_mutex);
    if (transfers_stopping || stop_requested.load(std::memory_order_acquire) ||
        handle == nullptr) {
      return false;
    }
    const std::size_t in_buf_size =
        std::clamp<std::size_t>(max_transfer_size, 16384u, 32768u);
    in_buffers.assign(kBulkInPoolSize,
                      std::vector<std::uint8_t>(in_buf_size, 0u));
    in_slot_busy.assign(kBulkInPoolSize, false);
    in_transfers.assign(kBulkInPoolSize, nullptr);

    out_buffers.resize(kBulkOutPoolSize);
    out_slot_busy.assign(kBulkOutPoolSize, false);
    out_transfers.assign(kBulkOutPoolSize, nullptr);

    for (std::size_t i = 0; i < kBulkOutPoolSize; ++i) {
      auto *xfer = libusb_alloc_transfer(0);
      if (xfer == nullptr) {
        return false;
      }
      out_transfers[i] = xfer;
    }

    int submitted = 0;
    for (std::size_t i = 0; i < kBulkInPoolSize; ++i) {
      auto *xfer = libusb_alloc_transfer(0);
      if (xfer == nullptr) {
        break;
      }
      auto *ctx = new InCtx{shared_from_this(), i};
      libusb_fill_bulk_transfer(
          xfer, handle, ifaces.bulk_in_ep, in_buffers[i].data(),
          static_cast<int>(in_buffers[i].size()), &Session::on_bulk_in,
          ctx, 0u);
      in_transfers[i] = xfer;
      in_slot_busy[i] = true;
      active_in_transfers.fetch_add(1, std::memory_order_acq_rel);
      const int rc = libusb_submit_transfer(xfer);
      if (rc == LIBUSB_SUCCESS) {
        ++submitted;
      } else {
        in_slot_busy[i] = false;
        xfer->user_data = nullptr;
        active_in_transfers.fetch_sub(1, std::memory_order_acq_rel);
        delete ctx;
        libusb_free_transfer(xfer);
        in_transfers[i] = nullptr;
      }
    }
    return submitted > 0;
  }

  bool cancel_and_free_transfers() {
    stop_requested.store(true, std::memory_order_release);
    auto issue_cancels = [this] {
      std::lock_guard lock(tx_mutex);
      transfers_stopping = true;
      for (std::size_t i = 0; i < in_transfers.size(); ++i) {
        if (in_transfers[i] != nullptr && i < in_slot_busy.size() &&
            in_slot_busy[i]) {
          (void)libusb_cancel_transfer(in_transfers[i]);
        }
      }
      for (std::size_t i = 0; i < out_transfers.size(); ++i) {
        if (out_transfers[i] != nullptr && i < out_slot_busy.size() &&
            out_slot_busy[i]) {
          (void)libusb_cancel_transfer(out_transfers[i]);
        }
      }
    };
    issue_cancels();

    const auto deadline =
        std::chrono::steady_clock::now() + std::chrono::milliseconds(1500);
    auto next_recancel =
        std::chrono::steady_clock::now() + std::chrono::milliseconds(100);
    while ((active_in_transfers.load(std::memory_order_acquire) > 0 ||
            active_out_transfers.load(std::memory_order_acquire) > 0) &&
           std::chrono::steady_clock::now() < deadline) {
      std::this_thread::sleep_for(std::chrono::milliseconds(5));
      const auto now = std::chrono::steady_clock::now();
      if (now >= next_recancel) {
        issue_cancels();
        next_recancel = now + std::chrono::milliseconds(100);
      }
    }

    bool any_stuck = false;
    std::lock_guard lock(tx_mutex);
    for (std::size_t i = 0; i < in_transfers.size(); ++i) {
      if (in_transfers[i] != nullptr) {
        const bool busy = (i < in_slot_busy.size() && in_slot_busy[i]);
        if (!busy) {
          libusb_free_transfer(in_transfers[i]);
        } else {
          // Never free a transfer that is still in-flight after drain timeout
          // (prefer leaking a stuck transfer over root-process UAF).
          any_stuck = true;
        }
        in_transfers[i] = nullptr;
      }
    }
    for (std::size_t i = 0; i < out_transfers.size(); ++i) {
      if (out_transfers[i] != nullptr) {
        const bool busy = (i < out_slot_busy.size() && out_slot_busy[i]);
        if (!busy) {
          libusb_free_transfer(out_transfers[i]);
        } else {
          any_stuck = true;
        }
        out_transfers[i] = nullptr;
      }
    }
    if (active_in_transfers.load(std::memory_order_acquire) > 0 ||
        active_out_transfers.load(std::memory_order_acquire) > 0) {
      any_stuck = true;
    }
    return !any_stuck;
  }

  bool send_rndis_control(const std::vector<std::uint8_t> &msg,
                          std::vector<std::uint8_t> &response_out,
                          std::string &error_out) {
    response_out.clear();
    const int send_rc = libusb_control_transfer(
        handle, kBmReqClassIfaceOut, kUsbReqSendEncapsulated, 0,
        ifaces.control_interface, const_cast<unsigned char *>(msg.data()),
        static_cast<std::uint16_t>(msg.size()), kControlTimeoutMs);
    if (send_rc < 0) {
      error_out = "SEND_ENCAPSULATED_COMMAND failed: " + libusb_err_str(send_rc);
      return false;
    }

    unsigned char buf[1024] = {};
    for (int attempt = 0; attempt < 50; ++attempt) {
      const int recv_rc = libusb_control_transfer(
          handle, kBmReqClassIfaceIn, kUsbReqGetEncapsulated, 0,
          ifaces.control_interface, buf,
          static_cast<std::uint16_t>(sizeof(buf)), 500u);
      if (recv_rc >= 0) {
        const std::span<const std::uint8_t> candidate(
            buf, static_cast<std::size_t>(recv_rc));
        if (!is_rndis_control_response_pending(candidate)) {
          response_out.assign(candidate.begin(), candidate.end());
          return true;
        }
        // 0-byte or 1-byte {0x00} stub means the gadget has not queued the
        // control reply yet; wait briefly and retry.
        std::this_thread::sleep_for(std::chrono::milliseconds(20));
        continue;
      }
      if (recv_rc == LIBUSB_ERROR_NO_DEVICE) {
        error_out = "device disconnected during RNDIS control transfer";
        return false;
      }
      std::this_thread::sleep_for(std::chrono::milliseconds(20));
    }
    error_out = "GET_ENCAPSULATED_RESPONSE timed out";
    return false;
  }

  void drain_pending_dhcp_rx(std::uint64_t now_ms) {
    std::deque<std::vector<std::uint8_t>> rx_batch;
    {
      std::lock_guard dlock(dhcp_mutex);
      if (pending_dhcp_rx_frames.empty()) {
        return;
      }
      rx_batch.swap(pending_dhcp_rx_frames);
    }
    for (const auto &frame : rx_batch) {
      DhcpAction action;
      {
        std::lock_guard dlock(dhcp_mutex);
        action = dhcp.on_ethernet_frame(frame, now_ms);
      }
      apply_dhcp_action(action);
    }
  }

  void run_io_loop() {
    RoutingMode active_mode;
    {
      std::lock_guard lock(mode_mutex);
      active_mode = routing_mode;
    }

    if (active_mode == RoutingMode::DirectOnly) {
      set_status_state("dhcp_discovering");
      DhcpAction action;
      {
        std::lock_guard dlock(dhcp_mutex);
        dhcp = DhcpClient(host_mac, random_u32());
        dhcp.reset(steady_now_ms());
        action = dhcp.tick(steady_now_ms());
      }
      apply_dhcp_action(action);
    } else {
      std::string err;
      if (bridge.configure_share_internet_dhcp(err)) {
        set_status_state("system_dhcp");
      } else {
        set_status_state("ip_config_error", err);
      }
    }

    std::uint64_t last_ip_poll_ms = 0;
    std::uint64_t last_keepalive_ms = steady_now_ms();
    std::uint64_t last_arp_ping_ms = steady_now_ms();
    int consecutive_keepalive_failures = 0;
    std::vector<std::vector<std::uint8_t>> bpf_frames;

    while (!stop_requested.load(std::memory_order_acquire)) {
      // Handle live routing mode switch.
      bool need_mode_switch = false;
      RoutingMode next_mode = active_mode;
      {
        std::lock_guard lock(mode_mutex);
        if (mode_change_pending) {
          need_mode_switch = true;
          next_mode = routing_mode;
          mode_change_pending = false;
        }
      }
      if (need_mode_switch) {
        std::string prev_ip;
        {
          std::lock_guard lock(status_mutex);
          prev_ip = ip;
          ip.clear();
          netmask.clear();
          gateway.clear();
        }
        bridge.clear_ip_config(prev_ip);
        active_mode = next_mode;
        if (active_mode == RoutingMode::DirectOnly) {
          set_status_state("dhcp_discovering");
          DhcpAction action;
          {
            std::lock_guard dlock(dhcp_mutex);
            pending_dhcp_rx_frames.clear();
            dhcp = DhcpClient(host_mac, random_u32());
            dhcp.reset(steady_now_ms());
            action = dhcp.tick(steady_now_ms());
          }
          apply_dhcp_action(action);
        } else {
          {
            std::lock_guard dlock(dhcp_mutex);
            pending_dhcp_rx_frames.clear();
          }
          std::string err;
          if (bridge.configure_share_internet_dhcp(err)) {
            set_status_state("system_dhcp");
          } else {
            set_status_state("ip_config_error", err);
          }
        }
      }

      if (active_mode == RoutingMode::DirectOnly) {
        drain_pending_dhcp_rx(steady_now_ms());
      }

      const int rc = bridge.read_frames(20, bpf_frames);
      if (rc < 0) {
        fatal_usb_error.store(true, std::memory_order_release);
        break;
      }
      for (auto &frame : bpf_frames) {
        enqueue_tx_frame(std::move(frame));
      }

      const std::uint64_t now_ms = steady_now_ms();
      if (active_mode == RoutingMode::DirectOnly) {
        drain_pending_dhcp_rx(now_ms);
        DhcpAction action;
        std::uint32_t lease_ip = 0;
        std::uint32_t lease_gw = 0;
        {
          std::lock_guard dlock(dhcp_mutex);
          action = dhcp.tick(now_ms);
          if (dhcp.lease().valid) {
            lease_ip = dhcp.lease().ip_be;
            lease_gw = dhcp.lease().router_be;
          }
        }
        apply_dhcp_action(action);
        // Periodically refresh gateway ARP if bound so idle links stay warm.
        if (lease_ip != 0u && now_ms - last_arp_ping_ms >= 30000u) {
          last_arp_ping_ms = now_ms;
          if (lease_gw != 0u) {
            enqueue_tx_frame(
                build_arp_request_frame(host_mac, lease_ip, lease_gw));
          }
        }
      } else if (now_ms - last_ip_poll_ms >= 1000u) {
        last_ip_poll_ms = now_ms;
        std::string cur_ip, cur_mask;
        if (bridge.query_assigned_ipv4(cur_ip, cur_mask)) {
          std::lock_guard lock(status_mutex);
          ip = cur_ip;
          netmask = cur_mask;
          state = "connected";
        }
      }

      // Send periodic RNDIS keepalive to detect wedged/unplugged gadgets.
      if (now_ms - last_keepalive_ms >= 5000u) {
        last_keepalive_ms = now_ms;
        std::vector<std::uint8_t> resp;
        std::string err;
        const auto msg = encode_rndis_keepalive(request_id++);
        RndisKeepaliveComplete cmplt;
        if (send_rndis_control(msg, resp, err) &&
            decode_rndis_keepalive_cmplt(resp, cmplt)) {
          consecutive_keepalive_failures = 0;
        } else {
          ++consecutive_keepalive_failures;
          if (consecutive_keepalive_failures >= 3) {
            set_status_state("disconnected", "RNDIS keepalive failed");
            fatal_usb_error.store(true, std::memory_order_release);
            break;
          }
        }
      }
    }

    stop_requested.store(true, std::memory_order_release);
    finished.store(true, std::memory_order_release);
  }

  void shutdown() {
    stop_requested.store(true, std::memory_order_release);
    if (io_thread.joinable()) {
      io_thread.join();
    }
    const bool all_drained = cancel_and_free_transfers();
    if (handle != nullptr && all_drained) {
      // Best-effort RNDIS HALT before releasing interfaces.
      const auto halt_msg = encode_rndis_halt(request_id++);
      (void)libusb_control_transfer(
          handle, kBmReqClassIfaceOut, kUsbReqSendEncapsulated, 0,
          ifaces.control_interface,
          const_cast<unsigned char *>(halt_msg.data()),
          static_cast<std::uint16_t>(halt_msg.size()), 300u);
      if (data_claimed && ifaces.separate_data_interface) {
        (void)libusb_release_interface(handle, ifaces.data_interface);
        data_claimed = false;
      }
      if (ctrl_claimed) {
        (void)libusb_release_interface(handle, ifaces.control_interface);
        ctrl_claimed = false;
      }
      libusb_close(handle);
      handle = nullptr;
    }
    clear_cached_bridge_names();
    bridge.close();
    finished.store(true, std::memory_order_release);
  }
};

UsbRndisManager::UsbRndisManager(std::string config_path,
                                 std::string managed_interfaces_path,
                                 bool skip_usb)
    : config_path_(std::move(config_path)),
      managed_interfaces_path_(std::move(managed_interfaces_path)),
      skip_usb_(skip_usb) {
  config_ = load_helper_config(config_path_);
}

UsbRndisManager::~UsbRndisManager() { stop(); }

bool UsbRndisManager::start(std::string &error_out) {
  if (running_.load(std::memory_order_acquire)) {
    return true;
  }

  // Clean up any orphaned feth* pairs left behind by a prior crash.
  FethBpfBridge::cleanup_orphaned_interfaces(managed_interfaces_path_);

  if (libusb_init(&usb_ctx_) != LIBUSB_SUCCESS || usb_ctx_ == nullptr) {
    error_out = "libusb_init failed";
    return false;
  }

  stop_requested_.store(false, std::memory_order_release);
  running_.store(true, std::memory_order_release);
  {
    std::lock_guard lock(state_mutex_);
    refresh_status_summary_locked();
  }

  usb_event_thread_ = std::thread([this] { usb_event_loop(); });
  supervisor_thread_ = std::thread([this] { supervisor_loop(); });
  return true;
}

void UsbRndisManager::stop() {
  if (!running_.exchange(false, std::memory_order_acq_rel) &&
      usb_ctx_ == nullptr) {
    return;
  }
  stop_requested_.store(true, std::memory_order_release);

  if (supervisor_thread_.joinable()) {
    supervisor_thread_.join();
  }

  teardown_all_sessions("service stopped");

  if (usb_event_thread_.joinable()) {
    usb_event_thread_.join();
  }

  if (usb_ctx_ != nullptr) {
    libusb_exit(usb_ctx_);
    usb_ctx_ = nullptr;
  }

  FethBpfBridge::cleanup_orphaned_interfaces(managed_interfaces_path_);
}

void UsbRndisManager::usb_event_loop() {
  while (!stop_requested_.load(std::memory_order_acquire)) {
    if (usb_ctx_ == nullptr) {
      break;
    }
    struct timeval tv{};
    tv.tv_sec = 0;
    tv.tv_usec = 100000;  // 100 ms
    (void)libusb_handle_events_timeout_completed(usb_ctx_, &tv, nullptr);
  }
}

void UsbRndisManager::supervisor_loop() {
  std::uint64_t last_wall_ms = wall_now_ms();
  std::uint64_t last_steady_ms = steady_now_ms();

  while (!stop_requested_.load(std::memory_order_acquire)) {
    // Detect macOS sleep/wake via wall vs monotonic clock jump.
    const std::uint64_t now_wall = wall_now_ms();
    const std::uint64_t now_steady = steady_now_ms();
    const std::int64_t wall_delta =
        static_cast<std::int64_t>(now_wall - last_wall_ms);
    const std::int64_t steady_delta =
        static_cast<std::int64_t>(now_steady - last_steady_ms);
    last_wall_ms = now_wall;
    last_steady_ms = now_steady;
    if (wall_delta - steady_delta > 5000 ||
        reconnect_requested_.exchange(false, std::memory_order_acq_rel)) {
      teardown_all_sessions("reconnecting");
    }

    reap_stopped_sessions();

    // Check coexistence with third-party TetherKit daemon/CLI.
    const std::string conflict = detect_tether_kit_process();
    if (!conflict.empty()) {
      {
        std::lock_guard lock(state_mutex_);
        tether_kit_conflict_ = true;
        conflict_process_ = conflict;
        last_error_ = "检测到第三方 " + conflict +
                      " 正在运行，已自动避让避免 USB 冲突。";
        refresh_status_summary_locked();
      }
      teardown_all_sessions("yielded to TetherKit");
      std::this_thread::sleep_for(std::chrono::milliseconds(1500));
      continue;
    }

    bool enabled = true;
    {
      std::lock_guard lock(state_mutex_);
      if (tether_kit_conflict_) {
        tether_kit_conflict_ = false;
        conflict_process_.clear();
        last_error_.clear();
      }
      enabled = config_.enabled;
      refresh_status_summary_locked();
    }

    if (!enabled) {
      teardown_all_sessions("disabled");
      std::this_thread::sleep_for(std::chrono::milliseconds(500));
      continue;
    }

    if (!skip_usb_) {
      scan_and_attach();
    }

    std::size_t active_count = 0;
    {
      std::lock_guard lock(state_mutex_);
      active_count = sessions_.size();
      refresh_status_summary_locked();
    }

    const int sleep_ms = active_count > 0 ? 1500 : 1000;
    for (int i = 0; i < sleep_ms / 100 &&
                    !stop_requested_.load(std::memory_order_acquire) &&
                    !reconnect_requested_.load(std::memory_order_acquire);
         ++i) {
      std::this_thread::sleep_for(std::chrono::milliseconds(100));
    }
  }
}

bool UsbRndisManager::discover_rndis_interface(libusb_device *device,
                                               DiscoveredRndisInterface &out) {
  libusb_config_descriptor *cfg = nullptr;
  if (libusb_get_active_config_descriptor(device, &cfg) != LIBUSB_SUCCESS ||
      cfg == nullptr) {
    if (libusb_get_config_descriptor(device, 0, &cfg) != LIBUSB_SUCCESS ||
        cfg == nullptr) {
      return false;
    }
  }

  bool found = false;
  for (int i = 0; i < cfg->bNumInterfaces && !found; ++i) {
    const auto &iface = cfg->interface[i];
    for (int a = 0; a < iface.num_altsetting; ++a) {
      const auto &alt = iface.altsetting[a];
      if (!is_rndis_control_class(alt.bInterfaceClass, alt.bInterfaceSubClass,
                                  alt.bInterfaceProtocol)) {
        continue;
      }

      // Case 1: Single composite interface carrying Bulk IN/OUT directly.
      std::uint8_t in_ep = 0, out_ep = 0;
      if (find_bulk_endpoints(alt, in_ep, out_ep)) {
        out.control_interface = alt.bInterfaceNumber;
        out.data_interface = alt.bInterfaceNumber;
        out.bulk_in_ep = in_ep;
        out.bulk_out_ep = out_ep;
        out.separate_data_interface = false;
        found = true;
        break;
      }

      // Case 2: IAD-grouped CDC Data (0x0A) interface.
      std::uint8_t iad_first = 0, iad_count = 0;
      const bool has_iad =
          find_iad_group_for_interface(cfg->extra, cfg->extra_length,
                                       alt.bInterfaceNumber, iad_first,
                                       iad_count) ||
          find_iad_group_for_interface(alt.extra, alt.extra_length,
                                       alt.bInterfaceNumber, iad_first,
                                       iad_count);

      auto try_data_iface = [&](int j) -> bool {
        if (j < 0 || j >= cfg->bNumInterfaces || j == i) {
          return false;
        }
        const auto &d_iface = cfg->interface[j];
        for (int da = 0; da < d_iface.num_altsetting; ++da) {
          const auto &d_alt = d_iface.altsetting[da];
          if (d_alt.bInterfaceClass != 0x0Au) {
            continue;
          }
          if (has_iad &&
              !(d_alt.bInterfaceNumber >= iad_first &&
                static_cast<unsigned>(d_alt.bInterfaceNumber) <
                    static_cast<unsigned>(iad_first) +
                        static_cast<unsigned>(iad_count))) {
            continue;
          }
          if (find_bulk_endpoints(d_alt, in_ep, out_ep)) {
            out.control_interface = alt.bInterfaceNumber;
            out.data_interface = d_alt.bInterfaceNumber;
            out.bulk_in_ep = in_ep;
            out.bulk_out_ep = out_ep;
            out.separate_data_interface = true;
            return true;
          }
        }
        return false;
      };

      if (try_data_iface(i + 1)) {
        found = true;
        break;
      }
      for (int j = 0; j < cfg->bNumInterfaces; ++j) {
        if (try_data_iface(j)) {
          found = true;
          break;
        }
      }
      // Last-resort fallback: ignore IAD bounds if a device omitted proper IAD.
      if (!found && has_iad) {
        for (int j = 0; j < cfg->bNumInterfaces; ++j) {
          if (j == i) continue;
          const auto &d_iface = cfg->interface[j];
          for (int da = 0; da < d_iface.num_altsetting; ++da) {
            const auto &d_alt = d_iface.altsetting[da];
            if (d_alt.bInterfaceClass == 0x0Au &&
                find_bulk_endpoints(d_alt, in_ep, out_ep)) {
              out.control_interface = alt.bInterfaceNumber;
              out.data_interface = d_alt.bInterfaceNumber;
              out.bulk_in_ep = in_ep;
              out.bulk_out_ep = out_ep;
              out.separate_data_interface = true;
              found = true;
              break;
            }
          }
          if (found) break;
        }
      }
      if (found) break;
    }
  }

  libusb_free_config_descriptor(cfg);
  return found;
}

bool UsbRndisManager::initialize_rndis_device(
    const std::shared_ptr<Session> &session, std::string &error_out) {
  std::vector<std::uint8_t> resp;

  // 1. INITIALIZE
  const auto init_msg =
      encode_rndis_initialize(session->request_id++, kDefaultMaxTransferSize);
  if (!session->send_rndis_control(init_msg, resp, error_out)) {
    return false;
  }
  RndisInitComplete init_cmplt;
  if (!decode_rndis_initialize_cmplt(resp, init_cmplt) ||
      init_cmplt.status != kRndisStatusSuccess) {
    error_out = "RNDIS INITIALIZE rejected";
    return false;
  }
  session->max_transfer_size =
      std::clamp<std::uint32_t>(init_cmplt.max_transfer_size, 2048u, 65536u);
  session->max_packets_per_transfer =
      std::max<std::uint32_t>(1u, init_cmplt.max_packets_per_transfer);
  session->alignment_factor = init_cmplt.packet_alignment_factor;

  // 2. QUERY OID_802_3_CURRENT_ADDRESS
  std::array<std::uint8_t, 6> dev_mac{};
  const auto mac_query =
      encode_rndis_query(session->request_id++, kOid8023CurrentAddress);
  if (session->send_rndis_control(mac_query, resp, error_out)) {
    RndisQueryComplete qc;
    if (decode_rndis_query_cmplt(resp, qc) &&
        qc.status == kRndisStatusSuccess) {
      (void)parse_rndis_mac_address(qc.info_buffer, dev_mac);
    }
  }
  session->device_mac = dev_mac;
  session->host_mac = sanitize_host_mac(dev_mac, random_u32());

  // 3. QUERY OID_GEN_MAXIMUM_FRAME_SIZE (best-effort)
  const auto mtu_query =
      encode_rndis_query(session->request_id++, kOidGenMaximumFrameSize);
  if (session->send_rndis_control(mtu_query, resp, error_out)) {
    RndisQueryComplete qc;
    std::uint32_t max_frame = 0;
    if (decode_rndis_query_cmplt(resp, qc) &&
        qc.status == kRndisStatusSuccess &&
        parse_rndis_u32(qc.info_buffer, max_frame)) {
      (void)max_frame;
    }
  }

  // 4. QUERY OID_GEN_MEDIA_CONNECT_STATUS (best-effort)
  const auto media_query =
      encode_rndis_query(session->request_id++, kOidGenMediaConnectStatus);
  if (session->send_rndis_control(media_query, resp, error_out)) {
    RndisQueryComplete qc;
    std::uint32_t media_state = kNdisMediaStateConnected;
    if (decode_rndis_query_cmplt(resp, qc) &&
        qc.status == kRndisStatusSuccess &&
        parse_rndis_u32(qc.info_buffer, media_state)) {
      (void)media_state;
    }
  }

  // 5. SET OID_GEN_CURRENT_PACKET_FILTER
  const auto filter_msg = encode_rndis_set_u32(
      session->request_id++, kOidGenCurrentPacketFilter, kDefaultPacketFilter);
  if (!session->send_rndis_control(filter_msg, resp, error_out)) {
    return false;
  }
  RndisSetComplete sc;
  if (!decode_rndis_set_cmplt(resp, sc) || sc.status != kRndisStatusSuccess) {
    error_out = "RNDIS SET packet filter failed";
    return false;
  }

  error_out.clear();
  return true;
}

void UsbRndisManager::scan_and_attach() {
  if (usb_ctx_ == nullptr) {
    return;
  }
  libusb_device **list = nullptr;
  const ssize_t count = libusb_get_device_list(usb_ctx_, &list);
  if (count < 0 || list == nullptr) {
    return;
  }

  RoutingMode mode = RoutingMode::DirectOnly;
  {
    std::lock_guard lock(state_mutex_);
    mode = config_.routing_mode;
  }

  for (ssize_t i = 0; i < count && !stop_requested_.load(); ++i) {
    libusb_device *dev = list[i];
    libusb_device_descriptor desc{};
    if (libusb_get_device_descriptor(dev, &desc) != LIBUSB_SUCCESS) {
      continue;
    }
    DiscoveredRndisInterface discovered;
    if (!discover_rndis_interface(dev, discovered)) {
      continue;
    }
    const std::string key = make_device_key(dev, desc);
    {
      std::lock_guard lock(state_mutex_);
      if (sessions_.count(key) > 0) {
        continue;
      }
    }

    libusb_device_handle *handle = nullptr;
    const int open_rc = libusb_open(dev, &handle);
    if (open_rc != LIBUSB_SUCCESS || handle == nullptr) {
      std::lock_guard lock(state_mutex_);
      if (open_rc == LIBUSB_ERROR_BUSY || open_rc == LIBUSB_ERROR_ACCESS) {
        last_error_ = "USB RNDIS 接口被占用 (" + libusb_err_str(open_rc) + ")";
        refresh_status_summary_locked();
      }
      continue;
    }

    (void)libusb_set_auto_detach_kernel_driver(handle, 1);

    auto session = std::make_shared<Session>(key, managed_interfaces_path_,
                                             mode, random_u32());
    session->handle = handle;
    session->ifaces = discovered;
    session->vendor_id = desc.idVendor;
    session->product_id = desc.idProduct;
    const std::string mfg = read_ascii_string(handle, desc.iManufacturer);
    const std::string prod = read_ascii_string(handle, desc.iProduct);
    session->device_label =
        (!prod.empty() ? prod : (!mfg.empty() ? mfg : "RNDIS 设备"));

    const int ctrl_rc =
        libusb_claim_interface(handle, discovered.control_interface);
    if (ctrl_rc != LIBUSB_SUCCESS) {
      session->shutdown();
      std::lock_guard lock(state_mutex_);
      if (ctrl_rc == LIBUSB_ERROR_BUSY || ctrl_rc == LIBUSB_ERROR_ACCESS) {
        last_error_ = "USB RNDIS 控制接口被占用 (" + libusb_err_str(ctrl_rc) +
                      ")，可能与第三方驱动冲突";
      } else {
        last_error_ = "claim control failed: " + libusb_err_str(ctrl_rc);
      }
      refresh_status_summary_locked();
      continue;
    }
    session->ctrl_claimed = true;

    if (discovered.separate_data_interface) {
      const int data_rc =
          libusb_claim_interface(handle, discovered.data_interface);
      if (data_rc != LIBUSB_SUCCESS) {
        session->shutdown();
        std::lock_guard lock(state_mutex_);
        if (data_rc == LIBUSB_ERROR_BUSY || data_rc == LIBUSB_ERROR_ACCESS) {
          last_error_ = "USB RNDIS 数据接口被占用 (" +
                        libusb_err_str(data_rc) + ")";
        } else {
          last_error_ = "claim data failed: " + libusb_err_str(data_rc);
        }
        refresh_status_summary_locked();
        continue;
      }
      session->data_claimed = true;
    }

    std::string err;
    if (!initialize_rndis_device(session, err)) {
      session->shutdown();
      std::lock_guard lock(state_mutex_);
      last_error_ = err;
      refresh_status_summary_locked();
      continue;
    }

    if (!session->bridge.open(session->host_mac, err)) {
      session->shutdown();
      std::lock_guard lock(state_mutex_);
      last_error_ = err;
      refresh_status_summary_locked();
      continue;
    }
    session->cache_bridge_names();

    // Read back the actual kernel link-layer MAC of fethN so DhcpClient and
    // ARP always match what the OS uses on the virtual interface.
    std::array<std::uint8_t, 6> kernel_mac{};
    if (session->bridge.query_link_mac(kernel_mac)) {
      session->host_mac = kernel_mac;
    }

    if (!session->start_usb_transfers()) {
      session->shutdown();
      std::lock_guard lock(state_mutex_);
      last_error_ = "failed to submit USB bulk IN transfers";
      refresh_status_summary_locked();
      continue;
    }

    session->io_thread = std::thread([session] { session->run_io_loop(); });
    {
      std::lock_guard lock(state_mutex_);
      sessions_.emplace(key, std::move(session));
      last_error_.clear();
      refresh_status_summary_locked();
    }
  }

  libusb_free_device_list(list, 1);
}

void UsbRndisManager::reap_stopped_sessions() {
  std::vector<std::shared_ptr<Session>> to_close;
  {
    std::lock_guard lock(state_mutex_);
    for (auto it = sessions_.begin(); it != sessions_.end();) {
      if (it->second->finished.load(std::memory_order_acquire) ||
          it->second->fatal_usb_error.load(std::memory_order_acquire)) {
        cumulative_rx_bytes_ +=
            it->second->rx_bytes.load(std::memory_order_relaxed);
        cumulative_tx_bytes_ +=
            it->second->tx_bytes.load(std::memory_order_relaxed);
        to_close.push_back(std::move(it->second));
        it = sessions_.erase(it);
      } else {
        ++it;
      }
    }
  }
  for (auto &session : to_close) {
    session->shutdown();
  }
}

void UsbRndisManager::teardown_all_sessions(const std::string &) {
  std::vector<std::shared_ptr<Session>> to_close;
  {
    std::lock_guard lock(state_mutex_);
    for (auto &kv : sessions_) {
      cumulative_rx_bytes_ +=
          kv.second->rx_bytes.load(std::memory_order_relaxed);
      cumulative_tx_bytes_ +=
          kv.second->tx_bytes.load(std::memory_order_relaxed);
      to_close.push_back(std::move(kv.second));
    }
    sessions_.clear();
    refresh_status_summary_locked();
  }
  for (auto &session : to_close) {
    session->shutdown();
  }
}

void UsbRndisManager::refresh_status_summary_locked() {
  if (!running_.load(std::memory_order_acquire)) {
    status_message_ = "未启动";
    return;
  }
  if (tether_kit_conflict_) {
    status_message_ = "检测到第三方 " + conflict_process_ + "，已避让";
    return;
  }
  if (!config_.enabled) {
    status_message_ = "已暂停";
    return;
  }
  if (sessions_.empty()) {
    status_message_ = last_error_.empty() ? "等待 RNDIS 设备接入" : last_error_;
    return;
  }
  const char *mode_label = config_.routing_mode == RoutingMode::ShareInternet
                               ? "共享手机上网"
                               : "仅副屏直连";
  status_message_ = "已桥接 " + std::to_string(sessions_.size()) + " 台设备（" +
                    mode_label + "）";
}

HelperStatusSnapshot UsbRndisManager::get_status() const {
  HelperStatusSnapshot snap;
  std::vector<std::shared_ptr<Session>> current;
  {
    std::lock_guard lock(state_mutex_);
    snap.running = running_.load(std::memory_order_acquire);
    snap.enabled = config_.enabled;
    snap.routing_mode = config_.routing_mode;
    snap.tether_kit_conflict = tether_kit_conflict_;
    snap.conflict_process = conflict_process_;
    snap.status_message = status_message_;
    snap.last_error = last_error_;
    snap.rx_bytes = cumulative_rx_bytes_;
    snap.tx_bytes = cumulative_tx_bytes_;
    current.reserve(sessions_.size());
    for (const auto &kv : sessions_) {
      current.push_back(kv.second);
    }
  }
  for (const auto &session : current) {
    auto s = session->snapshot();
    snap.rx_bytes += s.rx_bytes;
    snap.tx_bytes += s.tx_bytes;
    snap.active_interfaces.push_back(std::move(s));
  }
  return snap;
}

HelperStatusSnapshot UsbRndisManager::set_config(
    const HelperConfig &next_config) {
  std::vector<std::shared_ptr<Session>> current;
  {
    std::lock_guard lock(state_mutex_);
    config_ = next_config;
    (void)save_helper_config(config_path_, config_);
    for (const auto &kv : sessions_) {
      current.push_back(kv.second);
    }
    refresh_status_summary_locked();
  }
  if (next_config.enabled) {
    for (const auto &session : current) {
      session->apply_routing_mode_request(next_config.routing_mode);
    }
  } else {
    reconnect_requested_.store(true, std::memory_order_release);
  }
  return get_status();
}

HelperStatusSnapshot UsbRndisManager::request_reconnect() {
  reconnect_requested_.store(true, std::memory_order_release);
  return get_status();
}

}  // namespace deskmate::usbnet
