#pragma once

#include "DMBridge.h"
#include "DeskMateMicShm.hpp"

#include "deskmate/clock.hpp"
#include "deskmate/lan_transport.hpp"
#include "deskmate/platform/clipboard_sync.hpp"
#include "deskmate/platform/connection_diagnostics.hpp"
#include "deskmate/platform/lan_host_service.hpp"
#include "deskmate/platform/performance_diagnostics.hpp"
#include "deskmate/protocol.hpp"
#include "deskmate/session.hpp"

#include <libusb-1.0/libusb.h>

#include <array>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <deque>
#include <functional>
#include <memory>
#include <mutex>
#include <sstream>
#include <span>
#include <string>
#include <thread>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <vector>

struct DeviceLink;
class HostBoundaryImpl;

namespace deskmate::macos_bridge {

constexpr std::uint16_t kHdcVendorId = 0x12D1;
constexpr std::uint16_t kHdcProductId = 0x5000;
constexpr std::uint16_t kAccessoryVendorId = 0x18D1;
constexpr std::uint16_t kAccessoryProductIdMin = 0x2D00;
constexpr std::uint16_t kAccessoryProductIdMax = 0x2D05;
constexpr unsigned kControlTimeoutMs = 3000;
constexpr unsigned kReadTimeoutMs = 1;
constexpr unsigned kWriteTimeoutMs = 20;
constexpr unsigned kAsyncWriteTimeoutMs = 2000;
constexpr std::size_t kMaxRxBufferBytes = 256U * 1024U;
constexpr std::size_t kHostSchedulerMaxVideoUrbs = 32;
constexpr std::size_t kHostSchedulerMaxPendingVideoBytes = 2U * 1024U * 1024U;
constexpr std::uint64_t kHostSchedulerMaxUnsentFrameAgeNs = 100'000'000ULL;
constexpr std::uint32_t kUsbIpMaxBitrateKbps = 120'000U;

// Selects the byte count for the next Bulk OUT transfer.
// HarmonyOS/Android f_accessory read() is 16 KiB message-oriented: a transfer
// whose length is an exact multiple of USB wMaxPacketSize (512B High-Speed /
// 1024B SuperSpeed) has no terminating short packet, so the device UDC can
// coalesce the next 12 KiB video fragment into the same 16 KiB read and
// overflow/STALL the pipe. Splitting off 64 bytes ensures both chunks end in a
// short packet (< 512B).
[[nodiscard]] constexpr std::size_t select_bulk_out_chunk_bytes(
    std::size_t remaining_bytes,
    std::size_t max_transfer_bytes = 16384U) noexcept {
  if (remaining_bytes == 0 || max_transfer_bytes == 0) {
    return 0;
  }
  std::size_t chunk = remaining_bytes < max_transfer_bytes ? remaining_bytes
                                                           : max_transfer_bytes;
  if (chunk >= 512U && (chunk % 512U) == 0U) {
    chunk -= 64U;
  }
  return chunk;
}

/* 12 KiB payload + 32 B header stays under the device's 16 KiB accessory read
   buffer; larger packets are truncated by the driver. 64 fragments per frame
   (the protocol maximum) still covers a 768 KiB keyframe. */
constexpr std::size_t kVideoFragmentPayload = 12U * 1024U;
constexpr std::size_t kMaxPendingVideoFrames = 16;
/* The device shows a USB-accessory consent dialog the first time an accessory
   claims the interface. The protocol default of 2 s expires before anyone can
   tap it, so the host allows a full 20 s for the first ClientHello. */
constexpr std::uint64_t kHandshakeStageTimeoutNs = 20'000'000'000ULL;
constexpr auto kAoaSwitchCooldown = std::chrono::seconds(5);
constexpr auto kExpectedIdentityTtl = std::chrono::seconds(20);

struct InterfaceInfo {
  int interface_number = -1;
  std::uint8_t cls = 0;
  std::uint8_t sub_cls = 0;
  std::uint8_t proto = 0;
  int bulk_in = -1;
  int bulk_out = -1;
};

struct BulkEndpoints {
  int interface_number = -1;
  std::uint8_t endpoint_in = 0;
  std::uint8_t endpoint_out = 0;
};

struct UsbDeviceIdentity {
  std::string id;
  std::string name;
  std::string manufacturer;
  std::string serial;
  std::string port_path;
  std::uint16_t vendor_id = 0;
  std::uint16_t product_id = 0;
  std::uint8_t bus = 0;
  std::uint8_t address = 0;
  bool in_accessory_mode = false;
};

struct PendingConnectDevice {
  std::string id;
  std::string name;
  std::string manufacturer;
  std::string serial;
  std::string port_path;
  bool in_accessory_mode = false;
};

[[nodiscard]] constexpr bool should_hold_device_pending(
    bool auto_connect_on_plug, bool device_manual_only,
    bool has_active_grant) noexcept {
  if (has_active_grant) {
    return false;
  }
  return !auto_connect_on_plug || device_manual_only;
}

class UsbByteIo final : public deskmate::protocol::ByteIo {
 public:
  UsbByteIo(libusb_device_handle *handle, std::uint8_t endpoint_in,
            std::uint8_t endpoint_out, std::atomic<std::uint64_t> *rx_bytes,
            std::atomic<std::uint64_t> *tx_bytes,
            std::atomic<std::uint64_t> *bulk_errors,
            std::atomic<std::uint64_t> *write_timeouts,
            std::atomic<std::uint64_t> *write_timeout_bytes,
            std::function<void()> on_rx_ready = nullptr,
            libusb_context *context = nullptr);

