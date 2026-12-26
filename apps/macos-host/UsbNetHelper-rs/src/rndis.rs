//! Pure, safe RNDIS v1.0 control & aggregated packet codec (MS-RNDIS 2.2).

// RNDIS message types
pub const RNDIS_PACKET_MSG: u32 = 0x0000_0001;
pub const RNDIS_INITIALIZE_MSG: u32 = 0x0000_0002;
pub const RNDIS_HALT_MSG: u32 = 0x0000_0003;
pub const RNDIS_QUERY_MSG: u32 = 0x0000_0004;
pub const RNDIS_SET_MSG: u32 = 0x0000_0005;
#[allow(dead_code)]
pub const RNDIS_RESET_MSG: u32 = 0x0000_0006;
#[allow(dead_code)]
pub const RNDIS_INDICATE_STATUS_MSG: u32 = 0x0000_0007;
pub const RNDIS_KEEPALIVE_MSG: u32 = 0x0000_0008;

pub const RNDIS_INITIALIZE_CMPLT: u32 = 0x8000_0002;
pub const RNDIS_QUERY_CMPLT: u32 = 0x8000_0004;
pub const RNDIS_SET_CMPLT: u32 = 0x8000_0005;
#[allow(dead_code)]
pub const RNDIS_RESET_CMPLT: u32 = 0x8000_0006;
pub const RNDIS_KEEPALIVE_CMPLT: u32 = 0x8000_0008;

// RNDIS status codes
pub const RNDIS_STATUS_SUCCESS: u32 = 0x0000_0000;
#[allow(dead_code)]
pub const RNDIS_STATUS_PENDING: u32 = 0x0000_0103;
#[allow(dead_code)]
pub const RNDIS_STATUS_FAILURE: u32 = 0xC000_0001;
#[allow(dead_code)]
pub const RNDIS_STATUS_NOT_SUPPORTED: u32 = 0xC000_00BB;
#[allow(dead_code)]
pub const RNDIS_STATUS_MEDIA_CONNECT: u32 = 0x4001_000B;
#[allow(dead_code)]
pub const RNDIS_STATUS_MEDIA_DISCONNECT: u32 = 0x4001_000C;

// NDIS OIDs
pub const OID_GEN_CURRENT_PACKET_FILTER: u32 = 0x0001_010E;
pub const OID_GEN_MAXIMUM_FRAME_SIZE: u32 = 0x0001_0106;
pub const OID_GEN_MEDIA_CONNECT_STATUS: u32 = 0x0001_0114;
#[allow(dead_code)]
pub const OID_802_3_PERMANENT_ADDRESS: u32 = 0x0101_0101;
pub const OID_802_3_CURRENT_ADDRESS: u32 = 0x0101_0102;

// NDIS packet filter bits
pub const NDIS_PACKET_TYPE_DIRECTED: u32 = 0x0000_0001;
pub const NDIS_PACKET_TYPE_MULTICAST: u32 = 0x0000_0002;
pub const NDIS_PACKET_TYPE_ALL_MULTICAST: u32 = 0x0000_0004;
pub const NDIS_PACKET_TYPE_BROADCAST: u32 = 0x0000_0008;
#[allow(dead_code)]
pub const NDIS_PACKET_TYPE_PROMISCUOUS: u32 = 0x0000_0020;

pub const DEFAULT_PACKET_FILTER: u32 = NDIS_PACKET_TYPE_DIRECTED
    | NDIS_PACKET_TYPE_MULTICAST
    | NDIS_PACKET_TYPE_ALL_MULTICAST
    | NDIS_PACKET_TYPE_BROADCAST;

// RNDIS header sizes
pub const RNDIS_PACKET_HEADER_SIZE: usize = 44;
pub const RNDIS_INIT_MSG_SIZE: usize = 24;
pub const RNDIS_INIT_CMPLT_MIN_SIZE: usize = 52;
pub const RNDIS_HALT_MSG_SIZE: usize = 12;
pub const RNDIS_QUERY_MSG_HEADER_SIZE: usize = 28;
pub const RNDIS_QUERY_CMPLT_MIN_SIZE: usize = 24;
pub const RNDIS_SET_MSG_HEADER_SIZE: usize = 28;
pub const RNDIS_SET_CMPLT_MIN_SIZE: usize = 16;
pub const RNDIS_KEEPALIVE_MSG_SIZE: usize = 12;
pub const RNDIS_KEEPALIVE_CMPLT_MIN_SIZE: usize = 16;

