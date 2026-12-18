#include "deskmate/protocol.hpp"
#include "protocol_wire.hpp"

#include <algorithm>
#include <utility>

namespace deskmate::protocol {

using namespace detail;

namespace {

bool is_valid_clipboard_chunk_shape(const ClipboardSyncChunk& chunk) noexcept {
  if (chunk.encoding_version != kClipboardSyncEncodingVersion) {
    return false;
  }
  if ((chunk.flags & kClipboardReservedFlagsMask) != 0) {
    return false;
  }
  if (chunk.chunk_total == 0 || chunk.chunk_total > kClipboardMaxChunks) {
    return false;
  }
  if (chunk.chunk_index >= chunk.chunk_total) {
    return false;
  }
  if (chunk.total_utf8_bytes == 0 ||
      chunk.total_utf8_bytes > kClipboardMaxUtf8Bytes) {
    return false;
  }
  if ((chunk.flags & kClipboardFlagAck) != 0) {
    return chunk.chunk_index == 0 && chunk.chunk_total == 1 &&
           chunk.utf8_chunk.empty();
  }
  return !chunk.utf8_chunk.empty() &&
         chunk.utf8_chunk.size() <= kClipboardMaxChunkBytes &&
         chunk.utf8_chunk.size() <= chunk.total_utf8_bytes;
}

}  // namespace

std::uint32_t fnv1a_32(std::string_view text) noexcept {
  std::uint32_t hash = 2166136261U;
  for (const char ch : text) {
    hash ^= static_cast<std::uint8_t>(ch);
    hash *= 16777619U;
  }
  return hash;
}

bool is_valid_utf8(std::string_view text) noexcept {
  const std::size_t n = text.size();
  std::size_t i = 0;
  while (i < n) {
    const auto b0 = static_cast<std::uint8_t>(text[i]);
    if (b0 <= 0x7FU) {
      ++i;
      continue;
    }
    if (b0 >= 0xC2U && b0 <= 0xDFU) {
      if (i + 1 >= n) {
        return false;
      }
      const auto b1 = static_cast<std::uint8_t>(text[i + 1]);
      if (b1 < 0x80U || b1 > 0xBFU) {
        return false;
      }
      i += 2;
      continue;
    }
    if (b0 >= 0xE0U && b0 <= 0xEFU) {
      if (i + 2 >= n) {
        return false;
      }
      const auto b1 = static_cast<std::uint8_t>(text[i + 1]);
      const auto b2 = static_cast<std::uint8_t>(text[i + 2]);
      if (b2 < 0x80U || b2 > 0xBFU) {
        return false;
      }
      if (b0 == 0xE0U) {
        if (b1 < 0xA0U || b1 > 0xBFU) {
          return false;
        }
      } else if (b0 == 0xEDU) {
        if (b1 < 0x80U || b1 > 0x9FU) {
          return false;
        }
      } else if (b1 < 0x80U || b1 > 0xBFU) {
        return false;
      }
      i += 3;
      continue;
    }
    if (b0 >= 0xF0U && b0 <= 0xF4U) {
      if (i + 3 >= n) {
        return false;
      }
      const auto b1 = static_cast<std::uint8_t>(text[i + 1]);
      const auto b2 = static_cast<std::uint8_t>(text[i + 2]);
      const auto b3 = static_cast<std::uint8_t>(text[i + 3]);
      if (b2 < 0x80U || b2 > 0xBFU || b3 < 0x80U || b3 > 0xBFU) {
        return false;
      }
      if (b0 == 0xF0U) {
        if (b1 < 0x90U || b1 > 0xBFU) {
          return false;
        }
      } else if (b0 == 0xF4U) {
        if (b1 < 0x80U || b1 > 0x8FU) {
          return false;
        }
      } else if (b1 < 0x80U || b1 > 0xBFU) {
        return false;
      }
      i += 4;
      continue;
    }
    return false;
  }
  return true;
}

Result<std::vector<std::uint8_t>> encode_clipboard_sync_chunk(
    const ClipboardSyncChunk& chunk) {
  if (!is_valid_clipboard_chunk_shape(chunk)) {
    return Result<std::vector<std::uint8_t>>::failure(error(
        ErrorCode::InvalidLocalArgument, ErrorAction::RejectLocalArgument,
        "CLIPBOARD_SYNC chunk header or payload length is invalid"));
  }
  std::vector<std::uint8_t> out;
  out.reserve(kClipboardHeaderSize + chunk.utf8_chunk.size());
  out.push_back(chunk.encoding_version);
  out.push_back(chunk.flags);
  out.push_back(chunk.chunk_index);
  out.push_back(chunk.chunk_total);
  append_u32(out, chunk.transfer_id);
  append_u32(out, chunk.total_utf8_bytes);
  append_u32(out, chunk.content_hash32);
  out.insert(out.end(), chunk.utf8_chunk.begin(), chunk.utf8_chunk.end());
  return Result<std::vector<std::uint8_t>>::success(std::move(out));
}

Result<ClipboardSyncChunk> decode_clipboard_sync_chunk(
    std::span<const std::uint8_t> body) {
  if (body.size() < kClipboardHeaderSize ||
      body.size() > kClipboardHeaderSize + kClipboardMaxChunkBytes) {
    return Result<ClipboardSyncChunk>::failure(error(
        ErrorCode::InvalidControlPayload, ErrorAction::DiscardMessage,
        "CLIPBOARD_SYNC body length out of bounds"));
  }
  ClipboardSyncChunk chunk;
  chunk.encoding_version = body[0];
  chunk.flags = body[1];
  chunk.chunk_index = body[2];
  chunk.chunk_total = body[3];
  chunk.transfer_id = read_u32(body, 4);
  chunk.total_utf8_bytes = read_u32(body, 8);
  chunk.content_hash32 = read_u32(body, 12);
  chunk.utf8_chunk.assign(
      reinterpret_cast<const char*>(body.data() + kClipboardHeaderSize),
      body.size() - kClipboardHeaderSize);
  if (!is_valid_clipboard_chunk_shape(chunk)) {
    return Result<ClipboardSyncChunk>::failure(error(
        ErrorCode::InvalidControlPayload, ErrorAction::DiscardMessage,
        "CLIPBOARD_SYNC body contains invalid header fields or chunk size"));
  }
  return Result<ClipboardSyncChunk>::success(std::move(chunk));
}

Result<std::vector<ClipboardSyncChunk>> split_clipboard_text(
    std::string_view utf8, std::uint32_t transfer_id) {
  if (utf8.empty()) {
    return Result<std::vector<ClipboardSyncChunk>>::failure(error(
        ErrorCode::InvalidLocalArgument, ErrorAction::RejectLocalArgument,
        "CLIPBOARD_SYNC text must not be empty"));
  }
  if (utf8.size() > kClipboardMaxUtf8Bytes) {
    return Result<std::vector<ClipboardSyncChunk>>::failure(error(
        ErrorCode::PayloadTooLarge, ErrorAction::RejectLocalArgument,
        "CLIPBOARD_SYNC text exceeds 65536 bytes"));
  }
  if (!is_valid_utf8(utf8)) {
    return Result<std::vector<ClipboardSyncChunk>>::failure(error(
        ErrorCode::InvalidLocalArgument, ErrorAction::RejectLocalArgument,
        "CLIPBOARD_SYNC text is not valid UTF-8"));
  }
  const std::uint32_t total_bytes = static_cast<std::uint32_t>(utf8.size());
  const std::uint32_t hash = fnv1a_32(utf8);
  const std::size_t chunk_count =
      (utf8.size() + kClipboardMaxChunkBytes - 1U) / kClipboardMaxChunkBytes;
  std::vector<ClipboardSyncChunk> chunks;
  chunks.reserve(chunk_count);
  for (std::size_t i = 0; i < chunk_count; ++i) {
    const std::size_t offset = i * kClipboardMaxChunkBytes;
    const std::size_t len =
        std::min(kClipboardMaxChunkBytes, utf8.size() - offset);
    ClipboardSyncChunk chunk;
    chunk.encoding_version = kClipboardSyncEncodingVersion;
    chunk.flags = 0;
    chunk.chunk_index = static_cast<std::uint8_t>(i);
    chunk.chunk_total = static_cast<std::uint8_t>(chunk_count);
    chunk.transfer_id = transfer_id;
    chunk.total_utf8_bytes = total_bytes;
    chunk.content_hash32 = hash;
    chunk.utf8_chunk.assign(utf8.substr(offset, len));
    chunks.push_back(std::move(chunk));
  }
  return Result<std::vector<ClipboardSyncChunk>>::success(std::move(chunks));
}

ClipboardSyncChunk make_clipboard_ack_chunk(
    std::uint32_t transfer_id, std::uint32_t total_utf8_bytes,
    std::uint32_t content_hash32) noexcept {
  ClipboardSyncChunk chunk;
  chunk.encoding_version = kClipboardSyncEncodingVersion;
  chunk.flags = kClipboardFlagAck;
  chunk.chunk_index = 0;
  chunk.chunk_total = 1;
  chunk.transfer_id = transfer_id;
  chunk.total_utf8_bytes = total_utf8_bytes;
  chunk.content_hash32 = content_hash32;
  return chunk;
}

void ClipboardReassembler::reset() noexcept {
  active_ = false;
  transfer_id_ = 0;
  chunk_total_ = 0;
  expected_chunk_index_ = 0;
  total_utf8_bytes_ = 0;
  content_hash32_ = 0;
  buffer_.clear();
}

ClipboardFeedResult ClipboardReassembler::feed_encoded(
    std::span<const std::uint8_t> body) {
  const auto decoded = decode_clipboard_sync_chunk(body);
  if (!decoded) {
    return ClipboardFeedResult{};
  }
  return feed(decoded.value());
}

ClipboardFeedResult ClipboardReassembler::feed(
    const ClipboardSyncChunk& chunk) {
  if (!is_valid_clipboard_chunk_shape(chunk)) {
    return ClipboardFeedResult{};
  }
  if ((chunk.flags & kClipboardFlagAck) != 0) {
    return ClipboardFeedResult{
        ClipboardFeedStatus::Ack,
        std::nullopt,
        chunk.transfer_id,
        chunk.total_utf8_bytes,
        chunk.content_hash32,
    };
  }
  if (active_ && chunk.transfer_id != transfer_id_) {
    if (chunk.chunk_index != 0) {
      return ClipboardFeedResult{};
    }
    reset();
  }
  if (!active_) {
    if (chunk.chunk_index != 0) {
      return ClipboardFeedResult{};
    }
    active_ = true;
    transfer_id_ = chunk.transfer_id;
    chunk_total_ = chunk.chunk_total;
    expected_chunk_index_ = 0;
    total_utf8_bytes_ = chunk.total_utf8_bytes;
    content_hash32_ = chunk.content_hash32;
    buffer_.clear();
    buffer_.reserve(chunk.total_utf8_bytes);
  }
  if (chunk.chunk_total != chunk_total_ ||
      chunk.total_utf8_bytes != total_utf8_bytes_ ||
      chunk.content_hash32 != content_hash32_ ||
      chunk.chunk_index != expected_chunk_index_) {
    reset();
    return ClipboardFeedResult{};
  }
  const std::size_t new_size = buffer_.size() + chunk.utf8_chunk.size();
  const bool is_last_chunk = (chunk.chunk_index + 1U) == chunk_total_;
  if (new_size > total_utf8_bytes_ ||
      (!is_last_chunk && new_size >= total_utf8_bytes_) ||
      (is_last_chunk && new_size != total_utf8_bytes_)) {
    reset();
    return ClipboardFeedResult{};
  }
  buffer_.append(chunk.utf8_chunk);
  ++expected_chunk_index_;

  if (!is_last_chunk) {
    return ClipboardFeedResult{
        ClipboardFeedStatus::Incomplete,
        std::nullopt,
        transfer_id_,
        total_utf8_bytes_,
        content_hash32_,
    };
  }

  std::string completed = std::move(buffer_);
  const std::uint32_t tid = transfer_id_;
  const std::uint32_t total_bytes = total_utf8_bytes_;
  const std::uint32_t expected_hash = content_hash32_;
  reset();

  if (completed.size() != total_bytes ||
      fnv1a_32(completed) != expected_hash ||
      !is_valid_utf8(completed)) {
    return ClipboardFeedResult{};
  }
  return ClipboardFeedResult{
      ClipboardFeedStatus::Complete,
      ReassembledClipboardText{tid, expected_hash, std::move(completed)},
      tid,
      total_bytes,
      expected_hash,
  };
}

}  // namespace deskmate::protocol
