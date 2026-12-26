#include "WindowsBackendInternal.hpp"
#include "WindowsHostEvents.hpp"

#include "deskmate/windows/capture_encoder.hpp"
#include "deskmate/windows/host_controller.hpp"
#include "deskmate/windows/updater.hpp"
#include "deskmate/windows/usb_onboarding.hpp"
#include "deskmate/windows/virtual_display.hpp"

#include <charconv>
#include <cstdio>
#include <cstdlib>
#include <exception>
#include <limits>
#include <string>
#include <string_view>
#include <vector>

#include <windows.h>
#include <objbase.h>

namespace {

deskmate::windows::HostOptions startup_options;

bool parse_u16_arg(const char* text, std::uint16_t& out) {
  if (text == nullptr || text[0] == '\0') {
    return false;
  }
  unsigned int value = 0;
  const std::string_view sv(text);
  const auto [ptr, ec] =
      std::from_chars(sv.data(), sv.data() + sv.size(), value);
  if (ec != std::errc{} || ptr != sv.data() + sv.size() ||
      value > std::numeric_limits<std::uint16_t>::max()) {
    return false;
  }
  out = static_cast<std::uint16_t>(value);
  return true;
}

bool parse_options(int argc, char** argv,
                   deskmate::windows::HostOptions& options, bool& show_help,
                   std::string& error) {
  options = deskmate::windows::HostOptions{};
  show_help = false;
  error.clear();
  for (int index = 1; index < argc; ++index) {
    const std::string arg = argv[index];
    if (arg == "--width") {
      std::uint16_t value = 0;
      if (index + 1 >= argc || !parse_u16_arg(argv[++index], value)) {
        error = "invalid --width value (expected integer 0..65535)";
        return false;
      }
      options.width = value;
      options.size_explicit = true;
    } else if (arg == "--height") {
      std::uint16_t value = 0;
      if (index + 1 >= argc || !parse_u16_arg(argv[++index], value)) {
        error = "invalid --height value (expected integer 0..65535)";
        return false;
      }
      options.height = value;
      options.size_explicit = true;
    } else if (arg == "--fps") {
      std::uint16_t value = 0;
      if (index + 1 >= argc || !parse_u16_arg(argv[++index], value)) {
        error = "invalid --fps value (expected integer 0..65535)";
        return false;
      }
      options.refresh_hz = value;
      options.refresh_hz_explicit = true;
    } else if (arg == "--codec" && index + 1 < argc) {
      options.hevc = std::string(argv[++index]) != "h264";
      options.codec_explicit = true;
    } else if (arg == "--no-auto-match") {
      options.auto_match = false;
    } else if (arg == "--list-monitors" || arg == "--list-displays") {
      options.list_monitors = true;
    } else if (arg == "--dry-run") {
      options.dry_run = true;
    } else if (arg == "--headless") {
      options.headless = true;
    } else if ((arg == "--cleanup-old" || arg == "--cleanup-pid" ||
                arg == "--wait-for-pid") &&
               index + 1 < argc) {
      ++index;
    } else if (arg == "--help" || arg == "-h") {
      show_help = true;
    } else if (arg != "--smoke-test") {
      error = "unknown or incomplete argument " + arg;
      return false;
    }
  }
  return true;
}

void attach_cli_console() {
  const auto saved_out = GetStdHandle(STD_OUTPUT_HANDLE);
  const auto saved_err = GetStdHandle(STD_ERROR_HANDLE);
  const auto usable = [](HANDLE handle) {
    return handle && handle != INVALID_HANDLE_VALUE;
  };
  if (!usable(saved_out) || !usable(saved_err)) {
    if (AttachConsole(ATTACH_PARENT_PROCESS)) {
      FILE* stream = nullptr;
      if (!usable(saved_out)) freopen_s(&stream, "CONOUT$", "w", stdout);
      else SetStdHandle(STD_OUTPUT_HANDLE, saved_out);
      if (!usable(saved_err)) freopen_s(&stream, "CONOUT$", "w", stderr);
      else SetStdHandle(STD_ERROR_HANDLE, saved_err);
    }
  }
}

void print_usage() {
  std::printf(
      "DeskMate GPUI Windows Host\n"
      "  --width N --height N --fps N\n"
      "  --codec hevc|h264\n"
      "  --no-auto-match   Capture at the requested size instead of the\n"
      "                    monitor's native mode\n"
      "  --list-monitors   Print online monitors and exit\n"
      "  --dry-run         Capture and encode locally without USB AOA\n"
      "  --headless        Run without GUI window (console service mode)\n"
      "  --smoke-test      Run GPUI startup diagnostics\n");
}

int prepare_host(int argc, char** argv, deskmate::windows::HostOptions& options) {
  for (int index = 1; index < argc; ++index) {
    if (std::string(argv[index]) == "--register-parsec-mode" &&
        index + 3 < argc) {
      const int w = std::atoi(argv[index + 1]);
      const int h = std::atoi(argv[index + 2]);
      const int hz = std::atoi(argv[index + 3]);
      const int slot = (index + 4 < argc) ? std::atoi(argv[index + 4]) : 0;
      std::string err;
      return deskmate::windows::write_parsec_custom_mode_direct(w, h, hz, err,
                                                                slot)
                 ? 0
                 : 1;
    }
    if (std::string(argv[index]) == "--stop-usb-conflicts") {
      return deskmate::windows::run_elevated_stop_conflicts_cli(argc, argv);
    }
    if (std::string(argv[index]) == "--ensure-lan-firewall") {
      return deskmate::windows::run_elevated_ensure_lan_firewall_cli(argc,
                                                                      argv);
    }
    if (std::string(argv[index]) == "--apply-update") {
      return deskmate::windows::run_elevated_apply_update_cli(argc, argv);
    }
    if (std::string(argv[index]) == "--sync-installer-version") {
      return deskmate::windows::run_elevated_sync_installer_version_cli(argc,
                                                                        argv);
    }
  }
  bool show_help = false;
  std::string parse_error;
  if (!parse_options(argc, argv, options, show_help, parse_error)) {
    std::fprintf(stderr, "error: %s\n", parse_error.c_str());
    return 2;
  }
  if (show_help) {
    print_usage();
    return 0;
  }
  if (options.list_monitors) {
    for (const auto& monitor : deskmate::windows::list_monitors()) {
      std::puts(monitor.c_str());
    }
    return 0;
  }

  const auto startup_args = deskmate::windows::parse_startup_update_args(
      argc, const_cast<const char* const*>(argv));
  const std::uint32_t wait_pid = startup_args.wait_for_pid != 0
                                     ? startup_args.wait_for_pid
                                     : startup_args.cleanup_pid;
  const bool explicit_wait = startup_args.wait_for_pid != 0;
  if (wait_pid != 0) {
    deskmate::windows::wait_for_previous_instance_to_exit(wait_pid,
                                                            explicit_wait);
  }
  deskmate::windows::cleanup_old_executable_if_present(
      startup_args.cleanup_old_path, startup_args.cleanup_pid);
  deskmate::windows::ensure_installer_version_synced_on_startup(
      startup_args.launched_by_updater && !options.headless);

  if (!options.headless) {
    return -1;  // Continue into the GPUI application.
  }

  deskmate::windows::HostController controller(options);
  controller.start();
  std::printf("DeskMate Windows host running (headless).\n");
  std::fflush(stdout);
  MSG message{};
  {
    deskmate::win_shim::WindowsHostEvents events(controller);
    while (GetMessageW(&message, nullptr, 0, 0) > 0) {
      TranslateMessage(&message);
      DispatchMessageW(&message);
    }
  }
  controller.stop();
  return 0;
}

}  // namespace

