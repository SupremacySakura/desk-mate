#pragma once

#include "deskmate/lan_crypto.hpp"
#include "deskmate/lan_fec.hpp"
#include "deskmate/protocol.hpp"
#include "deskmate/session_types.hpp"

#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <vector>

namespace deskmate::lan {

inline constexpr std::size_t kLanVideoShardHeaderSize = 32;
inline constexpr std::size_t kLanVideoShardHeaderSizeV2 = 36;
inline constexpr std::size_t kLanVideoShardTagSize = 16;
inline constexpr std::size_t kDefaultLanShardPayload = 1260;
inline constexpr std::size_t kTailscaleLanShardPayload = 1120;
inline constexpr std::uint8_t kMaxLanDataShards = 200;
inline constexpr std::uint8_t kMaxLanParityShards = 55;
inline constexpr std::uint8_t kLanVideoShardVersion = 1;
inline constexpr std::uint8_t kLanVideoShardVersionV2 = 2;
inline constexpr std::uint8_t kMaxLanV2BlockDataShards = 32;
inline constexpr std::uint8_t kMaxLanV2BlocksPerFrame = 64;

inline constexpr std::uint8_t kLanVideoShardFlagKeyFrame = 0x01;
inline constexpr std::uint8_t kLanVideoShardFlagRecoveryIdr = 0x02;
inline constexpr std::uint8_t kLanVideoShardFlagFecParity = 0x04;
inline constexpr std::uint8_t kLanVideoShardValidFlagsMask =
    kLanVideoShardFlagKeyFrame | kLanVideoShardFlagRecoveryIdr |
    kLanVideoShardFlagFecParity;

inline constexpr std::size_t kMaxInFlightLanVideoFrames = 8;
inline constexpr std::uint64_t kMaxLanFrameWaitUs = 30000ULL;
inline constexpr std::uint64_t kDefaultLanReorderGraceUs = 12000ULL;
inline constexpr std::size_t kMaxLanHeldFrames = 3;
inline constexpr std::uint64_t kLanIdrThrottleUs = 250000ULL;
inline constexpr std::uint64_t kLanPacingMaxSpreadUs = 750ULL;
inline constexpr std::size_t kLanPacingShardThreshold = 12;
inline constexpr std::size_t kLanPacingBurstSize = 4;

struct LanVideoShardHeader {
  std::array<std::uint8_t, 2> magic{'D', 'V'};
  std::uint8_t version{kLanVideoShardVersion};
  std::uint8_t flags{0};
  std::uint32_t session_nonce{0};
  std::uint32_t video_stream_id{0};
  std::uint32_t frame_seq{0};
  std::uint8_t shard_index{0};
  std::uint8_t data_shards{0};
  std::uint8_t parity_shards{0};
  std::uint8_t key_epoch{0};
  std::uint32_t frame_total_bytes{0};
  std::uint64_t timestamp_us{0};
  std::uint8_t block_index{0};
  std::uint8_t block_total{1};
  std::uint16_t block_payload_bytes{0};

