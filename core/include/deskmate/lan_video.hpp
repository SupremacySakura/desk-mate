#pragma once

#include "deskmate/lan_crypto.hpp"
#include "deskmate/lan_fec.hpp"
#include "deskmate/protocol.hpp"

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <vector>

namespace deskmate::lan {

inline constexpr std::size_t kLanVideoShardHeaderSize = 32;
inline constexpr std::size_t kLanVideoShardTagSize = 16;
inline constexpr std::size_t kDefaultLanShardPayload = 1200;
// Safe payload for WireGuard/Tailscale 1280 B MTU:
// 1120 + 32 (header) + 16 (tag) + 8 (UDP) + 20 (IPv4) = 1196 B < 1280 B.
inline constexpr std::size_t kTailscaleLanShardPayload = 1120;
inline constexpr std::uint8_t kMaxLanDataShards = 200;
inline constexpr std::uint8_t kMaxLanParityShards = 55;
inline constexpr std::uint8_t kLanVideoShardVersion = 1;

inline constexpr std::uint8_t kLanVideoShardFlagKeyFrame = 0x01;
inline constexpr std::uint8_t kLanVideoShardFlagRecoveryIdr = 0x02;
inline constexpr std::uint8_t kLanVideoShardFlagFecParity = 0x04;
inline constexpr std::uint8_t kLanVideoShardValidFlagsMask =
    kLanVideoShardFlagKeyFrame | kLanVideoShardFlagRecoveryIdr |
    kLanVideoShardFlagFecParity;

inline constexpr std::size_t kMaxInFlightLanVideoFrames = 4;
inline constexpr std::uint64_t kMaxLanFrameWaitUs = 25'000ULL;
inline constexpr std::uint64_t kLanIdrThrottleUs = 250'000ULL;
inline constexpr std::uint64_t kLanPacingMaxSpreadUs = 2'500ULL;
inline constexpr std::size_t kLanPacingShardThreshold = 12;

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

  friend bool operator==(const LanVideoShardHeader&,
                         const LanVideoShardHeader&) = default;
};

[[nodiscard]] std::array<std::uint8_t, kLanVideoShardHeaderSize>
encode_shard_header(const LanVideoShardHeader& header) noexcept;

[[nodiscard]] std::optional<LanVideoShardHeader> decode_shard_header(
    std::span<const std::uint8_t> bytes) noexcept;

[[nodiscard]] std::array<std::uint8_t, kAeadNonceSize> build_shard_nonce(
    std::uint32_t session_nonce, std::uint8_t key_epoch,
    std::uint32_t frame_seq, std::uint8_t shard_index) noexcept;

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

  // Older senders also consumed UDP sequence numbers for TCP fallback.
  // Keep replay protection, but don't infer a missing frame across that cut.
  void note_tcp_frame() noexcept { tcp_since_last_udp_ = true; }

  [[nodiscard]] LanReassembleResult feed_datagram(
      std::span<const std::uint8_t> datagram, std::uint64_t now_us);

  // Expires incomplete frames older than min(25000 us, 2 * target_frame_interval_us).
  // Returns true if an IDR request should be sent (throttled to 250ms).
  [[nodiscard]] bool expire_stale_frames(
      std::uint64_t now_us, std::uint64_t target_frame_interval_us) noexcept;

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
  // Retain only the receipt mask after immediate delivery. Late parity (or
  // original data after FEC) can still arrive before the loss sample closes.
  struct ShardReceipt {
    std::uint32_t frame_seq{0};
    std::uint64_t timestamp_us{0};
    std::uint32_t frame_total_bytes{0};
    std::size_t shard_size{0};
    std::uint8_t data_shards{0};
    std::uint8_t parity_shards{0};
    std::uint16_t received_count{0};
    std::vector<bool> present;
  };

  struct FrameSlot : ShardReceipt {
    bool active{false};
    std::uint64_t first_arrival_us{0};
    bool is_keyframe{false};
    bool is_recovery_idr{false};
    std::vector<std::vector<std::uint8_t>> shards;
  };

  struct PendingReceipt : ShardReceipt {
    std::uint64_t completed_us{0};
    bool recovered{false};
  };

  void retire(std::uint32_t seq) noexcept;
  void account_shards(const ShardReceipt& receipt) noexcept;
  void finish_receipt(PendingReceipt& receipt) noexcept;
  bool maybe_trigger_idr(std::uint64_t now_us) noexcept;
  void drop_slot_unrecoverable(FrameSlot& slot, std::uint64_t now_us,
                               bool& request_idr) noexcept;
  void update_jitter(std::uint64_t now_us, std::uint64_t sender_ts_us) noexcept;

  std::array<std::uint8_t, kAeadKeySize> key_{};
  std::uint32_t session_nonce_{0};
  std::uint32_t video_stream_id_{0};
  std::uint8_t key_epoch_{0};

  std::array<FrameSlot, kMaxInFlightLanVideoFrames> slots_{};
  std::optional<std::uint32_t> last_retired_seq_;
  bool tcp_since_last_udp_{false};
  // 16 receipts cover over twice the 25ms grace at 240 fps. Never retain
  // frame payloads or consume one of the four reassembly slots for accounting.
  std::array<PendingReceipt, 16> pending_{};
  std::size_t next_receipt_{0};
  std::optional<std::uint64_t> last_idr_request_us_;

  bool has_prev_transit_{false};
  std::int64_t prev_transit_us_{0};
  double jitter_ewma_us_{0.0};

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

}  // namespace deskmate::lan