// Ethernet sanity bounds
pub const MIN_ETHERNET_FRAME_SIZE: usize = 14;
pub const MAX_ETHERNET_FRAME_SIZE: usize = 2048;
pub const DEFAULT_MAX_TRANSFER_SIZE: u32 = 32_768;
pub const MAX_ALLOWED_RNDIS_TRANSFER_SIZE: u32 = 262_144;

// Media connect status values
#[allow(dead_code)]
pub const NDIS_MEDIA_STATE_CONNECTED: u32 = 0;
#[allow(dead_code)]
pub const NDIS_MEDIA_STATE_DISCONNECTED: u32 = 1;

#[derive(Clone, Debug, Default, PartialEq, Eq)]
pub struct RndisInitComplete {
    pub request_id: u32,
    pub status: u32,
    pub major_version: u32,
    pub minor_version: u32,
    pub device_flags: u32,
    pub medium: u32,
    pub max_packets_per_transfer: u32,
    pub max_transfer_size: u32,
    pub packet_alignment_factor: u32,
}

#[derive(Clone, Debug, Default, PartialEq, Eq)]
pub struct RndisQueryComplete {
    pub request_id: u32,
    pub status: u32,
    pub info_buffer: Vec<u8>,
}

#[derive(Clone, Copy, Debug, Default, PartialEq, Eq)]
pub struct RndisSetComplete {
    pub request_id: u32,
    pub status: u32,
}

#[derive(Clone, Copy, Debug, Default, PartialEq, Eq)]
pub struct RndisKeepaliveComplete {
    pub request_id: u32,
    pub status: u32,
}

#[derive(Clone, Copy, Debug, Default, PartialEq, Eq)]
pub struct RndisKeepaliveMsg {
    pub request_id: u32,
}

#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub enum RndisDecodeStatus {
    Ok,
    Truncated,
    BadType,
    BadLength,
    Overflow,
    BadFrameLength,
}

#[derive(Clone, Debug, PartialEq, Eq)]
pub struct RndisPacketDecodeResult<'a> {
    pub status: RndisDecodeStatus,
    pub frames: Vec<&'a [u8]>,
    pub bytes_consumed: usize,
}

#[inline]
fn read_le32(data: &[u8], off: usize) -> Option<u32> {
    let bytes: [u8; 4] = data.get(off..off.checked_add(4)?)?.try_into().ok()?;
    Some(u32::from_le_bytes(bytes))
}

#[inline]
fn align_up(value: usize, alignment: usize) -> Option<usize> {
    if alignment <= 1 {
        return Some(value);
    }
    let rem = value % alignment;
    if rem == 0 {
        Some(value)
    } else {
        value.checked_add(alignment - rem)
    }
}

#[inline]
fn effective_alignment_bytes(factor: u32) -> usize {
    let clamped = factor.min(7);
    let a = 1usize << clamped;
    a.max(4)
}

#[inline]
fn is_all_zero(tail: &[u8]) -> bool {
    tail.iter().all(|&b| b == 0)
}

pub fn encode_rndis_initialize(request_id: u32, max_transfer_size: u32) -> Vec<u8> {
    let mut buf = Vec::with_capacity(RNDIS_INIT_MSG_SIZE);
    buf.extend_from_slice(&RNDIS_INITIALIZE_MSG.to_le_bytes());
    buf.extend_from_slice(&(RNDIS_INIT_MSG_SIZE as u32).to_le_bytes());
    buf.extend_from_slice(&request_id.to_le_bytes());
    buf.extend_from_slice(&1u32.to_le_bytes()); // MajorVersion
    buf.extend_from_slice(&0u32.to_le_bytes()); // MinorVersion
    buf.extend_from_slice(&max_transfer_size.to_le_bytes());
    buf
}

pub fn encode_rndis_query(request_id: u32, oid: u32, info_buffer: &[u8]) -> Vec<u8> {
    let total = RNDIS_QUERY_MSG_HEADER_SIZE + info_buffer.len();
    let mut buf = Vec::with_capacity(total);
    buf.extend_from_slice(&RNDIS_QUERY_MSG.to_le_bytes());
    buf.extend_from_slice(&(total as u32).to_le_bytes());
    buf.extend_from_slice(&request_id.to_le_bytes());
    buf.extend_from_slice(&oid.to_le_bytes());
    buf.extend_from_slice(&(info_buffer.len() as u32).to_le_bytes());
    let off: u32 = if info_buffer.is_empty() { 0 } else { 20 }; // offset from byte 8
    buf.extend_from_slice(&off.to_le_bytes());
    buf.extend_from_slice(&0u32.to_le_bytes()); // DeviceVcHandle
    buf.extend_from_slice(info_buffer);
    buf
}

