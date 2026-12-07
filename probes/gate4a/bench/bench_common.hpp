// Gate 4A shared measurement helpers.
//
// Every number produced here is a *software* measurement of the shared C++20
// core (`core/`): protocol fragmentation, `HostSendScheduler` admission and
// pumping, `MessageStreamDecoder` reassembly and the `0x05` four-timestamp
// `ClockSyncEstimator`. None of it is optical, USB-hardware or device
// evidence; the physical 240 fps capture is produced by
// `scripts/analyze_optical.py` and stays `PENDING_HARDWARE_CAPTURE` until a
// real camera recording is fed in.
#pragma once

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <span>
#include <string>
#include <vector>

namespace deskmate::gate4a {

// Deterministic xorshift64* so every run replays the same payload bytes and
// the same pseudorandom jitter sequence.
class SplitMix64 {
 public:
  explicit SplitMix64(std::uint64_t seed) : state_(seed) {}

  [[nodiscard]] std::uint64_t next() {
    state_ += 0x9E3779B97F4A7C15ULL;
    std::uint64_t z = state_;
    z = (z ^ (z >> 30U)) * 0xBF58476D1CE4E5B9ULL;
    z = (z ^ (z >> 27U)) * 0x94D049BB133111EBULL;
    return z ^ (z >> 31U);
  }

  // Uniform in [0, bound). `bound` must be non-zero.
  [[nodiscard]] std::uint64_t below(std::uint64_t bound) {
    return bound == 0 ? 0 : next() % bound;
  }

  // Uniform in [0, 1).
  [[nodiscard]] double unit() {
    return static_cast<double>(next() >> 11U) / 9007199254740992.0;
  }

 private:
  std::uint64_t state_;
};

struct Distribution {
  std::size_t count{};
  double p50_ms{};
  double p95_ms{};
  double p99_ms{};
  double max_ms{};
  double min_ms{};
  double mean_ms{};
};

// Nearest-rank percentile: the smallest sample whose rank is >= ceil(q * N).
// Nearest-rank is used instead of interpolation so a reported P95 is always a
// value that was actually observed.
[[nodiscard]] inline double nearest_rank(const std::vector<double>& sorted,
                                         double quantile) {
  if (sorted.empty()) {
    return 0.0;
  }
  const double clamped = std::clamp(quantile, 0.0, 1.0);
  const double rank = std::ceil(clamped * static_cast<double>(sorted.size()));
  const std::size_t index =
      static_cast<std::size_t>(std::max(1.0, rank)) - 1U;
  return sorted[std::min(index, sorted.size() - 1U)];
}

[[nodiscard]] inline Distribution summarize(std::vector<double> samples_ms) {
  Distribution out;
  out.count = samples_ms.size();
  if (samples_ms.empty()) {
    return out;
  }
  std::sort(samples_ms.begin(), samples_ms.end());
  out.min_ms = samples_ms.front();
  out.max_ms = samples_ms.back();
  out.p50_ms = nearest_rank(samples_ms, 0.50);
  out.p95_ms = nearest_rank(samples_ms, 0.95);
  out.p99_ms = nearest_rank(samples_ms, 0.99);
  double total = 0.0;
  for (const double value : samples_ms) {
    total += value;
  }
  out.mean_ms = total / static_cast<double>(samples_ms.size());
  return out;
}

// Fills `destination` with incompressible-looking pseudorandom bytes. The
// payload content is irrelevant to the core (it never parses video), but a
// deterministic non-trivial pattern keeps the benchmark reproducible and
// exercises the copy paths with real data.
inline void fill_payload(std::span<std::uint8_t> destination,
                         std::uint64_t seed) {
  SplitMix64 rng(seed);
  for (std::size_t offset = 0; offset < destination.size(); offset += 8U) {
    const std::uint64_t word = rng.next();
    const std::size_t chunk = std::min<std::size_t>(8U, destination.size() - offset);
    for (std::size_t index = 0; index < chunk; ++index) {
      destination[offset + index] =
          static_cast<std::uint8_t>((word >> (index * 8U)) & 0xFFU);
    }
  }
}

[[nodiscard]] inline std::string json_escape(const std::string& value) {
  std::string out;
  out.reserve(value.size() + 8U);
  for (const char character : value) {
    switch (character) {
      case '"':
        out += "\\\"";
        break;
      case '\\':
        out += "\\\\";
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
        if (static_cast<unsigned char>(character) < 0x20U) {
          out += '?';
        } else {
          out += character;
        }
        break;
    }
  }
  return out;
}

[[nodiscard]] inline std::string format_double(double value, int digits = 6) {
  char buffer[64];
  std::snprintf(buffer, sizeof(buffer), "%.*f", digits, value);
  return std::string(buffer);
}

}  // namespace deskmate::gate4a
