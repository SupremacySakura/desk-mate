#include "deskmate/lan_video.hpp"

#include <algorithm>
#include <cmath>
#include <cstring>

namespace deskmate::lan {
namespace {

void write_le16(std::uint8_t* p, std::uint16_t v) noexcept {
  p[0] = static_cast<std::uint8_t>(v & 0xffu);
  p[1] = static_cast<std::uint8_t>((v >> 8) & 0xffu);
}

void write_le32(std::uint8_t* p, std::uint32_t v) noexcept {
  for (int i = 0; i < 4; ++i) {
    p[i] = static_cast<std::uint8_t>((v >> (i * 8)) & 0xffu);
  }
}

void write_le64(std::uint8_t* p, std::uint64_t v) noexcept {
  for (int i = 0; i < 8; ++i) {
    p[i] = static_cast<std::uint8_t>((v >> (i * 8)) & 0xffu);
  }
}

std::uint16_t read_le16(const std::uint8_t* p) noexcept {
  return static_cast<std::uint16_t>(p[0]) |
         static_cast<std::uint16_t>(static_cast<std::uint16_t>(p[1]) << 8);
}

std::uint32_t read_le32(const std::uint8_t* p) noexcept {
  std::uint32_t v = 0;
  for (int i = 0; i < 4; ++i) {
    v |= static_cast<std::uint32_t>(p[i]) << (i * 8);
  }
  return v;
}

std::uint64_t read_le64(const std::uint8_t* p) noexcept {
  std::uint64_t v = 0;
  for (int i = 0; i < 8; ++i) {
    v |= static_cast<std::uint64_t>(p[i]) << (i * 8);
  }
  return v;
}

// Wrap-around safe serial number comparison (RFC 1982).
bool seq_is_older(std::uint32_t candidate, std::uint32_t reference) noexcept {
  return static_cast<std::int32_t>(candidate - reference) < 0;
}

bool seq_is_older_or_equal(std::uint32_t candidate,
                           std::uint32_t reference) noexcept {
  return static_cast<std::int32_t>(candidate - reference) <= 0;
}

}  // namespace

std::array<std::uint8_t, kLanVideoShardHeaderSize> encode_shard_header(
    const LanVideoShardHeader& header) noexcept {
  std::array<std::uint8_t, kLanVideoShardHeaderSize> out{};
  out[0] = header.magic[0];
  out[1] = header.magic[1];
  out[2] = header.version;
  out[3] = header.flags;
  write_le32(out.data() + 4, header.session_nonce);
  write_le32(out.data() + 8, header.video_stream_id);
  write_le32(out.data() + 12, header.frame_seq);
  out[16] = header.shard_index;
  out[17] = header.data_shards;
  out[18] = header.parity_shards;
  out[19] = header.key_epoch;
  write_le32(out.data() + 20, header.frame_total_bytes);
  write_le64(out.data() + 24, header.timestamp_us);
  return out;
}

std::array<std::uint8_t, kLanVideoShardHeaderSizeV2> encode_shard_header_v2(
    const LanVideoShardHeader& header) noexcept {
  std::array<std::uint8_t, kLanVideoShardHeaderSizeV2> out{};
  out[0] = header.magic[0];
  out[1] = header.magic[1];
  out[2] = kLanVideoShardVersionV2;
  out[3] = header.flags;
  write_le32(out.data() + 4, header.session_nonce);
  write_le32(out.data() + 8, header.video_stream_id);
  write_le32(out.data() + 12, header.frame_seq);
  out[16] = header.shard_index;
  out[17] = header.data_shards;
  out[18] = header.parity_shards;
  out[19] = header.key_epoch;
  write_le32(out.data() + 20, header.frame_total_bytes);
  write_le64(out.data() + 24, header.timestamp_us);
  out[32] = header.block_index;
  out[33] = header.block_total;
  write_le16(out.data() + 34, header.block_payload_bytes);
  return out;
}

std::optional<LanVideoShardHeader> decode_shard_header(
    std::span<const std::uint8_t> bytes) noexcept {
  if (bytes.size() < kLanVideoShardHeaderSize) {
    return std::nullopt;
  }
  if (bytes[0] != 'D' || bytes[1] != 'V') {
    return std::nullopt;
  }
  const std::uint8_t version = bytes[2];
  if (version != kLanVideoShardVersion && version != kLanVideoShardVersionV2) {
    return std::nullopt;
  }
  if (version == kLanVideoShardVersionV2 &&
      bytes.size() < kLanVideoShardHeaderSizeV2) {
    return std::nullopt;
  }
  if ((bytes[3] & static_cast<std::uint8_t>(~kLanVideoShardValidFlagsMask)) !=
      0) {
    return std::nullopt;
  }

  LanVideoShardHeader hdr;
  hdr.magic = {bytes[0], bytes[1]};
  hdr.version = version;
  hdr.flags = bytes[3];
  hdr.session_nonce = read_le32(bytes.data() + 4);
  hdr.video_stream_id = read_le32(bytes.data() + 8);
  hdr.frame_seq = read_le32(bytes.data() + 12);
  hdr.shard_index = bytes[16];
  hdr.data_shards = bytes[17];
  hdr.parity_shards = bytes[18];
  hdr.key_epoch = bytes[19];
  hdr.frame_total_bytes = read_le32(bytes.data() + 20);
  hdr.timestamp_us = read_le64(bytes.data() + 24);

  if (hdr.session_nonce == 0 || hdr.video_stream_id == 0 ||
      hdr.data_shards == 0 || hdr.parity_shards > kMaxLanParityShards ||
      static_cast<std::size_t>(hdr.data_shards) + hdr.parity_shards >
          kMaxFecTotalShards ||
      hdr.shard_index >=
          static_cast<std::uint16_t>(hdr.data_shards) + hdr.parity_shards ||
      hdr.frame_total_bytes == 0) {
    return std::nullopt;
  }

  if (version == kLanVideoShardVersion) {
    if (hdr.data_shards > kMaxLanDataShards) {
      return std::nullopt;
    }
    hdr.block_index = 0;
    hdr.block_total = 1;
    hdr.block_payload_bytes = 0;
  } else {
    if (hdr.data_shards > kMaxLanV2BlockDataShards) {
      return std::nullopt;
    }
    hdr.block_index = bytes[32];
    hdr.block_total = bytes[33];
    hdr.block_payload_bytes = read_le16(bytes.data() + 34);
    if (hdr.block_total == 0 || hdr.block_total > kMaxLanV2BlocksPerFrame ||
        hdr.block_index >= hdr.block_total || hdr.block_payload_bytes == 0 ||
        hdr.block_payload_bytes > hdr.frame_total_bytes ||
        hdr.block_payload_bytes >
            static_cast<std::uint32_t>(hdr.data_shards) *
                deskmate::protocol::kLanMaxShardPayload) {
      return std::nullopt;
    }
  }

  const bool flag_parity = (hdr.flags & kLanVideoShardFlagFecParity) != 0;
  const bool idx_parity = hdr.shard_index >= hdr.data_shards;
  if (flag_parity != idx_parity) {
    return std::nullopt;
  }
  return hdr;
}

std::array<std::uint8_t, kAeadNonceSize> build_shard_nonce(
    std::uint32_t session_nonce, std::uint8_t key_epoch,
    std::uint32_t frame_seq, std::uint8_t shard_index) noexcept {
  std::array<std::uint8_t, kAeadNonceSize> nonce{};
  const std::uint32_t mixed_nonce =
      session_nonce ^ (static_cast<std::uint32_t>(key_epoch) << 24);
  write_le32(nonce.data() + 0, mixed_nonce);
  write_le32(nonce.data() + 4, frame_seq);
  write_le16(nonce.data() + 8, static_cast<std::uint16_t>(shard_index));
  write_le16(nonce.data() + 10, 0);
  return nonce;
}

std::array<std::uint8_t, kAeadNonceSize> build_shard_nonce_v2(
    std::uint32_t session_nonce, std::uint8_t key_epoch,
    std::uint32_t frame_seq, std::uint8_t block_index,
    std::uint8_t shard_index) noexcept {
  std::array<std::uint8_t, kAeadNonceSize> nonce{};
  const std::uint32_t mixed_nonce =
      session_nonce ^ (static_cast<std::uint32_t>(key_epoch) << 24);
  write_le32(nonce.data() + 0, mixed_nonce);
  write_le32(nonce.data() + 4, frame_seq);
  write_le16(nonce.data() + 8, static_cast<std::uint16_t>(shard_index));
  write_le16(nonce.data() + 10, static_cast<std::uint16_t>(0x8000u | block_index));
  return nonce;
}

// --- LanVideoFragmenter ---

LanVideoFragmenter::LanVideoFragmenter(
    std::array<std::uint8_t, kAeadKeySize> udp_video_key,
    std::uint32_t session_nonce, std::uint32_t video_stream_id,
    std::uint8_t key_epoch, std::size_t max_shard_payload) noexcept
    : key_(udp_video_key),
      session_nonce_(session_nonce),
      video_stream_id_(video_stream_id),
      key_epoch_(key_epoch),
      max_shard_payload_(std::clamp<std::size_t>(
          max_shard_payload, deskmate::protocol::kLanMinShardPayload,
          deskmate::protocol::kLanMaxShardPayload)) {}

LanVideoFragmenter::~LanVideoFragmenter() noexcept {
  secure_zero(key_.data(), key_.size());
}

void LanVideoFragmenter::update_stream(std::uint32_t video_stream_id,
                                       std::uint8_t key_epoch) noexcept {
  video_stream_id_ = video_stream_id;
  key_epoch_ = key_epoch;
}

void LanVideoFragmenter::set_max_shard_payload(
    std::size_t max_shard_payload) noexcept {
  max_shard_payload_ = std::clamp<std::size_t>(
      max_shard_payload, deskmate::protocol::kLanMinShardPayload,
      deskmate::protocol::kLanMaxShardPayload);
}

void LanVideoFragmenter::set_multi_block_enabled(bool enabled) noexcept {
  multi_block_enabled_ = enabled;
}

std::size_t LanVideoFragmenter::max_udp_frame_bytes() const noexcept {
  if (multi_block_enabled_) {
    return static_cast<std::size_t>(kMaxLanV2BlocksPerFrame) *
           static_cast<std::size_t>(kMaxLanV2BlockDataShards) *
           max_shard_payload_;
  }
  return static_cast<std::size_t>(kMaxLanDataShards) * max_shard_payload_;
}

LanFragmentResult LanVideoFragmenter::fragment_and_encrypt(
    std::span<const std::uint8_t> annex_b_frame, std::uint32_t frame_seq,
    std::uint64_t timestamp_us, bool is_keyframe, bool is_recovery_idr,
    std::uint32_t loss_ppm, LanFecMode fec_mode) {
  LanFragmentResult result;
  if (annex_b_frame.empty()) {
    result.status = LanFragmentStatus::EmptyPayload;
    return result;
  }
  if (session_nonce_ == 0 || video_stream_id_ == 0) {
    result.status = LanFragmentStatus::InvalidArgument;
    return result;
  }
  if (annex_b_frame.size() > max_udp_frame_bytes()) {
    result.status = LanFragmentStatus::ExceedsUdpBlockLimit;
    return result;
  }

  const std::uint8_t base_flags =
      static_cast<std::uint8_t>((is_keyframe ? kLanVideoShardFlagKeyFrame : 0) |
                                (is_recovery_idr ? kLanVideoShardFlagRecoveryIdr
                                                 : 0));
  const auto encode_block = [&](std::span<const std::uint8_t> block_bytes,
                                std::uint8_t k, std::uint8_t m,
                                std::uint8_t block_index,
                                std::uint8_t block_total,
                                bool use_v2) -> bool {
    const std::size_t shard_size =
        (k == 1 && m == 0) ? block_bytes.size()
                           : (block_bytes.size() + k - 1u) / k;

    if (data_scratch_.size() < k) {
      data_scratch_.resize(k);
    }
    for (std::uint8_t i = 0; i < k; ++i) {
      auto& buf = data_scratch_[i];
      buf.resize(shard_size);
      const std::size_t offset = static_cast<std::size_t>(i) * shard_size;
      if (offset < block_bytes.size()) {
        const std::size_t copy_len =
            std::min(shard_size, block_bytes.size() - offset);
        std::memcpy(buf.data(), block_bytes.data() + offset, copy_len);
        if (copy_len < shard_size) {
          std::memset(buf.data() + copy_len, 0, shard_size - copy_len);
        }
      } else {
        std::memset(buf.data(), 0, shard_size);
      }
    }

    if (m > 0) {
      if (parity_scratch_.size() < m) {
        parity_scratch_.resize(m);
      }
      data_spans_scratch_.clear();
      data_spans_scratch_.reserve(k);
      for (std::uint8_t i = 0; i < k; ++i) {
        data_spans_scratch_.emplace_back(data_scratch_[i].data(), shard_size);
      }
      parity_spans_scratch_.clear();
      parity_spans_scratch_.reserve(m);
      for (std::uint8_t r = 0; r < m; ++r) {
        parity_scratch_[r].resize(shard_size);
        parity_spans_scratch_.emplace_back(parity_scratch_[r].data(),
                                           shard_size);
      }
      if (!encode_parity(data_spans_scratch_, parity_spans_scratch_,
                         shard_size)) {
        return false;
      }
    }

    const std::size_t total = static_cast<std::size_t>(k) + m;
    const std::size_t hdr_size =
        use_v2 ? kLanVideoShardHeaderSizeV2 : kLanVideoShardHeaderSize;
    for (std::size_t idx = 0; idx < total; ++idx) {
      const bool is_parity = idx >= k;
      LanVideoShardHeader hdr;
      hdr.version = use_v2 ? kLanVideoShardVersionV2 : kLanVideoShardVersion;
      hdr.flags = static_cast<std::uint8_t>(
          base_flags | (is_parity ? kLanVideoShardFlagFecParity : 0));
      hdr.session_nonce = session_nonce_;
      hdr.video_stream_id = video_stream_id_;
      hdr.frame_seq = frame_seq;
      hdr.shard_index = static_cast<std::uint8_t>(idx);
      hdr.data_shards = k;
      hdr.parity_shards = m;
      hdr.key_epoch = key_epoch_;
      hdr.frame_total_bytes = static_cast<std::uint32_t>(annex_b_frame.size());
      hdr.timestamp_us = timestamp_us;
      hdr.block_index = block_index;
      hdr.block_total = block_total;
      hdr.block_payload_bytes =
          use_v2 ? static_cast<std::uint16_t>(block_bytes.size()) : 0;

      std::vector<std::uint8_t> dgram(hdr_size + kLanVideoShardTagSize +
                                      shard_size);
      std::array<std::uint8_t, kAeadNonceSize> nonce{};
      if (use_v2) {
        const auto encoded_hdr = encode_shard_header_v2(hdr);
        std::memcpy(dgram.data(), encoded_hdr.data(), hdr_size);
        nonce = build_shard_nonce_v2(session_nonce_, key_epoch_, frame_seq,
                                     block_index, hdr.shard_index);
      } else {
        const auto encoded_hdr = encode_shard_header(hdr);
        std::memcpy(dgram.data(), encoded_hdr.data(), hdr_size);
        nonce = build_shard_nonce(session_nonce_, key_epoch_, frame_seq,
                                  hdr.shard_index);
      }

      const std::span<const std::uint8_t> aad(dgram.data(), hdr_size);
      const std::span<const std::uint8_t> plain =
          is_parity ? std::span<const std::uint8_t>(
                          parity_scratch_[idx - k].data(), shard_size)
                    : std::span<const std::uint8_t>(data_scratch_[idx].data(),
                                                    shard_size);
      aead_seal(key_, nonce, aad, plain,
                std::span<std::uint8_t>(
                    dgram.data() + hdr_size + kLanVideoShardTagSize, shard_size),
                std::span<std::uint8_t, kLanVideoShardTagSize>(
                    dgram.data() + hdr_size, kLanVideoShardTagSize));
      result.datagrams.push_back(std::move(dgram));
    }
    return true;
  };

  const std::size_t total_k =
      (annex_b_frame.size() + max_shard_payload_ - 1u) / max_shard_payload_;

  if (!multi_block_enabled_) {
    const auto k = static_cast<std::uint8_t>(total_k);
    const std::uint8_t m = LanFecPolicy::compute_parity_shards(
        k, is_keyframe || is_recovery_idr, loss_ppm, fec_mode);
    result.datagrams.reserve(static_cast<std::size_t>(k) + m);
    if (!encode_block(annex_b_frame, k, m, 0, 1, false)) {
      result.status = LanFragmentStatus::InvalidArgument;
      return result;
    }
    result.data_shards = k;
    result.parity_shards = m;
    result.total_data_shards = k;
    result.total_parity_shards = m;
    result.block_count = 1;
  } else {
    const std::size_t block_total =
        (total_k + kMaxLanV2BlockDataShards - 1u) / kMaxLanV2BlockDataShards;
    if (block_total == 0 || block_total > kMaxLanV2BlocksPerFrame) {
      result.status = LanFragmentStatus::ExceedsUdpBlockLimit;
      return result;
    }
    const std::size_t base_k = total_k / block_total;
    const std::size_t rem_k = total_k % block_total;
    std::uint16_t sum_k = 0;
    std::uint16_t sum_m = 0;
    std::size_t approx_total = total_k + (total_k * 2u) / 5u + block_total * 4u;
    result.datagrams.reserve(approx_total);

    std::size_t offset = 0;
    for (std::size_t b = 0; b < block_total; ++b) {
      const auto k_b = static_cast<std::uint8_t>(base_k + (b < rem_k ? 1u : 0u));
      const std::size_t remaining = annex_b_frame.size() - offset;
      const std::size_t block_bytes =
          (b + 1u == block_total)
              ? remaining
              : static_cast<std::size_t>(k_b) * max_shard_payload_;
      const std::uint8_t m_b = LanFecPolicy::compute_parity_shards(
          k_b, is_keyframe || is_recovery_idr, loss_ppm, fec_mode);
      if (!encode_block(annex_b_frame.subspan(offset, block_bytes), k_b, m_b,
                        static_cast<std::uint8_t>(b),
                        static_cast<std::uint8_t>(block_total), true)) {
        result.status = LanFragmentStatus::InvalidArgument;
        return result;
      }
      offset += block_bytes;
      sum_k = static_cast<std::uint16_t>(sum_k + k_b);
      sum_m = static_cast<std::uint16_t>(sum_m + m_b);
    }
    result.total_data_shards = sum_k;
    result.total_parity_shards = sum_m;
    result.block_count = static_cast<std::uint8_t>(block_total);
    result.data_shards =
        static_cast<std::uint8_t>(std::min<std::uint16_t>(sum_k, 255u));
    result.parity_shards =
        static_cast<std::uint8_t>(std::min<std::uint16_t>(sum_m, 255u));
  }

  result.status = LanFragmentStatus::Ok;
  const std::size_t total = result.datagrams.size();
  if (total > kLanPacingShardThreshold) {
    result.pacing_interval_us =
        static_cast<std::uint32_t>(kLanPacingMaxSpreadUs / (total - 1u));
  } else {
    result.pacing_interval_us = 0;
  }
  return result;
}

// --- LanVideoReassembler ---

LanVideoReassembler::LanVideoReassembler(
    std::array<std::uint8_t, kAeadKeySize> udp_video_key,
    std::uint32_t session_nonce, std::uint32_t video_stream_id,
    std::uint8_t key_epoch) noexcept
    : key_(udp_video_key),
      session_nonce_(session_nonce),
      video_stream_id_(video_stream_id),
      key_epoch_(key_epoch) {}

LanVideoReassembler::~LanVideoReassembler() noexcept {
  secure_zero(key_.data(), key_.size());
}

void LanVideoReassembler::reset_stream(std::uint32_t video_stream_id,
                                       std::uint8_t key_epoch) noexcept {
  video_stream_id_ = video_stream_id;
  key_epoch_ = key_epoch;
  for (auto& slot : slots_) {
    slot = FrameSlot{};
  }
  held_frames_.clear();
  pending_ = {};
  next_receipt_ = 0;
  last_retired_seq_.reset();
  tcp_since_last_udp_ = false;
  win_received_shards_ = 0;
  win_expected_shards_ = 0;
  win_fec_recovered_ = 0;
  win_unrecoverable_ = 0;
  has_prev_transit_ = false;
  prev_transit_us_ = 0;
  jitter_ewma_us_ = 0;
  stats_.jitter_us = 0;
}

void LanVideoReassembler::retire(std::uint32_t seq) noexcept {
  if (!last_retired_seq_ || seq_is_older(*last_retired_seq_, seq)) {
    last_retired_seq_ = seq;
  }
}

void LanVideoReassembler::account_shards(std::size_t expected,
                                         std::size_t received) noexcept {
  // Charge both sides of the fraction to the same window, even for frames
  // whose first arrival preceded the last feedback report.
  stats_.expected_shards += expected;
  stats_.received_shards += received;
  win_expected_shards_ += expected;
  win_received_shards_ += received;
}

void LanVideoReassembler::finish_receipt(PendingReceipt& receipt) noexcept {
  if (receipt.blocks.empty()) {
    return;
  }
  account_shards(receipt.total_expected, receipt.total_received);
  if (receipt.recovered) {
    ++win_fec_recovered_;
  }
  receipt = {};
}

bool LanVideoReassembler::maybe_trigger_idr(std::uint64_t now_us) noexcept {
  if (!last_idr_request_us_.has_value() ||
      now_us >= *last_idr_request_us_ + kLanIdrThrottleUs) {
    last_idr_request_us_ = now_us;
    return true;
  }
  return false;
}

void LanVideoReassembler::drop_slot_unrecoverable(FrameSlot& slot,
                                                  std::uint64_t now_us,
                                                  bool& request_idr,
                                                  bool suppress_idr) noexcept {
  if (!slot.active) {
    return;
  }
  retire(slot.frame_seq);
  account_shards(slot.total_expected, slot.total_received);
  ++stats_.unrecoverable_frames;
  ++win_unrecoverable_;
  slot = FrameSlot{};
  if (!suppress_idr && maybe_trigger_idr(now_us)) {
    request_idr = true;
  }
}

bool LanVideoReassembler::has_fresh_older_slot(
    std::uint32_t seq, std::uint64_t now_us) const noexcept {
  if (reorder_grace_us_ == 0) {
    return false;
  }
  for (const auto& slot : slots_) {
    if (!slot.active || !seq_is_older(slot.frame_seq, seq)) {
      continue;
    }
    const std::uint64_t age_us =
        now_us >= slot.first_arrival_us ? now_us - slot.first_arrival_us : 0ULL;
    if (age_us <= reorder_grace_us_) {
      return true;
    }
  }
  return false;
}

bool LanVideoReassembler::has_newer_held_frame(
    std::uint32_t seq) const noexcept {
  for (const auto& hf : held_frames_) {
    if (seq_is_older(seq, hf.frame.frame_seq)) {
      return true;
    }
  }
  return false;
}

void LanVideoReassembler::commit_released_frame(
    std::uint32_t released_seq, bool is_keyframe, std::uint64_t now_us,
    bool& request_idr, std::uint32_t pre_cleared_held) noexcept {
  // A whole lost frame has no slot and no known shard count. A newer
  // authenticated frame commits the gap once released from the reorder hold.
  const std::uint32_t gap = !tcp_since_last_udp_ && last_retired_seq_ &&
                                    seq_is_older(*last_retired_seq_, released_seq)
                                ? released_seq - *last_retired_seq_ - 1U
                                : 0U;
  std::uint32_t missing = gap > pre_cleared_held ? (gap - pre_cleared_held) : 0U;
  tcp_since_last_udp_ = false;
  retire(released_seq);

  const bool suppress_idr = is_keyframe && reorder_grace_us_ > 0;
  for (auto& slot : slots_) {
    if (slot.active && seq_is_older(slot.frame_seq, released_seq)) {
      if (released_seq - slot.frame_seq <= gap) {
        --missing;
      }
      drop_slot_unrecoverable(slot, now_us, request_idr, suppress_idr);
    }
  }
  if (missing != 0) {
    stats_.unrecoverable_frames += missing;
    win_unrecoverable_ += missing;
    if (!is_keyframe && maybe_trigger_idr(now_us)) {
      request_idr = true;
    }
  }
}

void LanVideoReassembler::append_ready_held_frames(
    std::uint64_t now_us, bool force_flush_all,
    std::vector<LanReassembledFrame>& out, bool& request_idr) {
  while (!held_frames_.empty()) {
    const HeldFrame& front = held_frames_.front();
    const bool expired = now_us >= front.held_at_us &&
                         (now_us - front.held_at_us) > reorder_grace_us_;
    if (!force_flush_all && !expired &&
        has_fresh_older_slot(front.frame.frame_seq, now_us)) {
      break;
    }
    LanReassembledFrame hf = std::move(held_frames_.front().frame);
    held_frames_.erase(held_frames_.begin());
    commit_released_frame(hf.frame_seq, hf.is_keyframe, now_us, request_idr);
    out.push_back(std::move(hf));
  }
}

std::vector<LanReassembledFrame> LanVideoReassembler::drain_ready_held_frames(
    std::uint64_t now_us, bool& should_request_idr) {
  std::vector<LanReassembledFrame> out;
  if (held_frames_.empty()) {
    return out;
  }
  append_ready_held_frames(now_us, /*force_flush_all=*/false, out,
                           should_request_idr);
  return out;
}

void LanVideoReassembler::update_jitter(std::uint64_t now_us,
                                        std::uint64_t sender_ts_us) noexcept {
  const std::int64_t transit =
      static_cast<std::int64_t>(now_us) - static_cast<std::int64_t>(sender_ts_us);
  if (has_prev_transit_) {
    const std::int64_t diff = transit - prev_transit_us_;
    const double abs_diff = static_cast<double>(diff < 0 ? -diff : diff);
    jitter_ewma_us_ += (abs_diff - jitter_ewma_us_) / 16.0;
    stats_.jitter_us = static_cast<std::uint32_t>(std::llround(jitter_ewma_us_));
  }
  prev_transit_us_ = transit;
  has_prev_transit_ = true;
}

LanReassembleResult LanVideoReassembler::feed_datagram(
    std::span<const std::uint8_t> datagram, std::uint64_t now_us) {
  LanReassembleResult result;
  if (datagram.size() <= kLanVideoShardHeaderSize + kLanVideoShardTagSize) {
    ++stats_.rejected_shards;
    result.status = LanReassembleStatus::Dropped;
    return result;
  }

  const auto hdr_opt = decode_shard_header(datagram);
  if (!hdr_opt.has_value()) {
    ++stats_.rejected_shards;
    result.status = LanReassembleStatus::Dropped;
    return result;
  }
  const LanVideoShardHeader& hdr = *hdr_opt;
  if (hdr.session_nonce != session_nonce_ ||
      hdr.video_stream_id != video_stream_id_ || hdr.key_epoch != key_epoch_) {
    ++stats_.rejected_shards;
    result.status = LanReassembleStatus::Dropped;
    return result;
  }

  const bool is_v2 = hdr.version == kLanVideoShardVersionV2;
  const std::size_t hdr_size =
      is_v2 ? kLanVideoShardHeaderSizeV2 : kLanVideoShardHeaderSize;
  if (datagram.size() <= hdr_size + kLanVideoShardTagSize) {
    ++stats_.rejected_shards;
    result.status = LanReassembleStatus::Dropped;
    return result;
  }

  const std::size_t block_payload_bytes =
      is_v2 ? static_cast<std::size_t>(hdr.block_payload_bytes)
            : static_cast<std::size_t>(hdr.frame_total_bytes);
  const std::size_t shard_size = datagram.size() - hdr_size - kLanVideoShardTagSize;
  const std::size_t min_expected_shard =
      (block_payload_bytes + hdr.data_shards - 1u) / hdr.data_shards;
  if (shard_size < min_expected_shard ||
      shard_size > deskmate::protocol::kLanMaxShardPayload) {
    ++stats_.rejected_shards;
    result.status = LanReassembleStatus::Dropped;
    return result;
  }

  FrameSlot* target = nullptr;
  for (auto& slot : slots_) {
    if (slot.active && slot.frame_seq == hdr.frame_seq) {
      target = &slot;
      break;
    }
  }
  PendingReceipt* late = nullptr;
  const bool is_held_frame =
      !held_frames_.empty() &&
      std::any_of(held_frames_.begin(), held_frames_.end(),
                  [&](const HeldFrame& hf) {
                    return hf.frame.frame_seq == hdr.frame_seq;
                  });
  if (!target &&
      (is_held_frame ||
       (last_retired_seq_ &&
        seq_is_older_or_equal(hdr.frame_seq, *last_retired_seq_)))) {
    for (auto& receipt : pending_) {
      if (!receipt.blocks.empty() && receipt.frame_seq == hdr.frame_seq &&
          now_us >= receipt.completed_us &&
          now_us - receipt.completed_us <= kMaxLanFrameWaitUs) {
        late = &receipt;
        break;
      }
    }
    if (!late) {
      ++stats_.rejected_shards;
      result.status = LanReassembleStatus::Dropped;
      return result;
    }
  }

  // Verify Poly1305 tag and decrypt payload into reusable scratch buffer
  // before mutating any slot state.
  decrypt_scratch_.resize(shard_size);
  const auto nonce =
      is_v2 ? build_shard_nonce_v2(hdr.session_nonce, hdr.key_epoch,
                                   hdr.frame_seq, hdr.block_index,
                                   hdr.shard_index)
            : build_shard_nonce(hdr.session_nonce, hdr.key_epoch, hdr.frame_seq,
                                hdr.shard_index);
  const std::span<const std::uint8_t> aad = datagram.first(hdr_size);
  const std::span<const std::uint8_t, kLanVideoShardTagSize> tag(
      datagram.data() + hdr_size, kLanVideoShardTagSize);
  const std::span<const std::uint8_t> ct =
      datagram.subspan(hdr_size + kLanVideoShardTagSize);
  if (!aead_open(key_, nonce, aad, ct, tag, decrypt_scratch_)) {
    ++stats_.rejected_shards;
    result.status = LanReassembleStatus::Dropped;
    return result;
  }

  const auto account_accepted = [&]() noexcept {
    ++stats_.accepted_datagrams;
    stats_.accepted_bytes += datagram.size();
    if (hdr.shard_index >= hdr.data_shards) {
      stats_.accepted_fec_bytes += datagram.size();
    } else {
      stats_.accepted_data_bytes += datagram.size();
    }
  };

  // Count a late shard only after authenticating it, checking metadata and
  // deduplicating. It never re-enters the decoder or the jitter estimator.
  if (late) {
    if (late->version != hdr.version ||
        late->frame_total_bytes != hdr.frame_total_bytes ||
        late->timestamp_us != hdr.timestamp_us ||
        late->block_total != hdr.block_total ||
        hdr.block_index >= late->blocks.size()) {
      ++stats_.rejected_shards;
      result.status = LanReassembleStatus::Dropped;
      return result;
    }
    BlockReceipt& br = late->blocks[hdr.block_index];
    if (!br.initialized || br.data_shards != hdr.data_shards ||
        br.parity_shards != hdr.parity_shards ||
        br.block_payload_bytes != block_payload_bytes ||
        br.shard_size != shard_size) {
      ++stats_.rejected_shards;
      result.status = LanReassembleStatus::Dropped;
      return result;
    }
    if (br.present[hdr.shard_index] != 0) {
      ++stats_.duplicate_shards;
      result.status = LanReassembleStatus::Incomplete;
      return result;
    }
    br.present[hdr.shard_index] = 1;
    ++br.received_count;
    ++late->total_received;
    account_accepted();
    if (late->total_received == late->total_expected) {
      finish_receipt(*late);
    }
    result.status = LanReassembleStatus::Incomplete;
    return result;
  }

  if (target) {
    if (target->version != hdr.version ||
        target->frame_total_bytes != hdr.frame_total_bytes ||
        target->timestamp_us != hdr.timestamp_us ||
        target->block_total != hdr.block_total ||
        hdr.block_index >= target->blocks.size()) {
      ++stats_.rejected_shards;
      result.status = LanReassembleStatus::Dropped;
      return result;
    }
  } else {
    for (auto& slot : slots_) {
      if (!slot.active) {
        target = &slot;
        break;
      }
    }
    if (target == nullptr) {
      // Evict the oldest slot if the incoming frame is newer.
      FrameSlot* oldest = &slots_[0];
      for (std::size_t i = 1; i < slots_.size(); ++i) {
        if (seq_is_older(slots_[i].frame_seq, oldest->frame_seq)) {
          oldest = &slots_[i];
        }
      }
      if (seq_is_older(hdr.frame_seq, oldest->frame_seq)) {
        ++stats_.rejected_shards;
        result.status = LanReassembleStatus::Dropped;
        return result;
      }
      drop_slot_unrecoverable(*oldest, now_us, result.should_request_idr);
      target = oldest;
    }

    target->active = true;
    target->frame_seq = hdr.frame_seq;
    target->first_arrival_us = now_us;
    target->timestamp_us = hdr.timestamp_us;
    target->frame_total_bytes = hdr.frame_total_bytes;
    target->version = hdr.version;
    target->block_total = hdr.block_total;
    target->completed_blocks = 0;
    target->total_expected = 0;
    target->total_received = 0;
    target->initialized_block_bytes = 0;
    target->is_keyframe = (hdr.flags & kLanVideoShardFlagKeyFrame) != 0;
    target->is_recovery_idr = (hdr.flags & kLanVideoShardFlagRecoveryIdr) != 0;
    target->any_block_recovered = false;
    target->blocks.clear();
    target->blocks.resize(hdr.block_total);
  }

  BlockState& blk = target->blocks[hdr.block_index];
  if (blk.initialized) {
    if (blk.data_shards != hdr.data_shards ||
        blk.parity_shards != hdr.parity_shards ||
        blk.block_payload_bytes != block_payload_bytes ||
        blk.shard_size != shard_size) {
      ++stats_.rejected_shards;
      result.status = LanReassembleStatus::Dropped;
      return result;
    }
    if (blk.present[hdr.shard_index] != 0) {
      ++stats_.duplicate_shards;
      result.status = LanReassembleStatus::Incomplete;
      return result;
    }
  } else {
    if (target->initialized_block_bytes + block_payload_bytes >
        target->frame_total_bytes) {
      ++stats_.rejected_shards;
      result.status = LanReassembleStatus::Dropped;
      return result;
    }
    const std::size_t total =
        static_cast<std::size_t>(hdr.data_shards) + hdr.parity_shards;
    blk.initialized = true;
    blk.completed = false;
    blk.recovered = false;
    blk.shard_size = shard_size;
    blk.block_payload_bytes = block_payload_bytes;
    blk.data_shards = hdr.data_shards;
    blk.parity_shards = hdr.parity_shards;
    blk.received_count = 0;
    blk.present.assign(total, 0);
    blk.shards.clear();
    blk.shards.resize(total);
    target->initialized_block_bytes += block_payload_bytes;
    target->total_expected += total;
  }

  blk.present[hdr.shard_index] = 1;
  ++blk.received_count;
  ++target->total_received;
  account_accepted();
  update_jitter(now_us, hdr.timestamp_us);

  // If this block is already decoded, only record arrival for loss accounting.
  if (blk.completed) {
    result.status = LanReassembleStatus::Incomplete;
    return result;
  }

  auto& shard_dst = blk.shards[hdr.shard_index];
  shard_dst.resize(shard_size);
  std::memcpy(shard_dst.data(), decrypt_scratch_.data(), shard_size);

  if (blk.received_count < blk.data_shards) {
    result.status = LanReassembleStatus::Incomplete;
    return result;
  }

  // Enough shards received for this block -> decode (fast path if all data
  // shards are present, otherwise small-matrix RS recovery).
  const std::size_t k = blk.data_shards;
  const std::size_t m = blk.parity_shards;
  const std::size_t total = k + m;
  bool present_stack[kMaxFecTotalShards]{};
  bool all_data_present = true;
  for (std::size_t i = 0; i < total; ++i) {
    present_stack[i] = (blk.present[i] != 0);
    if (i < k && !present_stack[i]) {
      all_data_present = false;
    }
  }

  FecDecodeStats dec_stats;
  if (all_data_present) {
    dec_stats.used_fast_path = true;
    dec_stats.recovered_shards = 0;
  } else {
    shard_spans_scratch_.clear();
    shard_spans_scratch_.reserve(total);
    for (std::size_t i = 0; i < total; ++i) {
      if (i < k && !present_stack[i]) {
        blk.shards[i].resize(blk.shard_size);
      }
      if (blk.shards[i].size() == blk.shard_size) {
        shard_spans_scratch_.emplace_back(blk.shards[i].data(), blk.shard_size);
      } else {
        // Placeholder empty-backed span never read by decode_missing when
        // present_mask[i] is false.
        shard_spans_scratch_.emplace_back();
      }
    }
    // decode_missing verifies every shard span has length shard_size, so
    // ensure absent parity spans also have storage only when needed.
    for (std::size_t i = k; i < total; ++i) {
      if (!present_stack[i]) {
        blk.shards[i].resize(blk.shard_size);
        shard_spans_scratch_[i] =
            std::span<std::uint8_t>(blk.shards[i].data(), blk.shard_size);
      }
    }
    if (!decode_missing(shard_spans_scratch_,
                        std::span<const bool>(present_stack, total), k, m,
                        blk.shard_size, &dec_stats)) {
      result.status = LanReassembleStatus::Incomplete;
      return result;
    }
  }

  blk.completed = true;
  blk.recovered = !dec_stats.used_fast_path;
  target->any_block_recovered |= blk.recovered;
  ++target->completed_blocks;

  if (target->completed_blocks < target->block_total) {
    result.status = LanReassembleStatus::Incomplete;
    return result;
  }

  // All blocks decoded: verify block byte totals match frame_total_bytes.
  if (target->initialized_block_bytes != target->frame_total_bytes) {
    drop_slot_unrecoverable(*target, now_us, result.should_request_idr);
    result.status = LanReassembleStatus::Dropped;
    return result;
  }

  LanReassembledFrame frame;
  frame.video_stream_id = video_stream_id_;
  frame.frame_seq = target->frame_seq;
  frame.timestamp_us = target->timestamp_us;
  frame.is_keyframe = target->is_keyframe;
  frame.is_recovery_idr = target->is_recovery_idr;
  frame.recovered_by_fec = target->any_block_recovered;
  frame.payload.resize(target->frame_total_bytes);

  std::size_t out_offset = 0;
  for (const auto& b : target->blocks) {
    std::size_t block_copied = 0;
    for (std::size_t i = 0;
         i < b.data_shards && block_copied < b.block_payload_bytes; ++i) {
      const std::size_t take =
          std::min(b.shard_size, b.block_payload_bytes - block_copied);
      std::memcpy(frame.payload.data() + out_offset + block_copied,
                  b.shards[i].data(), take);
      block_copied += take;
    }
    out_offset += b.block_payload_bytes;
  }

  ++stats_.completed_frames;
  if (!frame.recovered_by_fec) {
    ++stats_.fast_path_frames;
  } else {
    ++stats_.fec_recovered_frames;
  }

  const std::uint32_t completed_seq = target->frame_seq;
  if (target->total_received == target->total_expected) {
    account_shards(target->total_expected, target->total_received);
  } else {
    auto& pending = pending_[next_receipt_];
    next_receipt_ = (next_receipt_ + 1) % pending_.size();
    finish_receipt(pending);
    pending.frame_seq = target->frame_seq;
    pending.timestamp_us = target->timestamp_us;
    pending.frame_total_bytes = target->frame_total_bytes;
    pending.version = target->version;
    pending.block_total = target->block_total;
    pending.total_expected = target->total_expected;
    pending.total_received = target->total_received;
    pending.completed_us = now_us;
    pending.recovered = frame.recovered_by_fec;
    pending.blocks.clear();
    pending.blocks.reserve(target->blocks.size());
    for (auto& b : target->blocks) {
      pending.blocks.push_back(std::move(static_cast<BlockReceipt&>(b)));
    }
  }
  *target = FrameSlot{};

  // Tight-window out-of-order reorder hold: when a non-keyframe completes
  // while an older active incomplete slot is still within reorder_grace_us_,
  // hold it briefly so a late shard or FEC parity for the older frame can
  // complete and both frames are emitted strictly in order.
  if (reorder_grace_us_ > 0 && !frame.is_keyframe &&
      held_frames_.size() < kMaxLanHeldFrames &&
      has_fresh_older_slot(completed_seq, now_us)) {
    auto it = std::lower_bound(
        held_frames_.begin(), held_frames_.end(), completed_seq,
        [](const HeldFrame& hf, std::uint32_t seq) {
          return seq_is_older(hf.frame.frame_seq, seq);
        });
    held_frames_.insert(it, HeldFrame{std::move(frame), now_us});
    result.status = LanReassembleStatus::Incomplete;
    return result;
  }

  std::vector<LanReassembledFrame> emitted;
  if (frame.is_keyframe) {
    // Keyframe starts a fresh GOP: drop any older held frames immediately
    // (zero-HOL preserved for keyframes) and evict older incomplete slots.
    // Track complete held frames cleared inside (*last_retired_seq_, completed_seq)
    // so they are not miscounted as unrecoverable packet loss.
    std::uint32_t cleared_held = 0;
    if (!held_frames_.empty()) {
      const std::optional<std::uint32_t> prev_retired =
          !tcp_since_last_udp_ ? last_retired_seq_ : std::nullopt;
      held_frames_.erase(
          std::remove_if(held_frames_.begin(), held_frames_.end(),
                         [completed_seq, prev_retired,
                          &cleared_held](const HeldFrame& hf) {
                           if (!seq_is_older(hf.frame.frame_seq,
                                             completed_seq)) {
                             return false;
                           }
                           if (prev_retired &&
                               seq_is_older(*prev_retired,
                                            hf.frame.frame_seq)) {
                             ++cleared_held;
                           }
                           return true;
                         }),
          held_frames_.end());
    }
    commit_released_frame(completed_seq, /*is_keyframe=*/true, now_us,
                          result.should_request_idr, cleared_held);
    emitted.push_back(std::move(frame));
    if (!held_frames_.empty()) {
      append_ready_held_frames(now_us, /*force_flush_all=*/false, emitted,
                               result.should_request_idr);
    }
  } else {
    const bool queue_full =
        reorder_grace_us_ > 0 && held_frames_.size() >= kMaxLanHeldFrames;
    // Flush any held frames strictly older than completed_seq first so we
    // never emit out of ascending frame_seq order.
    if (!held_frames_.empty()) {
      while (!held_frames_.empty() &&
             seq_is_older(held_frames_.front().frame.frame_seq,
                          completed_seq)) {
        const bool expired =
            now_us >= held_frames_.front().held_at_us &&
            (now_us - held_frames_.front().held_at_us) > reorder_grace_us_;
        if (!queue_full && !expired &&
            has_fresh_older_slot(held_frames_.front().frame.frame_seq,
                                 now_us)) {
          break;
        }
        LanReassembledFrame hf = std::move(held_frames_.front().frame);
        held_frames_.erase(held_frames_.begin());
        commit_released_frame(hf.frame_seq, hf.is_keyframe, now_us,
                              result.should_request_idr);
        emitted.push_back(std::move(hf));
      }
    }
    commit_released_frame(completed_seq, /*is_keyframe=*/false, now_us,
                          result.should_request_idr);
    emitted.push_back(std::move(frame));
    if (!held_frames_.empty()) {
      append_ready_held_frames(now_us, /*force_flush_all=*/false, emitted,
                               result.should_request_idr);
    }
  }

  result.status = LanReassembleStatus::Completed;
  result.used_fast_path = !emitted.front().recovered_by_fec;
  result.frame = std::move(emitted.front());
  if (emitted.size() > 1) {
    result.extra_frames.reserve(emitted.size() - 1);
    for (std::size_t i = 1; i < emitted.size(); ++i) {
      result.extra_frames.push_back(std::move(emitted[i]));
    }
  }
  return result;
}

bool LanVideoReassembler::expire_stale_frames(
    std::uint64_t now_us, std::uint64_t target_frame_interval_us) noexcept {
  for (auto& receipt : pending_) {
    if (!receipt.blocks.empty() && now_us >= receipt.completed_us &&
        now_us - receipt.completed_us > kMaxLanFrameWaitUs) {
      finish_receipt(receipt);
    }
  }
  const std::uint64_t max_wait =
      target_frame_interval_us == 0
          ? kMaxLanFrameWaitUs
          : std::clamp<std::uint64_t>(3ULL * target_frame_interval_us,
                                      25'000ULL, 35'000ULL);
  bool request_idr = false;
  for (auto& slot : slots_) {
    if (!slot.active) {
      continue;
    }
    const std::uint64_t effective_wait =
        (reorder_grace_us_ > 0 && has_newer_held_frame(slot.frame_seq))
            ? std::min(max_wait, reorder_grace_us_)
            : max_wait;
    if (now_us >= slot.first_arrival_us &&
        (now_us - slot.first_arrival_us) > effective_wait) {
      drop_slot_unrecoverable(slot, now_us, request_idr);
    }
  }
  return request_idr;
}

deskmate::protocol::LanTransportFeedbackMessage
LanVideoReassembler::take_window_feedback(
    std::uint32_t rtt_us, std::uint32_t rx_bitrate_kbps) noexcept {
  deskmate::protocol::LanTransportFeedbackMessage fb;
  fb.version = deskmate::protocol::kLanTransportFeedbackEncodingVersion;
  fb.flags = 0;
  fb.rtt_us = rtt_us;
  fb.jitter_us = stats_.jitter_us;
  if (win_expected_shards_ > 0 &&
      win_received_shards_ < win_expected_shards_) {
    const std::uint64_t lost = win_expected_shards_ - win_received_shards_;
    const std::uint64_t ppm =
        (lost * 1'000'000ULL) / win_expected_shards_;
    fb.loss_ppm = static_cast<std::uint32_t>(
        std::min<std::uint64_t>(ppm, deskmate::protocol::kLanMaxLossPpm));
  } else {
    fb.loss_ppm = 0;
  }
  fb.fec_recovered_frames = win_fec_recovered_;
  fb.unrecoverable_frames = win_unrecoverable_;
  fb.rx_bitrate_kbps = rx_bitrate_kbps;

  win_received_shards_ = 0;
  win_expected_shards_ = 0;
  win_fec_recovered_ = 0;
  win_unrecoverable_ = 0;
  return fb;
}

// --- LanAbrController ---

LanAbrController::LanAbrController(std::uint32_t initial_bitrate_kbps,
                                   std::uint32_t max_bitrate_kbps,
                                   std::uint32_t min_bitrate_kbps) noexcept
    : min_bitrate_kbps_(std::max<std::uint32_t>(1000u, min_bitrate_kbps)),
      max_bitrate_kbps_(std::max(min_bitrate_kbps_, max_bitrate_kbps)),
      target_bitrate_kbps_(
          std::clamp(initial_bitrate_kbps, min_bitrate_kbps_, max_bitrate_kbps_)) {
}

void LanAbrController::set_max_bitrate_kbps(
    std::uint32_t max_bitrate_kbps) noexcept {
  // A 5 Mbps user limit may be below the default 6 Mbps ABR floor. Restore
  // the original floor when that limit is lifted.
  max_bitrate_kbps_ = std::max(1000U, max_bitrate_kbps);
  target_bitrate_kbps_ =
      std::clamp(target_bitrate_kbps_, min_bitrate_kbps(), max_bitrate_kbps_);
}

std::uint32_t LanAbrController::update(
    const deskmate::protocol::LanTransportFeedbackMessage& feedback) noexcept {
  // Older clients may still send empty reports with the last jitter EWMA.
  if (feedback.rx_bitrate_kbps == 0 && feedback.loss_ppm == 0 &&
      feedback.fec_recovered_frames == 0 && feedback.unrecoverable_frames == 0) {
    return target_bitrate_kbps_;
  }
  const bool is_bad = feedback.unrecoverable_frames > 0 ||
                      feedback.loss_ppm > 40'000u ||
                      feedback.jitter_us > 25'000u;
  if (is_bad) {
    ++consecutive_bad_;
    consecutive_good_ = 0;
    if (consecutive_bad_ >= 2u) {
      const std::uint64_t reduced =
          (static_cast<std::uint64_t>(target_bitrate_kbps_) * 17ULL) / 20ULL;
      target_bitrate_kbps_ = std::max<std::uint32_t>(
          min_bitrate_kbps(), static_cast<std::uint32_t>(reduced));
      consecutive_bad_ = 0;
    }
    return target_bitrate_kbps_;
  }

  consecutive_bad_ = 0;
  const bool is_good =
      feedback.unrecoverable_frames == 0 && feedback.loss_ppm < 10'000u;
  if (is_good) {
    ++consecutive_good_;
    if (consecutive_good_ >= 4u) {
      const std::uint32_t step = std::max<std::uint32_t>(
          1u, target_bitrate_kbps_ / 10u);
      const std::uint64_t increased =
          static_cast<std::uint64_t>(target_bitrate_kbps_) + step;
      target_bitrate_kbps_ = static_cast<std::uint32_t>(std::min<std::uint64_t>(
          increased, max_bitrate_kbps_));
      consecutive_good_ = 0;
    }
  } else {
    consecutive_good_ = 0;
  }
  return target_bitrate_kbps_;
}

// --- Independent LAN UDP Audio Channel ('D','A') ---

std::array<std::uint8_t, kLanUdpAudioHeaderSize> encode_audio_datagram_header(
    const LanUdpAudioHeader& header) noexcept {
  std::array<std::uint8_t, kLanUdpAudioHeaderSize> out{};
  out[0] = header.magic[0];
  out[1] = header.magic[1];
  out[2] = header.version;
  out[3] = header.flags;
  out[4] = header.key_epoch;
  out[5] = header.channels;
  write_le16(out.data() + 6, header.reserved);
  write_le32(out.data() + 8, header.sample_rate_hz);
  write_le32(out.data() + 12, header.seq);
  write_le64(out.data() + 16, header.timestamp_us);
  write_le16(out.data() + 24, header.payload_bytes);
  write_le16(out.data() + 26, header.reserved2);
  return out;
}

std::optional<LanUdpAudioHeader> decode_audio_datagram_header(
    std::span<const std::uint8_t> bytes) noexcept {
  if (bytes.size() < kLanUdpAudioHeaderSize) {
    return std::nullopt;
  }
  if (bytes[0] != 'D' || bytes[1] != 'A') {
    return std::nullopt;
  }
  if (bytes[2] != kLanUdpAudioVersion) {
    return std::nullopt;
  }
  if ((bytes[3] & static_cast<std::uint8_t>(~kLanUdpAudioValidFlagsMask)) !=
      0) {
    return std::nullopt;
  }
  const std::uint8_t channels = bytes[5];
  const std::uint16_t reserved = read_le16(bytes.data() + 6);
  const std::uint32_t sample_rate_hz = read_le32(bytes.data() + 8);
  const std::uint16_t payload_bytes = read_le16(bytes.data() + 24);
  const std::uint16_t reserved2 = read_le16(bytes.data() + 26);

  if ((channels != 1U && channels != 2U) || reserved != 0U || reserved2 != 0U) {
    return std::nullopt;
  }
  if (sample_rate_hz < deskmate::protocol::kMinAudioSampleRateHz ||
      sample_rate_hz > deskmate::protocol::kMaxAudioSampleRateHz) {
    return std::nullopt;
  }
  if (payload_bytes == 0U || payload_bytes > kMaxLanUdpAudioPayloadBytes) {
    return std::nullopt;
  }
  const std::size_t frame_stride = static_cast<std::size_t>(channels) * 2U;
  if ((payload_bytes % frame_stride) != 0U) {
    return std::nullopt;
  }

  LanUdpAudioHeader hdr;
  hdr.magic = {bytes[0], bytes[1]};
  hdr.version = bytes[2];
  hdr.flags = bytes[3];
  hdr.key_epoch = bytes[4];
  hdr.channels = channels;
  hdr.reserved = reserved;
  hdr.sample_rate_hz = sample_rate_hz;
  hdr.seq = read_le32(bytes.data() + 12);
  hdr.timestamp_us = read_le64(bytes.data() + 16);
  hdr.payload_bytes = payload_bytes;
  hdr.reserved2 = reserved2;
  return hdr;
}

std::array<std::uint8_t, kAeadNonceSize> build_audio_nonce(
    std::uint32_t session_nonce, std::uint8_t key_epoch, std::uint32_t seq,
    bool is_redundant) noexcept {
  std::array<std::uint8_t, kAeadNonceSize> nonce{};
  write_le32(nonce.data() + 0, session_nonce);
  write_le32(nonce.data() + 4, seq);
  nonce[8] = key_epoch;
  nonce[9] = is_redundant ? 1U : 0U;
  // Strictly disjoint from video v1 (0x0000) and video v2 (0x8000..0x803F).
  write_le16(nonce.data() + 10, 0x4000U);
  return nonce;
}

std::optional<std::vector<std::uint8_t>> encrypt_lan_udp_audio_datagram(
    const std::array<std::uint8_t, kAeadKeySize>& key,
    std::uint32_t session_nonce, std::uint8_t key_epoch, std::uint32_t seq,
    bool is_redundant, std::uint64_t timestamp_us,
    const deskmate::protocol::AudioFrame& frame) {
  if (session_nonce == 0U) {
    return std::nullopt;
  }
  if (frame.codec != deskmate::protocol::AudioCodec::PcmS16Le) {
    return std::nullopt;
  }
  if (frame.channels != 1U && frame.channels != 2U) {
    return std::nullopt;
  }
  if (frame.sample_rate_hz < deskmate::protocol::kMinAudioSampleRateHz ||
      frame.sample_rate_hz > deskmate::protocol::kMaxAudioSampleRateHz) {
    return std::nullopt;
  }
  if ((frame.flags &
       static_cast<std::uint16_t>(~deskmate::protocol::kAudioFlagValidMask)) !=
          0U ||
      (frame.flags & deskmate::protocol::kAudioFlagUplinkMic) != 0U) {
    return std::nullopt;
  }
  if (frame.data.empty() || frame.data.size() > kMaxLanUdpAudioPayloadBytes) {
    return std::nullopt;
  }
  const std::size_t frame_stride =
      static_cast<std::size_t>(frame.channels) * 2U;
  if ((frame.data.size() % frame_stride) != 0U) {
    return std::nullopt;
  }

  LanUdpAudioHeader hdr;
  hdr.version = kLanUdpAudioVersion;
  hdr.flags = is_redundant ? kLanUdpAudioFlagRedundant : 0U;
  hdr.key_epoch = key_epoch;
  hdr.channels = frame.channels;
  hdr.sample_rate_hz = frame.sample_rate_hz;
  hdr.seq = seq;
  hdr.timestamp_us = timestamp_us;
  hdr.payload_bytes = static_cast<std::uint16_t>(frame.data.size());

  const auto encoded_hdr = encode_audio_datagram_header(hdr);
  std::vector<std::uint8_t> dgram(kLanUdpAudioHeaderSize + kLanUdpAudioTagSize +
                                  frame.data.size());
  std::memcpy(dgram.data(), encoded_hdr.data(), kLanUdpAudioHeaderSize);

  const auto nonce =
      build_audio_nonce(session_nonce, key_epoch, seq, is_redundant);
  const std::span<const std::uint8_t> aad(dgram.data(), kLanUdpAudioHeaderSize);
  const std::span<const std::uint8_t> plain(frame.data.data(),
                                            frame.data.size());
  aead_seal(key, nonce, aad, plain,
            std::span<std::uint8_t>(
                dgram.data() + kLanUdpAudioHeaderSize + kLanUdpAudioTagSize,
                frame.data.size()),
            std::span<std::uint8_t, kLanUdpAudioTagSize>(
                dgram.data() + kLanUdpAudioHeaderSize, kLanUdpAudioTagSize));
  return dgram;
}

LanUdpAudioReceiver::LanUdpAudioReceiver(
    std::array<std::uint8_t, kAeadKeySize> udp_key, std::uint32_t session_nonce,
    std::uint8_t key_epoch) noexcept
    : key_(udp_key), session_nonce_(session_nonce), key_epoch_(key_epoch) {}

LanUdpAudioReceiver::~LanUdpAudioReceiver() noexcept {
  secure_zero(key_.data(), key_.size());
}

void LanUdpAudioReceiver::reset(std::uint8_t key_epoch) noexcept {
  key_epoch_ = key_epoch;
  initialized_ = false;
  expected_seq_ = 0;
  pending_.reset();
  pending_seq_ = 0;
  pending_arrival_ns_ = 0;
}

void LanUdpAudioReceiver::maybe_flush_expired_pending(
    std::uint64_t now_ns,
    std::vector<deskmate::protocol::ReceivedAudioFrame>& out) {
  if (!pending_.has_value()) {
    return;
  }
  if (now_ns >= pending_arrival_ns_ &&
      (now_ns - pending_arrival_ns_) > kLanUdpAudioReorderTimeoutNs) {
    out.push_back(std::move(*pending_));
    pending_.reset();
    expected_seq_ = pending_seq_ + 1U;
    ++stats_.emitted_frames;
    ++stats_.timeout_flushes;
  }
}

std::vector<deskmate::protocol::ReceivedAudioFrame>
LanUdpAudioReceiver::feed_datagram(std::span<const std::uint8_t> datagram,
                                   std::uint64_t now_ns) {
  std::vector<deskmate::protocol::ReceivedAudioFrame> out;
  if (datagram.size() < kLanUdpAudioHeaderSize + kLanUdpAudioTagSize) {
    ++stats_.rejected_datagrams;
    return out;
  }
  const auto hdr_opt = decode_audio_datagram_header(datagram);
  if (!hdr_opt.has_value()) {
    ++stats_.rejected_datagrams;
    return out;
  }
  const LanUdpAudioHeader& hdr = *hdr_opt;
  if (hdr.key_epoch != key_epoch_) {
    ++stats_.rejected_datagrams;
    return out;
  }
  const std::size_t expected_size =
      kLanUdpAudioHeaderSize + kLanUdpAudioTagSize + hdr.payload_bytes;
  if (datagram.size() != expected_size) {
    ++stats_.rejected_datagrams;
    return out;
  }

  const bool is_redundant = (hdr.flags & kLanUdpAudioFlagRedundant) != 0U;
  decrypt_scratch_.resize(hdr.payload_bytes);
  const auto nonce =
      build_audio_nonce(session_nonce_, hdr.key_epoch, hdr.seq, is_redundant);
  const std::span<const std::uint8_t> aad =
      datagram.first(kLanUdpAudioHeaderSize);
  const std::span<const std::uint8_t, kLanUdpAudioTagSize> tag(
      datagram.data() + kLanUdpAudioHeaderSize, kLanUdpAudioTagSize);
  const std::span<const std::uint8_t> ct =
      datagram.subspan(kLanUdpAudioHeaderSize + kLanUdpAudioTagSize);
  if (!aead_open(key_, nonce, aad, ct, tag, decrypt_scratch_)) {
    ++stats_.rejected_datagrams;
    return out;
  }

  ++stats_.accepted_datagrams;

  deskmate::protocol::ReceivedAudioFrame received;
  received.header.magic = {'D', 'A'};
  received.header.version = hdr.version;
  received.header.type =
      static_cast<std::uint8_t>(deskmate::protocol::MessageType::Audio);
  received.header.flags = hdr.flags;
  received.header.session_nonce = session_nonce_;
  received.header.video_stream_id = 0;
  received.header.seq = hdr.seq;
  received.header.payload_len = hdr.payload_bytes;
  received.header.timestamp_us = hdr.timestamp_us;
  received.frame.codec = deskmate::protocol::AudioCodec::PcmS16Le;
  received.frame.channels = hdr.channels;
  received.frame.flags = 0;
  received.frame.sample_rate_hz = hdr.sample_rate_hz;
  received.frame.data.assign(decrypt_scratch_.begin(), decrypt_scratch_.end());

  return feed_decoded_frame(hdr.seq, is_redundant, std::move(received), now_ns);
}

std::vector<deskmate::protocol::ReceivedAudioFrame>
LanUdpAudioReceiver::feed_decoded_frame(
    std::uint32_t seq, bool is_redundant,
    deskmate::protocol::ReceivedAudioFrame frame, std::uint64_t now_ns) {
  std::vector<deskmate::protocol::ReceivedAudioFrame> out;
  maybe_flush_expired_pending(now_ns, out);

  if (!initialized_) {
    initialized_ = true;
    expected_seq_ = seq + 1U;
    if (is_redundant) {
      ++stats_.recovered_frames;
    }
    ++stats_.emitted_frames;
    out.push_back(std::move(frame));
    return out;
  }

  if (seq_is_older(seq, expected_seq_)) {
    ++stats_.duplicates_dropped;
    return out;
  }

  if (seq == expected_seq_) {
    if (is_redundant) {
      ++stats_.recovered_frames;
    }
    ++stats_.emitted_frames;
    out.push_back(std::move(frame));
    expected_seq_ = seq + 1U;
    if (pending_.has_value() && pending_seq_ == expected_seq_) {
      out.push_back(std::move(*pending_));
      pending_.reset();
      expected_seq_ = pending_seq_ + 1U;
      ++stats_.emitted_frames;
    }
    return out;
  }

  if (seq == expected_seq_ + 1U) {
    if (pending_.has_value()) {
      ++stats_.duplicates_dropped;
      return out;
    }
    pending_ = std::move(frame);
    pending_seq_ = seq;
    pending_arrival_ns_ = now_ns;
    return out;
  }

  // seq > expected_seq_ + 1: flush any pending frame and fast-forward so
  // burst loss never accumulates audio latency.
  if (pending_.has_value()) {
    out.push_back(std::move(*pending_));
    pending_.reset();
    ++stats_.emitted_frames;
  }
  ++stats_.emitted_frames;
  out.push_back(std::move(frame));
  expected_seq_ = seq + 1U;
  return out;
}

std::vector<deskmate::protocol::ReceivedAudioFrame>
LanUdpAudioReceiver::poll_timeout(std::uint64_t now_ns) {
  std::vector<deskmate::protocol::ReceivedAudioFrame> out;
  maybe_flush_expired_pending(now_ns, out);
  return out;
}

}  // namespace deskmate::lan
