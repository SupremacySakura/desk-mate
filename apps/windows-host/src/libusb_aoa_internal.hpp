#pragma once

#include "deskmate/windows/libusb_aoa.hpp"

#ifndef DESKMATE_HAVE_LIBUSB
#define DESKMATE_HAVE_LIBUSB 0
#endif

#if DESKMATE_HAVE_LIBUSB

#ifdef __clang__
#pragma clang diagnostic push
#pragma clang diagnostic ignored "-Wzero-length-array"
#pragma clang diagnostic ignored "-Wc99-extensions"
#pragma clang diagnostic ignored "-Wdeprecated-enum-enum-conversion"
#endif
#include <libusb-1.0/libusb.h>
#ifdef __clang__
#pragma clang diagnostic pop
#endif

#include <cstddef>
#include <string>

namespace deskmate::windows::detail {

constexpr std::size_t kMaxRxBufferBytes = 256U * 1024U;

inline std::string libusb_text(int rc) {
  const char* name = libusb_error_name(rc);
  return name != nullptr ? std::string(name) : ("err:" + std::to_string(rc));
}

}  // namespace deskmate::windows::detail

#endif  // DESKMATE_HAVE_LIBUSB
