#include "HelperIpc.hpp"

#include <cctype>
#include <cerrno>
#include <cstdio>
#include <cstring>
#include <fcntl.h>
#include <fstream>
#include <poll.h>
#include <sstream>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/time.h>
#include <sys/un.h>
#include <unistd.h>

namespace deskmate::usbnet {

namespace {

std::size_t find_json_value_start(const std::string &json,
                                  const std::string &key) {
  const std::string quoted_key = "\"" + key + "\"";
  std::size_t pos = 0;
  while ((pos = json.find(quoted_key, pos)) != std::string::npos) {
    std::size_t after = pos + quoted_key.size();
    while (after < json.size() &&
           std::isspace(static_cast<unsigned char>(json[after]))) {
      ++after;
    }
    if (after < json.size() && json[after] == ':') {
      ++after;
      while (after < json.size() &&
             std::isspace(static_cast<unsigned char>(json[after]))) {
        ++after;
      }
      return after;
    }
    pos = after;
  }
  return std::string::npos;
}

bool write_all(int fd, const std::string &data) {
  std::size_t off = 0;
  while (off < data.size()) {
    const ssize_t n = ::send(fd, data.data() + off, data.size() - off, 0);
    if (n > 0) {
      off += static_cast<std::size_t>(n);
    } else if (n < 0 && errno == EINTR) {
      continue;
    } else {
      return false;
    }
  }
  return true;
}

}  // namespace

std::string json_escape(const std::string &value) {
  std::string out;
  out.reserve(value.size() + 8);
  for (unsigned char ch : value) {
    switch (ch) {
      case '\"': out += "\\\""; break;
      case '\\': out += "\\\\"; break;
      case '\b': out += "\\b"; break;
      case '\f': out += "\\f"; break;
      case '\n': out += "\\n"; break;
      case '\r': out += "\\r"; break;
      case '\t': out += "\\t"; break;
      default:
        if (ch < 0x20u) {
          char buf[8] = {};
          std::snprintf(buf, sizeof(buf), "\\u%04x", ch);
          out += buf;
        } else {
          out.push_back(static_cast<char>(ch));
        }
        break;
    }
  }
  return out;
}

bool json_extract_string(const std::string &json, const std::string &key,
                         std::string &out) {
  const std::size_t pos = find_json_value_start(json, key);
  if (pos == std::string::npos || pos >= json.size() || json[pos] != '\"') {
    return false;
  }
  std::string result;
  std::size_t i = pos + 1;
  while (i < json.size()) {
    const char ch = json[i++];
    if (ch == '\"') {
      out = std::move(result);
      return true;
    }
    if (ch == '\\') {
      if (i >= json.size()) {
        return false;
      }
      const char esc = json[i++];
      switch (esc) {
        case '\"': result.push_back('\"'); break;
        case '\\': result.push_back('\\'); break;
        case '/': result.push_back('/'); break;
        case 'b': result.push_back('\b'); break;
        case 'f': result.push_back('\f'); break;
        case 'n': result.push_back('\n'); break;
        case 'r': result.push_back('\r'); break;
        case 't': result.push_back('\t'); break;
        default: result.push_back(esc); break;
      }
    } else {
      result.push_back(ch);
    }
  }
  return false;
}

bool json_extract_bool(const std::string &json, const std::string &key,
                       bool &out) {
  const std::size_t pos = find_json_value_start(json, key);
  if (pos == std::string::npos) {
    return false;
  }
  if (json.compare(pos, 4, "true") == 0) {
    out = true;
    return true;
  }
  if (json.compare(pos, 5, "false") == 0) {
    out = false;
    return true;
  }
  return false;
}

HelperConfig load_helper_config(const std::string &config_path) {
  HelperConfig cfg;
  std::ifstream in(config_path);
  if (!in.is_open()) {
    return cfg;
  }
  std::ostringstream ss;
  ss << in.rdbuf();
  const std::string text = ss.str();

  bool enabled = true;
  if (json_extract_bool(text, "enabled", enabled)) {
    cfg.enabled = enabled;
  }
  std::string mode_str;
  if (json_extract_string(text, "routingMode", mode_str)) {
    RoutingMode mode = RoutingMode::DirectOnly;
    if (parse_routing_mode(mode_str, mode)) {
      cfg.routing_mode = mode;
    }
  }
  return cfg;
}

bool save_helper_config(const std::string &config_path,
                        const HelperConfig &config) {
  if (config_path.empty()) {
    return false;
  }
  const std::string tmp_path = config_path + ".tmp";
  {
    std::ofstream out(tmp_path, std::ios::trunc);
    if (!out.is_open()) {
      return false;
    }
    out << "{\"enabled\":" << (config.enabled ? "true" : "false")
        << ",\"routingMode\":\"" << routing_mode_to_string(config.routing_mode)
        << "\"}\n";
    out.flush();
    if (!out.good()) {
      ::unlink(tmp_path.c_str());
      return false;
    }
  }
  ::chmod(tmp_path.c_str(), 0644);
  if (::rename(tmp_path.c_str(), config_path.c_str()) != 0) {
    ::unlink(tmp_path.c_str());
    return false;
  }
  return true;
}

std::string serialize_helper_status_json(const HelperStatusSnapshot &snapshot) {
  std::ostringstream out;
  out << "{\"ok\":true"
      << ",\"version\":\"" << json_escape(kUsbNetHelperVersion) << "\""
      << ",\"build\":" << kUsbNetHelperBuild
      << ",\"running\":" << (snapshot.running ? "true" : "false")
      << ",\"enabled\":" << (snapshot.enabled ? "true" : "false")
      << ",\"routingMode\":\""
      << routing_mode_to_string(snapshot.routing_mode) << "\""
      << ",\"tetherKitConflict\":"
      << (snapshot.tether_kit_conflict ? "true" : "false")
      << ",\"conflictProcess\":\"" << json_escape(snapshot.conflict_process)
      << "\""
      << ",\"statusMessage\":\"" << json_escape(snapshot.status_message) << "\""
      << ",\"lastError\":\"" << json_escape(snapshot.last_error) << "\""
      << ",\"rxBytes\":" << snapshot.rx_bytes
      << ",\"txBytes\":" << snapshot.tx_bytes
      << ",\"activeInterfaces\":[";
  for (std::size_t i = 0; i < snapshot.active_interfaces.size(); ++i) {
    const auto &it = snapshot.active_interfaces[i];
    if (i > 0) {
      out << ",";
    }
    out << "{\"interfaceName\":\"" << json_escape(it.interface_name) << "\""
        << ",\"peerName\":\"" << json_escape(it.peer_name) << "\""
        << ",\"ip\":\"" << json_escape(it.ip) << "\""
        << ",\"netmask\":\"" << json_escape(it.netmask) << "\""
        << ",\"gateway\":\"" << json_escape(it.gateway) << "\""
        << ",\"mac\":\"" << json_escape(it.mac) << "\""
        << ",\"deviceLabel\":\"" << json_escape(it.device_label) << "\""
        << ",\"state\":\"" << json_escape(it.state) << "\""
        << ",\"routingMode\":\"" << routing_mode_to_string(it.routing_mode)
        << "\""
        << ",\"rxBytes\":" << it.rx_bytes
        << ",\"txBytes\":" << it.tx_bytes << "}";
  }
  out << "]}\n";
  return out.str();
}

HelperIpcServer::HelperIpcServer(std::string socket_path, uid_t owner_uid,
                                 Handlers handlers)
    : socket_path_(std::move(socket_path)),
      owner_uid_(owner_uid),
      handlers_(std::move(handlers)) {}

HelperIpcServer::~HelperIpcServer() { stop(); }

bool HelperIpcServer::start(std::string &error_out) {
  stop();
  if (socket_path_.empty()) {
    error_out = "socket path is empty";
    return false;
  }

  struct sockaddr_un addr{};
  if (socket_path_.size() >= sizeof(addr.sun_path)) {
    error_out = "socket path too long";
    return false;
  }

  struct stat st{};
  if (::lstat(socket_path_.c_str(), &st) == 0) {
    if (!S_ISSOCK(st.st_mode)) {
      error_out = "refusing non-socket file at " + socket_path_;
      return false;
    }
    if (::unlink(socket_path_.c_str()) != 0) {
      error_out = std::string("failed to unlink stale socket: ") +
                  std::strerror(errno);
      return false;
    }
  }

  const int fd = ::socket(AF_UNIX, SOCK_STREAM, 0);
  if (fd < 0) {
    error_out = std::string("socket() failed: ") + std::strerror(errno);
    return false;
  }
  const int fd_flags = ::fcntl(fd, F_GETFD, 0);
  if (fd_flags >= 0) {
    (void)::fcntl(fd, F_SETFD, fd_flags | FD_CLOEXEC);
  }

  addr.sun_family = AF_UNIX;
  std::strncpy(addr.sun_path, socket_path_.c_str(), sizeof(addr.sun_path) - 1);

  if (::bind(fd, reinterpret_cast<struct sockaddr *>(&addr), sizeof(addr)) !=
      0) {
    error_out = std::string("bind() failed: ") + std::strerror(errno);
    ::close(fd);
    return false;
  }

  // Only root and the installing GUI user (owner_uid_) may access the socket.
  if (::geteuid() == 0) {
    (void)::chown(socket_path_.c_str(), owner_uid_, 0);
  }
  if (::chmod(socket_path_.c_str(), 0660) != 0) {
    error_out = std::string("chmod(socket, 0660) failed: ") +
                std::strerror(errno);
    ::close(fd);
    ::unlink(socket_path_.c_str());
    return false;
  }

  if (::listen(fd, 8) != 0) {
    error_out = std::string("listen() failed: ") + std::strerror(errno);
    ::close(fd);
    ::unlink(socket_path_.c_str());
    return false;
  }

  listen_fd_ = fd;
  stop_requested_.store(false, std::memory_order_release);
  accept_thread_ = std::thread([this] { accept_loop(); });
  return true;
}

void HelperIpcServer::stop() {
  stop_requested_.store(true, std::memory_order_release);
  if (listen_fd_ >= 0) {
    ::shutdown(listen_fd_, SHUT_RDWR);
    ::close(listen_fd_);
    listen_fd_ = -1;
  }
  if (accept_thread_.joinable()) {
    accept_thread_.join();
  }
  if (!socket_path_.empty()) {
    struct stat st{};
    if (::lstat(socket_path_.c_str(), &st) == 0 && S_ISSOCK(st.st_mode)) {
      ::unlink(socket_path_.c_str());
    }
  }
}

void HelperIpcServer::accept_loop() {
  while (!stop_requested_.load(std::memory_order_acquire)) {
    struct pollfd pfd{};
    pfd.fd = listen_fd_;
    pfd.events = POLLIN;
    const int prc = ::poll(&pfd, 1, 200);
    if (prc <= 0) {
      continue;
    }
    if ((pfd.revents & POLLIN) == 0) {
      continue;
    }
    const int client_fd = ::accept(listen_fd_, nullptr, nullptr);
    if (client_fd < 0) {
      continue;
    }
    const int client_flags = ::fcntl(client_fd, F_GETFD, 0);
    if (client_flags >= 0) {
      (void)::fcntl(client_fd, F_SETFD, client_flags | FD_CLOEXEC);
    }
    handle_client(client_fd);
    ::close(client_fd);
  }
}

void HelperIpcServer::handle_client(int client_fd) {
  uid_t peer_uid = static_cast<uid_t>(-1);
  gid_t peer_gid = static_cast<gid_t>(-1);
  if (::getpeereid(client_fd, &peer_uid, &peer_gid) != 0) {
    return;
  }
  if (peer_uid != 0 && peer_uid != owner_uid_) {
    (void)write_all(client_fd, "{\"ok\":false,\"error\":\"unauthorized\"}\n");
    return;
  }

  struct timeval tv{};
  tv.tv_sec = 2;
  tv.tv_usec = 0;
  (void)::setsockopt(client_fd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));
  (void)::setsockopt(client_fd, SOL_SOCKET, SO_SNDTIMEO, &tv, sizeof(tv));