pub fn encode_rndis_set(request_id: u32, oid: u32, info_buffer: &[u8]) -> Vec<u8> {
    let total = RNDIS_SET_MSG_HEADER_SIZE + info_buffer.len();
    let mut buf = Vec::with_capacity(total);
    buf.extend_from_slice(&RNDIS_SET_MSG.to_le_bytes());
    buf.extend_from_slice(&(total as u32).to_le_bytes());
    buf.extend_from_slice(&request_id.to_le_bytes());
    buf.extend_from_slice(&oid.to_le_bytes());
    buf.extend_from_slice(&(info_buffer.len() as u32).to_le_bytes());
    let off: u32 = if info_buffer.is_empty() { 0 } else { 20 }; // offset from byte 8
    buf.extend_from_slice(&off.to_le_bytes());
    buf.extend_from_slice(&0u32.to_le_bytes()); // DeviceVcHandle
    buf.extend_from_slice(info_buffer);
    buf
}

pub fn encode_rndis_set_u32(request_id: u32, oid: u32, value: u32) -> Vec<u8> {
    encode_rndis_set(request_id, oid, &value.to_le_bytes())
}

pub fn encode_rndis_keepalive(request_id: u32) -> Vec<u8> {
    let mut buf = Vec::with_capacity(RNDIS_KEEPALIVE_MSG_SIZE);
    buf.extend_from_slice(&RNDIS_KEEPALIVE_MSG.to_le_bytes());
    buf.extend_from_slice(&(RNDIS_KEEPALIVE_MSG_SIZE as u32).to_le_bytes());
    buf.extend_from_slice(&request_id.to_le_bytes());
    buf
}

#[allow(dead_code)]
pub fn encode_rndis_keepalive_cmplt(request_id: u32, status: u32) -> Vec<u8> {
    let mut buf = Vec::with_capacity(RNDIS_KEEPALIVE_CMPLT_MIN_SIZE);
    buf.extend_from_slice(&RNDIS_KEEPALIVE_CMPLT.to_le_bytes());
    buf.extend_from_slice(&(RNDIS_KEEPALIVE_CMPLT_MIN_SIZE as u32).to_le_bytes());
    buf.extend_from_slice(&request_id.to_le_bytes());
    buf.extend_from_slice(&status.to_le_bytes());
    buf
}

pub fn encode_rndis_halt(request_id: u32) -> Vec<u8> {
    let mut buf = Vec::with_capacity(RNDIS_HALT_MSG_SIZE);
    buf.extend_from_slice(&RNDIS_HALT_MSG.to_le_bytes());
    buf.extend_from_slice(&(RNDIS_HALT_MSG_SIZE as u32).to_le_bytes());
    buf.extend_from_slice(&request_id.to_le_bytes());
    buf
}

pub fn decode_rndis_initialize_cmplt(data: &[u8]) -> Option<RndisInitComplete> {
    if data.len() < RNDIS_INIT_CMPLT_MIN_SIZE {
        return None;
    }
    let msg_type = read_le32(data, 0)?;
    let msg_len = read_le32(data, 4)? as usize;
    if msg_type != RNDIS_INITIALIZE_CMPLT
        || msg_len < RNDIS_INIT_CMPLT_MIN_SIZE
        || msg_len > data.len()
    {
        return None;
    }
    let mut max_packets = read_le32(data, 32)?;
    let mut max_transfer = read_le32(data, 36)?;
    if max_packets == 0 {
        max_packets = 1;
    }
    if max_transfer > MAX_ALLOWED_RNDIS_TRANSFER_SIZE {
        max_transfer = MAX_ALLOWED_RNDIS_TRANSFER_SIZE;
    }
    Some(RndisInitComplete {
        request_id: read_le32(data, 8)?,
        status: read_le32(data, 12)?,
        major_version: read_le32(data, 16)?,
        minor_version: read_le32(data, 20)?,
        device_flags: read_le32(data, 24)?,
        medium: read_le32(data, 28)?,
        max_packets_per_transfer: max_packets,
        max_transfer_size: max_transfer,
        packet_alignment_factor: read_le32(data, 40)?,
    })
}