namespace deskmate::win_shim {
const windows::HostOptions& startup_host_options() {
  return startup_options;
}
}  // namespace deskmate::win_shim

extern "C" int32_t dm_host_windows_prepare(int argc, const char* const* argv) {
  SetDefaultDllDirectories(LOAD_LIBRARY_SEARCH_SYSTEM32);
  std::vector<std::string> storage(argv, argv + argc);
  std::vector<char*> mutable_argv;
  mutable_argv.reserve(storage.size() + 1);
  for (auto& arg : storage) {
    mutable_argv.push_back(arg.data());
  }
  mutable_argv.push_back(nullptr);
  for (const auto& arg : storage) {
    if (arg == "--headless" || arg == "--list-monitors" ||
        arg == "--list-displays" || arg == "--help" || arg == "-h" ||
        arg == "--smoke-test") {
      attach_cli_console();
      break;
    }
  }
  const HRESULT com = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
  int result = 1;
  try {
    result = prepare_host(argc, mutable_argv.data(), startup_options);
  } catch (const std::exception& err) {
    std::fprintf(stderr, "DeskMate startup failed: %s\n", err.what());
  }
  std::fflush(stdout);
  std::fflush(stderr);
  if (SUCCEEDED(com)) CoUninitialize();
  return result;
}