  friend bool operator==(const LanVideoShardHeader&,
                         const LanVideoShardHeader&) = default;
};

namespace detail {
[[nodiscard]] inline DmLanVideoShardHeader to_c_shard(
    const LanVideoShardHeader& h) noexcept {
  return DmLanVideoShardHeader{{h.magic[0], h.magic[1]}, h.version, h.flags,
                               h.session_nonce, h.video_stream_id, h.frame_seq,
                               h.shard_index, h.data_shards, h.parity_shards,
                               h.key_epoch, h.frame_total_bytes, h.timestamp_us,
                               h.block_index, h.block_total,
                               h.block_payload_bytes};
}
[[nodiscard]] inline LanVideoShardHeader from_c_shard(
    const DmLanVideoShardHeader& h) noexcept {
  return LanVideoShardHeader{{h.magic[0], h.magic[1]}, h.version, h.flags,
                             h.session_nonce, h.video_stream_id, h.frame_seq,
                             h.shard_index, h.data_shards, h.parity_shards,
                             h.key_epoch, h.frame_total_bytes, h.timestamp_us,
                             h.block_index, h.block_total,
                             h.block_payload_bytes};
}
}  // namespace detail

[[nodiscard]] inline std::array<std::uint8_t, kLanVideoShardHeaderSize>
encode_shard_header(const LanVideoShardHeader& header) noexcept {
  std::array<std::uint8_t, kLanVideoShardHeaderSize> out{};
  const DmLanVideoShardHeader c = detail::to_c_shard(header);
  (void)dm_lan_video_encode_shard_header(&c, out.data());
  return out;
}

[[nodiscard]] inline std::array<std::uint8_t, kLanVideoShardHeaderSizeV2>
encode_shard_header_v2(const LanVideoShardHeader& header) noexcept {
  std::array<std::uint8_t, kLanVideoShardHeaderSizeV2> out{};
  const DmLanVideoShardHeader c = detail::to_c_shard(header);
  (void)dm_lan_video_encode_shard_header_v2(&c, out.data());
  return out;
}

[[nodiscard]] inline std::optional<LanVideoShardHeader> decode_shard_header(
    std::span<const std::uint8_t> bytes) noexcept {
  DmLanVideoShardHeader c{};
  if (!dm_lan_video_decode_shard_header(cabi_detail::to_slice(bytes), &c)) {
    return std::nullopt;
  }
  return detail::from_c_shard(c);
}

[[nodiscard]] inline std::array<std::uint8_t, kAeadNonceSize> build_shard_nonce(
    std::uint32_t session_nonce, std::uint8_t key_epoch,
    std::uint32_t frame_seq, std::uint8_t shard_index) noexcept {
  std::array<std::uint8_t, kAeadNonceSize> out{};
  (void)dm_lan_video_build_shard_nonce(session_nonce, key_epoch, frame_seq,
                                       shard_index, out.data());
  return out;
}

[[nodiscard]] inline std::array<std::uint8_t, kAeadNonceSize>
build_shard_nonce_v2(std::uint32_t session_nonce, std::uint8_t key_epoch,
                     std::uint32_t frame_seq, std::uint8_t block_index,
                     std::uint8_t shard_index) noexcept {
  std::array<std::uint8_t, kAeadNonceSize> out{};
  (void)dm_lan_video_build_shard_nonce_v2(session_nonce, key_epoch, frame_seq,
                                          block_index, shard_index, out.data());
  return out;
}

enum class LanFragmentStatus : std::uint8_t {
  Ok = 0,
  EmptyPayload = 1,
  InvalidArgument = 2,
  ExceedsUdpBlockLimit = 3,
};

struct LanFragmentResult {
  LanFragmentStatus status{LanFragmentStatus::Ok};
  std::vector<std::vector<std::uint8_t>> datagrams;
  std::uint32_t pacing_interval_us{0};
  std::uint8_t data_shards{0};
  std::uint8_t parity_shards{0};
  std::uint16_t total_data_shards{0};
  std::uint16_t total_parity_shards{0};
  std::uint8_t block_count{1};
};

class LanVideoFragmenter {
 public:
  LanVideoFragmenter(std::array<std::uint8_t, kAeadKeySize> udp_video_key,
                     std::uint32_t session_nonce, std::uint32_t video_stream_id,
                     std::uint8_t key_epoch = 0,
                     std::size_t max_shard_payload =
                         kDefaultLanShardPayload) noexcept
      : handle_(dm_lan_video_fragmenter_new(udp_video_key.data(), session_nonce,
                                            video_stream_id, key_epoch,
                                            max_shard_payload)) {
    secure_zero(udp_video_key.data(), udp_video_key.size());
  }
  ~LanVideoFragmenter() noexcept { dm_lan_video_fragmenter_free(handle_); }
  LanVideoFragmenter(const LanVideoFragmenter&) = delete;
  LanVideoFragmenter& operator=(const LanVideoFragmenter&) = delete;

  void update_stream(std::uint32_t video_stream_id,
                     std::uint8_t key_epoch) noexcept {
    dm_lan_video_fragmenter_update_stream(handle_, video_stream_id, key_epoch);
  }
  void set_max_shard_payload(std::size_t max_shard_payload) noexcept {
    dm_lan_video_fragmenter_set_max_shard_payload(handle_, max_shard_payload);
  }
  void set_multi_block_enabled(bool enabled) noexcept {
    dm_lan_video_fragmenter_set_multi_block_enabled(handle_, enabled);
  }
  [[nodiscard]] bool multi_block_enabled() const noexcept {
    return dm_lan_video_fragmenter_multi_block_enabled(handle_);
  }
  [[nodiscard]] std::size_t max_udp_frame_bytes() const noexcept {
    return dm_lan_video_fragmenter_max_udp_frame_bytes(handle_);
  }

