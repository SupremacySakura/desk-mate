#include "deskmate/windows/capture_encoder.hpp"
#include "deskmate/windows/host_controller.hpp"
#include "deskmate/windows/studio_ui.hpp"
#include "deskmate/windows/updater.hpp"
#include "deskmate/windows/usb_onboarding.hpp"
#include "deskmate/windows/virtual_display.hpp"

#include <charconv>
#include <chrono>
#include <cstdio>
#include <cerrno>
#include <cstdlib>
#include <limits>
#include <string>
#include <string_view>
#include <thread>
#include <vector>

#ifdef _WIN32
#include <windows.h>
#include <shellapi.h>  // must follow windows.h
#include <objbase.h>
#endif

namespace {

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
    }
  }
  return true;
}

void print_usage() {
  std::printf(
      "DeskMate Windows Host\n"
      "  --width N --height N --fps N\n"
      "  --codec hevc|h264\n"
      "  --no-auto-match   Capture at the requested size instead of the\n"
      "                    monitor's native mode\n"
      "  --list-monitors   Print online monitors and exit\n"
      "  --dry-run         Capture and encode locally without USB AOA\n"
      "  --headless        Run without GUI window (console service mode)\n");
}

int run_deskmate_host(int argc, char** argv) {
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
  deskmate::windows::HostOptions options;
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

  deskmate::windows::HostController controller(options);
  controller.start();

  int exit_code = 0;
  if (options.headless) {
    std::printf("DeskMate Windows host running (headless); connect an Android "
                "or HarmonyOS device over USB-C.\n");
    std::fflush(stdout);
#ifdef _WIN32
    MSG message{};
    while (GetMessageW(&message, nullptr, 0, 0) > 0) {
      TranslateMessage(&message);
      DispatchMessageW(&message);
    }
#else
    std::this_thread::sleep_for(std::chrono::seconds(2));
#endif
  } else {
    exit_code = deskmate::windows::run_studio_ui(controller);
  }
  controller.stop();
  return exit_code;
}

}  // namespace

#ifdef _WIN32

int WINAPI WinMain(HINSTANCE, HINSTANCE, LPSTR, int) {
  SetDefaultDllDirectories(LOAD_LIBRARY_SEARCH_SYSTEM32);
  SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
  // STA COM is required on the UI thread for Direct2D, Shell Tray, and
  // Clipboard; DXGI/Media Foundation capture threads initialize MTA themselves.
  const HRESULT com = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
  const bool com_owned = SUCCEEDED(com);

  int wargc = 0;
  LPWSTR* wargv = CommandLineToArgvW(GetCommandLineW(), &wargc);
  std::vector<std::string> storage;
  std::vector<char*> argv;
  if (wargv != nullptr) {
    storage.reserve(static_cast<std::size_t>(wargc));
    argv.reserve(static_cast<std::size_t>(wargc));
    for (int i = 0; i < wargc; ++i) {
      const int needed = WideCharToMultiByte(CP_UTF8, 0, wargv[i], -1, nullptr,
                                             0, nullptr, nullptr);
      std::string utf8(needed > 1 ? static_cast<std::size_t>(needed - 1) : 0,
                       '\0');
      if (needed > 1) {
        WideCharToMultiByte(CP_UTF8, 0, wargv[i], -1, utf8.data(), needed,
                            nullptr, nullptr);
      }
      storage.push_back(std::move(utf8));
      argv.push_back(storage.back().data());
    }
    LocalFree(wargv);
  } else {
    storage.emplace_back("DeskMateHost.exe");
    argv.push_back(storage.back().data());
  }

  bool needs_console = false;
  for (std::size_t i = 1; i < storage.size(); ++i) {
    if (storage[i] == "--headless" || storage[i] == "--list-monitors" ||
        storage[i] == "--list-displays" || storage[i] == "--help" ||
        storage[i] == "-h") {
      needs_console = true;
      break;
    }
  }
  if (needs_console) {
    if (AttachConsole(ATTACH_PARENT_PROCESS) || AllocConsole()) {
      FILE* dummy = nullptr;
      freopen_s(&dummy, "CONOUT$", "w", stdout);
      freopen_s(&dummy, "CONOUT$", "w", stderr);
    }
  }

  const int status =
      run_deskmate_host(static_cast<int>(argv.size()), argv.data());
  if (com_owned) {
    CoUninitialize();
  }
  return status;
}

#else

int main(int argc, char** argv) { return run_deskmate_host(argc, argv); }

#endif