pub fn decode_rndis_query_cmplt(data: &[u8]) -> Option<RndisQueryComplete> {
    if data.len() < RNDIS_QUERY_CMPLT_MIN_SIZE {
        return None;
    }
    let msg_type = read_le32(data, 0)?;
    let msg_len = read_le32(data, 4)? as usize;
    if msg_type != RNDIS_QUERY_CMPLT
        || msg_len < RNDIS_QUERY_CMPLT_MIN_SIZE
        || msg_len > data.len()
    {
        return None;
    }
    let request_id = read_le32(data, 8)?;
    let status = read_le32(data, 12)?;
    let info_len = read_le32(data, 16)? as usize;
    let info_off = read_le32(data, 20)? as usize;
    let mut info_buffer = Vec::new();
    if info_len > 0 {
        // InformationBufferOffset is relative to RequestId (byte offset 8).
        let start = info_off.checked_add(8)?;
        if start < RNDIS_QUERY_CMPLT_MIN_SIZE || start > msg_len || info_len > msg_len - start {
            return None;
        }
        info_buffer.extend_from_slice(&data[start..start + info_len]);
    }
    Some(RndisQueryComplete {
        request_id,
        status,
        info_buffer,
    })
}

pub fn decode_rndis_set_cmplt(data: &[u8]) -> Option<RndisSetComplete> {
    if data.len() < RNDIS_SET_CMPLT_MIN_SIZE {
        return None;
    }
    let msg_type = read_le32(data, 0)?;
    let msg_len = read_le32(data, 4)? as usize;
    if msg_type != RNDIS_SET_CMPLT || msg_len < RNDIS_SET_CMPLT_MIN_SIZE || msg_len > data.len() {
        return None;
    }
    Some(RndisSetComplete {
        request_id: read_le32(data, 8)?,
        status: read_le32(data, 12)?,
    })
}

pub fn decode_rndis_keepalive_cmplt(data: &[u8]) -> Option<RndisKeepaliveComplete> {
    if data.len() < RNDIS_KEEPALIVE_CMPLT_MIN_SIZE {
        return None;
    }
    let msg_type = read_le32(data, 0)?;
    let msg_len = read_le32(data, 4)? as usize;
    if msg_type != RNDIS_KEEPALIVE_CMPLT
        || msg_len < RNDIS_KEEPALIVE_CMPLT_MIN_SIZE
        || msg_len > data.len()
    {
        return None;
    }
    Some(RndisKeepaliveComplete {
        request_id: read_le32(data, 8)?,
        status: read_le32(data, 12)?,
    })
}

#[allow(dead_code)]
pub fn decode_rndis_keepalive_msg(data: &[u8]) -> Option<RndisKeepaliveMsg> {
    if data.len() < RNDIS_KEEPALIVE_MSG_SIZE {
        return None;
    }
    let msg_type = read_le32(data, 0)?;
    let msg_len = read_le32(data, 4)? as usize;
    if msg_type != RNDIS_KEEPALIVE_MSG
        || msg_len < RNDIS_KEEPALIVE_MSG_SIZE
        || msg_len > data.len()
    {
        return None;
    }
    Some(RndisKeepaliveMsg {
        request_id: read_le32(data, 8)?,
    })
}

/// Per MS-RNDIS and Linux `f_rndis.c` (Android/HarmonyOS),
/// `GET_ENCAPSULATED_RESPONSE` returns a 0-byte transfer or a 1-byte `{0x00}`
/// stub when no reply is queued yet.
pub fn is_rndis_control_response_pending(data: &[u8]) -> bool {
    data.len() < 8
}

pub fn parse_rndis_mac_address(info_buffer: &[u8]) -> Option<[u8; 6]> {
    info_buffer.get(..6)?.try_into().ok()
}

pub fn parse_rndis_u32(info_buffer: &[u8]) -> Option<u32> {
    read_le32(info_buffer, 0)
}

