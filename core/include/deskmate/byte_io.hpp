#pragma once

#include <cstddef>
#include <cstdint>
#include <functional>
#include <span>

namespace deskmate::protocol {

enum class IoStatus {
  Ok,
  WouldBlock,
  Closed,
  Error,
};

struct IoResult {
  IoStatus status{IoStatus::Ok};
  std::size_t bytes{};
};

struct WriteCompletion {
  IoStatus status{IoStatus::Ok};
  std::size_t requested_bytes{};
  std::size_t completed_bytes{};
};

class ByteIo {
 public:
  ByteIo() = default;
  ByteIo(const ByteIo&) = delete;
  ByteIo& operator=(const ByteIo&) = delete;
  virtual ~ByteIo() = default;

  [[nodiscard]] virtual IoResult read(std::span<std::uint8_t> destination) = 0;
  [[nodiscard]] virtual IoResult write(std::span<const std::uint8_t> source) = 0;
  // Pure observation hook for asynchronous transports. The returned IoResult
  // keeps the existing write contract unchanged; the callback reports when
  // bytes have actually left the transport (or failed after being accepted).
  // WouldBlock is not a completion and therefore does not invoke the callback.
  [[nodiscard]] virtual IoResult write_with_completion(
      std::span<const std::uint8_t> source,
      std::function<void(WriteCompletion)> on_complete) {
    const auto result = write(source);
    if (result.status != IoStatus::WouldBlock && on_complete) {
      const std::size_t completed = result.bytes;
      const std::size_t requested =
          result.status == IoStatus::Ok ? result.bytes : source.size();
      on_complete(WriteCompletion{result.status, requested, completed});
    }
    return result;
  }
  virtual void cancel() {}
};

}  // namespace deskmate::protocol