  [[nodiscard]] LanFragmentResult fragment_and_encrypt(
      std::span<const std::uint8_t> annex_b_frame, std::uint32_t frame_seq,
      std::uint64_t timestamp_us, bool is_keyframe, bool is_recovery_idr,
      std::uint32_t loss_ppm, LanFecMode fec_mode) {
    LanFragmentResult out{};
    DmLanFragmentMeta meta{};
    auto cb = [](void* ctx, DmSlice dg) {
      static_cast<std::vector<std::vector<std::uint8_t>>*>(ctx)->push_back(
          cabi_detail::to_vector(dg));
    };
    const std::uint8_t status = dm_lan_video_fragmenter_fragment_and_encrypt(
        handle_, cabi_detail::to_slice(annex_b_frame), frame_seq, timestamp_us,
        is_keyframe, is_recovery_idr, loss_ppm,
        static_cast<std::uint8_t>(fec_mode), &meta, &out.datagrams, cb);
    out.status = static_cast<LanFragmentStatus>(status);
    out.pacing_interval_us = meta.pacing_interval_us;
    out.data_shards = meta.data_shards;
    out.parity_shards = meta.parity_shards;
    out.total_data_shards = meta.total_data_shards;
    out.total_parity_shards = meta.total_parity_shards;
    out.block_count = meta.block_count;
    return out;
  }

 private:
  DmLanVideoFragmenter* handle_{nullptr};
};

struct LanReassembledFrame {
  std::uint32_t video_stream_id{0};
  std::uint32_t frame_seq{0};
  std::uint64_t timestamp_us{0};
  bool is_keyframe{false};
  bool is_recovery_idr{false};
  bool recovered_by_fec{false};
  std::vector<std::uint8_t> payload;
};

enum class LanReassembleStatus : std::uint8_t {
  Incomplete = 0,
  Completed = 1,
  Dropped = 2,
};

struct LanReassembleResult {
  LanReassembleStatus status{LanReassembleStatus::Dropped};
  std::optional<LanReassembledFrame> frame;
  std::vector<LanReassembledFrame> extra_frames;
  bool should_request_idr{false};
  bool used_fast_path{false};
};

struct LanTransportStats {
  std::uint64_t received_shards{0};
  std::uint64_t expected_shards{0};
  std::uint64_t duplicate_shards{0};
  std::uint64_t rejected_shards{0};
  std::uint64_t accepted_datagrams{0};
  std::uint64_t accepted_bytes{0};
  std::uint64_t accepted_data_bytes{0};
  std::uint64_t accepted_fec_bytes{0};
  std::uint64_t completed_frames{0};
  std::uint64_t fast_path_frames{0};
  std::uint64_t fec_recovered_frames{0};
  std::uint64_t unrecoverable_frames{0};
  std::uint32_t jitter_us{0};
};

class LanVideoReassembler {
 public:
  LanVideoReassembler(std::array<std::uint8_t, kAeadKeySize> udp_video_key,
                      std::uint32_t session_nonce,
                      std::uint32_t video_stream_id,
                      std::uint8_t key_epoch = 0) noexcept
      : handle_(dm_lan_video_reassembler_new(
            udp_video_key.data(), session_nonce, video_stream_id, key_epoch)) {
    secure_zero(udp_video_key.data(), udp_video_key.size());
  }
  ~LanVideoReassembler() noexcept { dm_lan_video_reassembler_free(handle_); }
  LanVideoReassembler(const LanVideoReassembler&) = delete;
  LanVideoReassembler& operator=(const LanVideoReassembler&) = delete;

  void reset_stream(std::uint32_t video_stream_id,
                    std::uint8_t key_epoch) noexcept {
    dm_lan_video_reassembler_reset_stream(handle_, video_stream_id, key_epoch);
  }
  void set_reorder_grace_us(std::uint64_t grace_us) noexcept {
    dm_lan_video_reassembler_set_reorder_grace_us(handle_, grace_us);
  }
  [[nodiscard]] std::uint64_t reorder_grace_us() const noexcept {
    return dm_lan_video_reassembler_reorder_grace_us(handle_);
  }
  void note_tcp_frame() noexcept {
    dm_lan_video_reassembler_note_tcp_frame(handle_);
  }

