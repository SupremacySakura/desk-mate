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
  ClipboardReassembler() : handle_(dm_clipboard_reassembler_new()) {}
  ~ClipboardReassembler() { dm_clipboard_reassembler_free(handle_); }
  ClipboardReassembler(const ClipboardReassembler&) = delete;
  ClipboardReassembler& operator=(const ClipboardReassembler&) = delete;

  [[nodiscard]] ClipboardFeedResult feed(const ClipboardSyncChunk& chunk) {
    DmClipboardSyncChunk c{chunk.encoding_version,
                           chunk.flags,
                           chunk.chunk_index,
                           chunk.chunk_total,
                           chunk.transfer_id,
                           chunk.total_utf8_bytes,
                           chunk.content_hash32,
                           cabi_detail::to_slice(chunk.utf8_chunk)};
    ClipboardFeedResult out{};
    auto cb = [](void* ctx, const DmClipboardFeedResult* r) {
      auto* dst = static_cast<ClipboardFeedResult*>(ctx);
      dst->status = static_cast<ClipboardFeedStatus>(r->status);
      dst->transfer_id = r->transfer_id;
      dst->total_utf8_bytes = r->total_utf8_bytes;
      dst->content_hash32 = r->content_hash32;
      if (r->has_text) {
        dst->text = ReassembledClipboardText{r->text_transfer_id,
                                             r->text_content_hash32,
                                             cabi_detail::to_string(r->text)};
      }
    };
    dm_clipboard_reassembler_feed(handle_, &c, &out, cb);
    return out;
  }

  [[nodiscard]] ClipboardFeedResult feed_encoded(
      std::span<const std::uint8_t> body) {
    ClipboardFeedResult out{};
    auto cb = [](void* ctx, const DmClipboardFeedResult* r) {
      auto* dst = static_cast<ClipboardFeedResult*>(ctx);
      dst->status = static_cast<ClipboardFeedStatus>(r->status);
      dst->transfer_id = r->transfer_id;
      dst->total_utf8_bytes = r->total_utf8_bytes;
      dst->content_hash32 = r->content_hash32;
      if (r->has_text) {
        dst->text = ReassembledClipboardText{r->text_transfer_id,
                                             r->text_content_hash32,
                                             cabi_detail::to_string(r->text)};
      }
    };
    dm_clipboard_reassembler_feed_encoded(handle_, cabi_detail::to_slice(body),
                                          &out, cb);
    return out;
  }

  void reset() noexcept { dm_clipboard_reassembler_reset(handle_); }

 private:
  DmClipboardReassembler* handle_{nullptr};
};

[[nodiscard]] inline std::uint32_t fnv1a_32(std::string_view text) noexcept {
  return dm_cabi_clipboard_hash_fnv1a(
      text.empty() ? nullptr : reinterpret_cast<const std::uint8_t*>(text.data()),
      text.size());
}

[[nodiscard]] inline bool is_valid_utf8(std::string_view text) noexcept {
  return dm_cabi_is_valid_utf8(
      text.empty() ? nullptr : reinterpret_cast<const std::uint8_t*>(text.data()),
      text.size());
}

[[nodiscard]] inline Result<std::vector<std::uint8_t>>
encode_clipboard_sync_chunk(const ClipboardSyncChunk& chunk) {
  const DmClipboardSyncChunk c{chunk.encoding_version,
                               chunk.flags,
                               chunk.chunk_index,
                               chunk.chunk_total,
                               chunk.transfer_id,
                               chunk.total_utf8_bytes,
                               chunk.content_hash32,
                               cabi_detail::to_slice(chunk.utf8_chunk)};
  cabi_detail::OwnedBytesGuard out;
  const DmProtoError err = dm_proto_encode_clipboard_sync_chunk(&c, &out.buf);
  if (err.code != 0) {
    return Result<std::vector<std::uint8_t>>::failure(detail::from_c_error(err));
  }
  return Result<std::vector<std::uint8_t>>::success(out.to_vector());
}

[[nodiscard]] inline Result<ClipboardSyncChunk> decode_clipboard_sync_chunk(
    std::span<const std::uint8_t> body) {
  DmClipboardSyncChunk c{};
  cabi_detail::OwnedBytesGuard utf8;
  const DmProtoError err = dm_proto_decode_clipboard_sync_chunk(
      cabi_detail::to_slice(body), &c, &utf8.buf);
  if (err.code != 0) {
    return Result<ClipboardSyncChunk>::failure(detail::from_c_error(err));
  }
  return Result<ClipboardSyncChunk>::success(
      ClipboardSyncChunk{c.encoding_version, c.flags, c.chunk_index,
                         c.chunk_total, c.transfer_id, c.total_utf8_bytes,
                         c.content_hash32, utf8.to_string()});
}

[[nodiscard]] inline Result<std::vector<ClipboardSyncChunk>>
split_clipboard_text(std::string_view utf8, std::uint32_t transfer_id) {
  std::vector<ClipboardSyncChunk> chunks;
  auto cb = [](void* ctx, const DmClipboardSyncChunk* c) {
    auto* vec = static_cast<std::vector<ClipboardSyncChunk>*>(ctx);
    vec->push_back(ClipboardSyncChunk{
        c->encoding_version, c->flags, c->chunk_index, c->chunk_total,
        c->transfer_id, c->total_utf8_bytes, c->content_hash32,
        cabi_detail::to_string(c->utf8_chunk)});
  };
  const DmProtoError err = dm_proto_split_clipboard_text(
      cabi_detail::to_slice(utf8), transfer_id, &chunks, cb);
  if (err.code != 0) {
    return Result<std::vector<ClipboardSyncChunk>>::failure(
        detail::from_c_error(err));
  }
  return Result<std::vector<ClipboardSyncChunk>>::success(std::move(chunks));
}

[[nodiscard]] inline ClipboardSyncChunk make_clipboard_ack_chunk(
    std::uint32_t transfer_id, std::uint32_t total_utf8_bytes,
    std::uint32_t content_hash32) noexcept {
  const DmClipboardSyncChunk c = dm_proto_make_clipboard_ack_chunk(
      transfer_id, total_utf8_bytes, content_hash32);
  return ClipboardSyncChunk{c.encoding_version, c.flags, c.chunk_index,
                            c.chunk_total, c.transfer_id, c.total_utf8_bytes,
                            c.content_hash32, {}};
}

}  // namespace deskmate::protocol
