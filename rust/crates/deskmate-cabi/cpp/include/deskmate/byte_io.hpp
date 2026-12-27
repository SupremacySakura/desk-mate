#pragma once

#include "deskmate_cabi.h"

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

namespace detail {
[[nodiscard]] inline DmByteIoVTable make_byte_io_vtable(ByteIo& io) noexcept {
  DmByteIoVTable vt{};
  vt.ctx = &io;
  vt.read = [](void* ctx, std::uint8_t* dst, std::size_t len) -> DmIoResult {
    const IoResult r = static_cast<ByteIo*>(ctx)->read(
        std::span<std::uint8_t>(dst, len));
    return DmIoResult{static_cast<std::uint8_t>(r.status), r.bytes};
  };
  vt.write = [](void* ctx, const std::uint8_t* src,
                std::size_t len) -> DmIoResult {
    const IoResult r = static_cast<ByteIo*>(ctx)->write(
        std::span<const std::uint8_t>(src, len));
    return DmIoResult{static_cast<std::uint8_t>(r.status), r.bytes};
  };
  vt.cancel = [](void* ctx) { static_cast<ByteIo*>(ctx)->cancel(); };
  return vt;
}
}  // namespace detail

}  // namespace deskmate::protocol