  [[nodiscard]] LanReassembleResult feed_datagram(
      std::span<const std::uint8_t> datagram, std::uint64_t now_us) {
    LanReassembleResult out{};
    auto cb = [](void* ctx, const DmLanReassembledFrame* f, bool is_extra) {
      auto* dst = static_cast<LanReassembleResult*>(ctx);
      LanReassembledFrame rf{f->video_stream_id, f->frame_seq, f->timestamp_us,
                             f->is_keyframe, f->is_recovery_idr,
                             f->recovered_by_fec,
                             cabi_detail::to_vector(f->payload)};
      if (is_extra) {
        dst->extra_frames.push_back(std::move(rf));
      } else {
        dst->frame = std::move(rf);
      }
    };
    const std::uint8_t status = dm_lan_video_reassembler_feed_datagram(
        handle_, cabi_detail::to_slice(datagram), now_us,
        &out.should_request_idr, &out.used_fast_path, &out, cb);
    out.status = static_cast<LanReassembleStatus>(status);
    return out;
  }

  [[nodiscard]] bool expire_stale_frames(
      std::uint64_t now_us, std::uint64_t target_frame_interval_us) noexcept {
    return dm_lan_video_reassembler_expire_stale_frames(
        handle_, now_us, target_frame_interval_us);
  }

  [[nodiscard]] std::vector<LanReassembledFrame> drain_ready_held_frames(
      std::uint64_t now_us, bool& should_request_idr) {
    std::vector<LanReassembledFrame> out;
    auto cb = [](void* ctx, const DmLanReassembledFrame* f) {
      static_cast<std::vector<LanReassembledFrame>*>(ctx)->push_back(
          LanReassembledFrame{f->video_stream_id, f->frame_seq, f->timestamp_us,
                              f->is_keyframe, f->is_recovery_idr,
                              f->recovered_by_fec,
                              cabi_detail::to_vector(f->payload)});
    };
    dm_lan_video_reassembler_drain_ready_held_frames(
        handle_, now_us, &should_request_idr, &out, cb);
    return out;
  }

  [[nodiscard]] const LanTransportStats& stats() const noexcept {
    const DmLanTransportStats s = dm_lan_video_reassembler_stats(handle_);
    stats_cache_ = LanTransportStats{
        s.received_shards, s.expected_shards, s.duplicate_shards,
        s.rejected_shards, s.accepted_datagrams, s.accepted_bytes,
        s.accepted_data_bytes, s.accepted_fec_bytes, s.completed_frames,
        s.fast_path_frames, s.fec_recovered_frames, s.unrecoverable_frames,
        s.jitter_us};
    return stats_cache_;
  }

  [[nodiscard]] bool has_window_samples() const noexcept {
    return dm_lan_video_reassembler_has_window_samples(handle_);
  }

  [[nodiscard]] deskmate::protocol::LanTransportFeedbackMessage
  take_window_feedback(std::uint32_t rtt_us,
                       std::uint32_t rx_bitrate_kbps) noexcept {
    return deskmate::protocol::detail::from_c_ltf(
        dm_lan_video_reassembler_take_window_feedback(handle_, rtt_us,
                                                      rx_bitrate_kbps));
  }

 private:
  DmLanVideoReassembler* handle_{nullptr};
  mutable LanTransportStats stats_cache_{};
};

class LanAbrController {
 public:
  LanAbrController(std::uint32_t initial_bitrate_kbps,
                   std::uint32_t max_bitrate_kbps,
                   std::uint32_t min_bitrate_kbps = 6000U) noexcept
      : handle_(dm_lan_abr_new(initial_bitrate_kbps, max_bitrate_kbps,
                               min_bitrate_kbps)) {}
  ~LanAbrController() { dm_lan_abr_free(handle_); }
  LanAbrController(const LanAbrController&) = delete;
  LanAbrController& operator=(const LanAbrController&) = delete;

  std::uint32_t update(
      const deskmate::protocol::LanTransportFeedbackMessage& feedback) noexcept {
    const DmLanTransportFeedbackMessage c =
        deskmate::protocol::detail::to_c_ltf(feedback);
    return dm_lan_abr_update(handle_, &c);
  }
  void set_max_bitrate_kbps(std::uint32_t max_bitrate_kbps) noexcept {
    dm_lan_abr_set_max_bitrate_kbps(handle_, max_bitrate_kbps);
  }
  [[nodiscard]] std::uint32_t target_bitrate_kbps() const noexcept {
    return dm_lan_abr_target_bitrate_kbps(handle_);
  }
  [[nodiscard]] std::uint32_t min_bitrate_kbps() const noexcept {
    return dm_lan_abr_min_bitrate_kbps(handle_);
  }
  [[nodiscard]] std::uint32_t max_bitrate_kbps() const noexcept {
    return dm_lan_abr_max_bitrate_kbps(handle_);
  }

