#pragma once

#include <cctype>
#include <string>
#include <string_view>

namespace deskmate::platform::detail {

inline std::string trim_sv(std::string_view sv) {
  while (!sv.empty() &&
         std::isspace(static_cast<unsigned char>(sv.front())) != 0) {
    sv.remove_prefix(1);
  }
  while (!sv.empty() &&
         std::isspace(static_cast<unsigned char>(sv.back())) != 0) {
    sv.remove_suffix(1);
  }
  return std::string(sv);
}

}  // namespace deskmate::platform::detail
