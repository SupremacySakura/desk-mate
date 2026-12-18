#include "deskmate/platform/update_manifest.hpp"

#include "update_string_utils.hpp"

#include <cstdint>
#include <string>
#include <string_view>
#include <utility>

namespace deskmate::platform {
namespace {

bool parse_uint_component(std::string_view part, int& out) {
  if (part.empty()) {
    return false;
  }
  if (part.size() > 1 && part[0] == '0') {
    return false;
  }
  std::uint64_t acc = 0;
  for (char ch : part) {
    if (ch < '0' || ch > '9') {
      return false;
    }
    acc = acc * 10ULL + static_cast<std::uint64_t>(ch - '0');
    if (acc > 999999ULL) {
      return false;
    }
  }
  out = static_cast<int>(acc);
  return true;
}

}  // namespace

bool parse_semver(std::string_view text, SemVer& out) {
  std::string s = detail::trim_sv(text);
  if (!s.empty() && (s[0] == 'v' || s[0] == 'V')) {
    s.erase(s.begin());
  }
  const auto plus = s.find('+');
  if (plus != std::string::npos) {
    s.erase(plus);
  }
  std::string core = s;
  std::string pre;
  const auto dash = s.find('-');
  if (dash != std::string::npos) {
    core = s.substr(0, dash);
    pre = s.substr(dash + 1);
    if (pre.empty()) {
      return false;
    }
  }

  const auto d1 = core.find('.');
  if (d1 == std::string::npos) {
    return false;
  }
  const auto d2 = core.find('.', d1 + 1);
  if (d2 == std::string::npos || core.find('.', d2 + 1) != std::string::npos) {
    return false;
  }

  SemVer parsed;
  if (!parse_uint_component(std::string_view(core).substr(0, d1), parsed.major) ||
      !parse_uint_component(std::string_view(core).substr(d1 + 1, d2 - d1 - 1),
                            parsed.minor) ||
      !parse_uint_component(std::string_view(core).substr(d2 + 1),
                            parsed.patch)) {
    return false;
  }
  parsed.prerelease = std::move(pre);
  out = std::move(parsed);
  return true;
}

int compare_semver(const SemVer& a, const SemVer& b) noexcept {
  if (a.major != b.major) {
    return a.major < b.major ? -1 : 1;
  }
  if (a.minor != b.minor) {
    return a.minor < b.minor ? -1 : 1;
  }
  if (a.patch != b.patch) {
    return a.patch < b.patch ? -1 : 1;
  }
  if (a.prerelease.empty() && b.prerelease.empty()) {
    return 0;
  }
  if (a.prerelease.empty()) {
    return 1;
  }
  if (b.prerelease.empty()) {
    return -1;
  }
  if (a.prerelease == b.prerelease) {
    return 0;
  }
  return a.prerelease < b.prerelease ? -1 : 1;
}

bool is_newer_version(std::string_view candidate, std::string_view current) {
  SemVer cand{};
  SemVer cur{};
  if (!parse_semver(candidate, cand) || !parse_semver(current, cur)) {
    return false;
  }
  return compare_semver(cand, cur) > 0;
}

}  // namespace deskmate::platform
