#pragma once

#include <thread>

#include <windows.h>

namespace deskmate::windows {
class HostController;
}

namespace deskmate::win_shim {

// A hidden top-level window receives broadcasts even while GPUI has no windows.
// Keep the controller alive and running until this receiver has been destroyed.
class WindowsHostEvents {
 public:
  explicit WindowsHostEvents(windows::HostController& controller);
  ~WindowsHostEvents();
  WindowsHostEvents(const WindowsHostEvents&) = delete;
  WindowsHostEvents& operator=(const WindowsHostEvents&) = delete;

 private:
  HWND window_{};
  std::thread thread_;
};

}  // namespace deskmate::win_shim