pub fn append_rndis_packet_msg(
    out_buffer: &mut Vec<u8>,
    ethernet_frame: &[u8],
    alignment_factor: u32,
) -> bool {
    if ethernet_frame.len() < MIN_ETHERNET_FRAME_SIZE
        || ethernet_frame.len() > MAX_ETHERNET_FRAME_SIZE
    {
        return false;
    }
    let align = effective_alignment_bytes(alignment_factor);
    let Some(msg_len) = align_up(RNDIS_PACKET_HEADER_SIZE + ethernet_frame.len(), align) else {
        return false;
    };
    let base = out_buffer.len();
    out_buffer.resize(base + msg_len, 0);
    let hdr = &mut out_buffer[base..base + RNDIS_PACKET_HEADER_SIZE];
    hdr[0..4].copy_from_slice(&RNDIS_PACKET_MSG.to_le_bytes());
    hdr[4..8].copy_from_slice(&(msg_len as u32).to_le_bytes());
    hdr[8..12].copy_from_slice(&((RNDIS_PACKET_HEADER_SIZE - 8) as u32).to_le_bytes());
    hdr[12..16].copy_from_slice(&(ethernet_frame.len() as u32).to_le_bytes());
    let payload_start = base + RNDIS_PACKET_HEADER_SIZE;
    out_buffer[payload_start..payload_start + ethernet_frame.len()]
        .copy_from_slice(ethernet_frame);
    true
}

#[allow(dead_code)]
pub fn encode_rndis_packet_msg(ethernet_frame: &[u8], alignment_factor: u32) -> Vec<u8> {
    let mut buf = Vec::new();
    if append_rndis_packet_msg(&mut buf, ethernet_frame, alignment_factor) {
        buf
    } else {
        Vec::new()
    }
}

/// Aggregates as many frames as fit within `max_transfer_size` and `max_packets`.
/// Returns `(encoded_bulk_bytes, frames_consumed_from_input)`.
pub fn encode_rndis_aggregated_packets(
    ethernet_frames: &[Vec<u8>],
    max_transfer_size: usize,
    max_packets: u32,
    alignment_factor: u32,
) -> (Vec<u8>, usize) {
    let mut frames_encoded = 0usize;
    let mut out = Vec::new();
    if ethernet_frames.is_empty()
        || max_packets == 0
        || max_transfer_size < RNDIS_PACKET_HEADER_SIZE + MIN_ETHERNET_FRAME_SIZE
    {
        return (out, 0);
    }
    let align = effective_alignment_bytes(alignment_factor);
    let max_pkts = max_packets as usize;
    for frame in ethernet_frames {
        if frames_encoded >= max_pkts {
            break;
        }
        if frame.len() < MIN_ETHERNET_FRAME_SIZE || frame.len() > MAX_ETHERNET_FRAME_SIZE {
            // Skip invalid frame rather than wedging the queue.
            frames_encoded += 1;
            continue;
        }
        let Some(msg_len) = align_up(RNDIS_PACKET_HEADER_SIZE + frame.len(), align) else {
            frames_encoded += 1;
            continue;
        };
        if out.len().saturating_add(msg_len) > max_transfer_size {
            if out.is_empty() {
                // Never silently stall on a single frame larger than max_transfer_size.
                frames_encoded += 1;
                continue;
            }
            break;
        }
        if append_rndis_packet_msg(&mut out, frame, alignment_factor) {
            frames_encoded += 1;
        }
    }
    (out, frames_encoded)
}

/// Decodes one or more aggregated `REMOTE_NDIS_PACKET_MSG` records inside a
/// single USB bulk transfer. Zero-copy: returned slices reference `bulk_data`.
pub fn decode_rndis_packet_msgs(bulk_data: &[u8]) -> RndisPacketDecodeResult<'_> {
    let mut result = RndisPacketDecodeResult {
        status: RndisDecodeStatus::Ok,
        frames: Vec::new(),
        bytes_consumed: 0,
    };
    if bulk_data.is_empty() {
        return result;
    }

    let mut offset = 0usize;
    while offset < bulk_data.len() {
        let remaining = bulk_data.len() - offset;
        let tail = &bulk_data[offset..];

        // Many Android/HarmonyOS gadgets pad the end of an aggregated USB
        // transfer with zero bytes to avoid ZLP or hit alignment.
        if remaining < 4 {
            if is_all_zero(tail) {
                offset = bulk_data.len();
                break;
            }
            result.status = RndisDecodeStatus::Truncated;
            break;
        }

        let Some(msg_type) = read_le32(tail, 0) else {
            result.status = RndisDecodeStatus::Truncated;
            break;
        };
        if msg_type == 0 && is_all_zero(tail) {
            offset = bulk_data.len();
            break;
        }
        if remaining < RNDIS_PACKET_HEADER_SIZE {
            result.status = RndisDecodeStatus::Truncated;
            break;
        }
        if msg_type != RNDIS_PACKET_MSG {
            result.status = RndisDecodeStatus::BadType;
            break;
        }

        let msg_len = read_le32(tail, 4).unwrap_or(0) as usize;
        if msg_len < RNDIS_PACKET_HEADER_SIZE || msg_len > remaining {
            result.status = RndisDecodeStatus::BadLength;
            break;
        }

        let data_offset = read_le32(tail, 8).unwrap_or(0) as usize;
        let data_length = read_le32(tail, 12).unwrap_or(0) as usize;

        // data_offset is relative to byte 8 of the message (DataOffset field).
        if data_offset > msg_len - 8 {
            result.status = RndisDecodeStatus::Overflow;
            break;
        }
        let payload_rel = data_offset + 8;
        if payload_rel < RNDIS_PACKET_HEADER_SIZE || data_length > msg_len - payload_rel {
            result.status = RndisDecodeStatus::Overflow;
            break;
        }
        if !(MIN_ETHERNET_FRAME_SIZE..=MAX_ETHERNET_FRAME_SIZE).contains(&data_length) {
            result.status = RndisDecodeStatus::BadFrameLength;
            break;
        }

        result
            .frames
            .push(&tail[payload_rel..payload_rel + data_length]);
        offset += msg_len;
    }

    result.bytes_consumed = offset;
    result
}