  ~UsbByteIo() override;

  deskmate::protocol::IoResult read(
      std::span<std::uint8_t> destination) override;
  deskmate::protocol::IoResult write(
      std::span<const std::uint8_t> source) override;
  bool has_pending_writes() const noexcept;
  bool consume_write_blocked() noexcept;
  bool consume_until_client_hello();
  void drain_rx();
  bool is_device_gone() const noexcept;
  bool is_in_failed() const noexcept;
  void clear_out_failure() noexcept;
  void cancel() override;

 private:
  struct AsyncState;

  struct TransferCookie {
    std::shared_ptr<AsyncState> owner{};
    std::size_t index{0};
  };

  struct OutSlot {
    libusb_transfer *transfer{nullptr};
    std::vector<unsigned char> buffer;
    std::atomic<bool> busy{false};
    TransferCookie cookie{};
  };

  static constexpr std::size_t kInTransferCount = 4;
  static constexpr std::size_t kInTransferBytes = 16384;
  static constexpr std::size_t kOutSlotCount = 32;
  static constexpr std::size_t kMaxOutTransferBytes = 16384;

  struct AsyncState {
    libusb_device_handle *handle{nullptr};
    libusb_context *context{nullptr};
    std::uint8_t endpoint_in{0};
    std::uint8_t endpoint_out{0};

    std::mutex callback_mutex;
    std::atomic<std::uint64_t> *rx_bytes{nullptr};
    std::atomic<std::uint64_t> *tx_bytes{nullptr};
    std::atomic<std::uint64_t> *bulk_errors{nullptr};
    std::atomic<std::uint64_t> *write_timeouts{nullptr};
    std::atomic<std::uint64_t> *write_timeout_bytes{nullptr};
    std::function<void()> on_rx_ready;

    std::atomic<bool> write_blocked{false};
    std::atomic<bool> out_wake_needed{false};
    std::atomic<std::uint64_t> out_complete_seq{0};
    std::atomic<bool> stop{false};
    std::atomic<bool> closed{false};
    std::atomic<bool> in_failed{false};
    std::atomic<bool> out_failed{false};
    std::atomic<int> active_transfers{0};
    std::atomic<int> consecutive_in_errors{0};

    std::mutex transfer_mutex;
    std::mutex rx_mutex;
    std::deque<std::uint8_t> rx_buffer;
    std::array<libusb_transfer *, kInTransferCount> in_transfers{};
    std::array<TransferCookie, kInTransferCount> in_cookies{};
    std::array<std::array<unsigned char, kInTransferBytes>, kInTransferCount>
        in_buffers{};
    std::array<OutSlot, kOutSlotCount> out_slots{};

    ~AsyncState();
  };

  static void LIBUSB_CALL on_in_complete(libusb_transfer *transfer);
  static void LIBUSB_CALL on_out_complete(libusb_transfer *transfer);

  static void notify_wake(const std::shared_ptr<AsyncState> &state);
  static void submit_in_transfer(const std::shared_ptr<AsyncState> &state,
                                 std::size_t index);
  static void handle_in_complete(const std::shared_ptr<AsyncState> &state,
                                 libusb_transfer *transfer);
  static void handle_out_complete(const std::shared_ptr<AsyncState> &state,
                                  libusb_transfer *transfer);
  static void cancel_active_transfers_locked(AsyncState &state);
  void event_loop();

