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

bool is_ascii_digits(std::string_view sv) noexcept {
  if (sv.empty()) {
    return false;
  }
  for (char ch : sv) {
    if (ch < '0' || ch > '9') {
      return false;
    }
  }
  return true;
}

std::string_view strip_leading_zeros(std::string_view sv) noexcept {
  std::size_t i = 0;
  while (i + 1 < sv.size() && sv[i] == '0') {
    ++i;
  }
  return sv.substr(i);
}

// SemVer 2.0.0 §11.4 dot-separated prerelease identifier comparison.
int compare_prerelease_identifier(std::string_view a,
                                  std::string_view b) noexcept {
  if (a == b) {
    return 0;
  }
  const bool a_num = is_ascii_digits(a);
  const bool b_num = is_ascii_digits(b);
  if (a_num && b_num) {
    const std::string_view an = strip_leading_zeros(a);
    const std::string_view bn = strip_leading_zeros(b);
    if (an.size() != bn.size()) {
      return an.size() < bn.size() ? -1 : 1;
    }
    for (std::size_t i = 0; i < an.size(); ++i) {
      if (an[i] != bn[i]) {
        return an[i] < bn[i] ? -1 : 1;
      }
    }
    return 0;
  }
  if (a_num != b_num) {
    return a_num ? -1 : 1;
  }
  const std::size_t min_len = a.size() < b.size() ? a.size() : b.size();
  for (std::size_t i = 0; i < min_len; ++i) {
    const auto ca = static_cast<unsigned char>(a[i]);
    const auto cb = static_cast<unsigned char>(b[i]);
    if (ca != cb) {
      return ca < cb ? -1 : 1;
    }
  }
  if (a.size() != b.size()) {
    return a.size() < b.size() ? -1 : 1;
  }
  return 0;
}

int compare_prerelease(std::string_view a, std::string_view b) noexcept {
  if (a == b) {
    return 0;
  }
  std::size_t pos_a = 0;
  std::size_t pos_b = 0;
  while (true) {
    const bool done_a = pos_a > a.size();
    const bool done_b = pos_b > b.size();
    if (done_a && done_b) {
      return 0;
    }
    if (done_a) {
      return -1;
    }
    if (done_b) {
      return 1;
    }
    const std::size_t dot_a = a.find('.', pos_a);
    const std::size_t end_a =
        dot_a == std::string_view::npos ? a.size() : dot_a;
    const std::size_t dot_b = b.find('.', pos_b);
    const std::size_t end_b =
        dot_b == std::string_view::npos ? b.size() : dot_b;
    const int cmp = compare_prerelease_identifier(
        a.substr(pos_a, end_a - pos_a), b.substr(pos_b, end_b - pos_b));
    if (cmp != 0) {
      return cmp;
    }
    pos_a = dot_a == std::string_view::npos ? a.size() + 1 : dot_a + 1;
    pos_b = dot_b == std::string_view::npos ? b.size() + 1 : dot_b + 1;
  }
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
  return compare_prerelease(a.prerelease, b.prerelease);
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