 private:
  DmLanAbrController* handle_{nullptr};
};

inline constexpr std::size_t kLanUdpAudioHeaderSize = 28;
inline constexpr std::size_t kLanUdpAudioTagSize = 16;
inline constexpr std::uint8_t kLanUdpAudioVersion = 1;
inline constexpr std::uint8_t kLanUdpAudioFlagRedundant = 0x01;
inline constexpr std::uint8_t kLanUdpAudioValidFlagsMask =
    kLanUdpAudioFlagRedundant;
inline constexpr std::size_t kMaxLanUdpAudioPayloadBytes = 4088;
inline constexpr std::uint64_t kLanUdpAudioRedundancyMaxGapNs = 50000000ULL;
inline constexpr std::uint64_t kLanUdpAudioReorderTimeoutNs = 12000000ULL;

struct LanUdpAudioHeader {
  std::array<std::uint8_t, 2> magic{'D', 'A'};
  std::uint8_t version{kLanUdpAudioVersion};
  std::uint8_t flags{0};
  std::uint8_t key_epoch{0};
  std::uint8_t channels{deskmate::protocol::kDefaultAudioChannels};
  std::uint16_t reserved{0};
  std::uint32_t sample_rate_hz{deskmate::protocol::kDefaultAudioSampleRateHz};
  std::uint32_t seq{0};
  std::uint64_t timestamp_us{0};
  std::uint16_t payload_bytes{0};
  std::uint16_t reserved2{0};

  friend bool operator==(const LanUdpAudioHeader&,
                         const LanUdpAudioHeader&) = default;
};

[[nodiscard]] inline std::array<std::uint8_t, kLanUdpAudioHeaderSize>
encode_audio_datagram_header(const LanUdpAudioHeader& h) noexcept {
  std::array<std::uint8_t, kLanUdpAudioHeaderSize> out{};
  const DmLanUdpAudioHeader c{{h.magic[0], h.magic[1]}, h.version, h.flags,
                              h.key_epoch, h.channels, h.reserved,
                              h.sample_rate_hz, h.seq, h.timestamp_us,
                              h.payload_bytes, h.reserved2};
  (void)dm_lan_audio_encode_header(&c, out.data());
  return out;
}

[[nodiscard]] inline std::optional<LanUdpAudioHeader>
decode_audio_datagram_header(std::span<const std::uint8_t> bytes) noexcept {
  DmLanUdpAudioHeader c{};
  if (!dm_lan_audio_decode_header(cabi_detail::to_slice(bytes), &c)) {
    return std::nullopt;
  }
  return LanUdpAudioHeader{{c.magic[0], c.magic[1]}, c.version, c.flags,
                           c.key_epoch, c.channels, c.reserved,
                           c.sample_rate_hz, c.seq, c.timestamp_us,
                           c.payload_bytes, c.reserved2};
}

[[nodiscard]] inline std::array<std::uint8_t, kAeadNonceSize> build_audio_nonce(
    std::uint32_t session_nonce, std::uint8_t key_epoch, std::uint32_t seq,
    bool is_redundant) noexcept {
  std::array<std::uint8_t, kAeadNonceSize> out{};
  (void)dm_lan_audio_build_nonce(session_nonce, key_epoch, seq, is_redundant,
                                 out.data());
  return out;
}

[[nodiscard]] inline bool is_lan_udp_audio_datagram(
    std::span<const std::uint8_t> datagram) noexcept {
  return dm_lan_audio_is_datagram(cabi_detail::to_slice(datagram));
}

[[nodiscard]] inline std::optional<std::vector<std::uint8_t>>
encrypt_lan_udp_audio_datagram(
    const std::array<std::uint8_t, kAeadKeySize>& key,
    std::uint32_t session_nonce, std::uint8_t key_epoch, std::uint32_t seq,
    bool is_redundant, std::uint64_t timestamp_us,
    const deskmate::protocol::AudioFrame& frame) {
  const DmAudioFrame c = deskmate::protocol::detail::to_c_audio(frame);
  cabi_detail::OwnedBytesGuard out;
  if (!dm_lan_audio_encrypt_datagram(key.data(), session_nonce, key_epoch, seq,
                                     is_redundant, timestamp_us, &c,
                                     &out.buf)) {
    return std::nullopt;
  }
  return out.to_vector();
}

struct LanUdpAudioStats {
  std::uint64_t accepted_datagrams{0};
  std::uint64_t rejected_datagrams{0};
  std::uint64_t emitted_frames{0};
  std::uint64_t duplicates_dropped{0};
  std::uint64_t recovered_frames{0};
  std::uint64_t timeout_flushes{0};
};

class LanUdpAudioReceiver {
 public:
  LanUdpAudioReceiver(std::array<std::uint8_t, kAeadKeySize> udp_key,
                      std::uint32_t session_nonce,
                      std::uint8_t key_epoch = 0) noexcept
      : handle_(dm_lan_audio_receiver_new(udp_key.data(), session_nonce,
                                          key_epoch)) {
    secure_zero(udp_key.data(), udp_key.size());
  }
  ~LanUdpAudioReceiver() noexcept { dm_lan_audio_receiver_free(handle_); }
  LanUdpAudioReceiver(const LanUdpAudioReceiver&) = delete;
  LanUdpAudioReceiver& operator=(const LanUdpAudioReceiver&) = delete;