  std::shared_ptr<AsyncState> state_;
  std::thread events_thread_;
};

// BridgeUsbIo.cpp
bool is_accessory(std::uint16_t vendor_id, std::uint16_t product_id);
bool is_hdc_device(std::uint16_t vendor_id, std::uint16_t product_id);
bool is_known_mobile_vendor(std::uint16_t vendor_id) noexcept;
bool has_adb_or_hdc_interface_info(
    std::span<const InterfaceInfo> ifaces) noexcept;
bool has_usb_network_interface_info(
    std::span<const InterfaceInfo> ifaces) noexcept;
bool has_rndis_interface_info(
    std::span<const InterfaceInfo> ifaces) noexcept;
bool has_aoa_bulk_interface_info(
    std::span<const InterfaceInfo> ifaces) noexcept;
bool is_non_mobile_peripheral_info(
    std::uint8_t device_class, std::span<const InterfaceInfo> ifaces) noexcept;
bool is_accessory_info(std::uint16_t vendor_id, std::uint16_t product_id,
                       std::span<const InterfaceInfo> ifaces) noexcept;
bool is_aoa_switch_candidate_info(
    std::uint16_t vendor_id, std::uint16_t product_id,
    std::uint8_t device_class, std::span<const InterfaceInfo> ifaces) noexcept;
std::string libusb_text(int rc);
std::vector<InterfaceInfo> read_interface_infos(libusb_device *device);
bool select_bulk_endpoints_info(std::span<const InterfaceInfo> ifaces,
                                BulkEndpoints &out);
bool is_accessory_device(libusb_device *device,
                         const libusb_device_descriptor &desc);
bool is_aoa_switch_candidate(libusb_device *device,
                             const libusb_device_descriptor &desc);
bool find_bulk_endpoints(libusb_device *device, BulkEndpoints &out,
                         std::string &error);
bool is_accessory_present_at(libusb_context *context, std::uint8_t bus,
                             std::uint8_t address);
bool send_aoa_string(libusb_device_handle *handle, std::uint16_t index,
                     const std::string &value, std::string &error);

// BridgeDiscovery.cpp
std::string format_device_instance_key(std::uint8_t bus, std::uint8_t address,
                                       std::uint16_t vendor_id,
                                       std::uint16_t product_id);
void resolve_device_identity(DMBridge *bridge, UsbDeviceIdentity &identity);
void inspect_usb_device(DMBridge *bridge, libusb_device *device,
                        const libusb_device_descriptor &desc,
                        libusb_device_handle *existing_handle, bool try_open,
                        UsbDeviceIdentity &identity);
bool is_device_blocked(DMBridge *bridge, const std::string &device_id);
bool is_device_manually_disconnected(DMBridge *bridge,
                                     const std::string &device_id);
void merge_expected_identity(UsbDeviceIdentity &target,
                             const UsbDeviceIdentity &expected);
bool trigger_aoa_switch(DMBridge *bridge, libusb_device *candidate_device,
                        const UsbDeviceIdentity &identity, std::string &error,
                        bool &unsupported_out, bool &open_failed_out,
                        bool &busy_out);
std::vector<std::string> detect_occupying_processes();
void reap_finished_links(DMBridge *bridge);
void attach_accessory_link(DMBridge *bridge, libusb_device *device,
                           const libusb_device_descriptor &desc,
                           UsbDeviceIdentity identity,
                           bool *busy_out = nullptr);
void discovery_main(DMBridge *bridge);

// BridgeSession.cpp
std::uint32_t random_nonzero_u32();
std::string state_name(deskmate::protocol::SessionState state);
std::string json_escape(const std::string &value);
std::vector<std::shared_ptr<DeviceLink>> snapshot_links(DMBridge *bridge);
std::shared_ptr<DeviceLink> find_link(DMBridge *bridge, std::uint64_t link_id);
std::shared_ptr<DeviceLink> first_link(DMBridge *bridge);
void dispatch_intent(DMBridge *bridge, std::uint64_t link_id, int32_t capture,
                     int32_t input);
void publish_authoritative_link_intent(
    DMBridge *bridge, const std::shared_ptr<DeviceLink> &link,
    bool force_disable = false);
void dispatch_input(DMBridge *bridge, std::uint64_t link_id);
void dispatch_clipboard(DMBridge *bridge, std::uint64_t link_id,
                        const std::string &text);
void dispatch_text_input(DMBridge *bridge, std::uint64_t link_id,
                         const std::string &text, std::uint64_t arbiter_gen);
bool gate_and_dispatch_text_inputs(
    DMBridge *bridge, const std::shared_ptr<DeviceLink> &link,
    const std::vector<deskmate::protocol::TextInputMessage> &batch,
    bool silenced_before_pump, std::uint64_t gen_before_pump);
void recreate_link_io(const std::shared_ptr<DeviceLink> &link);
void start_session(const std::shared_ptr<DeviceLink> &link);
void wait_stop_or_link(const std::shared_ptr<DeviceLink> &link,
                       std::chrono::milliseconds duration);
void teardown_link(const std::shared_ptr<DeviceLink> &link);
void link_worker(std::shared_ptr<DeviceLink> link);
void cleanup_legacy_virtual_mic_shm(DMBridge *bridge);
bool ensure_virtual_mic_shm_open_locked(DMBridge *bridge,
                                        std::string *error_out = nullptr);
void stop_other_active_mic_links_locked(
    DMBridge *bridge, std::uint64_t keep_link_id, std::uint32_t eff_rate,
    std::uint8_t eff_channels,
    std::vector<std::shared_ptr<DeviceLink>> &stopped_links_out);
void stop_other_active_mic_links(DMBridge *bridge, std::uint64_t keep_link_id,
                                 std::uint32_t eff_rate,
                                 std::uint8_t eff_channels);
void clear_mic_owner_if_matches(DMBridge *bridge, std::uint64_t link_id);
bool is_session_alive_for_deferred_mic_stop(
    const deskmate::protocol::HostSession *session) noexcept;
bool flush_pending_mic_stop_for_link(const std::shared_ptr<DeviceLink> &link);
void clear_virtual_mic_owner_and_silence_locked(DMBridge *bridge,
                                                std::uint64_t cleared_gen);
void activate_virtual_mic_owner_locked(DMBridge *bridge, std::uint64_t link_id,
                                       std::uint64_t owner_gen);
bool write_uplink_pcm_batch_if_owner(
    const std::shared_ptr<DeviceLink> &link, std::uint64_t expected_gen,
    const std::vector<deskmate::protocol::ReceivedAudioFrame> &uplink_batch,
    bool *shm_ok_out = nullptr, std::string *shm_error_out = nullptr);
void handle_mic_control_message_locked(
    const std::shared_ptr<DeviceLink> &link,
    const deskmate::protocol::MicControlMessage &mmsg);
bool request_bridge_keyframe(const std::shared_ptr<DeviceLink> &link,
                             std::uint64_t now_ns,
                             std::uint64_t min_interval_ns = 0);
void signal_link_tx_wakeup(const std::shared_ptr<DeviceLink> &link);
void signal_discovery_wakeup(DMBridge *bridge, bool notify_all = true);
std::string encode_json_string_array(
    const std::vector<std::string> &items);
bool should_backoff_lan_tcp_write(bool has_pending_output,
                                  std::uint64_t before_tx_bytes,
                                  std::uint64_t after_tx_bytes,
                                  std::uint64_t before_rx_bytes,
                                  std::uint64_t after_rx_bytes,
                                  bool made_progress) noexcept;

// BridgeLan.cpp
std::string default_lan_trust_store_path();
void start_lan_services(DMBridge *bridge);
void stop_lan_services(DMBridge *bridge);
void update_lan_host_name(DMBridge *bridge, const std::string &host_name);
void register_and_attach_lan_link(DMBridge *bridge,
                                  const std::shared_ptr<DeviceLink> &lan_link,
                                  const deskmate::lan::LanPeerIdentity &peer,
                                  bool *start_silenced_out = nullptr);
void register_and_attach_usb_link(DMBridge *bridge,
                                  const std::shared_ptr<DeviceLink> &usb_link);
void bind_arbiter_device_identity(DMBridge *bridge,
                                  const std::string &usb_stable_key,
                                  const std::string &lan_fingerprint);
void update_arbiter_usb_link_id(DMBridge *bridge,
                                const std::shared_ptr<DeviceLink> &usb_link,
                                std::uint64_t old_link_id,
                                std::uint64_t new_link_id);
void notify_arbiter_usb_connected(DMBridge *bridge,
                                  const std::shared_ptr<DeviceLink> &usb_link);
void notify_arbiter_lan_updated(DMBridge *bridge,
                                const std::shared_ptr<DeviceLink> &lan_link);
void set_arbiter_device_aliases(
    DMBridge *bridge,
    std::unordered_map<std::string, std::string> aliases_by_device_id);
void update_arbiter_session_ready(const std::shared_ptr<DeviceLink> &link,
                                  bool ready);
void notify_arbiter_usb_disconnected(
    DMBridge *bridge, const std::shared_ptr<DeviceLink> &usb_link);
void notify_arbiter_lan_disconnected(
    DMBridge *bridge, const std::shared_ptr<DeviceLink> &lan_link);
const char *link_transport_kind(const std::shared_ptr<DeviceLink> &link) noexcept;
const char *transport_kind_label(std::string_view kind) noexcept;
int32_t switch_link_transport(DMBridge *bridge, std::uint64_t link_id,
                              const std::string &target_kind);

}  // namespace deskmate::macos_bridge

