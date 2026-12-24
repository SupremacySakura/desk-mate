#pragma once

#include "DhcpClient.hpp"
#include "FethBpfBridge.hpp"
#include "HelperIpc.hpp"
#include "RndisProtocol.hpp"

#include <atomic>
#include <cstdint>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <unordered_map>
#include <vector>

struct libusb_context;
struct libusb_device;
struct libusb_device_handle;
struct libusb_config_descriptor;

namespace deskmate::usbnet {

struct DiscoveredRndisInterface {
  std::uint8_t control_interface = 0;
  std::uint8_t data_interface = 0;
  std::uint8_t bulk_in_ep = 0;
  std::uint8_t bulk_out_ep = 0;
  bool separate_data_interface = true;
};

// Pure helper: matches RNDIS interface class/subclass/protocol signatures.
bool is_rndis_control_class(std::uint8_t cls, std::uint8_t sub_cls,
                            std::uint8_t proto);

// Pure helper: returns non-empty process name if TetherKit is running.
std::string detect_tether_kit_process();

class UsbRndisManager {
 public:
  struct Session;

  UsbRndisManager(std::string config_path, std::string managed_interfaces_path,
                  bool skip_usb = false);
  ~UsbRndisManager();

  UsbRndisManager(const UsbRndisManager &) = delete;
  UsbRndisManager &operator=(const UsbRndisManager &) = delete;

  bool start(std::string &error_out);
  void stop();

  HelperStatusSnapshot get_status() const;
  HelperStatusSnapshot set_config(const HelperConfig &next_config);
  HelperStatusSnapshot request_reconnect();

 private:
  void supervisor_loop();
  void usb_event_loop();
  void scan_and_attach();
  void teardown_all_sessions(const std::string &reason);
  void reap_stopped_sessions();
  void refresh_status_summary_locked();
  bool discover_rndis_interface(libusb_device *device,
                                DiscoveredRndisInterface &out);
  bool initialize_rndis_device(const std::shared_ptr<Session> &session,
                               std::string &error_out);

  std::string config_path_;
  std::string managed_interfaces_path_;
  bool skip_usb_ = false;

  libusb_context *usb_ctx_ = nullptr;
  std::atomic<bool> stop_requested_{false};
  std::atomic<bool> reconnect_requested_{false};
  std::atomic<bool> running_{false};

  std::thread supervisor_thread_;
  std::thread usb_event_thread_;

  mutable std::mutex state_mutex_;
  HelperConfig config_{};
  bool tether_kit_conflict_ = false;
  std::string conflict_process_;
  std::string status_message_ = "未启动";
  std::string last_error_;
  std::uint64_t cumulative_rx_bytes_ = 0;
  std::uint64_t cumulative_tx_bytes_ = 0;

  std::unordered_map<std::string, std::shared_ptr<Session>> sessions_;
};

}  // namespace deskmate::usbnet
