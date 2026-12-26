#pragma once

#include "deskmate/lan_crypto.hpp"
#include "deskmate/lan_fec.hpp"
#include "deskmate/protocol.hpp"
#include "deskmate/session_types.hpp"

#include <algorithm>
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
// Wi-Fi/PPPoE/VLAN MTU-safe:
// 1260 + 36 (v2 header) + 16 (tag) + 8 (UDP) + 20 (IPv4) = 1340 B.
inline constexpr std::size_t kDefaultLanShardPayload = 1260;
// Safe payload for WireGuard/Tailscale 1280 B MTU:
// 1120 + 36 (v2 header) + 16 (tag) + 8 (UDP) + 20 (IPv4) = 1200 B < 1280 B.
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
inline constexpr std::uint64_t kMaxLanFrameWaitUs = 30'000ULL;
inline constexpr std::uint64_t kDefaultLanReorderGraceUs = 12'000ULL;
inline constexpr std::size_t kMaxLanHeldFrames = 3;
inline constexpr std::uint64_t kLanIdrThrottleUs = 250'000ULL;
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
  // v2 multi-block fields (ignored in v1 32-byte wire header):
  std::uint8_t block_index{0};
  std::uint8_t block_total{1};
  std::uint16_t block_payload_bytes{0};

  friend bool operator==(const LanVideoShardHeader&,
                         const LanVideoShardHeader&) = default;
};

[[nodiscard]] std::array<std::uint8_t, kLanVideoShardHeaderSize>
encode_shard_header(const LanVideoShardHeader& header) noexcept;

[[nodiscard]] std::array<std::uint8_t, kLanVideoShardHeaderSizeV2>
encode_shard_header_v2(const LanVideoShardHeader& header) noexcept;

// Decodes both v1 (32-byte) and v2 (36-byte) shard headers.
[[nodiscard]] std::optional<LanVideoShardHeader> decode_shard_header(
    std::span<const std::uint8_t> bytes) noexcept;

[[nodiscard]] std::array<std::uint8_t, kAeadNonceSize> build_shard_nonce(
    std::uint32_t session_nonce, std::uint8_t key_epoch,
    std::uint32_t frame_seq, std::uint8_t shard_index) noexcept;