struct DeviceLink : public std::enable_shared_from_this<DeviceLink> {
  struct PendingVideo {
    std::vector<std::uint8_t> bytes;
    std::uint64_t pts_us{};
    bool keyframe{};
  };

  struct PendingAudio {
    deskmate::protocol::AudioFrame frame;
    std::uint64_t pts_us{};
  };

  struct QueuedInputItem {
    deskmate::protocol::InputEvent event{};
    std::uint64_t arbiter_gen{0};
    bool is_text{false};
    std::string text{};
  };

  struct QueuedPenInputItem {
    deskmate::protocol::PenInputEvent event{};
    std::uint64_t arbiter_gen{0};
  };

  enum class PendingLanIdrChannel : std::uint8_t {
    None = 0,
    Tcp = 1,
    Udp = 2,
  };

  DMBridge *bridge = nullptr;
  std::uint64_t link_id = 0;

  libusb_device_handle *handle = nullptr;
  int interface_number = -1;
  std::uint8_t endpoint_in = 0;
  std::uint8_t endpoint_out = 0;
  bool interface_claimed = false;

  bool is_lan_link{false};
  bool is_usb_ip_link{false};
  std::unique_ptr<HostBoundaryImpl> boundary;
  std::unique_ptr<deskmate::macos_bridge::UsbByteIo> io;
  std::unique_ptr<deskmate::platform::TcpByteIo> lan_tcp_io;
  std::unique_ptr<deskmate::lan::EncryptedByteIo> lan_encrypted_io;
  std::unique_ptr<deskmate::platform::LanUdpVideoSender> lan_udp_video;
  std::string lan_peer_ip;
  std::string lan_fingerprint;
  // Guarded by bridge->lan_mutex.
  std::string arbiter_stable_key;
  std::string arbiter_device_key;
  bool arbiter_session_ready{false};
  std::atomic<bool> lan_silenced{false};
  std::atomic<bool> usb_silenced{false};
  [[nodiscard]] bool is_link_silenced() const noexcept {
    return is_lan_link ? lan_silenced.load(std::memory_order_acquire)
                       : usb_silenced.load(std::memory_order_acquire);
  }
  std::atomic<std::uint64_t> arbiter_generation{0};
  std::atomic<std::uint8_t> pending_lan_idr_channel{0};
  std::atomic<bool> lan_last_udp_bound{false};
  // Written exclusively by link_worker thread.
  std::uint64_t lan_udp_bytes_prev_streams{0};
  // Single authoritative monotonic UDP bytes total (prev streams + current stream).
  std::atomic<std::uint64_t> lan_udp_bytes_total{0};
  std::atomic<bool> lan_udp_bound{false};
  std::atomic<bool> lan_fallback_tcp{false};
  std::atomic<std::uint32_t> lan_rtt_us{0};
  std::atomic<std::uint32_t> lan_jitter_us{0};
  std::atomic<std::uint32_t> lan_loss_ppm{0};
  std::atomic<std::uint32_t> lan_fec_recovered_frames{0};
  std::atomic<std::uint32_t> lan_unrecoverable_frames{0};
  std::atomic<std::uint32_t> lan_target_bitrate_kbps{0};
  std::atomic<std::uint64_t> lan_udp_frames_sent{0};
  std::atomic<std::uint64_t> lan_tcp_fallback_frames{0};
  std::atomic<std::uint64_t> lan_udp_bytes_sent{0};
  std::atomic<std::uint64_t> lan_udp_data_bytes_sent{0};
  std::atomic<std::uint64_t> lan_udp_fec_bytes_sent{0};
  std::atomic<std::uint64_t> lan_udp_datagrams_sent{0};
  std::atomic<std::uint64_t> lan_udp_frames_failed{0};
  std::atomic<std::uint64_t> lan_udp_partial_bytes_sent{0};
  std::atomic<std::uint64_t> lan_fallback_no_bind_frames{0};
  std::atomic<std::uint64_t> lan_fallback_config_frames{0};
  std::atomic<std::uint64_t> lan_fallback_frame_too_large_frames{0};
  std::atomic<std::uint64_t> lan_fallback_session_gate_frames{0};
  std::atomic<std::uint64_t> lan_fallback_stream_mismatch_frames{0};
  std::atomic<std::uint64_t> lan_fallback_send_error_frames{0};
  std::atomic<std::uint64_t> lan_fallback_attempts{0};
  std::atomic<std::uint64_t> lan_fallback_tcp_queued_frames{0};
  std::atomic<std::uint64_t> lan_fallback_tcp_rejected_frames{0};
  std::atomic<std::uint64_t> lan_fallback_resolved_attempts{0};
  std::atomic<bool> lan_udp_open{false};
  std::atomic<std::uint8_t> lan_udp_state{0};
  std::atomic<std::uint8_t> lan_first_fallback_reason{0};
  std::atomic<std::uint8_t> lan_active_fallback_reason{0};
  std::atomic<std::uint8_t> lan_latest_fallback_reason{0};
  std::atomic<std::uint64_t> lan_tcp_bytes_sent{0};
  std::atomic<bool> lan_has_diag_origin_ns{false};
  std::atomic<std::uint64_t> lan_diag_origin_ns{0};
  std::atomic<std::uint32_t> lan_diag_video_stream_id{0};
  std::atomic<std::uint8_t> lan_diag_key_epoch{0};
  std::atomic<std::uint64_t> lan_write_backpressure_waits{0};
  std::atomic<std::uint64_t> idr_required_recovery_requests{0};
  std::atomic<std::uint64_t> transport_switch_keyframe_requests{0};
  std::atomic<std::uint64_t> backlog_drop_keyframe_requests{0};
  std::atomic<bool> force_keyframe_pending{false};
  std::atomic<std::uint32_t> force_keyframe_seq{0};
  std::atomic<std::uint64_t> last_force_keyframe_ns{0};
  std::atomic<std::uint64_t> scheduler_video_frames_enqueued{0};
  std::atomic<std::uint64_t> scheduler_video_frames_submitted{0};
  std::atomic<std::uint64_t> scheduler_video_frames_completed{0};
  std::atomic<std::uint64_t> scheduler_video_frames_failed{0};
  std::atomic<std::uint64_t> scheduler_video_frames_dropped{0};
  std::atomic<std::uint64_t> scheduler_video_bytes_enqueued{0};
  std::atomic<std::uint64_t> scheduler_video_bytes_submitted{0};
  std::atomic<std::uint64_t> scheduler_video_bytes_completed{0};
  std::atomic<std::uint64_t> scheduler_video_bytes_partial{0};
  std::atomic<std::uint64_t> session_generation{0};
  std::mutex idr_diag_mutex;
  deskmate::protocol::SchedulerRecoveryStats idr_recovery_stats{};
  std::atomic<std::uint64_t> config_first_frame_requests{0};
  std::uint32_t last_config_first_frame_id{0};
  std::chrono::steady_clock::time_point reconnect_started_at{};
  mutable std::mutex performance_window_mutex;
  deskmate::platform::CounterWindow send_window;
  deskmate::platform::CounterWindow lan_udp_frames_window;
  deskmate::platform::CounterWindow tcp_frames_written_window;
  deskmate::platform::CounterWindow usb_submit_accepted_window;
  deskmate::platform::CounterWindow scheduler_enqueued_window;
  deskmate::platform::CounterWindow lan_udp_bytes_window;
  deskmate::platform::CounterWindow lan_tcp_bytes_window;
  deskmate::platform::CounterWindow lan_fec_window;
  deskmate::platform::CounterWindow lan_unrecoverable_window;
  deskmate::platform::CounterWindow idr_reject_window;
  std::unique_ptr<deskmate::protocol::SteadyClock> clock;
  std::unique_ptr<deskmate::protocol::HostSession> session;

