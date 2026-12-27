//! H.264/HEVC Annex-B NAL unit parsing, parameter-set collection, and
//! AVCC/HVCC length-prefixed conversion.

const H264_SPS: u8 = 7;
const H264_PPS: u8 = 8;
const H264_IDR: u8 = 5;
const HEVC_VPS: u8 = 32;
const HEVC_SPS: u8 = 33;
const HEVC_PPS: u8 = 34;

/// A single NAL unit span (excluding its Annex-B start code).
#[derive(Debug, Clone, Copy, PartialEq, Eq, Default)]
pub struct NalUnit {
    pub offset: usize,
    pub size: usize,
}

fn start_code_length(bytes: &[u8], offset: usize) -> usize {
    if offset + 3 <= bytes.len()
        && bytes[offset] == 0
        && bytes[offset + 1] == 0
        && bytes[offset + 2] == 1
    {
        return 3;
    }
    if offset + 4 <= bytes.len()
        && bytes[offset] == 0
        && bytes[offset + 1] == 0
        && bytes[offset + 2] == 0
        && bytes[offset + 3] == 1
    {
        return 4;
    }
    0
}

fn append_start_code(out: &mut Vec<u8>) {
    out.extend_from_slice(&[0, 0, 0, 1]);
}

/// Returns `true` if `bytes` begins with a 3-byte or 4-byte Annex-B start code.
#[must_use]
pub fn looks_like_annex_b(bytes: &[u8]) -> bool {
    start_code_length(bytes, 0) != 0
}

/// Splits an Annex-B bitstream into NAL unit ranges (excluding start codes).
#[must_use]
pub fn split_annex_b(bytes: &[u8]) -> Vec<NalUnit> {
    let mut units = Vec::new();
    let mut cursor = 0usize;
    let mut current_start = 0usize;
    let mut in_nal = false;
    while cursor + 3 <= bytes.len() {
        let prefix = start_code_length(bytes, cursor);
        if prefix == 0 {
            cursor += 1;
            continue;
        }
        if in_nal && cursor > current_start {
            units.push(NalUnit {
                offset: current_start,
                size: cursor - current_start,
            });
        }
        cursor += prefix;
        current_start = cursor;
        in_nal = true;
    }
    if in_nal && current_start < bytes.len() {
        units.push(NalUnit {
            offset: current_start,
            size: bytes.len() - current_start,
        });
    }
    units
}

/// Returns `true` if `nal_header` denotes SPS/PPS (H.264) or VPS/SPS/PPS (HEVC).
#[must_use]
pub const fn is_parameter_set(nal_header: u8, hevc: bool) -> bool {
    if hevc {
        let nal_type = (nal_header >> 1) & 0x3F;
        nal_type == HEVC_VPS || nal_type == HEVC_SPS || nal_type == HEVC_PPS
    } else {
        let nal_type = nal_header & 0x1F;
        nal_type == H264_SPS || nal_type == H264_PPS
    }
}

/// Returns `true` if `nal_header` denotes an IDR (H.264) or IRAP (HEVC) keyframe NAL.
#[must_use]
pub const fn is_keyframe_nal(nal_header: u8, hevc: bool) -> bool {
    if hevc {
        let nal_type = (nal_header >> 1) & 0x3F;
        nal_type >= 16 && nal_type <= 23
    } else {
        (nal_header & 0x1F) == H264_IDR
    }
}

/// Extracts SPS/PPS (H.264) or VPS/SPS/PPS (HEVC) in 4-byte-start-code Annex-B form.
#[must_use]
pub fn collect_parameter_sets(annex_b: &[u8], hevc: bool) -> Vec<u8> {
    let mut out = Vec::new();
    for unit in split_annex_b(annex_b) {
        if unit.size == 0 {
            continue;
        }
        if !is_parameter_set(annex_b[unit.offset], hevc) {
            continue;
        }
        append_start_code(&mut out);
        out.extend_from_slice(&annex_b[unit.offset..unit.offset + unit.size]);
    }
    out
}

/// Accepts either Annex-B or 4-byte big-endian length-prefixed AVCC/HVCC input
/// and returns Annex-B bytes.
#[must_use]
pub fn to_annex_b(bytes: &[u8], _hevc: bool) -> Vec<u8> {
    if bytes.is_empty() {
        return Vec::new();
    }
    if bytes.len() >= 4
        && bytes[0] == 0
        && bytes[1] == 0
        && bytes[2] == 0
        && bytes[3] == 1
        && bytes.len() != 5
    {
        return bytes.to_vec();
    }

    let mut out = Vec::with_capacity(bytes.len());
    let mut offset = 0usize;
    let mut valid_length_prefixed = true;
    while offset < bytes.len() {
        if offset + 4 > bytes.len() {
            valid_length_prefixed = false;
            break;
        }
        let length = u32::from_be_bytes([
            bytes[offset],
            bytes[offset + 1],
            bytes[offset + 2],
            bytes[offset + 3],
        ]) as usize;
        offset += 4;
        if length == 0 || length > bytes.len() - offset {
            valid_length_prefixed = false;
            break;
        }
        append_start_code(&mut out);
        out.extend_from_slice(&bytes[offset..offset + length]);
        offset += length;
    }
    if valid_length_prefixed && offset == bytes.len() && !out.is_empty() {
        return out;
    }
    bytes.to_vec()
}
