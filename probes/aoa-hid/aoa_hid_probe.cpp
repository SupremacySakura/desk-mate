#include "deskmate/platform/aoa.hpp"
#include "deskmate/platform/aoa_hid.hpp"

#include <libusb-1.0/libusb.h>

#include <algorithm>
#include <array>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <iostream>
#include <optional>
#include <span>
#include <sstream>
#include <string>
#include <string_view>
#include <thread>
#include <vector>

namespace {

constexpr unsigned int kControlTimeoutMs = 3000;

constexpr std::uint8_t kAoaInRequestType =
    static_cast<std::uint8_t>(LIBUSB_REQUEST_TYPE_VENDOR) |
    static_cast<std::uint8_t>(LIBUSB_RECIPIENT_DEVICE) |
    static_cast<std::uint8_t>(LIBUSB_ENDPOINT_IN);

constexpr std::uint8_t kAoaOutRequestType =
    static_cast<std::uint8_t>(LIBUSB_REQUEST_TYPE_VENDOR) |
    static_cast<std::uint8_t>(LIBUSB_RECIPIENT_DEVICE) |
    static_cast<std::uint8_t>(LIBUSB_ENDPOINT_OUT);

int map_libusb_error(int rc) noexcept {
  switch (rc) {
    case LIBUSB_ERROR_NO_DEVICE:
      return deskmate::platform::kUsbErrNoDevice;
    case LIBUSB_ERROR_PIPE:
      return deskmate::platform::kUsbErrPipe;
    case LIBUSB_ERROR_TIMEOUT:
      return deskmate::platform::kUsbErrTimeout;
    case LIBUSB_ERROR_IO:
    default:
      return rc < 0 ? deskmate::platform::kUsbErrIo : rc;
  }
}

class LibusbControlTransport final
    : public deskmate::platform::UsbControlTransport {
 public:
  explicit LibusbControlTransport(libusb_device_handle* handle) noexcept
      : handle_(handle) {}

  int control_in(std::uint8_t request, std::uint16_t value, std::uint16_t index,
                 std::span<std::uint8_t> data) override {
    if (handle_ == nullptr) {
      return deskmate::platform::kUsbErrNoDevice;
    }
    const int rc = libusb_control_transfer(
        handle_, kAoaInRequestType, request, value, index, data.data(),
        static_cast<std::uint16_t>(data.size()), kControlTimeoutMs);
    last_libusb_rc_ = rc;
    return rc < 0 ? map_libusb_error(rc) : rc;
  }

  int control_out(std::uint8_t request, std::uint16_t value,
                  std::uint16_t index,
                  std::span<const std::uint8_t> data) override {
    if (handle_ == nullptr) {
      return deskmate::platform::kUsbErrNoDevice;
    }
    unsigned char* ptr = data.empty()
                             ? nullptr
                             : const_cast<unsigned char*>(data.data());
    const int rc = libusb_control_transfer(
        handle_, kAoaOutRequestType, request, value, index, ptr,
        static_cast<std::uint16_t>(data.size()), kControlTimeoutMs);
    last_libusb_rc_ = rc;
    return rc < 0 ? map_libusb_error(rc) : rc;
  }

  [[nodiscard]] int last_libusb_rc() const noexcept { return last_libusb_rc_; }

 private:
  libusb_device_handle* handle_{nullptr};
  int last_libusb_rc_{LIBUSB_SUCCESS};
};

std::string json_escape(std::string_view input) {
  std::string out;
  out.reserve(input.size() + 4);
  for (const unsigned char ch : input) {
    switch (ch) {
      case '\"':
        out += "\\\"";
        break;
      case '\\':
        out += "\\\\";
        break;
      case '\b':
        out += "\\b";
        break;
      case '\f':
        out += "\\f";
        break;
      case '\n':
        out += "\\n";
        break;
      case '\r':
        out += "\\r";
        break;
      case '\t':
        out += "\\t";
        break;
      default:
        if (ch < 0x20U) {
          char buf[8]{};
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

std::string hex16(std::uint16_t value) {
  char buf[8]{};
  std::snprintf(buf, sizeof(buf), "0x%04x", value);
  return buf;
}

std::string usb_port_path(libusb_device* dev, std::uint8_t bus) {
  std::array<std::uint8_t, 8> ports{};
  const int count =
      libusb_get_port_numbers(dev, ports.data(), static_cast<int>(ports.size()));
  if (count <= 0) {
    return {};
  }
  std::ostringstream out;
  out << static_cast<unsigned>(bus) << ':';
  for (int i = 0; i < count; ++i) {
    if (i > 0) {
      out << '.';
    }
    out << static_cast<unsigned>(ports[static_cast<std::size_t>(i)]);
  }
  return out.str();
}

std::string describe_interfaces(libusb_device* dev) {
  libusb_config_descriptor* config = nullptr;
  int rc = libusb_get_active_config_descriptor(dev, &config);
  if (rc != LIBUSB_SUCCESS) {
    rc = libusb_get_config_descriptor(dev, 0, &config);
  }
  if (rc != LIBUSB_SUCCESS || config == nullptr) {
    return {};
  }
  std::ostringstream out;
  bool first = true;
  for (std::uint8_t i = 0; i < config->bNumInterfaces; ++i) {
    const auto& iface = config->interface[i];
    if (iface.num_altsetting <= 0) {
      continue;
    }
    const auto& alt = iface.altsetting[0];
    if (!first) {
      out << ',';
    }
    first = false;
    char buf[48]{};
    std::snprintf(buf, sizeof(buf), "if%u:%02x/%02x/%02x",
                  static_cast<unsigned>(alt.bInterfaceNumber),
                  static_cast<unsigned>(alt.bInterfaceClass),
                  static_cast<unsigned>(alt.bInterfaceSubClass),
                  static_cast<unsigned>(alt.bInterfaceProtocol));
    out << buf;
  }
  libusb_free_config_descriptor(config);
  return out.str();
}

bool has_aoa_bulk_interface(libusb_device* dev) {
  libusb_config_descriptor* config = nullptr;
  int rc = libusb_get_active_config_descriptor(dev, &config);
  if (rc != LIBUSB_SUCCESS) {
    rc = libusb_get_config_descriptor(dev, 0, &config);
  }
  if (rc != LIBUSB_SUCCESS || config == nullptr) {
    return false;
  }
  bool found = false;
  for (std::uint8_t i = 0; i < config->bNumInterfaces && !found; ++i) {
    const auto& iface = config->interface[i];
    for (int a = 0; a < iface.num_altsetting; ++a) {
      const auto& d = iface.altsetting[a];
      if (d.bInterfaceClass == 0xFF && d.bInterfaceSubClass == 0xFF &&
          d.bInterfaceProtocol == 0x00) {
        bool has_in = false;
        bool has_out = false;
        for (std::uint8_t e = 0; e < d.bNumEndpoints; ++e) {
          if ((d.endpoint[e].bmAttributes & 0x03U) == 0x02U) {
            if ((d.endpoint[e].bEndpointAddress & 0x80U) != 0) {
              has_in = true;
            } else {
              has_out = true;
            }
          }
        }
        if (has_in && has_out) {
          found = true;
          break;
        }
      }
    }
  }
  libusb_free_config_descriptor(config);
  return found;
}

std::string read_ascii_string(libusb_device_handle* handle,
                              std::uint8_t index) {
  if (handle == nullptr || index == 0) {
    return {};
  }
  std::array<unsigned char, 128> buf{};
  const int n = libusb_get_string_descriptor_ascii(
      handle, index, buf.data(), static_cast<int>(buf.size() - 1));
  if (n <= 0) {
    return {};
  }
  return std::string(reinterpret_cast<const char*>(buf.data()),
                     static_cast<std::size_t>(n));
}

std::optional<std::uint16_t> parse_hex_u16(std::string_view text) {
  if (text.empty()) {
    return std::nullopt;
  }
  std::string s(text);
  char* end = nullptr;
  const unsigned long val = std::strtoul(s.c_str(), &end, 16);
  if (end == s.c_str() || *end != '\0' || val > 0xFFFFUL) {
    return std::nullopt;
  }
  return static_cast<std::uint16_t>(val);
}

struct Options {
  bool run_h1_controlled{false};
  bool json_output{false};
  std::optional<std::uint16_t> vid;
  std::optional<std::uint16_t> pid;
};

void print_usage(const char* argv0) {
  std::fprintf(
      stderr,
      "Usage:\n"
      "  %s [--probe-h0] [--json] [--vid <hex> --pid <hex>]\n"
      "      Non-destructive H0 USB discovery. Queries AOA_GET_PROTOCOL (51)\n"
      "      ONLY on devices already in AOA accessory mode or explicitly\n"
      "      selected via --vid/--pid. Never registers HID or sends events.\n\n"
      "  %s --run-h1-controlled --vid <hex> --pid <hex> [--json]\n"
      "      Runs a controlled H1 test using AoaHidController: probes protocol,\n"
      "      registers keyboard+mouse, sends one harmless pointer nudge,\n"
      "      immediately calls release_all() and unregister_all().\n",
      argv0, argv0);
}

struct DeviceRecord {
  std::uint16_t vid{};
  std::uint16_t pid{};
  std::uint8_t bus{};
  std::uint8_t address{};
  std::string port_path;
  std::string interfaces;
  std::string manufacturer;
  std::string product;
  std::string serial;
  bool known_mobile_vendor{false};
  bool is_aoa_accessory{false};
  bool is_hdc_candidate{false};
  bool has_aoa_bulk{false};
  std::optional<std::uint16_t> aoa_protocol;
  std::string open_error;
  std::string protocol_error;
};

std::string classify_usb_mode(const DeviceRecord& rec) {
  if (rec.is_aoa_accessory) {
    return "aoa_accessory";
  }
  if (rec.is_hdc_candidate) {
    return "hdc";
  }
  if (rec.has_aoa_bulk) {
    return "vendor_aoa_bulk";
  }
  if (rec.known_mobile_vendor) {
    return "mobile_non_aoa";
  }
  return "other";
}

int run_probe_h0(libusb_context* ctx, const Options& opts) {
  libusb_device** list = nullptr;
  const ssize_t count = libusb_get_device_list(ctx, &list);
  if (count < 0) {
    std::fprintf(stderr, "error: libusb_get_device_list failed: %s\n",
                 libusb_error_name(static_cast<int>(count)));
    return 1;
  }

  std::vector<DeviceRecord> records;
  int mobile_count = 0;
  int aoa_count = 0;

  for (ssize_t i = 0; i < count; ++i) {
    libusb_device* dev = list[i];
    libusb_device_descriptor desc{};
    if (libusb_get_device_descriptor(dev, &desc) != LIBUSB_SUCCESS) {
      continue;
    }

    const bool filter_match =
        opts.vid.has_value() && opts.pid.has_value() &&
        desc.idVendor == *opts.vid && desc.idProduct == *opts.pid;
    if (opts.vid.has_value() && opts.pid.has_value() && !filter_match) {
      continue;
    }

    DeviceRecord rec;
    rec.vid = desc.idVendor;
    rec.pid = desc.idProduct;
    rec.bus = libusb_get_bus_number(dev);
    rec.address = libusb_get_device_address(dev);
    rec.port_path = usb_port_path(dev, rec.bus);
    rec.interfaces = describe_interfaces(dev);
    rec.known_mobile_vendor =
        deskmate::platform::is_known_mobile_vendor(rec.vid);
    rec.is_aoa_accessory =
        deskmate::platform::is_aoa_accessory(rec.vid, rec.pid);
    rec.is_hdc_candidate =
        deskmate::platform::is_aoa_hdc_candidate(rec.vid, rec.pid);
    rec.has_aoa_bulk = has_aoa_bulk_interface(dev);

    if (rec.known_mobile_vendor) {
      ++mobile_count;
    }
    if (rec.is_aoa_accessory) {
      ++aoa_count;
    }

    // Only attempt open + descriptor strings + AOA_GET_PROTOCOL when strictly
    // permitted: already in AOA accessory mode, or explicitly selected.
    if (rec.is_aoa_accessory || filter_match) {
      libusb_device_handle* handle = nullptr;
      const int open_rc = libusb_open(dev, &handle);
      if (open_rc != LIBUSB_SUCCESS) {
        rec.open_error = libusb_error_name(open_rc);
      } else {
        rec.manufacturer = read_ascii_string(handle, desc.iManufacturer);
        rec.product = read_ascii_string(handle, desc.iProduct);
        rec.serial = read_ascii_string(handle, desc.iSerialNumber);
        LibusbControlTransport transport(handle);
        rec.aoa_protocol =
            deskmate::platform::AoaHidController::probe_protocol_version(
                transport);
        if (!rec.aoa_protocol.has_value()) {
          rec.protocol_error = libusb_error_name(transport.last_libusb_rc());
        }
        libusb_close(handle);
      }
    }

    records.push_back(std::move(rec));
  }

  libusb_free_device_list(list, 1);

  if (opts.json_output) {
    std::cout << "{\n"
              << "  \"mode\": \"h0_non_destructive\",\n"
              << "  \"total_usb_devices\": " << records.size() << ",\n"
              << "  \"known_mobile_devices\": " << mobile_count << ",\n"
              << "  \"aoa_accessory_devices\": " << aoa_count << ",\n"
              << "  \"devices\": [\n";
    for (std::size_t i = 0; i < records.size(); ++i) {
      const auto& r = records[i];
      std::cout << "    {\n"
                << "      \"vid\": \"" << hex16(r.vid) << "\",\n"
                << "      \"pid\": \"" << hex16(r.pid) << "\",\n"
                << "      \"bus\": " << static_cast<unsigned>(r.bus) << ",\n"
                << "      \"address\": " << static_cast<unsigned>(r.address)
                << ",\n"
                << "      \"port_path\": \"" << json_escape(r.port_path)
                << "\",\n"
                << "      \"usb_mode\": \"" << classify_usb_mode(r) << "\",\n"
                << "      \"known_mobile_vendor\": "
                << (r.known_mobile_vendor ? "true" : "false") << ",\n"
                << "      \"is_aoa_accessory\": "
                << (r.is_aoa_accessory ? "true" : "false") << ",\n"
                << "      \"has_aoa_bulk\": "
                << (r.has_aoa_bulk ? "true" : "false") << ",\n"
                << "      \"interfaces\": \"" << json_escape(r.interfaces)
                << "\",\n"
                << "      \"aoa_protocol\": "
                << (r.aoa_protocol.has_value()
                        ? std::to_string(*r.aoa_protocol)
                        : "null")
                << ",\n"
                << "      \"open_error\": \"" << json_escape(r.open_error)
                << "\",\n"
                << "      \"protocol_error\": \""
                << json_escape(r.protocol_error) << "\"\n"
                << "    }" << (i + 1 < records.size() ? "," : "") << "\n";
    }
    std::cout << "  ]\n}\n";
  } else {
    std::cout << "AOA 2.0 HID H0 non-destructive scan\n"
              << "  total USB devices:     " << records.size() << "\n"
              << "  known mobile vendors:  " << mobile_count << "\n"
              << "  AOA accessory devices: " << aoa_count << "\n";
    if (records.empty()) {
      std::cout << "  (no matching USB devices found)\n";
    }
    for (const auto& r : records) {
      std::cout << "  - " << hex16(r.vid) << ":" << hex16(r.pid)
                << " bus=" << static_cast<unsigned>(r.bus)
                << " addr=" << static_cast<unsigned>(r.address)
                << " port=" << (r.port_path.empty() ? "-" : r.port_path)
                << " mode=" << classify_usb_mode(r)
                << " if=[" << (r.interfaces.empty() ? "-" : r.interfaces) << "]";
      if (r.aoa_protocol.has_value()) {
        std::cout << " aoa_protocol=" << *r.aoa_protocol
                  << " hid_capable="
                  << (deskmate::platform::is_aoa_hid_protocol_supported(
                          *r.aoa_protocol)
                          ? "yes"
                          : "no");
      } else if (!r.open_error.empty()) {
        std::cout << " open_error=" << r.open_error;
      } else if (!r.protocol_error.empty()) {
        std::cout << " protocol_error=" << r.protocol_error;
      }
      if (!r.product.empty()) {
        std::cout << " product=\"" << r.product << "\"";
      }
      std::cout << "\n";
    }
    if (mobile_count == 0 && aoa_count == 0 && !opts.vid.has_value()) {
      std::cout << "Result: 0 physical mobile/AOA USB devices attached; "
                   "H1-H4 remain PENDING_HARDWARE_VERIFICATION.\n";
    }
  }
  return 0;
}

void print_summary(const deskmate::platform::AoaHidProbeSummary& s,
                   bool json_output) {
  if (json_output) {
    std::cout << "{\n"
              << "  \"mode\": \"h1_controlled\",\n"
              << "  \"vid\": \"" << hex16(s.vid) << "\",\n"
              << "  \"pid\": \"" << hex16(s.pid) << "\",\n"
              << "  \"protocol_version\": " << s.protocol_version << ",\n"
              << "  \"usb_mode\": \"" << json_escape(s.usb_mode) << "\",\n"
              << "  \"register_ok\": " << (s.register_ok ? "true" : "false")
              << ",\n"
              << "  \"descriptor_ok\": " << (s.descriptor_ok ? "true" : "false")
              << ",\n"
              << "  \"event_ok\": " << (s.event_ok ? "true" : "false") << ",\n"
              << "  \"unregister_ok\": " << (s.unregister_ok ? "true" : "false")
              << ",\n"
              << "  \"coexistence_ok\": "
              << (s.coexistence_ok ? "true" : "false") << ",\n"
              << "  \"failure_reason\": \"" << json_escape(s.failure_reason)
              << "\"\n"
              << "}\n";
  } else {
    std::cout << "AOA 2.0 HID H1 controlled probe summary\n"
              << "  device:           " << hex16(s.vid) << ":" << hex16(s.pid)
              << " (" << s.usb_mode << ")\n"
              << "  protocol_version: " << s.protocol_version << "\n"
              << "  register_ok:      " << (s.register_ok ? "true" : "false")
              << "\n"
              << "  descriptor_ok:    " << (s.descriptor_ok ? "true" : "false")
              << "\n"
              << "  event_ok:         " << (s.event_ok ? "true" : "false") << "\n"
              << "  unregister_ok:    " << (s.unregister_ok ? "true" : "false")
              << "\n"
              << "  coexistence_ok:   "
              << (s.coexistence_ok ? "true" : "false") << "\n"
              << "  failure_reason:   "
              << (s.failure_reason.empty() ? "-" : s.failure_reason) << "\n";
  }
}

int run_h1_controlled(libusb_context* ctx, const Options& opts) {
  if (!opts.vid.has_value() || !opts.pid.has_value()) {
    std::fprintf(stderr,
                 "error: --run-h1-controlled requires explicit --vid and --pid\n");
    return 2;
  }

  deskmate::platform::AoaHidProbeSummary summary;
  summary.vid = *opts.vid;
  summary.pid = *opts.pid;
  summary.usb_mode = deskmate::platform::is_aoa_accessory(*opts.vid, *opts.pid)
                         ? "aoa_accessory"
                         : "explicit_non_aoa";

  libusb_device_handle* handle =
      libusb_open_device_with_vid_pid(ctx, *opts.vid, *opts.pid);
  if (handle == nullptr) {
    summary.failure_reason = "failed_to_open_device";
    print_summary(summary, opts.json_output);
    return 1;
  }

  LibusbControlTransport transport(handle);
  const auto proto =
      deskmate::platform::AoaHidController::probe_protocol_version(transport);
  if (!proto.has_value()) {
    summary.failure_reason =
        std::string("aoa_get_protocol_failed:") +
        libusb_error_name(transport.last_libusb_rc());
    libusb_close(handle);
    print_summary(summary, opts.json_output);
    return 1;
  }
  summary.protocol_version = *proto;

  if (!deskmate::platform::is_aoa_hid_protocol_supported(*proto)) {
    summary.failure_reason = "protocol_version_below_2";
    libusb_close(handle);
    print_summary(summary, opts.json_output);
    return 1;
  }

  deskmate::platform::AoaHidController controller(transport);
  const auto reg_err = controller.register_devices(*proto);
  if (reg_err != deskmate::platform::AoaHidError::Ok) {
    summary.failure_reason =
        std::string("register_failed:") +
        deskmate::platform::aoa_hid_error_name(reg_err) + ":" +
        libusb_error_name(transport.last_libusb_rc());
    (void)controller.unregister_all();
    libusb_close(handle);
    print_summary(summary, opts.json_output);
    return 1;
  }
  summary.register_ok = true;
  summary.descriptor_ok = true;

  // Give the mobile OS kernel a brief moment to bind hid-generic.
  std::this_thread::sleep_for(std::chrono::milliseconds(150));

  // Send a single harmless relative pointer nudge (+1, 0), then (-1, 0).
  deskmate::platform::MouseHidReport nudge_right{};
  nudge_right.dx = 1;
  deskmate::platform::MouseHidReport nudge_left{};
  nudge_left.dx = -1;

  const auto ev1 = controller.send_mouse_report(nudge_right);
  const auto ev2 = (ev1 == deskmate::platform::AoaHidError::Ok)
                       ? controller.send_mouse_report(nudge_left)
                       : ev1;
  summary.event_ok = (ev2 == deskmate::platform::AoaHidError::Ok);
  if (!summary.event_ok) {
    summary.failure_reason =
        std::string("event_failed:") +
        deskmate::platform::aoa_hid_error_name(ev2) + ":" +
        libusb_error_name(transport.last_libusb_rc());
  }

  (void)controller.release_all();
  const auto unreg_err = controller.unregister_all();
  summary.unregister_ok = (unreg_err == deskmate::platform::AoaHidError::Ok);
  if (!summary.unregister_ok && summary.failure_reason.empty()) {
    summary.failure_reason =
        std::string("unregister_failed:") +
        deskmate::platform::aoa_hid_error_name(unreg_err) + ":" +
        libusb_error_name(transport.last_libusb_rc());
  }

  // Coexistence with DeskMate's bulk AOA stream must be verified manually with
  // a live session; keep false in standalone probe mode.
  summary.coexistence_ok = false;

  libusb_close(handle);
  print_summary(summary, opts.json_output);
  return summary.event_ok && summary.unregister_ok ? 0 : 1;
}

}  // namespace

int main(int argc, char** argv) {
  Options opts;
  for (int i = 1; i < argc; ++i) {
    const std::string_view arg(argv[i]);
    if (arg == "--probe-h0") {
      opts.run_h1_controlled = false;
    } else if (arg == "--run-h1-controlled") {
      opts.run_h1_controlled = true;
    } else if (arg == "--json") {
      opts.json_output = true;
    } else if (arg == "--vid" && i + 1 < argc) {
      opts.vid = parse_hex_u16(argv[++i]);
      if (!opts.vid.has_value()) {
        std::fprintf(stderr, "error: invalid --vid hex value\n");
        return 2;
      }
    } else if (arg == "--pid" && i + 1 < argc) {
      opts.pid = parse_hex_u16(argv[++i]);
      if (!opts.pid.has_value()) {
        std::fprintf(stderr, "error: invalid --pid hex value\n");
        return 2;
      }
    } else if (arg == "--help" || arg == "-h") {
      print_usage(argv[0]);
      return 0;
    } else {
      std::fprintf(stderr, "error: unknown argument: %s\n", argv[i]);
      print_usage(argv[0]);
      return 2;
    }
  }

  if (opts.vid.has_value() != opts.pid.has_value()) {
    std::fprintf(stderr, "error: --vid and --pid must be provided together\n");
    return 2;
  }

  libusb_context* ctx = nullptr;
  const int init_rc = libusb_init(&ctx);
  if (init_rc != LIBUSB_SUCCESS) {
    std::fprintf(stderr, "error: libusb_init failed: %s\n",
                 libusb_error_name(init_rc));
    return 1;
  }

  const int exit_code =
      opts.run_h1_controlled ? run_h1_controlled(ctx, opts)
                             : run_probe_h0(ctx, opts);
  libusb_exit(ctx);
  return exit_code;
}
