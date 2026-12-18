#pragma once

#include "deskmate/protocol_core.hpp"

#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace deskmate::protocol {

inline constexpr std::uint8_t kClipboardSyncEncodingVersion = 1;
inline constexpr std::uint8_t kClipboardFlagAck = 0x01;
inline constexpr std::uint8_t kClipboardReservedFlagsMask =
    static_cast<std::uint8_t>(~kClipboardFlagAck);
inline constexpr std::size_t kClipboardMaxUtf8Bytes = 65536;
inline constexpr std::size_t kClipboardMaxChunkBytes = 3800;
inline constexpr std::uint8_t kClipboardMaxChunks = 18;
inline constexpr std::size_t kClipboardHeaderSize = 16;

struct ClipboardSyncChunk {
  std::uint8_t encoding_version{kClipboardSyncEncodingVersion};
  std::uint8_t flags{0};
  std::uint8_t chunk_index{0};
  std::uint8_t chunk_total{1};
  std::uint32_t transfer_id{0};
  std::uint32_t total_utf8_bytes{0};
  std::uint32_t content_hash32{0};
  std::string utf8_chunk;

  friend bool operator==(const ClipboardSyncChunk&,
                         const ClipboardSyncChunk&) = default;
};

struct ReassembledClipboardText {
  std::uint32_t transfer_id{};
  std::uint32_t content_hash32{};
  std::string text;

  friend bool operator==(const ReassembledClipboardText&,
                         const ReassembledClipboardText&) = default;
};

enum class ClipboardFeedStatus {
  Incomplete,
  Complete,
  Ack,
  Rejected,
};

struct ClipboardFeedResult {
  ClipboardFeedStatus status{ClipboardFeedStatus::Rejected};
  std::optional<ReassembledClipboardText> text;
  std::uint32_t transfer_id{};
  std::uint32_t total_utf8_bytes{};
  std::uint32_t content_hash32{};
};

class ClipboardReassembler {
 public:
  [[nodiscard]] ClipboardFeedResult feed(const ClipboardSyncChunk& chunk);
  [[nodiscard]] ClipboardFeedResult feed_encoded(
      std::span<const std::uint8_t> body);
  void reset() noexcept;

 private:
  bool active_{false};
  std::uint32_t transfer_id_{0};
  std::uint8_t chunk_total_{0};
  std::uint8_t expected_chunk_index_{0};
  std::uint32_t total_utf8_bytes_{0};
  std::uint32_t content_hash32_{0};
  std::string buffer_;
};

[[nodiscard]] std::uint32_t fnv1a_32(std::string_view text) noexcept;
[[nodiscard]] bool is_valid_utf8(std::string_view text) noexcept;
[[nodiscard]] Result<std::vector<std::uint8_t>> encode_clipboard_sync_chunk(
    const ClipboardSyncChunk& chunk);
[[nodiscard]] Result<ClipboardSyncChunk> decode_clipboard_sync_chunk(
    std::span<const std::uint8_t> body);
[[nodiscard]] Result<std::vector<ClipboardSyncChunk>> split_clipboard_text(
    std::string_view utf8, std::uint32_t transfer_id);
[[nodiscard]] ClipboardSyncChunk make_clipboard_ack_chunk(
    std::uint32_t transfer_id, std::uint32_t total_utf8_bytes,
    std::uint32_t content_hash32) noexcept;

}  // namespace deskmate::protocol
