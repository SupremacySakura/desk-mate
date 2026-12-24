#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>
#include <string>
#include <vector>

namespace deskmate::usbnet {

// RNDIS message types (MS-RNDIS 2.2)
inline constexpr std::uint32_t kRndisPacketMsg = 0x00000001u;
inline constexpr std::uint32_t kRndisInitializeMsg = 0x00000002u;
inline constexpr std::uint32_t kRndisHaltMsg = 0x00000003u;
inline constexpr std::uint32_t kRndisQueryMsg = 0x00000004u;
inline constexpr std::uint32_t kRndisSetMsg = 0x00000005u;
inline constexpr std::uint32_t kRndisResetMsg = 0x00000006u;
inline constexpr std::uint32_t kRndisIndicateStatusMsg = 0x00000007u;
inline constexpr std::uint32_t kRndisKeepaliveMsg = 0x00000008u;

inline constexpr std::uint32_t kRndisInitializeCmplt = 0x80000002u;
inline constexpr std::uint32_t kRndisQueryCmplt = 0x80000004u;
inline constexpr std::uint32_t kRndisSetCmplt = 0x80000005u;
inline constexpr std::uint32_t kRndisResetCmplt = 0x80000006u;
inline constexpr std::uint32_t kRndisKeepaliveCmplt = 0x80000008u;

// RNDIS status codes
inline constexpr std::uint32_t kRndisStatusSuccess = 0x00000000u;
inline constexpr std::uint32_t kRndisStatusPending = 0x00000103u;
inline constexpr std::uint32_t kRndisStatusFailure = 0xC0000001u;
inline constexpr std::uint32_t kRndisStatusNotSupported = 0xC00000BBu;
inline constexpr std::uint32_t kRndisStatusMediaConnect = 0x4001000Bu;
inline constexpr std::uint32_t kRndisStatusMediaDisconnect = 0x4001000Cu;

// NDIS OIDs
inline constexpr std::uint32_t kOidGenCurrentPacketFilter = 0x0001010Eu;
inline constexpr std::uint32_t kOidGenMaximumFrameSize = 0x00010106u;
inline constexpr std::uint32_t kOidGenMediaConnectStatus = 0x00010114u;
inline constexpr std::uint32_t kOid8023PermanentAddress = 0x01010101u;
inline constexpr std::uint32_t kOid8023CurrentAddress = 0x01010102u;

// NDIS packet filter bits
inline constexpr std::uint32_t kNdisPacketTypeDirected = 0x00000001u;
inline constexpr std::uint32_t kNdisPacketTypeMulticast = 0x00000002u;
inline constexpr std::uint32_t kNdisPacketTypeAllMulticast = 0x00000004u;
inline constexpr std::uint32_t kNdisPacketTypeBroadcast = 0x00000008u;
inline constexpr std::uint32_t kNdisPacketTypePromiscuous = 0x00000020u;

inline constexpr std::uint32_t kDefaultPacketFilter =
    kNdisPacketTypeDirected | kNdisPacketTypeMulticast |
    kNdisPacketTypeAllMulticast | kNdisPacketTypeBroadcast;

// RNDIS header sizes
inline constexpr std::size_t kRndisPacketHeaderSize = 44u;
inline constexpr std::size_t kRndisInitMsgSize = 24u;
inline constexpr std::size_t kRndisInitCmpltMinSize = 52u;
inline constexpr std::size_t kRndisHaltMsgSize = 12u;
inline constexpr std::size_t kRndisQueryMsgHeaderSize = 28u;
inline constexpr std::size_t kRndisQueryCmpltMinSize = 24u;
inline constexpr std::size_t kRndisSetMsgHeaderSize = 28u;
inline constexpr std::size_t kRndisSetCmpltMinSize = 16u;
inline constexpr std::size_t kRndisKeepaliveMsgSize = 12u;
inline constexpr std::size_t kRndisKeepaliveCmpltMinSize = 16u;

// Ethernet sanity bounds
inline constexpr std::size_t kMinEthernetFrameSize = 14u;
inline constexpr std::size_t kMaxEthernetFrameSize = 2048u;
inline constexpr std::uint32_t kDefaultMaxTransferSize = 32768u;
inline constexpr std::uint32_t kMaxAllowedRndisTransferSize = 262144u;

// Media connect status values
inline constexpr std::uint32_t kNdisMediaStateConnected = 0u;
inline constexpr std::uint32_t kNdisMediaStateDisconnected = 1u;

struct RndisInitComplete {
  std::uint32_t request_id = 0;
  std::uint32_t status = 0;
  std::uint32_t major_version = 0;
  std::uint32_t minor_version = 0;
  std::uint32_t device_flags = 0;
  std::uint32_t medium = 0;
  std::uint32_t max_packets_per_transfer = 1;
  std::uint32_t max_transfer_size = 16384;
  std::uint32_t packet_alignment_factor = 0;
};

struct RndisQueryComplete {
  std::uint32_t request_id = 0;
  std::uint32_t status = 0;
  std::vector<std::uint8_t> info_buffer;
};

struct RndisSetComplete {
  std::uint32_t request_id = 0;
  std::uint32_t status = 0;
};

struct RndisKeepaliveComplete {
  std::uint32_t request_id = 0;
  std::uint32_t status = 0;
};

struct RndisKeepaliveMsg {
  std::uint32_t request_id = 0;
};

enum class RndisDecodeStatus {
  Ok,
  Truncated,
  BadType,
  BadLength,
  Overflow,
  BadFrameLength,
};

struct RndisPacketDecodeResult {
  RndisDecodeStatus status = RndisDecodeStatus::Ok;
  std::vector<std::span<const std::uint8_t>> frames;
  std::size_t bytes_consumed = 0;
};

// Control message encoders
std::vector<std::uint8_t> encode_rndis_initialize(
    std::uint32_t request_id,
    std::uint32_t max_transfer_size = kDefaultMaxTransferSize);

std::vector<std::uint8_t> encode_rndis_query(
    std::uint32_t request_id, std::uint32_t oid,
    std::span<const std::uint8_t> info_buffer = {});

std::vector<std::uint8_t> encode_rndis_set(
    std::uint32_t request_id, std::uint32_t oid,
    std::span<const std::uint8_t> info_buffer);

std::vector<std::uint8_t> encode_rndis_set_u32(std::uint32_t request_id,
                                               std::uint32_t oid,
                                               std::uint32_t value);

std::vector<std::uint8_t> encode_rndis_keepalive(std::uint32_t request_id);

std::vector<std::uint8_t> encode_rndis_keepalive_cmplt(
    std::uint32_t request_id, std::uint32_t status = kRndisStatusSuccess);

std::vector<std::uint8_t> encode_rndis_halt(std::uint32_t request_id);

// Control message decoders
bool decode_rndis_initialize_cmplt(std::span<const std::uint8_t> data,
                                   RndisInitComplete &out);

bool decode_rndis_query_cmplt(std::span<const std::uint8_t> data,
                              RndisQueryComplete &out);

bool decode_rndis_set_cmplt(std::span<const std::uint8_t> data,
                            RndisSetComplete &out);

bool decode_rndis_keepalive_cmplt(std::span<const std::uint8_t> data,
                                  RndisKeepaliveComplete &out);

bool decode_rndis_keepalive_msg(std::span<const std::uint8_t> data,
                                RndisKeepaliveMsg &out);

// Helpers for common query responses
bool is_rndis_control_response_pending(std::span<const std::uint8_t> data);
bool parse_rndis_mac_address(std::span<const std::uint8_t> info_buffer,
                             std::array<std::uint8_t, 6> &mac_out);
bool parse_rndis_u32(std::span<const std::uint8_t> info_buffer,
                     std::uint32_t &value_out);

// Data message encoders (single & multi-packet aggregation)
bool append_rndis_packet_msg(std::vector<std::uint8_t> &out_buffer,
                             std::span<const std::uint8_t> ethernet_frame,
                             std::uint32_t alignment_factor = 0);

std::vector<std::uint8_t> encode_rndis_packet_msg(
    std::span<const std::uint8_t> ethernet_frame,
    std::uint32_t alignment_factor = 0);

// Aggregates as many frames as fit within max_transfer_size and max_packets.
std::vector<std::uint8_t> encode_rndis_aggregated_packets(
    std::span<const std::vector<std::uint8_t>> ethernet_frames,
    std::size_t max_transfer_size, std::uint32_t max_packets,
    std::uint32_t alignment_factor, std::size_t &frames_encoded_out);

// Decodes one or more aggregated REMOTE_NDIS_PACKET_MSG records inside a
// single USB bulk transfer. Zero-copy: returned spans reference `bulk_data`.
RndisPacketDecodeResult decode_rndis_packet_msgs(
    std::span<const std::uint8_t> bulk_data);

// Formats MAC address as "aa:bb:cc:dd:ee:ff".
std::string format_mac_address(const std::array<std::uint8_t, 6> &mac);

// Validates a macOS-compatible locally administered unicast MAC address; if the
// device reported a multicast/zero MAC, derives a stable fallback MAC.
std::array<std::uint8_t, 6> sanitize_host_mac(
    const std::array<std::uint8_t, 6> &device_mac, std::uint32_t seed);

}  // namespace deskmate::usbnet
