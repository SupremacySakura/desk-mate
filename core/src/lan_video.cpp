#include "deskmate/lan_video.hpp"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <memory>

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

std::optional<LanVideoShardHeader> decode_shard_header(
    std::span<const std::uint8_t> bytes) noexcept {
  if (bytes.size() < kLanVideoShardHeaderSize) {
    return std::nullopt;
  }
  if (bytes[0] != 'D' || bytes[1] != 'V' ||
      bytes[2] != kLanVideoShardVersion) {
    return std::nullopt;
  }
  if ((bytes[3] & static_cast<std::uint8_t>(~kLanVideoShardValidFlagsMask)) !=
      0) {
    return std::nullopt;
  }

  LanVideoShardHeader hdr;
  hdr.magic = {bytes[0], bytes[1]};
  hdr.version = bytes[2];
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
      hdr.data_shards == 0 || hdr.data_shards > kMaxLanDataShards ||
      hdr.parity_shards > kMaxLanParityShards ||
      static_cast<std::size_t>(hdr.data_shards) + hdr.parity_shards >
          kMaxFecTotalShards ||
      hdr.shard_index >=
          static_cast<std::uint16_t>(hdr.data_shards) + hdr.parity_shards ||
      hdr.frame_total_bytes == 0) {
    return std::nullopt;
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

std::size_t LanVideoFragmenter::max_udp_frame_bytes() const noexcept {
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

  const std::uint8_t k = static_cast<std::uint8_t>(
      (annex_b_frame.size() + max_shard_payload_ - 1u) / max_shard_payload_);
  const std::uint8_t m = LanFecPolicy::compute_parity_shards(
      k, is_keyframe || is_recovery_idr, loss_ppm, fec_mode);
  const std::size_t shard_size =
      (k == 1 && m == 0)
          ? annex_b_frame.size()
          : (annex_b_frame.size() + k - 1u) / k;

  // Build k equal-sized data shards (zero-padded in last shard if needed).
  std::vector<std::vector<std::uint8_t>> data_bufs(
      k, std::vector<std::uint8_t>(shard_size, 0));
  for (std::uint8_t i = 0; i < k; ++i) {
    const std::size_t offset = static_cast<std::size_t>(i) * shard_size;
    if (offset < annex_b_frame.size()) {
      const std::size_t copy_len =
          std::min(shard_size, annex_b_frame.size() - offset);
      std::memcpy(data_bufs[i].data(), annex_b_frame.data() + offset, copy_len);
    }
  }

  std::vector<std::vector<std::uint8_t>> parity_bufs(
      m, std::vector<std::uint8_t>(shard_size, 0));
  if (m > 0) {
    std::vector<std::span<const std::uint8_t>> data_spans;
    data_spans.reserve(k);
    for (std::uint8_t i = 0; i < k; ++i) {
      data_spans.emplace_back(data_bufs[i]);
    }
    std::vector<std::span<std::uint8_t>> parity_spans;
    parity_spans.reserve(m);
    for (std::uint8_t r = 0; r < m; ++r) {
      parity_spans.emplace_back(parity_bufs[r]);
    }
    if (!encode_parity(data_spans, parity_spans, shard_size)) {
      result.status = LanFragmentStatus::InvalidArgument;
      return result;
    }
  }

  const std::size_t total = static_cast<std::size_t>(k) + m;
  result.datagrams.reserve(total);
  const std::uint8_t base_flags =
      static_cast<std::uint8_t>((is_keyframe ? kLanVideoShardFlagKeyFrame : 0) |
                                (is_recovery_idr ? kLanVideoShardFlagRecoveryIdr
                                                 : 0));

  for (std::size_t idx = 0; idx < total; ++idx) {
    const bool is_parity = idx >= k;
    LanVideoShardHeader hdr;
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

    const auto encoded_hdr = encode_shard_header(hdr);
    const auto nonce = build_shard_nonce(session_nonce_, key_epoch_, frame_seq,
                                         hdr.shard_index);

    std::vector<std::uint8_t> dgram(kLanVideoShardHeaderSize +
                                    kLanVideoShardTagSize + shard_size);
    std::memcpy(dgram.data(), encoded_hdr.data(), kLanVideoShardHeaderSize);

    const std::span<const std::uint8_t> plain =
        is_parity ? std::span<const std::uint8_t>(parity_bufs[idx - k])
                  : std::span<const std::uint8_t>(data_bufs[idx]);
    aead_seal(key_, nonce, encoded_hdr, plain,
              std::span<std::uint8_t>(
                  dgram.data() + kLanVideoShardHeaderSize + kLanVideoShardTagSize,
                  shard_size),
              std::span<std::uint8_t, kLanVideoShardTagSize>(
                  dgram.data() + kLanVideoShardHeaderSize,
                  kLanVideoShardTagSize));
    result.datagrams.push_back(std::move(dgram));
  }

  result.status = LanFragmentStatus::Ok;
  result.data_shards = k;
  result.parity_shards = m;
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
  has_last_completed_seq_ = false;
  last_completed_seq_ = 0;
  has_prev_transit_ = false;
  prev_transit_us_ = 0;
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
                                                  bool& request_idr) noexcept {
  if (!slot.active) {
    return;
  }
  const std::uint64_t total_expected =
      static_cast<std::uint64_t>(slot.data_shards) + slot.parity_shards;
  stats_.expected_shards += total_expected;
  win_expected_shards_ += total_expected;
  ++stats_.unrecoverable_frames;
  ++win_unrecoverable_;
  slot = FrameSlot{};
  if (maybe_trigger_idr(now_us)) {
    request_idr = true;
  }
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
    return result;
  }

  const auto hdr_opt = decode_shard_header(datagram);
  if (!hdr_opt.has_value()) {
    ++stats_.rejected_shards;
    return result;
  }
  const LanVideoShardHeader& hdr = *hdr_opt;
  if (hdr.session_nonce != session_nonce_ ||
      hdr.video_stream_id != video_stream_id_ || hdr.key_epoch != key_epoch_) {
    ++stats_.rejected_shards;
    return result;
  }

  const std::size_t shard_size =
      datagram.size() - kLanVideoShardHeaderSize - kLanVideoShardTagSize;
  const std::size_t min_expected_shard =
      (static_cast<std::size_t>(hdr.frame_total_bytes) + hdr.data_shards - 1u) /
      hdr.data_shards;
  if (shard_size < min_expected_shard ||
      shard_size > deskmate::protocol::kLanMaxShardPayload) {
    ++stats_.rejected_shards;
    return result;
  }

  // Drop shards belonging to already completed or older frames.
  if (has_last_completed_seq_ &&
      seq_is_older_or_equal(hdr.frame_seq, last_completed_seq_)) {
    ++stats_.rejected_shards;
    return result;
  }

  // Verify Poly1305 tag and decrypt payload before mutating any slot state.
  std::vector<std::uint8_t> plain(shard_size);
  const auto nonce = build_shard_nonce(hdr.session_nonce, hdr.key_epoch,
                                       hdr.frame_seq, hdr.shard_index);
  const std::span<const std::uint8_t> aad =
      datagram.first(kLanVideoShardHeaderSize);
  const std::span<const std::uint8_t, kLanVideoShardTagSize> tag(
      datagram.data() + kLanVideoShardHeaderSize, kLanVideoShardTagSize);
  const std::span<const std::uint8_t> ct =
      datagram.subspan(kLanVideoShardHeaderSize + kLanVideoShardTagSize);
  if (!aead_open(key_, nonce, aad, ct, tag, plain)) {
    ++stats_.rejected_shards;
    return result;
  }

  // Locate existing slot or allocate one.
  FrameSlot* target = nullptr;
  for (auto& slot : slots_) {
    if (slot.active && slot.frame_seq == hdr.frame_seq) {
      target = &slot;
      break;
    }
  }

  if (target == nullptr) {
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
        return result;
      }
      drop_slot_unrecoverable(*oldest, now_us, result.should_request_idr);
      target = oldest;
    }

    const std::size_t total =
        static_cast<std::size_t>(hdr.data_shards) + hdr.parity_shards;
    target->active = true;
    target->frame_seq = hdr.frame_seq;
    target->first_arrival_us = now_us;
    target->timestamp_us = hdr.timestamp_us;
    target->frame_total_bytes = hdr.frame_total_bytes;
    target->shard_size = shard_size;
    target->data_shards = hdr.data_shards;
    target->parity_shards = hdr.parity_shards;
    target->is_keyframe = (hdr.flags & kLanVideoShardFlagKeyFrame) != 0;
    target->is_recovery_idr = (hdr.flags & kLanVideoShardFlagRecoveryIdr) != 0;
    target->received_count = 0;
    target->shards.assign(total, std::vector<std::uint8_t>(shard_size, 0));
    target->present.assign(total, false);
  } else {
    // Consistency check against first shard of this frame.
    if (target->data_shards != hdr.data_shards ||
        target->parity_shards != hdr.parity_shards ||
        target->frame_total_bytes != hdr.frame_total_bytes ||
        target->shard_size != shard_size) {
      ++stats_.rejected_shards;
      return result;
    }
    if (target->present[hdr.shard_index]) {
      ++stats_.duplicate_shards;
      result.status = LanReassembleStatus::Incomplete;
      return result;
    }
  }

  target->shards[hdr.shard_index] = std::move(plain);
  target->present[hdr.shard_index] = true;
  ++target->received_count;
  ++stats_.received_shards;
  ++win_received_shards_;
  update_jitter(now_us, hdr.timestamp_us);

  if (target->received_count < target->data_shards) {
    result.status = LanReassembleStatus::Incomplete;
    return result;
  }

  // Enough shards received -> decode (fast path if all data shards present).
  const std::size_t k = target->data_shards;
  const std::size_t m = target->parity_shards;
  std::vector<std::span<std::uint8_t>> shard_spans;
  shard_spans.reserve(k + m);
  for (std::size_t i = 0; i < k + m; ++i) {
    shard_spans.emplace_back(target->shards[i]);
  }
  std::vector<bool> mask_bool = target->present;
  // Convert vector<bool> to contiguous bool array for std::span<const bool>.
  std::vector<std::uint8_t> mask_bytes(k + m, 0);
  std::unique_ptr<bool[]> present_arr(new bool[k + m]);
  for (std::size_t i = 0; i < k + m; ++i) {
    present_arr[i] = mask_bool[i];
  }

  FecDecodeStats dec_stats;
  if (!decode_missing(shard_spans, std::span<const bool>(present_arr.get(), k + m),
                      k, m, target->shard_size, &dec_stats)) {
    result.status = LanReassembleStatus::Incomplete;
    return result;
  }

  LanReassembledFrame frame;
  frame.video_stream_id = video_stream_id_;
  frame.frame_seq = target->frame_seq;
  frame.timestamp_us = target->timestamp_us;
  frame.is_keyframe = target->is_keyframe;
  frame.is_recovery_idr = target->is_recovery_idr;
  frame.recovered_by_fec = !dec_stats.used_fast_path;
  frame.payload.resize(target->frame_total_bytes);

  std::size_t copied = 0;
  for (std::size_t i = 0; i < k && copied < frame.payload.size(); ++i) {
    const std::size_t take =
        std::min(target->shard_size, frame.payload.size() - copied);
    std::memcpy(frame.payload.data() + copied, target->shards[i].data(), take);
    copied += take;
  }

  // Account expected shards for loss rate estimation.
  const std::uint64_t expected_for_frame =
      static_cast<std::uint64_t>(k) + m;
  stats_.expected_shards += expected_for_frame;
  win_expected_shards_ += expected_for_frame;
  ++stats_.completed_frames;
  if (dec_stats.used_fast_path) {
    ++stats_.fast_path_frames;
  } else {
    ++stats_.fec_recovered_frames;
    ++win_fec_recovered_;
  }

  const std::uint32_t completed_seq = target->frame_seq;
  *target = FrameSlot{};
  has_last_completed_seq_ = true;
  last_completed_seq_ = completed_seq;

  // Evict any older incomplete frames (zero head-of-line blocking).
  for (auto& slot : slots_) {
    if (slot.active && seq_is_older(slot.frame_seq, completed_seq)) {
      drop_slot_unrecoverable(slot, now_us, result.should_request_idr);
    }
  }

  result.status = LanReassembleStatus::Completed;
  result.used_fast_path = dec_stats.used_fast_path;
  result.frame = std::move(frame);
  return result;
}

