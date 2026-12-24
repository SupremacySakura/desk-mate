#include "RndisProtocol.hpp"

#include <cstdio>
#include <cstring>

namespace deskmate::usbnet {

namespace {

inline std::uint32_t read_le32(const std::uint8_t *p) {
  return static_cast<std::uint32_t>(p[0]) |
         (static_cast<std::uint32_t>(p[1]) << 8) |
         (static_cast<std::uint32_t>(p[2]) << 16) |
         (static_cast<std::uint32_t>(p[3]) << 24);
}

inline void write_le32(std::uint8_t *p, std::uint32_t v) {
  p[0] = static_cast<std::uint8_t>(v & 0xFFu);
  p[1] = static_cast<std::uint8_t>((v >> 8) & 0xFFu);
  p[2] = static_cast<std::uint8_t>((v >> 16) & 0xFFu);
  p[3] = static_cast<std::uint8_t>((v >> 24) & 0xFFu);
}

inline void append_le32(std::vector<std::uint8_t> &buf, std::uint32_t v) {
  const std::size_t off = buf.size();
  buf.resize(off + 4u);
  write_le32(buf.data() + off, v);
}

inline std::size_t align_up(std::size_t value, std::size_t alignment) {
  if (alignment <= 1u) {
    return value;
  }
  const std::size_t rem = value % alignment;
  return rem == 0u ? value : (value + (alignment - rem));
}

inline std::size_t effective_alignment_bytes(std::uint32_t factor) {
  // Clamp to a sane power-of-two boundary (min 4 bytes for safety).
  if (factor > 7u) {
    factor = 7u;
  }
  const std::size_t a = std::size_t{1} << factor;
  return a < 4u ? 4u : a;
}

inline bool is_all_zero_or_padding(std::span<const std::uint8_t> tail) {
  for (std::uint8_t b : tail) {
    if (b != 0u) {
      return false;
    }
  }
  return true;
}

}  // namespace

std::vector<std::uint8_t> encode_rndis_initialize(
    std::uint32_t request_id, std::uint32_t max_transfer_size) {
  std::vector<std::uint8_t> buf;
  buf.reserve(kRndisInitMsgSize);
  append_le32(buf, kRndisInitializeMsg);
  append_le32(buf, static_cast<std::uint32_t>(kRndisInitMsgSize));
  append_le32(buf, request_id);
  append_le32(buf, 1u);  // MajorVersion
  append_le32(buf, 0u);  // MinorVersion
  append_le32(buf, max_transfer_size);
  return buf;
}

std::vector<std::uint8_t> encode_rndis_query(
    std::uint32_t request_id, std::uint32_t oid,
    std::span<const std::uint8_t> info_buffer) {
  const std::size_t total = kRndisQueryMsgHeaderSize + info_buffer.size();
  std::vector<std::uint8_t> buf;
  buf.reserve(total);
  append_le32(buf, kRndisQueryMsg);
  append_le32(buf, static_cast<std::uint32_t>(total));
  append_le32(buf, request_id);
  append_le32(buf, oid);
  append_le32(buf, static_cast<std::uint32_t>(info_buffer.size()));
  append_le32(buf, info_buffer.empty() ? 0u : 20u);  // offset from byte 8
  append_le32(buf, 0u);  // DeviceVcHandle
  buf.insert(buf.end(), info_buffer.begin(), info_buffer.end());
  return buf;
}

std::vector<std::uint8_t> encode_rndis_set(
    std::uint32_t request_id, std::uint32_t oid,
    std::span<const std::uint8_t> info_buffer) {
  const std::size_t total = kRndisSetMsgHeaderSize + info_buffer.size();
  std::vector<std::uint8_t> buf;
  buf.reserve(total);
  append_le32(buf, kRndisSetMsg);
  append_le32(buf, static_cast<std::uint32_t>(total));
  append_le32(buf, request_id);
  append_le32(buf, oid);
  append_le32(buf, static_cast<std::uint32_t>(info_buffer.size()));
  append_le32(buf, info_buffer.empty() ? 0u : 20u);  // offset from byte 8
  append_le32(buf, 0u);  // DeviceVcHandle
  buf.insert(buf.end(), info_buffer.begin(), info_buffer.end());
  return buf;
}

std::vector<std::uint8_t> encode_rndis_set_u32(std::uint32_t request_id,
                                               std::uint32_t oid,
                                               std::uint32_t value) {
  std::array<std::uint8_t, 4> payload{};
  write_le32(payload.data(), value);
  return encode_rndis_set(request_id, oid, payload);
}

std::vector<std::uint8_t> encode_rndis_keepalive(std::uint32_t request_id) {
  std::vector<std::uint8_t> buf;
  buf.reserve(kRndisKeepaliveMsgSize);
  append_le32(buf, kRndisKeepaliveMsg);
  append_le32(buf, static_cast<std::uint32_t>(kRndisKeepaliveMsgSize));
  append_le32(buf, request_id);
  return buf;
}

std::vector<std::uint8_t> encode_rndis_keepalive_cmplt(std::uint32_t request_id,
                                                       std::uint32_t status) {
  std::vector<std::uint8_t> buf;
  buf.reserve(kRndisKeepaliveCmpltMinSize);
  append_le32(buf, kRndisKeepaliveCmplt);
  append_le32(buf, static_cast<std::uint32_t>(kRndisKeepaliveCmpltMinSize));
  append_le32(buf, request_id);
  append_le32(buf, status);
  return buf;
}

std::vector<std::uint8_t> encode_rndis_halt(std::uint32_t request_id) {
  std::vector<std::uint8_t> buf;
  buf.reserve(kRndisHaltMsgSize);
  append_le32(buf, kRndisHaltMsg);
  append_le32(buf, static_cast<std::uint32_t>(kRndisHaltMsgSize));
  append_le32(buf, request_id);
  return buf;
}

bool decode_rndis_initialize_cmplt(std::span<const std::uint8_t> data,
                                   RndisInitComplete &out) {
  if (data.size() < kRndisInitCmpltMinSize) {
    return false;
  }
  const std::uint32_t msg_type = read_le32(data.data() + 0);
  const std::uint32_t msg_len = read_le32(data.data() + 4);
  if (msg_type != kRndisInitializeCmplt) {
    return false;
  }
  if (msg_len < kRndisInitCmpltMinSize || msg_len > data.size()) {
    return false;
  }
  out.request_id = read_le32(data.data() + 8);
  out.status = read_le32(data.data() + 12);
  out.major_version = read_le32(data.data() + 16);
  out.minor_version = read_le32(data.data() + 20);
  out.device_flags = read_le32(data.data() + 24);
  out.medium = read_le32(data.data() + 28);
  out.max_packets_per_transfer = read_le32(data.data() + 32);
  out.max_transfer_size = read_le32(data.data() + 36);
  out.packet_alignment_factor = read_le32(data.data() + 40);
  if (out.max_packets_per_transfer == 0u) {
    out.max_packets_per_transfer = 1u;
  }
  if (out.max_transfer_size > kMaxAllowedRndisTransferSize) {
    out.max_transfer_size = kMaxAllowedRndisTransferSize;
  }
  return true;
}

bool decode_rndis_query_cmplt(std::span<const std::uint8_t> data,
                              RndisQueryComplete &out) {
  if (data.size() < kRndisQueryCmpltMinSize) {
    return false;
  }
  const std::uint32_t msg_type = read_le32(data.data() + 0);
  const std::uint32_t msg_len = read_le32(data.data() + 4);
  if (msg_type != kRndisQueryCmplt) {
    return false;
  }
  if (msg_len < kRndisQueryCmpltMinSize || msg_len > data.size()) {
    return false;
  }
  out.request_id = read_le32(data.data() + 8);
  out.status = read_le32(data.data() + 12);
  const std::uint32_t info_len = read_le32(data.data() + 16);
  const std::uint32_t info_off = read_le32(data.data() + 20);
  out.info_buffer.clear();
  if (info_len > 0u) {
    // InformationBufferOffset is relative to RequestId (byte offset 8).
    const std::size_t start = static_cast<std::size_t>(info_off) + 8u;
    if (start < 8u || start > msg_len || info_len > msg_len - start) {
      return false;
    }
    if (start < kRndisQueryCmpltMinSize) {
      return false;
    }
    out.info_buffer.assign(data.begin() + static_cast<std::ptrdiff_t>(start),
                           data.begin() +
                               static_cast<std::ptrdiff_t>(start + info_len));
  }
  return true;
}

bool decode_rndis_set_cmplt(std::span<const std::uint8_t> data,
                            RndisSetComplete &out) {
  if (data.size() < kRndisSetCmpltMinSize) {
    return false;
  }
  const std::uint32_t msg_type = read_le32(data.data() + 0);
  const std::uint32_t msg_len = read_le32(data.data() + 4);
  if (msg_type != kRndisSetCmplt) {
    return false;
  }
  if (msg_len < kRndisSetCmpltMinSize || msg_len > data.size()) {
    return false;
  }
  out.request_id = read_le32(data.data() + 8);
  out.status = read_le32(data.data() + 12);
  return true;
}

bool decode_rndis_keepalive_cmplt(std::span<const std::uint8_t> data,
                                  RndisKeepaliveComplete &out) {
  if (data.size() < kRndisKeepaliveCmpltMinSize) {
    return false;
  }
  const std::uint32_t msg_type = read_le32(data.data() + 0);
  const std::uint32_t msg_len = read_le32(data.data() + 4);
  if (msg_type != kRndisKeepaliveCmplt) {
    return false;
  }
  if (msg_len < kRndisKeepaliveCmpltMinSize || msg_len > data.size()) {
    return false;
  }
  out.request_id = read_le32(data.data() + 8);
  out.status = read_le32(data.data() + 12);
  return true;
}

bool decode_rndis_keepalive_msg(std::span<const std::uint8_t> data,
                                RndisKeepaliveMsg &out) {
  if (data.size() < kRndisKeepaliveMsgSize) {
    return false;
  }
  const std::uint32_t msg_type = read_le32(data.data() + 0);
  const std::uint32_t msg_len = read_le32(data.data() + 4);
  if (msg_type != kRndisKeepaliveMsg || msg_len < kRndisKeepaliveMsgSize ||
      msg_len > data.size()) {
    return false;
  }
  out.request_id = read_le32(data.data() + 8);
  return true;
}

bool is_rndis_control_response_pending(std::span<const std::uint8_t> data) {
  // Per MS-RNDIS and Linux f_rndis.c (Android/HarmonyOS), GET_ENCAPSULATED_RESPONSE
  // returns a 0-byte transfer or a 1-byte {0x00} stub when no reply is queued yet.
  // Any valid RNDIS control message is at least 8 bytes (MessageType + MessageLength).
  return data.size() < 8u;
}

bool parse_rndis_mac_address(std::span<const std::uint8_t> info_buffer,
                             std::array<std::uint8_t, 6> &mac_out) {
  if (info_buffer.size() < 6u) {
    return false;
  }
  std::memcpy(mac_out.data(), info_buffer.data(), 6u);
  return true;
}

bool parse_rndis_u32(std::span<const std::uint8_t> info_buffer,
                     std::uint32_t &value_out) {
  if (info_buffer.size() < 4u) {
    return false;
  }
  value_out = read_le32(info_buffer.data());
  return true;
}

bool append_rndis_packet_msg(std::vector<std::uint8_t> &out_buffer,
                             std::span<const std::uint8_t> ethernet_frame,
                             std::uint32_t alignment_factor) {
  if (ethernet_frame.size() < kMinEthernetFrameSize ||
      ethernet_frame.size() > kMaxEthernetFrameSize) {
    return false;
  }
  const std::size_t align = effective_alignment_bytes(alignment_factor);
  const std::size_t raw_len = kRndisPacketHeaderSize + ethernet_frame.size();
  const std::size_t msg_len = align_up(raw_len, align);
  const std::size_t base = out_buffer.size();
  out_buffer.resize(base + msg_len, 0u);
  std::uint8_t *hdr = out_buffer.data() + base;
  write_le32(hdr + 0, kRndisPacketMsg);
  write_le32(hdr + 4, static_cast<std::uint32_t>(msg_len));
  write_le32(hdr + 8, static_cast<std::uint32_t>(kRndisPacketHeaderSize - 8u));
  write_le32(hdr + 12, static_cast<std::uint32_t>(ethernet_frame.size()));
  // Remaining header fields (OOB, per-packet info, vc handle, reserved) are 0.
  std::memcpy(hdr + kRndisPacketHeaderSize, ethernet_frame.data(),
              ethernet_frame.size());
  return true;
}

std::vector<std::uint8_t> encode_rndis_packet_msg(
    std::span<const std::uint8_t> ethernet_frame,
    std::uint32_t alignment_factor) {
  std::vector<std::uint8_t> buf;
  if (!append_rndis_packet_msg(buf, ethernet_frame, alignment_factor)) {
    return {};
  }
  return buf;
}

std::vector<std::uint8_t> encode_rndis_aggregated_packets(
    std::span<const std::vector<std::uint8_t>> ethernet_frames,
    std::size_t max_transfer_size, std::uint32_t max_packets,
    std::uint32_t alignment_factor, std::size_t &frames_encoded_out) {
  frames_encoded_out = 0u;
  std::vector<std::uint8_t> out;
  if (ethernet_frames.empty() || max_packets == 0u ||
      max_transfer_size < kRndisPacketHeaderSize + kMinEthernetFrameSize) {
    return out;
  }
  const std::size_t align = effective_alignment_bytes(alignment_factor);
  for (const auto &frame : ethernet_frames) {
    if (frames_encoded_out >= max_packets) {
      break;
    }
    if (frame.size() < kMinEthernetFrameSize ||
        frame.size() > kMaxEthernetFrameSize) {
      // Skip invalid frame rather than wedging the queue.
      ++frames_encoded_out;
      continue;
    }
    const std::size_t msg_len =
        align_up(kRndisPacketHeaderSize + frame.size(), align);
    if (out.size() + msg_len > max_transfer_size) {
      if (out.empty()) {
        // Never silently stall on a single frame larger than max_transfer_size.
        ++frames_encoded_out;
        continue;
      }
      break;
    }
    if (append_rndis_packet_msg(out, frame, alignment_factor)) {
      ++frames_encoded_out;
    }
  }
  return out;
}

RndisPacketDecodeResult decode_rndis_packet_msgs(
    std::span<const std::uint8_t> bulk_data) {
  RndisPacketDecodeResult result;
  if (bulk_data.empty()) {
    return result;
  }

  std::size_t offset = 0u;
  while (offset < bulk_data.size()) {
    const std::size_t remaining = bulk_data.size() - offset;
    // Many Android/HarmonyOS gadgets pad the end of an aggregated USB transfer
    // with zero bytes to avoid ZLP or hit alignment.
    if (remaining < 4u) {
      if (is_all_zero_or_padding(bulk_data.subspan(offset))) {
        offset = bulk_data.size();
        break;
      }
      result.status = RndisDecodeStatus::Truncated;
      break;
    }

    const std::uint8_t *hdr = bulk_data.data() + offset;
    const std::uint32_t msg_type = read_le32(hdr + 0);
    if (msg_type == 0u && is_all_zero_or_padding(bulk_data.subspan(offset))) {
      offset = bulk_data.size();
      break;
    }
    if (remaining < kRndisPacketHeaderSize) {
      result.status = RndisDecodeStatus::Truncated;
      break;
    }
    if (msg_type != kRndisPacketMsg) {
      result.status = RndisDecodeStatus::BadType;
      break;
    }

    const std::uint32_t msg_len = read_le32(hdr + 4);
    if (msg_len < kRndisPacketHeaderSize || msg_len > remaining) {
      result.status = RndisDecodeStatus::BadLength;
      break;
    }

    const std::uint32_t data_offset = read_le32(hdr + 8);
    const std::uint32_t data_length = read_le32(hdr + 12);

    // data_offset is relative to byte 8 of the message (DataOffset field).
    if (data_offset > msg_len - 8u) {
      result.status = RndisDecodeStatus::Overflow;
      break;
    }
    const std::size_t payload_rel = static_cast<std::size_t>(data_offset) + 8u;
    if (payload_rel < kRndisPacketHeaderSize) {
      result.status = RndisDecodeStatus::Overflow;
      break;
    }
    if (data_length > msg_len - payload_rel) {
      result.status = RndisDecodeStatus::Overflow;
      break;
    }
    if (data_length < kMinEthernetFrameSize ||
        data_length > kMaxEthernetFrameSize) {
      result.status = RndisDecodeStatus::BadFrameLength;
      break;
    }

    result.frames.push_back(bulk_data.subspan(offset + payload_rel, data_length));
    offset += msg_len;
  }

  result.bytes_consumed = offset;
  return result;
}

std::string format_mac_address(const std::array<std::uint8_t, 6> &mac) {
  char buf[24] = {};
  std::snprintf(buf, sizeof(buf), "%02x:%02x:%02x:%02x:%02x:%02x", mac[0],
                mac[1], mac[2], mac[3], mac[4], mac[5]);
  return std::string(buf);
}

std::array<std::uint8_t, 6> sanitize_host_mac(
    const std::array<std::uint8_t, 6> &device_mac, std::uint32_t seed) {
  bool all_zero = true;
  bool all_ff = true;
  for (std::uint8_t b : device_mac) {
    if (b != 0x00u) all_zero = false;
    if (b != 0xFFu) all_ff = false;
  }
  std::array<std::uint8_t, 6> out = device_mac;
  if (all_zero || all_ff || (out[0] & 0x01u) != 0u) {
    out = {0x02u, 0x44u, 0x4Du,
           static_cast<std::uint8_t>((seed >> 16) & 0xFFu),
           static_cast<std::uint8_t>((seed >> 8) & 0xFFu),
           static_cast<std::uint8_t>(seed & 0xFFu)};
  } else {
    // Ensure locally-administered bit is set so macOS feth doesn't collide
    // with the peer's MAC address on the virtual Ethernet link.
    out[0] = static_cast<std::uint8_t>((out[0] & 0xFEu) | 0x02u);
    out[5] = static_cast<std::uint8_t>(out[5] ^ 0x01u);
  }
  return out;
}

}  // namespace deskmate::usbnet