  deskmate::protocol::ByteIo *active_byte_io() noexcept {
    return is_lan_link
               ? static_cast<deskmate::protocol::ByteIo *>(lan_encrypted_io.get())
               : static_cast<deskmate::protocol::ByteIo *>(io.get());
  }

  std::mutex session_mutex;
  std::mutex video_mutex;
  std::condition_variable wake_cv;
  int lan_wake_pipe[2]{-1, -1};
  bool rx_wakeup = false;
  bool tx_wakeup = false;
  std::deque<PendingVideo> video_queue;
  std::deque<PendingAudio> audio_queue;
  std::atomic<std::uint64_t> frames_dropped_backlog{0};

  std::mutex input_mutex;
  std::deque<QueuedInputItem> pending_inputs;
  std::deque<QueuedPenInputItem> pending_pen_inputs;

  // Lock order invariant: intent_dispatch_mutex is ALWAYS outermost relative to
  // bridge->lan_mutex and link->session_mutex. Serializes all intent callbacks
  // for a link so an older silence can never land after a newer resume.
  std::mutex intent_dispatch_mutex;
  std::uint64_t last_dispatched_intent_gen{0};
  bool has_dispatched_intent{false};

  std::mutex touch_bar_mutex;
  std::deque<deskmate::protocol::ReceivedTouchBarMessage> pending_touch_bar_tx;
  std::deque<deskmate::protocol::ReceivedTouchBarMessage> pending_touch_bar_rx;