pub fn format_mac_address(mac: &[u8; 6]) -> String {
    format!(
        "{:02x}:{:02x}:{:02x}:{:02x}:{:02x}:{:02x}",
        mac[0], mac[1], mac[2], mac[3], mac[4], mac[5]
    )
}

pub fn sanitize_host_mac(device_mac: [u8; 6], seed: u32) -> [u8; 6] {
    let all_zero = device_mac.iter().all(|&b| b == 0x00);
    let all_ff = device_mac.iter().all(|&b| b == 0xFF);
    if all_zero || all_ff || (device_mac[0] & 0x01) != 0 {
        [
            0x02,
            0x44,
            0x4D,
            ((seed >> 16) & 0xFF) as u8,
            ((seed >> 8) & 0xFF) as u8,
            (seed & 0xFF) as u8,
        ]
    } else {
        let mut out = device_mac;
        out[0] = (out[0] & 0xFE) | 0x02;
        out[5] ^= 0x01;
        out
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    fn write_le32(buf: &mut [u8], off: usize, v: u32) {
        buf[off..off + 4].copy_from_slice(&v.to_le_bytes());
    }

    fn make_eth_frame(size: usize, tag: u8) -> Vec<u8> {
        let mut f = vec![tag; size];
        f[0] = 0x02;
        f[1] = 0x44;
        f[2] = 0x4D;
        f[12] = 0x08;
        f[13] = 0x00;
        f
    }

    #[test]
    fn initialize_roundtrip() {
        let req = encode_rndis_initialize(42, 32_768);
        assert_eq!(req.len(), RNDIS_INIT_MSG_SIZE);
        assert_eq!(read_le32(&req, 0), Some(RNDIS_INITIALIZE_MSG));
        assert_eq!(read_le32(&req, 4), Some(RNDIS_INIT_MSG_SIZE as u32));
        assert_eq!(read_le32(&req, 8), Some(42));
        assert_eq!(read_le32(&req, 12), Some(1));
        assert_eq!(read_le32(&req, 16), Some(0));
        assert_eq!(read_le32(&req, 20), Some(32_768));

        let mut cmplt = vec![0u8; 52];
        write_le32(&mut cmplt, 0, RNDIS_INITIALIZE_CMPLT);
        write_le32(&mut cmplt, 4, 52);
        write_le32(&mut cmplt, 8, 42);
        write_le32(&mut cmplt, 12, RNDIS_STATUS_SUCCESS);
        write_le32(&mut cmplt, 16, 1);
        write_le32(&mut cmplt, 20, 0);
        write_le32(&mut cmplt, 24, 1);
        write_le32(&mut cmplt, 28, 0);
        write_le32(&mut cmplt, 32, 8);
        write_le32(&mut cmplt, 36, 16_384);
        write_le32(&mut cmplt, 40, 2);

        let parsed = decode_rndis_initialize_cmplt(&cmplt).unwrap();
        assert_eq!(parsed.request_id, 42);
        assert_eq!(parsed.status, RNDIS_STATUS_SUCCESS);
        assert_eq!(parsed.max_packets_per_transfer, 8);
        assert_eq!(parsed.max_transfer_size, 16_384);
        assert_eq!(parsed.packet_alignment_factor, 2);

        // Truncated buffer rejected.
        assert!(decode_rndis_initialize_cmplt(&cmplt[..40]).is_none());
        // Wrong type rejected.
        write_le32(&mut cmplt, 0, RNDIS_QUERY_CMPLT);
        assert!(decode_rndis_initialize_cmplt(&cmplt).is_none());
    }

    #[test]
    fn query_set_keepalive_halt() {
        let q = encode_rndis_query(7, OID_802_3_CURRENT_ADDRESS, &[]);
        assert_eq!(q.len(), RNDIS_QUERY_MSG_HEADER_SIZE);
        assert_eq!(read_le32(&q, 0), Some(RNDIS_QUERY_MSG));
        assert_eq!(read_le32(&q, 12), Some(OID_802_3_CURRENT_ADDRESS));

        let mut qc_raw = vec![0u8; 30];
        write_le32(&mut qc_raw, 0, RNDIS_QUERY_CMPLT);
        write_le32(&mut qc_raw, 4, 30);
        write_le32(&mut qc_raw, 8, 7);
        write_le32(&mut qc_raw, 12, RNDIS_STATUS_SUCCESS);
        write_le32(&mut qc_raw, 16, 6);
        write_le32(&mut qc_raw, 20, 16); // 8 + 16 = 24
        qc_raw[24..30].copy_from_slice(&[0xAA, 0xBB, 0xCC, 0xDD, 0xEE, 0x02]);

        let qc = decode_rndis_query_cmplt(&qc_raw).unwrap();
        assert_eq!(qc.info_buffer.len(), 6);
        let mac = parse_rndis_mac_address(&qc.info_buffer).unwrap();
        assert_eq!(format_mac_address(&mac), "aa:bb:cc:dd:ee:02");

        // Query overflow rejected.
        write_le32(&mut qc_raw, 20, 0xFFFF_FFF0);
        assert!(decode_rndis_query_cmplt(&qc_raw).is_none());

        let host_mac = sanitize_host_mac(mac, 0x123456);
        assert_eq!(host_mac[0] & 0x01, 0); // unicast
        assert_ne!(host_mac[0] & 0x02, 0); // locally administered
        assert_ne!(host_mac, mac);

        let set_msg = encode_rndis_set_u32(8, OID_GEN_CURRENT_PACKET_FILTER, DEFAULT_PACKET_FILTER);
        assert_eq!(set_msg.len(), RNDIS_SET_MSG_HEADER_SIZE + 4);
        assert_eq!(read_le32(&set_msg, 0), Some(RNDIS_SET_MSG));
        assert_eq!(read_le32(&set_msg, 12), Some(OID_GEN_CURRENT_PACKET_FILTER));
        assert_eq!(read_le32(&set_msg, 28), Some(DEFAULT_PACKET_FILTER));

        let mut sc_raw = vec![0u8; 16];
        write_le32(&mut sc_raw, 0, RNDIS_SET_CMPLT);
        write_le32(&mut sc_raw, 4, 16);
        write_le32(&mut sc_raw, 8, 8);
        write_le32(&mut sc_raw, 12, RNDIS_STATUS_SUCCESS);
        let sc = decode_rndis_set_cmplt(&sc_raw).unwrap();
        assert_eq!(sc.status, RNDIS_STATUS_SUCCESS);

        let ka = encode_rndis_keepalive(9);
        assert_eq!(ka.len(), RNDIS_KEEPALIVE_MSG_SIZE);
        let ka_in = decode_rndis_keepalive_msg(&ka).unwrap();
        assert_eq!(ka_in.request_id, 9);

        let ka_cmplt = encode_rndis_keepalive_cmplt(9, RNDIS_STATUS_SUCCESS);
        let ka_out = decode_rndis_keepalive_cmplt(&ka_cmplt).unwrap();
        assert_eq!(ka_out.request_id, 9);

        let halt = encode_rndis_halt(10);
        assert_eq!(halt.len(), RNDIS_HALT_MSG_SIZE);
        assert_eq!(read_le32(&halt, 0), Some(RNDIS_HALT_MSG));

        // 0-byte and 1-byte {0x00} stubs must be treated as pending replies.
        assert!(is_rndis_control_response_pending(&[]));
        assert!(is_rndis_control_response_pending(&[0x00]));
        assert!(is_rndis_control_response_pending(&[0u8; 7]));
        assert!(!is_rndis_control_response_pending(&ka_cmplt));
        assert!(!is_rndis_control_response_pending(&sc_raw));
    }

    #[test]
    fn single_and_aggregated_packet_framing() {
        let f1 = make_eth_frame(60, 0x11);
        let f2 = make_eth_frame(1514, 0x22);
        let f3 = make_eth_frame(14, 0x33);

        let single = encode_rndis_packet_msg(&f1, 2);
        assert!(!single.is_empty());
        let dec_single = decode_rndis_packet_msgs(&single);
        assert_eq!(dec_single.status, RndisDecodeStatus::Ok);
        assert_eq!(dec_single.frames.len(), 1);
        assert_eq!(dec_single.frames[0], f1.as_slice());

        // Multi-packet aggregation with alignment + trailing zero padding.
        let batch = vec![f1.clone(), f2.clone(), f3.clone()];
        let (mut agg, encoded) = encode_rndis_aggregated_packets(&batch, 16_384, 8, 2);
        assert_eq!(encoded, 3);
        agg.resize(agg.len() + 12, 0); // trailing gadget padding
        let dec_agg = decode_rndis_packet_msgs(&agg);
        assert_eq!(dec_agg.status, RndisDecodeStatus::Ok);
        assert_eq!(dec_agg.frames.len(), 3);
        assert_eq!(dec_agg.frames[0], f1.as_slice());
        assert_eq!(dec_agg.frames[1], f2.as_slice());
        assert_eq!(dec_agg.frames[2], f3.as_slice());
        assert_eq!(dec_agg.frames[1][100], 0x22);

        // Respects max_transfer_size boundary.
        let (limited, encoded_lim) = encode_rndis_aggregated_packets(&batch, 1600, 8, 2);
        assert_eq!(encoded_lim, 1);
        let dec_limited = decode_rndis_packet_msgs(&limited);
        assert_eq!(dec_limited.status, RndisDecodeStatus::Ok);
        assert_eq!(dec_limited.frames.len(), 1);
    }

    #[test]
    fn malformed_packet_rejection() {
        // Too short / too large Ethernet frame on encode.
        assert!(encode_rndis_packet_msg(&[0u8; 10], 0).is_empty());
        assert!(encode_rndis_packet_msg(&[0u8; 3000], 0).is_empty());

        // Bad message type.
        let mut bad = vec![0u8; 64];
        write_le32(&mut bad, 0, 0x1234_5678);
        write_le32(&mut bad, 4, 64);
        assert_eq!(
            decode_rndis_packet_msgs(&bad).status,
            RndisDecodeStatus::BadType
        );

        // Length exceeds buffer.
        let mut bad_len = vec![0u8; 64];
        write_le32(&mut bad_len, 0, RNDIS_PACKET_MSG);
        write_le32(&mut bad_len, 4, 128);
        assert_eq!(
            decode_rndis_packet_msgs(&bad_len).status,
            RndisDecodeStatus::BadLength
        );

        // data_offset overflow.
        let mut bad_off = vec![0u8; 64];
        write_le32(&mut bad_off, 0, RNDIS_PACKET_MSG);
        write_le32(&mut bad_off, 4, 64);
        write_le32(&mut bad_off, 8, 0xFFFF_FFF0);
        write_le32(&mut bad_off, 12, 20);
        assert_eq!(
            decode_rndis_packet_msgs(&bad_off).status,
            RndisDecodeStatus::Overflow
        );

        // data_offset + data_length past msg_len.
        let mut bad_span = vec![0u8; 64];
        write_le32(&mut bad_span, 0, RNDIS_PACKET_MSG);
        write_le32(&mut bad_span, 4, 64);
        write_le32(&mut bad_span, 8, 36);
        write_le32(&mut bad_span, 12, 40); // 44 + 40 > 64
        assert_eq!(
            decode_rndis_packet_msgs(&bad_span).status,
            RndisDecodeStatus::Overflow
        );

        // Frame shorter than 14 bytes.
        let mut short_frame = vec![0u8; 64];
        write_le32(&mut short_frame, 0, RNDIS_PACKET_MSG);
        write_le32(&mut short_frame, 4, 64);
        write_le32(&mut short_frame, 8, 36);
        write_le32(&mut short_frame, 12, 10);
        assert_eq!(
            decode_rndis_packet_msgs(&short_frame).status,
            RndisDecodeStatus::BadFrameLength
        );
    }
}