// v2 nonce encodes (0x8000 | block_index) into bytes [10..11] so nonces are
// unique per (frame_seq, block_index, shard_index) and disjoint from v1.
[[nodiscard]] std::array<std::uint8_t, kAeadNonceSize> build_shard_nonce_v2(
    std::uint32_t session_nonce, std::uint8_t key_epoch,
    std::uint32_t frame_seq, std::uint8_t block_index,
    std::uint8_t shard_index) noexcept;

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
                         kDefaultLanShardPayload) noexcept;
  ~LanVideoFragmenter() noexcept;

  void update_stream(std::uint32_t video_stream_id,
                     std::uint8_t key_epoch) noexcept;
  void set_max_shard_payload(std::size_t max_shard_payload) noexcept;
  void set_multi_block_enabled(bool enabled) noexcept;
  [[nodiscard]] bool multi_block_enabled() const noexcept {
    return multi_block_enabled_;
  }
  [[nodiscard]] std::size_t max_udp_frame_bytes() const noexcept;

  [[nodiscard]] LanFragmentResult fragment_and_encrypt(
      std::span<const std::uint8_t> annex_b_frame, std::uint32_t frame_seq,
      std::uint64_t timestamp_us, bool is_keyframe, bool is_recovery_idr,
      std::uint32_t loss_ppm, LanFecMode fec_mode);

 private:
  std::array<std::uint8_t, kAeadKeySize> key_{};
  std::uint32_t session_nonce_{0};
  std::uint32_t video_stream_id_{0};
  std::uint8_t key_epoch_{0};
  std::size_t max_shard_payload_{kDefaultLanShardPayload};
  bool multi_block_enabled_{false};

  // Reusable scratch buffers to minimize hot-path heap allocations.
  std::vector<std::vector<std::uint8_t>> data_scratch_;
  std::vector<std::vector<std::uint8_t>> parity_scratch_;
  std::vector<std::span<const std::uint8_t>> data_spans_scratch_;
  std::vector<std::span<std::uint8_t>> parity_spans_scratch_;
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
  // Additional frames released in ascending frame_seq order when completing
  // an older frame (or a keyframe) unblocks held out-of-order frames.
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
                      std::uint8_t key_epoch = 0) noexcept;
  ~LanVideoReassembler() noexcept;

  void reset_stream(std::uint32_t video_stream_id,
                    std::uint8_t key_epoch) noexcept;

  // Tight-window out-of-order reorder grace in microseconds (0 = legacy
  // immediate zero-HOL eviction; e.g. kDefaultLanReorderGraceUs = 12ms for
  // real Wi-Fi/LAN sessions).
  void set_reorder_grace_us(std::uint64_t grace_us) noexcept {
    reorder_grace_us_ = grace_us;
  }
  [[nodiscard]] std::uint64_t reorder_grace_us() const noexcept {
    return reorder_grace_us_;
  }

  // Older senders also consumed UDP sequence numbers for TCP fallback.
  // Keep replay protection, but don't infer a missing frame across that cut.
  void note_tcp_frame() noexcept { tcp_since_last_udp_ = true; }

  [[nodiscard]] LanReassembleResult feed_datagram(
      std::span<const std::uint8_t> datagram, std::uint64_t now_us);

  // Expires incomplete frames older than clamp(3 * target_frame_interval_us, 25ms, 35ms),
  // or kMaxLanFrameWaitUs when target_frame_interval_us is 0. When newer frames
  // are held in the reorder window, blocking older slots expire after
  // reorder_grace_us_ so held frames never stall past the grace window.
  // Returns true if an IDR request should be sent (throttled to 250ms).
  [[nodiscard]] bool expire_stale_frames(
      std::uint64_t now_us, std::uint64_t target_frame_interval_us) noexcept;

  // Releases any held out-of-order frames that are no longer blocked by a fresh
  // older incomplete slot (or have waited longer than reorder_grace_us_), in
  // ascending frame_seq order. Call right after expire_stale_frames().
  [[nodiscard]] std::vector<LanReassembledFrame> drain_ready_held_frames(
      std::uint64_t now_us, bool& should_request_idr);

  [[nodiscard]] const LanTransportStats& stats() const noexcept {
    return stats_;
  }

  [[nodiscard]] bool has_window_samples() const noexcept {
    return win_expected_shards_ != 0 || win_unrecoverable_ != 0;
  }

  // Builds a 250ms window LanTransportFeedbackMessage and resets window counters.
  [[nodiscard]] deskmate::protocol::LanTransportFeedbackMessage
  take_window_feedback(std::uint32_t rtt_us,
                       std::uint32_t rx_bitrate_kbps) noexcept;

 private:
  // Retain only per-block receipt masks after immediate delivery. Late parity
  // (or original data after FEC) can still arrive before the loss sample closes.
  struct BlockReceipt {
    std::size_t shard_size{0};
    std::size_t block_payload_bytes{0};
    std::uint8_t data_shards{0};
    std::uint8_t parity_shards{0};
    std::uint16_t received_count{0};
    bool initialized{false};
    std::vector<std::uint8_t> present;
  };

  struct BlockState : BlockReceipt {
    bool completed{false};
    bool recovered{false};
    std::vector<std::vector<std::uint8_t>> shards;
  };

  struct FrameReceipt {
    std::uint32_t frame_seq{0};
    std::uint64_t timestamp_us{0};
    std::uint32_t frame_total_bytes{0};
    std::uint8_t version{kLanVideoShardVersion};
    std::uint8_t block_total{1};
    std::size_t total_expected{0};
    std::size_t total_received{0};
    std::vector<BlockReceipt> blocks;
  };

  struct FrameSlot {
    bool active{false};
    std::uint32_t frame_seq{0};
    std::uint64_t timestamp_us{0};
    std::uint32_t frame_total_bytes{0};
    std::uint8_t version{kLanVideoShardVersion};
    std::uint8_t block_total{1};
    std::uint8_t completed_blocks{0};
    std::size_t total_expected{0};
    std::size_t total_received{0};
    std::size_t initialized_block_bytes{0};
    std::uint64_t first_arrival_us{0};
    bool is_keyframe{false};
    bool is_recovery_idr{false};
    bool any_block_recovered{false};
    std::vector<BlockState> blocks;
  };

  struct PendingReceipt : FrameReceipt {
    std::uint64_t completed_us{0};
    bool recovered{false};
  };

  struct HeldFrame {
    LanReassembledFrame frame;
    std::uint64_t held_at_us{0};
  };

  void retire(std::uint32_t seq) noexcept;
  void account_shards(std::size_t expected, std::size_t received) noexcept;
  void finish_receipt(PendingReceipt& receipt) noexcept;
  bool maybe_trigger_idr(std::uint64_t now_us) noexcept;
  void drop_slot_unrecoverable(FrameSlot& slot, std::uint64_t now_us,
                               bool& request_idr,
                               bool suppress_idr = false) noexcept;
  [[nodiscard]] bool has_fresh_older_slot(std::uint32_t seq,
                                          std::uint64_t now_us) const noexcept;
  [[nodiscard]] bool has_newer_held_frame(std::uint32_t seq) const noexcept;
  void commit_released_frame(std::uint32_t released_seq, bool is_keyframe,
                             std::uint64_t now_us, bool& request_idr,
                             std::uint32_t pre_cleared_held = 0) noexcept;
  void append_ready_held_frames(std::uint64_t now_us, bool force_flush_all,
                                std::vector<LanReassembledFrame>& out,
                                bool& request_idr);
  void update_jitter(std::uint64_t now_us, std::uint64_t sender_ts_us) noexcept;

  std::array<std::uint8_t, kAeadKeySize> key_{};
  std::uint32_t session_nonce_{0};
  std::uint32_t video_stream_id_{0};
  std::uint8_t key_epoch_{0};
  std::uint64_t reorder_grace_us_{0};

  std::array<FrameSlot, kMaxInFlightLanVideoFrames> slots_{};
  std::vector<HeldFrame> held_frames_;
  std::optional<std::uint32_t> last_retired_seq_;
  bool tcp_since_last_udp_{false};
  // 16 receipts cover over twice the 25ms grace at 240 fps. Never retain
  // frame payloads or consume one of the reassembly slots for accounting.
  std::array<PendingReceipt, 16> pending_{};
  std::size_t next_receipt_{0};
  std::optional<std::uint64_t> last_idr_request_us_;

  bool has_prev_transit_{false};
  std::int64_t prev_transit_us_{0};
  double jitter_ewma_us_{0.0};

  // Reusable hot-path scratch buffers to avoid per-datagram allocations.
  std::vector<std::uint8_t> decrypt_scratch_;
  std::vector<std::span<std::uint8_t>> shard_spans_scratch_;

  LanTransportStats stats_{};
  // Per-250ms window counters for feedback generation:
  std::uint64_t win_received_shards_{0};
  std::uint64_t win_expected_shards_{0};
  std::uint32_t win_fec_recovered_{0};
  std::uint32_t win_unrecoverable_{0};
};