  std::mutex snapshot_mutex;
  std::string cached_state{"idle"};
  std::string cached_negotiated{"none"};
  std::string cached_client_platform{"unknown"};
  bool cached_input_enabled{false};
  bool cached_clipboard_sync_negotiated{false};
  deskmate::macos_bridge::UsbDeviceIdentity active_device{};
  bool active_device_valid{false};
  std::uint8_t active_bus{0};
  std::uint8_t active_address{0};
  bool awaiting_client_hello_active{false};
  std::chrono::steady_clock::time_point awaiting_client_hello_since{};

  std::thread worker;
  std::atomic<bool> stop_requested{false};
  std::atomic<bool> disconnect_requested{false};
  std::atomic<bool> reconnect_requested{false};
  std::atomic<bool> running{false};
  std::atomic<bool> needs_keyframe{false};
  std::atomic<std::uint32_t> keyframe_request_id{0};
  std::atomic<std::int32_t> negotiated_width{0};
  std::atomic<std::int32_t> negotiated_height{0};
  std::atomic<std::int32_t> negotiated_refresh_hz{0};
  std::atomic<std::int32_t> negotiated_codec{0};
  std::atomic<std::int32_t> negotiated_pixel_format{0};
  std::atomic<std::int32_t> max_supported_refresh_hz{0};
  std::atomic<std::int32_t> cached_work_mode{1};
  // Guarded by snapshot_mutex so (preset, max_bitrate_mbps, revision) and
  // (color_mode, dynamic_range_mode, revision) are read/written atomically.
  std::int32_t cached_quality_preset{0};
  std::int32_t cached_max_bitrate_mbps{0};
  std::uint64_t cached_quality_revision{0};
  std::int32_t cached_color_profile_mode{0};
  std::int32_t cached_dynamic_range_mode{0};
  std::uint64_t cached_color_profile_revision{0};
  std::atomic<bool> mic_enabled{false};
  std::atomic<bool> mic_muted{false};
  std::atomic<std::uint64_t> mic_owner_gen{0};
  std::atomic<bool> mic_permission_denied{false};
  std::atomic<bool> mic_aec_ns_enabled{false};
  std::atomic<bool> mic_stop_pending{false};
  std::atomic<float> mic_rms_level{0.0F};
  std::atomic<std::uint64_t> mic_last_frame_ns{0};
  std::atomic<std::uint8_t> cached_readiness_stage{0};
  std::atomic<std::uint32_t> cached_surface_generation{0};
  std::atomic<std::uint16_t> cached_peer_protocol_caps{0};
  std::atomic<bool> cached_peer_is_legacy{false};
  std::uint32_t next_config_id{0};

  std::atomic<int32_t> last_dispatched_capture_intent{0};
  std::atomic<int32_t> last_dispatched_input_intent{0};
  int32_t pending_capture_intent = -1;
  int32_t pending_input_intent = -1;

  std::atomic<std::uint64_t> frames_submitted{0};
  std::atomic<std::uint64_t> frames_sent{0};
  std::atomic<std::uint64_t> frames_rejected{0};
  std::atomic<std::uint64_t> input_events{0};
  std::atomic<std::uint64_t> reconnects{0};
  std::atomic<std::uint64_t> last_reconnect_duration_ms{0};
  std::atomic<std::uint64_t> last_reconnect_attempts{0};
  std::atomic<std::uint64_t> rx_bytes{0};
  std::atomic<std::uint64_t> tx_bytes{0};
  std::atomic<std::uint64_t> bulk_errors{0};

  std::atomic<std::uint64_t> perf_idr_wait{0};
  std::atomic<std::uint64_t> perf_invalid{0};
  std::atomic<std::uint64_t> perf_other_rejected{0};
  std::atomic<std::uint64_t> perf_inactive{0};
  std::atomic<std::uint64_t> perf_write_timeouts{0};
  std::atomic<std::uint64_t> perf_write_timeout_bytes{0};
  std::atomic<std::uint64_t> pending_video_bytes{0};

  std::mutex error_mutex;
  std::string last_error;

  ~DeviceLink();
  void init_lan_wake_pipe() noexcept;
  void notify_wake(bool all = false) noexcept;

  void log(const std::string &message);
  void set_error(const std::string &message) {
    {
      std::lock_guard lock(error_mutex);
      last_error = message;
    }
    log("[link " + std::to_string(link_id) + "] error: " + message);
  }
  void clear_error() {
    std::lock_guard lock(error_mutex);
    last_error.clear();
  }
};

class HostBoundaryImpl final : public deskmate::protocol::HostBoundary {
 public:
  explicit HostBoundaryImpl(DeviceLink *link) : link_(link) {}

  void set_capture_encoding_intent(bool enabled) override {
    link_->pending_capture_intent = enabled ? 1 : 0;
  }
  void set_input_injection_intent(bool enabled) override {
    link_->pending_input_intent = enabled ? 1 : 0;
  }

 private:
  DeviceLink *link_;
};

struct DMBridge {
  struct TimedIdentity {
    deskmate::macos_bridge::UsbDeviceIdentity identity;
    std::chrono::steady_clock::time_point expires_at;
  };

  DMBridgeConfig config{};
  libusb_context *context = nullptr;

  std::mutex links_mutex;
  std::unordered_map<std::uint64_t, std::shared_ptr<DeviceLink>> links;
  std::vector<std::shared_ptr<DeviceLink>> standby_links;
  std::vector<std::shared_ptr<DeviceLink>> finished_links;
  std::uint64_t next_link_id{1};
  std::atomic<std::uint64_t> next_session_generation{1};
  std::uint64_t last_reconnect_attempts{0};