bool LanVideoReassembler::expire_stale_frames(
    std::uint64_t now_us, std::uint64_t target_frame_interval_us) noexcept {
  const std::uint64_t max_wait =
      target_frame_interval_us == 0
          ? kMaxLanFrameWaitUs
          : std::min<std::uint64_t>(kMaxLanFrameWaitUs,
                                    2ULL * target_frame_interval_us);
  bool request_idr = false;
  for (auto& slot : slots_) {
    if (!slot.active) {
      continue;
    }
    if (now_us >= slot.first_arrival_us &&
        (now_us - slot.first_arrival_us) > max_wait) {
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
  max_bitrate_kbps_ = std::max(min_bitrate_kbps_, max_bitrate_kbps);
  target_bitrate_kbps_ =
      std::clamp(target_bitrate_kbps_, min_bitrate_kbps_, max_bitrate_kbps_);
}

std::uint32_t LanAbrController::update(
    const deskmate::protocol::LanTransportFeedbackMessage& feedback) noexcept {
  const bool is_bad = feedback.unrecoverable_frames > 0 ||
                      feedback.loss_ppm > 40'000u ||
                      feedback.jitter_us > 15'000u;
  if (is_bad) {
    ++consecutive_bad_;
    consecutive_good_ = 0;
    if (consecutive_bad_ >= 2u) {
      const std::uint64_t reduced =
          (static_cast<std::uint64_t>(target_bitrate_kbps_) * 3ULL) / 4ULL;
      target_bitrate_kbps_ = std::max<std::uint32_t>(
          min_bitrate_kbps_, static_cast<std::uint32_t>(reduced));
      consecutive_bad_ = 0;
    }
    return target_bitrate_kbps_;
  }

  consecutive_bad_ = 0;
  const bool is_good =
      feedback.unrecoverable_frames == 0 && feedback.loss_ppm < 10'000u;
  if (is_good) {
    ++consecutive_good_;
    if (consecutive_good_ >= 12u) {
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

}  // namespace deskmate::lan
