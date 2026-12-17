#pragma once

#include <cstdint>
#include <string>
#include <vector>

namespace deskmate::windows {

struct QrCodeMatrix {
  int version = 0;
  int size = 0;
  std::vector<uint8_t> modules;

  bool at(int x, int y) const {
    if (x < 0 || y < 0 || x >= size || y >= size) {
      return false;
    }
    return modules[static_cast<std::size_t>(y * size + x)] != 0;
  }
};

// Pure C++ zero-dependency QR Code encoder (ISO/IEC 18004, Byte mode, Versions 1-10, ECC M with L fallback).
bool encode_qr_code(const std::string& text, QrCodeMatrix* out);

}  // namespace deskmate::windows