// AIMD Adaptive Bitrate Controller fed every 250ms with LanTransportFeedback.
class LanAbrController {
 public:
  LanAbrController(std::uint32_t initial_bitrate_kbps,
                   std::uint32_t max_bitrate_kbps,
                   std::uint32_t min_bitrate_kbps = 6000U) noexcept;

  std::uint32_t update(
      const deskmate::protocol::LanTransportFeedbackMessage& feedback) noexcept;

  void set_max_bitrate_kbps(std::uint32_t max_bitrate_kbps) noexcept;
  [[nodiscard]] std::uint32_t target_bitrate_kbps() const noexcept {
    return target_bitrate_kbps_;
  }
  [[nodiscard]] std::uint32_t min_bitrate_kbps() const noexcept {
    return std::min(min_bitrate_kbps_, max_bitrate_kbps_);
  }
  [[nodiscard]] std::uint32_t max_bitrate_kbps() const noexcept {
    return max_bitrate_kbps_;
  }

 private:
  std::uint32_t min_bitrate_kbps_;
  std::uint32_t max_bitrate_kbps_;
  std::uint32_t target_bitrate_kbps_;
  std::uint32_t consecutive_bad_{0};
  std::uint32_t consecutive_good_{0};
};

// --- Independent LAN UDP Audio Channel ('D','A' wire format) ---
// Header = 28 bytes (explicit LE, full header passed as AEAD AAD).
// + 960 B (5ms 48kHz stereo S16LE PCM) + 16 B Poly1305 tag = 1004 B total,
// strictly below both Wi-Fi (1260 B) and Tailscale (1120 B) shard payload limits.
inline constexpr std::size_t kLanUdpAudioHeaderSize = 28;
inline constexpr std::size_t kLanUdpAudioTagSize = 16;
inline constexpr std::uint8_t kLanUdpAudioVersion = 1;
inline constexpr std::uint8_t kLanUdpAudioFlagRedundant = 0x01;
inline constexpr std::uint8_t kLanUdpAudioValidFlagsMask =
    kLanUdpAudioFlagRedundant;