  std::thread discovery_worker;
  std::mutex discovery_mutex;
  std::condition_variable discovery_cv;
  bool discovery_wakeup{false};
  std::atomic<bool> stop_requested{false};
  std::atomic<bool> system_sleeping{false};
  std::atomic<bool> wake_recovery_pending{false};
  std::atomic<bool> discovery_reload_requested{false};
  std::atomic<bool> auto_match_resolution{false};
  std::atomic<bool> mirror_available{true};
  std::atomic<bool> auto_connect_on_plug{true};

  std::mutex device_policy_mutex;
  std::unordered_set<std::string> blocked_device_ids;
  std::unordered_set<std::string> manual_connect_device_ids;
  std::unordered_map<std::string, std::chrono::steady_clock::time_point>
      manual_connect_allow_until;
  std::unordered_set<std::string> manually_disconnected_ids;
  std::unordered_map<std::string, std::string> manually_disconnected_names;
  std::unordered_map<std::string, std::string> passively_disconnected_reasons;
  std::unordered_map<std::string, deskmate::macos_bridge::UsbDeviceIdentity>
      hdc_identity_cache;
  std::unordered_map<std::string, deskmate::macos_bridge::UsbDeviceIdentity>
      hdc_identity_by_port;
  deskmate::macos_bridge::UsbDeviceIdentity last_hdc_identity{};
  bool has_last_hdc_identity{false};
  std::chrono::steady_clock::time_point last_hdc_seen_at{};
  std::unordered_map<std::string, std::chrono::steady_clock::time_point>
      aoa_switch_cooldown;
  std::unordered_map<std::string, std::chrono::steady_clock::time_point>
      aoa_unsupported_until;
  std::unordered_map<std::string, std::uint32_t> aoa_protocol_failure_counts;
  std::unordered_map<std::string, TimedIdentity> expected_identity_by_port;
  std::chrono::steady_clock::time_point sleep_started_at{};

  std::mutex snapshot_mutex;
  bool blocked_device_present{false};
  std::string blocked_device_name;
  std::vector<std::string> blocked_device_names;
  std::vector<deskmate::macos_bridge::PendingConnectDevice>
      pending_connect_devices;
  std::vector<std::string> manually_disconnected_device_ids;
  std::vector<std::string> manually_disconnected_device_names;
  std::vector<std::string> passively_disconnected_device_ids;
  std::vector<std::string> passively_disconnected_device_names;
  std::string last_passive_disconnect_error;
  deskmate::platform::RecentDisconnect last_recent_disconnect{};
  std::string last_reconnect_source;
  std::string last_standby_status;
  std::chrono::steady_clock::time_point waiting_since{};
  bool has_enumerated_mobile_or_accessory{false};
  bool usb_tether_device_present{false};
  bool usb_tether_rndis_present{false};
  bool port_busy_error{false};
  std::vector<std::string> occupying_processes;
  std::uint32_t consecutive_aoa_protocol_failures{0};
  std::string suspected_non_aoa_label;
  std::chrono::steady_clock::time_point last_conflict_scan_at{};

  std::mutex error_mutex;
  std::string discovery_error;

  std::mutex host_identity_mutex;
  std::string host_display_name;
  deskmate::protocol::HostCapabilities host_capabilities{
      deskmate::protocol::HostOs::MacOS,
      deskmate::protocol::TrackpadBackend::QuartzCompatible,
      deskmate::protocol::kInputCapHidKeyboard |
          deskmate::protocol::kInputCapConsumerKeys |
          deskmate::protocol::kInputCapTrackpadSurface |
          deskmate::protocol::kInputCapTouchBar |
          deskmate::protocol::kInputCapMirrorDisplay |
          deskmate::protocol::kInputCapStreamQuality |
          deskmate::protocol::kInputCapStylusPen |
          deskmate::protocol::kInputCapClipboardSync |
          deskmate::protocol::kInputCapCanvasNativeTouch |
          deskmate::protocol::kInputCapColorProfile |
          deskmate::protocol::kInputCapMicUplink |
          deskmate::protocol::kInputCapLanUdpFec |
          deskmate::protocol::kInputCapTextInput |
          deskmate::protocol::kInputCapReadinessFeedback};

