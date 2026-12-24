#include "FethBpfBridge.hpp"
#include "HelperIpc.hpp"
#include "UsbRndisTransport.hpp"

#include <csignal>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <sys/stat.h>
#include <unistd.h>

namespace {

volatile std::sig_atomic_t g_should_exit = 0;

void handle_signal(int) { g_should_exit = 1; }

void print_usage(const char *argv0) {
  std::fprintf(stderr,
               "Usage: %s [options]\n"
               "  --version              Print helper version and exit\n"
               "  --foreground           Run in foreground (with USB scanning)\n"
               "  --no-usb               Skip USB scanning (IPC-only test mode)\n"
               "  --config-dir PATH      Override config/state directory\n"
               "  --socket PATH          Override Unix control socket path\n"
               "  --owner-uid UID        Authorize UID to connect to socket\n",
               argv0);
}

}  // namespace

int main(int argc, char **argv) {
  std::string support_dir = deskmate::usbnet::kUsbNetDefaultSupportDir;
  std::string socket_path_override;
  bool foreground = false;
  bool skip_usb = false;
  uid_t owner_uid = ::geteuid();
  bool owner_uid_explicit = false;

  for (int i = 1; i < argc; ++i) {
    const char *arg = argv[i];
    if (std::strcmp(arg, "--version") == 0) {
      std::printf("DeskMateUsbNetHelper %s (build %d)\n",
                  deskmate::usbnet::kUsbNetHelperVersion,
                  deskmate::usbnet::kUsbNetHelperBuild);
      return 0;
    }
    if (std::strcmp(arg, "--foreground") == 0) {
      foreground = true;
      continue;
    }
    if (std::strcmp(arg, "--no-usb") == 0) {
      skip_usb = true;
      continue;
    }
    if (std::strcmp(arg, "--help") == 0 || std::strcmp(arg, "-h") == 0) {
      print_usage(argv[0]);
      return 0;
    }
    if (std::strcmp(arg, "--config-dir") == 0 && i + 1 < argc) {
      support_dir = argv[++i];
      continue;
    }
    if (std::strcmp(arg, "--socket") == 0 && i + 1 < argc) {
      socket_path_override = argv[++i];
      continue;
    }
    if (std::strcmp(arg, "--owner-uid") == 0 && i + 1 < argc) {
      char *end = nullptr;
      const unsigned long parsed = std::strtoul(argv[++i], &end, 10);
      if (end != nullptr && *end == '\0') {
        owner_uid = static_cast<uid_t>(parsed);
        owner_uid_explicit = true;
      } else {
        std::fprintf(stderr, "invalid --owner-uid\n");
        return 2;
      }
      continue;
    }
    std::fprintf(stderr, "unknown option: %s\n", arg);
    print_usage(argv[0]);
    return 2;
  }

  // Ensure support directory exists in foreground test mode.
  (void)::mkdir(support_dir.c_str(), 0755);

  const std::string config_path = support_dir + "/config.json";
  const std::string managed_path = support_dir + "/managed_interfaces.txt";
  const std::string socket_path = !socket_path_override.empty()
                                      ? socket_path_override
                                      : (support_dir + "/control.sock");

  // Ignore SIGPIPE so disconnected IPC clients never crash the daemon.
  std::signal(SIGPIPE, SIG_IGN);
  std::signal(SIGTERM, handle_signal);
  std::signal(SIGINT, handle_signal);

  if (!owner_uid_explicit && ::geteuid() == 0) {
    struct stat st{};
    if (::stat(config_path.c_str(), &st) == 0 && st.st_uid != 0) {
      owner_uid = st.st_uid;
    }
  }

  deskmate::usbnet::UsbRndisManager manager(config_path, managed_path,
                                            skip_usb);
  std::string err;
  if (!manager.start(err)) {
    std::fprintf(stderr, "DeskMateUsbNetHelper failed to start: %s\n",
                 err.c_str());
    return 1;
  }

  deskmate::usbnet::HelperIpcServer::Handlers handlers;
  handlers.get_status = [&manager] { return manager.get_status(); };
  handlers.set_config = [&manager](const deskmate::usbnet::HelperConfig &cfg) {
    return manager.set_config(cfg);
  };
  handlers.reconnect = [&manager] { return manager.request_reconnect(); };

  deskmate::usbnet::HelperIpcServer ipc(socket_path, owner_uid,
                                        std::move(handlers));
  if (!ipc.start(err)) {
    std::fprintf(stderr, "DeskMateUsbNetHelper IPC failed: %s\n", err.c_str());
    manager.stop();
    return 1;
  }

  std::fprintf(stderr,
               "DeskMateUsbNetHelper %s started (foreground=%d, no_usb=%d, socket=%s)\n",
               deskmate::usbnet::kUsbNetHelperVersion, foreground ? 1 : 0,
               skip_usb ? 1 : 0, socket_path.c_str());

  while (!g_should_exit) {
    ::usleep(100000);
  }

  ipc.stop();
  manager.stop();
  return 0;
}