  void reset(std::uint8_t key_epoch) noexcept {
    dm_lan_audio_receiver_reset(handle_, key_epoch);
  }

  [[nodiscard]] std::vector<deskmate::protocol::ReceivedAudioFrame>
  feed_datagram(std::span<const std::uint8_t> datagram, std::uint64_t now_ns) {
    std::vector<deskmate::protocol::ReceivedAudioFrame> out;
    auto cb = [](void* ctx, const DmReceivedAudioFrame* item) {
      static_cast<std::vector<deskmate::protocol::ReceivedAudioFrame>*>(ctx)
          ->push_back(deskmate::protocol::ReceivedAudioFrame{
              deskmate::protocol::detail::from_c_header(item->header),
              deskmate::protocol::detail::from_c_audio(item->frame)});
    };
    dm_lan_audio_receiver_feed_datagram(handle_, cabi_detail::to_slice(datagram),
                                        now_ns, &out, cb);
    return out;
  }

  [[nodiscard]] std::vector<deskmate::protocol::ReceivedAudioFrame>
  feed_decoded_frame(std::uint32_t seq, bool is_redundant,
                     deskmate::protocol::ReceivedAudioFrame frame,
                     std::uint64_t now_ns) {
    std::vector<deskmate::protocol::ReceivedAudioFrame> out;
    const dm_wire_header hdr =
        deskmate::protocol::detail::to_c_header(frame.header);
    const DmAudioFrame af = deskmate::protocol::detail::to_c_audio(frame.frame);
    auto cb = [](void* ctx, const DmReceivedAudioFrame* item) {
      static_cast<std::vector<deskmate::protocol::ReceivedAudioFrame>*>(ctx)
          ->push_back(deskmate::protocol::ReceivedAudioFrame{
              deskmate::protocol::detail::from_c_header(item->header),
              deskmate::protocol::detail::from_c_audio(item->frame)});
    };
    dm_lan_audio_receiver_feed_decoded_frame(handle_, seq, is_redundant, &hdr,
                                             &af, now_ns, &out, cb);
    return out;
  }

  [[nodiscard]] std::vector<deskmate::protocol::ReceivedAudioFrame>
  poll_timeout(std::uint64_t now_ns) {
    std::vector<deskmate::protocol::ReceivedAudioFrame> out;
    auto cb = [](void* ctx, const DmReceivedAudioFrame* item) {
      static_cast<std::vector<deskmate::protocol::ReceivedAudioFrame>*>(ctx)
          ->push_back(deskmate::protocol::ReceivedAudioFrame{
              deskmate::protocol::detail::from_c_header(item->header),
              deskmate::protocol::detail::from_c_audio(item->frame)});
    };
    dm_lan_audio_receiver_poll_timeout(handle_, now_ns, &out, cb);
    return out;
  }

  [[nodiscard]] const LanUdpAudioStats& stats() const noexcept {
    const DmLanUdpAudioStats s = dm_lan_audio_receiver_stats(handle_);
    stats_cache_ = LanUdpAudioStats{s.accepted_datagrams, s.rejected_datagrams,
                                    s.emitted_frames, s.duplicates_dropped,
                                    s.recovered_frames, s.timeout_flushes};
    return stats_cache_;
  }
  [[nodiscard]] std::uint8_t key_epoch() const noexcept {
    return dm_lan_audio_receiver_key_epoch(handle_);
  }

 private:
  DmLanUdpAudioReceiver* handle_{nullptr};
  mutable LanUdpAudioStats stats_cache_{};
};

}  // namespace deskmate::lan