inline constexpr std::size_t kMaxLanUdpAudioPayloadBytes = 4088;
inline constexpr std::uint64_t kLanUdpAudioRedundancyMaxGapNs = 50'000'000ULL;
inline constexpr std::uint64_t kLanUdpAudioReorderTimeoutNs = 12'000'000ULL;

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

[[nodiscard]] std::array<std::uint8_t, kLanUdpAudioHeaderSize>
encode_audio_datagram_header(const LanUdpAudioHeader& header) noexcept;

[[nodiscard]] std::optional<LanUdpAudioHeader> decode_audio_datagram_header(
    std::span<const std::uint8_t> bytes) noexcept;

// Disjoint nonce domain from video shards: bytes [10..11] == 0x4000
// (video v1 uses 0x0000; video v2 uses 0x8000..0x803F).
// Also encodes session_nonce, seq, key_epoch, and is_redundant injectively so
// primary and redundant copies of the same seq always have distinct nonces.
[[nodiscard]] std::array<std::uint8_t, kAeadNonceSize> build_audio_nonce(
    std::uint32_t session_nonce, std::uint8_t key_epoch, std::uint32_t seq,
    bool is_redundant) noexcept;

[[nodiscard]] inline bool is_lan_udp_audio_datagram(
    std::span<const std::uint8_t> datagram) noexcept {
  return datagram.size() >= kLanUdpAudioHeaderSize + kLanUdpAudioTagSize &&
         datagram[0] == 'D' && datagram[1] == 'A';
}

[[nodiscard]] std::optional<std::vector<std::uint8_t>>
encrypt_lan_udp_audio_datagram(
    const std::array<std::uint8_t, kAeadKeySize>& key,
    std::uint32_t session_nonce, std::uint8_t key_epoch, std::uint32_t seq,
    bool is_redundant, std::uint64_t timestamp_us,
    const deskmate::protocol::AudioFrame& frame);

struct LanUdpAudioStats {
  std::uint64_t accepted_datagrams{0};
  std::uint64_t rejected_datagrams{0};
  std::uint64_t emitted_frames{0};
  std::uint64_t duplicates_dropped{0};
  std::uint64_t recovered_frames{0};
  std::uint64_t timeout_flushes{0};
};

// Decrypts, authenticates, deduplicates, and performs bounded 1-frame reorder
// so a single lost Wi-Fi datagram is recovered 5 ms later via its redundant
// copy without stalling on double/burst loss.
class LanUdpAudioReceiver {
 public:
  LanUdpAudioReceiver(std::array<std::uint8_t, kAeadKeySize> udp_key,
                      std::uint32_t session_nonce,
                      std::uint8_t key_epoch = 0) noexcept;
  ~LanUdpAudioReceiver() noexcept;

  void reset(std::uint8_t key_epoch) noexcept;

  [[nodiscard]] std::vector<deskmate::protocol::ReceivedAudioFrame>
  feed_datagram(std::span<const std::uint8_t> datagram, std::uint64_t now_ns);

  [[nodiscard]] std::vector<deskmate::protocol::ReceivedAudioFrame>
  feed_decoded_frame(std::uint32_t seq, bool is_redundant,
                     deskmate::protocol::ReceivedAudioFrame frame,
                     std::uint64_t now_ns);

  [[nodiscard]] std::vector<deskmate::protocol::ReceivedAudioFrame>
  poll_timeout(std::uint64_t now_ns);

  [[nodiscard]] const LanUdpAudioStats& stats() const noexcept {
    return stats_;
  }
  [[nodiscard]] std::uint8_t key_epoch() const noexcept { return key_epoch_; }

 private:
  void maybe_flush_expired_pending(
      std::uint64_t now_ns,
      std::vector<deskmate::protocol::ReceivedAudioFrame>& out);

  std::array<std::uint8_t, kAeadKeySize> key_{};
  std::uint32_t session_nonce_{0};
  std::uint8_t key_epoch_{0};
  bool initialized_{false};
  std::uint32_t expected_seq_{0};
  std::optional<deskmate::protocol::ReceivedAudioFrame> pending_;
  std::uint32_t pending_seq_{0};
  std::uint64_t pending_arrival_ns_{0};
  std::vector<std::uint8_t> decrypt_scratch_;
  LanUdpAudioStats stats_{};
};

}  // namespace deskmate::lan