  std::string line;
  line.reserve(256);
  char buf[512];
  constexpr std::size_t kMaxRequestLen = 8192u;
  while (line.size() < kMaxRequestLen) {
    const ssize_t n = ::recv(client_fd, buf, sizeof(buf), 0);
    if (n > 0) {
      for (ssize_t i = 0; i < n; ++i) {
        if (buf[i] == '\n') {
          const std::string reply = dispatch_command(line);
          (void)write_all(client_fd, reply);
          return;
        }
        line.push_back(buf[i]);
      }
    } else if (n == 0) {
      break;
    } else if (errno == EINTR) {
      continue;
    } else {
      break;
    }
  }
  if (!line.empty()) {
    const std::string reply = dispatch_command(line);
    (void)write_all(client_fd, reply);
  }
}

std::string HelperIpcServer::dispatch_command(const std::string &line) {
  std::string cmd;
  if (!json_extract_string(line, "cmd", cmd)) {
    return "{\"ok\":false,\"error\":\"missing cmd\"}\n";
  }
  if (cmd == "status") {
    if (!handlers_.get_status) {
      return "{\"ok\":false,\"error\":\"status handler unavailable\"}\n";
    }
    return serialize_helper_status_json(handlers_.get_status());
  }
  if (cmd == "set_config") {
    if (!handlers_.set_config || !handlers_.get_status) {
      return "{\"ok\":false,\"error\":\"config handler unavailable\"}\n";
    }
    const HelperStatusSnapshot cur = handlers_.get_status();
    HelperConfig next;
    next.enabled = cur.enabled;
    next.routing_mode = cur.routing_mode;
    bool enabled_val = false;
    if (json_extract_bool(line, "enabled", enabled_val)) {
      next.enabled = enabled_val;
    }
    std::string mode_str;
    if (json_extract_string(line, "routingMode", mode_str)) {
      RoutingMode parsed = RoutingMode::DirectOnly;
      if (!parse_routing_mode(mode_str, parsed)) {
        return "{\"ok\":false,\"error\":\"invalid routingMode\"}\n";
      }
      next.routing_mode = parsed;
    }
    return serialize_helper_status_json(handlers_.set_config(next));
  }
  if (cmd == "reconnect") {
    if (!handlers_.reconnect) {
      return "{\"ok\":false,\"error\":\"reconnect handler unavailable\"}\n";
    }
    return serialize_helper_status_json(handlers_.reconnect());
  }
  return "{\"ok\":false,\"error\":\"unknown cmd\"}\n";
}

}  // namespace deskmate::usbnet