  std::atomic<bool> lan_enabled{true};
  std::atomic<bool> lan_stop_requested{false};
  std::thread lan_worker;
  // Lock order invariant: lan_pump_mutex -> lan_mutex -> links_mutex -> input_mutex (never reverse).
  std::mutex lan_pump_mutex;
  std::mutex lan_mutex;
  deskmate::protocol::SteadyClock lan_clock;
  deskmate::platform::LanIdentityStore lan_identity_store;
  std::unique_ptr<deskmate::platform::LanPairingSessionManager> lan_pairing;
  std::unique_ptr<deskmate::platform::LanHostServer> lan_server;
  deskmate::platform::LanDiscoveryResponder lan_discovery;
  // Lock order invariant: lan_mutex -> links_mutex -> input_mutex (never reverse).
  struct ArbiterLinkRecord {
    std::uint64_t link_id{0};
    bool is_lan{false};
    bool is_usb_ip{false};
    bool session_ready{false};
    std::string stable_key;
    std::string arbiter_key;
    std::string canonical_name;
    std::string raw_id_token;
    std::string client_platform;
  };
  enum class ManualTransportPreference : std::uint8_t {
    Auto = 0,
    UsbAoa = 1,
    UsbIp = 2,
    Lan = 3,
  };
  deskmate::lan::DeviceTransportArbiter transport_arbiter;
  std::unordered_map<std::string, ManualTransportPreference>
      manual_transport_prefs;
  std::unordered_map<std::string, std::string> arbiter_usb_to_lan_bindings;
  std::unordered_map<std::string, std::string> arbiter_lan_to_usb_bindings;
  std::unordered_map<std::string, std::string> arbiter_device_aliases;
  std::unordered_map<std::uint64_t, ArbiterLinkRecord>
      arbiter_records_by_link_id;
  std::unordered_map<std::string, std::unordered_set<std::uint64_t>>
      arbiter_usb_links_by_key;
  std::unordered_map<std::string, std::unordered_set<std::uint64_t>>
      arbiter_lan_links_by_key;
  std::string lan_trust_store_path_override;
  std::uint16_t lan_tcp_port_override{deskmate::lan::kDefaultLanControlPort};
  std::uint16_t lan_udp_video_port_override{
      deskmate::lan::kDefaultLanVideoUdpPort};
  std::uint16_t lan_discovery_udp_port_override{
      deskmate::lan::kDefaultLanDiscoveryUdpPort};
  bool lan_allow_loopback_override{false};
  std::uint32_t lan_pbkdf2_iterations_override{
      deskmate::lan::kDefaultPinPbkdf2Iterations};
  std::string lan_last_error;
  std::string lan_cached_local_ip;
  std::vector<std::string> lan_cached_local_ips;
  deskmate::platform::LocalLanInterfaces lan_cached_local_interfaces;
  std::string lan_selected_local_ip;

  // Lock order invariant for mic ownership:
  //   mic_owner_mutex -> links_mutex (snapshot only, released immediately)
  //   mic_owner_mutex -> link->session_mutex (single link at a time)
  //   mic_owner_mutex -> virtual_mic_mutex (leaf)
  // Never acquire mic_owner_mutex while holding links_mutex, session_mutex,
  // or virtual_mic_mutex.
  std::mutex mic_owner_mutex;
  std::uint64_t mic_owner_gen{0};
  std::mutex virtual_mic_mutex;
  std::uint64_t virtual_mic_owner_link_id{0};
  std::uint64_t virtual_mic_owner_gen{0};
  deskmate::macos_mic::SharedMicRing virtual_mic_shm;
  std::string virtual_mic_shm_path_override;
  std::string legacy_mic_shm_path_override;
  std::string virtual_mic_last_error;
  std::atomic<std::uint64_t> active_mic_link_id{0};

  DMLogCallback log_callback = nullptr;
  void *log_context = nullptr;
  DMIntentCallback intent_callback = nullptr;
  void *intent_context = nullptr;
  DMInputCallback input_callback = nullptr;
  void *input_context = nullptr;
  DMLinkIntentCallback link_intent_callback = nullptr;
  void *link_intent_context = nullptr;
  DMLinkInputCallback link_input_callback = nullptr;
  void *link_input_context = nullptr;
  DMLinkClipboardCallback link_clipboard_callback = nullptr;
  void *link_clipboard_context = nullptr;
  DMLinkTextInputCallback link_text_input_callback = nullptr;
  void *link_text_input_context = nullptr;

  const bool perf_trace = std::getenv("DESKMATE_PERF_TRACE") != nullptr;

  void log(const std::string &message) {
    if (log_callback != nullptr) {
      log_callback(message.c_str(), log_context);
    }
  }

  void set_discovery_error(const std::string &message) {
    bool changed = false;
    {
      std::lock_guard lock(error_mutex);
      changed = (discovery_error != message);
      discovery_error = message;
    }
    if (changed && !message.empty()) {
      log("error: " + message);
    }
  }

  void clear_discovery_error() {
    std::lock_guard lock(error_mutex);
    discovery_error.clear();
  }
};

namespace deskmate::macos_bridge {

inline char *copy_json_to_c_string(const std::ostringstream &json) {
  const std::string text = json.str();
  auto *buffer = static_cast<char *>(std::malloc(text.size() + 1));
  if (buffer != nullptr) {
    std::memcpy(buffer, text.c_str(), text.size() + 1);
  }
  return buffer;
}

inline void store_link_mic_off_fields(DeviceLink &link) {
  link.mic_enabled.store(false, std::memory_order_release);
  link.mic_muted.store(false, std::memory_order_release);
  link.mic_owner_gen.store(0ULL, std::memory_order_release);
  link.mic_aec_ns_enabled.store(false, std::memory_order_release);
  link.mic_rms_level.store(0.0F, std::memory_order_release);
  link.mic_last_frame_ns.store(0ULL, std::memory_order_release);
}

inline void erase_parallel_pair(std::vector<std::string> &ids,
                                std::vector<std::string> &names,
                                const std::string &target) {
  for (std::size_t i = ids.size(); i > 0; --i) {
    if (ids[i - 1] == target) {
      ids.erase(ids.begin() + static_cast<std::ptrdiff_t>(i - 1));
      if (i - 1 < names.size()) {
        names.erase(names.begin() + static_cast<std::ptrdiff_t>(i - 1));
      }
    }
  }
}

inline std::pair<int32_t, int32_t> take_pending_intents_locked(
    DeviceLink &link) {
  const int32_t capture = link.pending_capture_intent;
  const int32_t input = link.pending_input_intent;
  link.pending_capture_intent = -1;
  link.pending_input_intent = -1;
  return {capture, input};
}

}  // namespace deskmate::macos_bridge
