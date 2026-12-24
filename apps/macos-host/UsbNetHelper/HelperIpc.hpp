#pragma once

#include "DhcpClient.hpp"

#include <atomic>
#include <cstdint>
#include <functional>
#include <string>
#include <thread>
#include <vector>

namespace deskmate::usbnet {

inline constexpr const char *kUsbNetHelperVersion = "1.0.2";
inline constexpr int kUsbNetHelperBuild = 3;

inline constexpr const char *kUsbNetDefaultSupportDir =
    "/Library/Application Support/DeskMate/UsbNet";
inline constexpr const char *kUsbNetDefaultConfigPath =
    "/Library/Application Support/DeskMate/UsbNet/config.json";
inline constexpr const char *kUsbNetDefaultSocketPath =
    "/Library/Application Support/DeskMate/UsbNet/control.sock";
inline constexpr const char *kUsbNetDefaultManagedInterfacesPath =
    "/Library/Application Support/DeskMate/UsbNet/managed_interfaces.txt";

struct HelperConfig {
  bool enabled = true;
  RoutingMode routing_mode = RoutingMode::DirectOnly;
};

struct ActiveInterfaceStatus {
  std::string interface_name;
  std::string peer_name;
  std::string ip;
  std::string netmask;
  std::string gateway;
  std::string mac;
  std::string device_label;
  std::string state;
  RoutingMode routing_mode = RoutingMode::DirectOnly;
  std::uint64_t rx_bytes = 0;
  std::uint64_t tx_bytes = 0;
};

struct HelperStatusSnapshot {
  bool running = false;
  bool enabled = true;
  RoutingMode routing_mode = RoutingMode::DirectOnly;
  bool tether_kit_conflict = false;
  std::string conflict_process;
  std::string status_message;
  std::string last_error;
  std::uint64_t rx_bytes = 0;
  std::uint64_t tx_bytes = 0;
  std::vector<ActiveInterfaceStatus> active_interfaces;
};

std::string json_escape(const std::string &value);

HelperConfig load_helper_config(const std::string &config_path);
bool save_helper_config(const std::string &config_path,
                        const HelperConfig &config);

std::string serialize_helper_status_json(const HelperStatusSnapshot &snapshot);

// Minimal JSON field extractors for the flat helper IPC protocol.
bool json_extract_string(const std::string &json, const std::string &key,
                         std::string &out);
bool json_extract_bool(const std::string &json, const std::string &key,
                       bool &out);

class HelperIpcServer {
 public:
  struct Handlers {
    std::function<HelperStatusSnapshot()> get_status;
    std::function<HelperStatusSnapshot(const HelperConfig &)> set_config;
    std::function<HelperStatusSnapshot()> reconnect;
  };

  HelperIpcServer(std::string socket_path, uid_t owner_uid, Handlers handlers);
  ~HelperIpcServer();

  HelperIpcServer(const HelperIpcServer &) = delete;
  HelperIpcServer &operator=(const HelperIpcServer &) = delete;

  bool start(std::string &error_out);
  void stop();

 private:
  void accept_loop();
  void handle_client(int client_fd);
  std::string dispatch_command(const std::string &line);

  std::string socket_path_;
  uid_t owner_uid_ = 0;
  Handlers handlers_;
  int listen_fd_ = -1;
  std::atomic<bool> stop_requested_{false};
  std::thread accept_thread_;
};

}  // namespace deskmate::usbnet
