#include "FethBpfBridge.hpp"
#include "RndisProtocol.hpp"

#include <array>
#include <cassert>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <net/bpf.h>
#include <vector>

using namespace deskmate::usbnet;

namespace {

void write_le32(std::uint8_t *p, std::uint32_t v) {
  p[0] = static_cast<std::uint8_t>(v & 0xFFu);
  p[1] = static_cast<std::uint8_t>((v >> 8) & 0xFFu);
  p[2] = static_cast<std::uint8_t>((v >> 16) & 0xFFu);
  p[3] = static_cast<std::uint8_t>((v >> 24) & 0xFFu);
}

std::uint32_t read_le32(const std::uint8_t *p) {
  return static_cast<std::uint32_t>(p[0]) |
         (static_cast<std::uint32_t>(p[1]) << 8) |
         (static_cast<std::uint32_t>(p[2]) << 16) |
         (static_cast<std::uint32_t>(p[3]) << 24);
}

std::vector<std::uint8_t> make_eth_frame(std::size_t size, std::uint8_t tag) {
  std::vector<std::uint8_t> f(size, tag);
  f[0] = 0x02;
  f[1] = 0x44;
  f[2] = 0x4D;
  f[12] = 0x08;
  f[13] = 0x00;
  return f;
}

void test_initialize_roundtrip() {
  const auto req = encode_rndis_initialize(42u, 32768u);
  assert(req.size() == kRndisInitMsgSize);
  assert(read_le32(req.data() + 0) == kRndisInitializeMsg);
  assert(read_le32(req.data() + 4) == kRndisInitMsgSize);
  assert(read_le32(req.data() + 8) == 42u);
  assert(read_le32(req.data() + 12) == 1u);
  assert(read_le32(req.data() + 16) == 0u);
  assert(read_le32(req.data() + 20) == 32768u);

  std::vector<std::uint8_t> cmplt(52u, 0u);
  write_le32(cmplt.data() + 0, kRndisInitializeCmplt);
  write_le32(cmplt.data() + 4, 52u);
  write_le32(cmplt.data() + 8, 42u);
  write_le32(cmplt.data() + 12, kRndisStatusSuccess);
  write_le32(cmplt.data() + 16, 1u);
  write_le32(cmplt.data() + 20, 0u);
  write_le32(cmplt.data() + 24, 1u);
  write_le32(cmplt.data() + 28, 0u);
  write_le32(cmplt.data() + 32, 8u);
  write_le32(cmplt.data() + 36, 16384u);
  write_le32(cmplt.data() + 40, 2u);

  RndisInitComplete parsed;
  assert(decode_rndis_initialize_cmplt(cmplt, parsed));
  assert(parsed.request_id == 42u);
  assert(parsed.status == kRndisStatusSuccess);
  assert(parsed.max_packets_per_transfer == 8u);
  assert(parsed.max_transfer_size == 16384u);
  assert(parsed.packet_alignment_factor == 2u);

  // Truncated buffer rejected.
  assert(!decode_rndis_initialize_cmplt(
      std::span<const std::uint8_t>(cmplt.data(), 40u), parsed));
  // Wrong type rejected.
  write_le32(cmplt.data() + 0, kRndisQueryCmplt);
  assert(!decode_rndis_initialize_cmplt(cmplt, parsed));
}

void test_query_set_keepalive_halt() {
  const auto q = encode_rndis_query(7u, kOid8023CurrentAddress);
  assert(q.size() == kRndisQueryMsgHeaderSize);
  assert(read_le32(q.data() + 0) == kRndisQueryMsg);
  assert(read_le32(q.data() + 12) == kOid8023CurrentAddress);

  std::vector<std::uint8_t> qc_raw(30u, 0u);
  write_le32(qc_raw.data() + 0, kRndisQueryCmplt);
  write_le32(qc_raw.data() + 4, 30u);
  write_le32(qc_raw.data() + 8, 7u);
  write_le32(qc_raw.data() + 12, kRndisStatusSuccess);
  write_le32(qc_raw.data() + 16, 6u);
  write_le32(qc_raw.data() + 20, 16u);  // 8 + 16 = 24
  qc_raw[24] = 0xAA;
  qc_raw[25] = 0xBB;
  qc_raw[26] = 0xCC;
  qc_raw[27] = 0xDD;
  qc_raw[28] = 0xEE;
  qc_raw[29] = 0x02;

  RndisQueryComplete qc;
  assert(decode_rndis_query_cmplt(qc_raw, qc));
  assert(qc.info_buffer.size() == 6u);
  std::array<std::uint8_t, 6> mac{};
  assert(parse_rndis_mac_address(qc.info_buffer, mac));
  assert(format_mac_address(mac) == "aa:bb:cc:dd:ee:02");

  // Query overflow rejected.
  write_le32(qc_raw.data() + 20, 0xFFFFFFF0u);
  assert(!decode_rndis_query_cmplt(qc_raw, qc));

  const auto host_mac = sanitize_host_mac(mac, 0x123456u);
  assert((host_mac[0] & 0x01u) == 0u);  // unicast
  assert((host_mac[0] & 0x02u) != 0u);  // locally administered
  assert(host_mac != mac);

  const auto set_msg = encode_rndis_set_u32(8u, kOidGenCurrentPacketFilter,
                                            kDefaultPacketFilter);
  assert(set_msg.size() == kRndisSetMsgHeaderSize + 4u);
  assert(read_le32(set_msg.data() + 0) == kRndisSetMsg);
  assert(read_le32(set_msg.data() + 12) == kOidGenCurrentPacketFilter);
  assert(read_le32(set_msg.data() + 28) == kDefaultPacketFilter);

  std::vector<std::uint8_t> sc_raw(16u, 0u);
  write_le32(sc_raw.data() + 0, kRndisSetCmplt);
  write_le32(sc_raw.data() + 4, 16u);
  write_le32(sc_raw.data() + 8, 8u);
  write_le32(sc_raw.data() + 12, kRndisStatusSuccess);
  RndisSetComplete sc;
  assert(decode_rndis_set_cmplt(sc_raw, sc));
  assert(sc.status == kRndisStatusSuccess);

  const auto ka = encode_rndis_keepalive(9u);
  assert(ka.size() == kRndisKeepaliveMsgSize);
  RndisKeepaliveMsg ka_in;
  assert(decode_rndis_keepalive_msg(ka, ka_in));
  assert(ka_in.request_id == 9u);

  const auto ka_cmplt = encode_rndis_keepalive_cmplt(9u, kRndisStatusSuccess);
  RndisKeepaliveComplete ka_out;
  assert(decode_rndis_keepalive_cmplt(ka_cmplt, ka_out));
  assert(ka_out.request_id == 9u);

  const auto halt = encode_rndis_halt(10u);
  assert(halt.size() == kRndisHaltMsgSize);
  assert(read_le32(halt.data() + 0) == kRndisHaltMsg);

  // GET_ENCAPSULATED_RESPONSE 0-byte and 1-byte {0x00} stubs must be treated
  // as pending replies (Linux f_rndis.c behavior).
  assert(is_rndis_control_response_pending({}));
  const std::array<std::uint8_t, 1> stub_zero = {0x00u};
  assert(is_rndis_control_response_pending(stub_zero));
  const std::array<std::uint8_t, 7> short_hdr = {};
  assert(is_rndis_control_response_pending(short_hdr));
  assert(!is_rndis_control_response_pending(ka_cmplt));
  assert(!is_rndis_control_response_pending(sc_raw));
}

void test_single_and_aggregated_packet_framing() {
  const auto f1 = make_eth_frame(60u, 0x11u);
  const auto f2 = make_eth_frame(1514u, 0x22u);
  const auto f3 = make_eth_frame(14u, 0x33u);

  const auto single = encode_rndis_packet_msg(f1, 2u);
  assert(!single.empty());
  const auto dec_single = decode_rndis_packet_msgs(single);
  assert(dec_single.status == RndisDecodeStatus::Ok);
  assert(dec_single.frames.size() == 1u);
  assert(dec_single.frames[0].size() == f1.size());
  assert(std::memcmp(dec_single.frames[0].data(), f1.data(), f1.size()) == 0);

  // Multi-packet aggregation with alignment + trailing zero padding.
  std::vector<std::vector<std::uint8_t>> batch = {f1, f2, f3};
  std::size_t encoded = 0;
  auto agg = encode_rndis_aggregated_packets(batch, 16384u, 8u, 2u, encoded);
  assert(encoded == 3u);
  agg.resize(agg.size() + 12u, 0u);  // trailing gadget padding
  const auto dec_agg = decode_rndis_packet_msgs(agg);
  assert(dec_agg.status == RndisDecodeStatus::Ok);
  assert(dec_agg.frames.size() == 3u);
  assert(dec_agg.frames[0].size() == f1.size());
  assert(dec_agg.frames[1].size() == f2.size());
  assert(dec_agg.frames[2].size() == f3.size());
  assert(dec_agg.frames[1][100] == 0x22u);

  // Respects max_transfer_size boundary.
  encoded = 0;
  auto limited = encode_rndis_aggregated_packets(batch, 1600u, 8u, 2u, encoded);
  assert(encoded == 1u);
  const auto dec_limited = decode_rndis_packet_msgs(limited);
  assert(dec_limited.status == RndisDecodeStatus::Ok);
  assert(dec_limited.frames.size() == 1u);
}

void test_malformed_packet_rejection() {
  // Too short Ethernet frame on encode.
  assert(encode_rndis_packet_msg(std::vector<std::uint8_t>(10u, 0u)).empty());
  // Too large Ethernet frame on encode.
  assert(encode_rndis_packet_msg(std::vector<std::uint8_t>(3000u, 0u)).empty());

  // Bad message type.
  std::vector<std::uint8_t> bad(64u, 0u);
  write_le32(bad.data() + 0, 0x12345678u);
  write_le32(bad.data() + 4, 64u);
  auto r1 = decode_rndis_packet_msgs(bad);
  assert(r1.status == RndisDecodeStatus::BadType);

  // Length exceeds buffer.
  std::vector<std::uint8_t> bad_len(64u, 0u);
  write_le32(bad_len.data() + 0, kRndisPacketMsg);
  write_le32(bad_len.data() + 4, 128u);
  auto r2 = decode_rndis_packet_msgs(bad_len);
  assert(r2.status == RndisDecodeStatus::BadLength);

  // data_offset overflow.
  std::vector<std::uint8_t> bad_off(64u, 0u);
  write_le32(bad_off.data() + 0, kRndisPacketMsg);
  write_le32(bad_off.data() + 4, 64u);
  write_le32(bad_off.data() + 8, 0xFFFFFFF0u);
  write_le32(bad_off.data() + 12, 20u);
  auto r3 = decode_rndis_packet_msgs(bad_off);
  assert(r3.status == RndisDecodeStatus::Overflow);

  // data_offset + data_length past msg_len.
  std::vector<std::uint8_t> bad_span(64u, 0u);
  write_le32(bad_span.data() + 0, kRndisPacketMsg);
  write_le32(bad_span.data() + 4, 64u);
  write_le32(bad_span.data() + 8, 36u);
  write_le32(bad_span.data() + 12, 40u);  // 44 + 40 > 64
  auto r4 = decode_rndis_packet_msgs(bad_span);
  assert(r4.status == RndisDecodeStatus::Overflow);

  // Frame shorter than 14 bytes.
  std::vector<std::uint8_t> short_frame(64u, 0u);
  write_le32(short_frame.data() + 0, kRndisPacketMsg);
  write_le32(short_frame.data() + 4, 64u);
  write_le32(short_frame.data() + 8, 36u);
  write_le32(short_frame.data() + 12, 10u);
  auto r5 = decode_rndis_packet_msgs(short_frame);
  assert(r5.status == RndisDecodeStatus::BadFrameLength);
}

void test_bpf_hdr_18_byte_parsing() {
  // Real macOS XNU /dev/bpf* delivers Ethernet frames with bh_hdrlen == 18
  // even though sizeof(struct bpf_hdr) == 20.
  auto make_bpf_record = [](const std::vector<std::uint8_t> &frame,
                            std::uint16_t hdr_len) {
    struct bpf_hdr hdr{};
    hdr.bh_caplen = static_cast<bpf_u_int32>(frame.size());
    hdr.bh_datalen = static_cast<bpf_u_int32>(frame.size());
    hdr.bh_hdrlen = hdr_len;
    const std::size_t rec_len = BPF_WORDALIGN(hdr_len + frame.size());
    std::vector<std::uint8_t> rec(rec_len, 0u);
    std::memcpy(rec.data(), &hdr, 18u);
    std::memcpy(rec.data() + hdr_len, frame.data(), frame.size());
    return rec;
  };

  std::vector<std::uint8_t> f1(42u, 0xAAu);
  f1[0] = 0x12u;
  f1[1] = 0x08u;
  std::vector<std::uint8_t> f2(98u, 0xBBu);
  f2[0] = 0x7Eu;
  f2[1] = 0xE2u;

  std::vector<std::uint8_t> buf = make_bpf_record(f1, 18u);
  const auto rec2 = make_bpf_record(f2, 18u);
  buf.insert(buf.end(), rec2.begin(), rec2.end());

  std::vector<std::vector<std::uint8_t>> decoded;
  const std::size_t count = parse_bpf_read_buffer(buf, decoded);
  assert(count == 2u);
  assert(decoded.size() == 2u);
  assert(decoded[0] == f1);
  assert(decoded[1] == f2);

  // Reject hdr_len < 18.
  std::vector<std::uint8_t> bad_hdr = make_bpf_record(f1, 18u);
  bad_hdr[16] = 16u;
  bad_hdr[17] = 0u;
  decoded.clear();
  assert(parse_bpf_read_buffer(bad_hdr, decoded) == 0u);
  assert(decoded.empty());
}

}  // namespace

int main() {
  test_initialize_roundtrip();
  test_query_set_keepalive_halt();
  test_single_and_aggregated_packet_framing();
  test_malformed_packet_rejection();
  test_bpf_hdr_18_byte_parsing();
  std::printf("PASS rndis-protocol-test\n");
  return 0;
}
