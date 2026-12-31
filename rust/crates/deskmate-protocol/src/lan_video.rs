//! Encrypted LAN UDP video (`'D','V'` v1/v2 + FEC), ABR controller, and UDP audio (`'D','A'`).
//!
//! 1:1 port of `core/include/deskmate/lan_video.hpp` and `core/src/lan_video.cpp`.

use crate::lan_crypto::{aead_open, aead_seal, secure_zero, AEAD_KEY_SIZE, AEAD_NONCE_SIZE};
use crate::lan_fec::{
    decode_missing, encode_parity, FecDecodeStats, LanFecPolicy, MAX_FEC_TOTAL_SHARDS,
};
use crate::protocol::{
    AudioCodec, AudioFrame, Header, LanFecMode, LanTransportFeedbackMessage, MessageType,
    K_AUDIO_FLAG_UPLINK_MIC, K_AUDIO_FLAG_VALID_MASK, K_DEFAULT_AUDIO_CHANNELS,
    K_DEFAULT_AUDIO_SAMPLE_RATE_HZ, K_LAN_MAX_LOSS_PPM, K_LAN_MAX_SHARD_PAYLOAD,
    K_LAN_MIN_SHARD_PAYLOAD, K_LAN_TRANSPORT_FEEDBACK_ENCODING_VERSION, K_MAX_AUDIO_SAMPLE_RATE_HZ,
    K_MIN_AUDIO_SAMPLE_RATE_HZ,
};
use crate::session::ReceivedAudioFrame;

pub const K_LAN_VIDEO_SHARD_HEADER_SIZE: usize = 32;
pub const K_LAN_VIDEO_SHARD_HEADER_SIZE_V2: usize = 36;
pub const K_LAN_VIDEO_SHARD_TAG_SIZE: usize = 16;
pub const K_DEFAULT_LAN_SHARD_PAYLOAD: usize = 1260;
pub const K_TAILSCALE_LAN_SHARD_PAYLOAD: usize = 1120;
pub const K_MAX_LAN_DATA_SHARDS: u8 = 200;
pub const K_MAX_LAN_PARITY_SHARDS: u8 = 55;
pub const K_LAN_VIDEO_SHARD_VERSION: u8 = 1;
pub const K_LAN_VIDEO_SHARD_VERSION_V2: u8 = 2;
pub const K_MAX_LAN_V2_BLOCK_DATA_SHARDS: u8 = 32;
pub const K_MAX_LAN_V2_BLOCKS_PER_FRAME: u8 = 64;

pub const K_LAN_VIDEO_SHARD_FLAG_KEY_FRAME: u8 = 0x01;
pub const K_LAN_VIDEO_SHARD_FLAG_RECOVERY_IDR: u8 = 0x02;
pub const K_LAN_VIDEO_SHARD_FLAG_FEC_PARITY: u8 = 0x04;
pub const K_LAN_VIDEO_SHARD_VALID_FLAGS_MASK: u8 = K_LAN_VIDEO_SHARD_FLAG_KEY_FRAME
    | K_LAN_VIDEO_SHARD_FLAG_RECOVERY_IDR
    | K_LAN_VIDEO_SHARD_FLAG_FEC_PARITY;

pub const K_MAX_IN_FLIGHT_LAN_VIDEO_FRAMES: usize = 8;
pub const K_MAX_LAN_FRAME_WAIT_US: u64 = 30_000;
pub const K_DEFAULT_LAN_REORDER_GRACE_US: u64 = 12_000;
pub const K_MAX_LAN_HELD_FRAMES: usize = 3;
pub const K_LAN_IDR_THROTTLE_US: u64 = 250_000;
pub const K_LAN_PACING_MAX_SPREAD_US: u64 = 750;
pub const K_LAN_PACING_SHARD_THRESHOLD: usize = 12;
pub const K_LAN_PACING_BURST_SIZE: usize = 4;

// Wrap-around safe serial number comparison (RFC 1982).
#[inline]
fn seq_is_older(candidate: u32, reference: u32) -> bool {
    (candidate.wrapping_sub(reference) as i32) < 0
}

#[inline]
fn seq_is_older_or_equal(candidate: u32, reference: u32) -> bool {
    (candidate.wrapping_sub(reference) as i32) <= 0
}

#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub struct LanVideoShardHeader {
    pub magic: [u8; 2],
    pub version: u8,
    pub flags: u8,
    pub session_nonce: u32,
    pub video_stream_id: u32,
    pub frame_seq: u32,
    pub shard_index: u8,
    pub data_shards: u8,
    pub parity_shards: u8,
    pub key_epoch: u8,
    pub frame_total_bytes: u32,
    pub timestamp_us: u64,
    // v2 multi-block fields (ignored in v1 32-byte wire header):
    pub block_index: u8,
    pub block_total: u8,
    pub block_payload_bytes: u16,
}

impl Default for LanVideoShardHeader {
    fn default() -> Self {
        Self {
            magic: *b"DV",
            version: K_LAN_VIDEO_SHARD_VERSION,
            flags: 0,
            session_nonce: 0,
            video_stream_id: 0,
            frame_seq: 0,
            shard_index: 0,
            data_shards: 0,
            parity_shards: 0,
            key_epoch: 0,
            frame_total_bytes: 0,
            timestamp_us: 0,
            block_index: 0,
            block_total: 1,
            block_payload_bytes: 0,
        }
    }
}

#[must_use]
pub fn encode_shard_header(header: &LanVideoShardHeader) -> [u8; K_LAN_VIDEO_SHARD_HEADER_SIZE] {
    let mut out = [0u8; K_LAN_VIDEO_SHARD_HEADER_SIZE];
    out[0] = header.magic[0];
    out[1] = header.magic[1];
    out[2] = header.version;
    out[3] = header.flags;
    out[4..8].copy_from_slice(&header.session_nonce.to_le_bytes());
    out[8..12].copy_from_slice(&header.video_stream_id.to_le_bytes());
    out[12..16].copy_from_slice(&header.frame_seq.to_le_bytes());
    out[16] = header.shard_index;
    out[17] = header.data_shards;
    out[18] = header.parity_shards;
    out[19] = header.key_epoch;
    out[20..24].copy_from_slice(&header.frame_total_bytes.to_le_bytes());
    out[24..32].copy_from_slice(&header.timestamp_us.to_le_bytes());
    out
}

#[must_use]
pub fn encode_shard_header_v2(
    header: &LanVideoShardHeader,
) -> [u8; K_LAN_VIDEO_SHARD_HEADER_SIZE_V2] {
    let mut out = [0u8; K_LAN_VIDEO_SHARD_HEADER_SIZE_V2];
    out[0] = header.magic[0];
    out[1] = header.magic[1];
    out[2] = K_LAN_VIDEO_SHARD_VERSION_V2;
    out[3] = header.flags;
    out[4..8].copy_from_slice(&header.session_nonce.to_le_bytes());
    out[8..12].copy_from_slice(&header.video_stream_id.to_le_bytes());
    out[12..16].copy_from_slice(&header.frame_seq.to_le_bytes());
    out[16] = header.shard_index;
    out[17] = header.data_shards;
    out[18] = header.parity_shards;
    out[19] = header.key_epoch;
    out[20..24].copy_from_slice(&header.frame_total_bytes.to_le_bytes());
    out[24..32].copy_from_slice(&header.timestamp_us.to_le_bytes());
    out[32] = header.block_index;
    out[33] = header.block_total;
    out[34..36].copy_from_slice(&header.block_payload_bytes.to_le_bytes());
    out
}

#[must_use]
pub fn decode_shard_header(bytes: &[u8]) -> Option<LanVideoShardHeader> {
    if bytes.len() < K_LAN_VIDEO_SHARD_HEADER_SIZE || bytes[0] != b'D' || bytes[1] != b'V' {
        return None;
    }
    let version = bytes[2];
    if version != K_LAN_VIDEO_SHARD_VERSION && version != K_LAN_VIDEO_SHARD_VERSION_V2 {
        return None;
    }
    if version == K_LAN_VIDEO_SHARD_VERSION_V2 && bytes.len() < K_LAN_VIDEO_SHARD_HEADER_SIZE_V2 {
        return None;
    }
    if (bytes[3] & !K_LAN_VIDEO_SHARD_VALID_FLAGS_MASK) != 0 {
        return None;
    }

    let mut hdr = LanVideoShardHeader {
        magic: [bytes[0], bytes[1]],
        version,
        flags: bytes[3],
        session_nonce: u32::from_le_bytes(bytes[4..8].try_into().unwrap()),
        video_stream_id: u32::from_le_bytes(bytes[8..12].try_into().unwrap()),
        frame_seq: u32::from_le_bytes(bytes[12..16].try_into().unwrap()),
        shard_index: bytes[16],
        data_shards: bytes[17],
        parity_shards: bytes[18],
        key_epoch: bytes[19],
        frame_total_bytes: u32::from_le_bytes(bytes[20..24].try_into().unwrap()),
        timestamp_us: u64::from_le_bytes(bytes[24..32].try_into().unwrap()),
        block_index: 0,
        block_total: 1,
        block_payload_bytes: 0,
    };

    if hdr.session_nonce == 0
        || hdr.video_stream_id == 0
        || hdr.data_shards == 0
        || hdr.parity_shards > K_MAX_LAN_PARITY_SHARDS
        || hdr.data_shards as usize + hdr.parity_shards as usize > MAX_FEC_TOTAL_SHARDS
        || hdr.shard_index as u16 >= hdr.data_shards as u16 + hdr.parity_shards as u16
        || hdr.frame_total_bytes == 0
    {
        return None;
    }

    if version == K_LAN_VIDEO_SHARD_VERSION {
        if hdr.data_shards > K_MAX_LAN_DATA_SHARDS {
            return None;
        }
    } else {
        if hdr.data_shards > K_MAX_LAN_V2_BLOCK_DATA_SHARDS {
            return None;
        }
        hdr.block_index = bytes[32];
        hdr.block_total = bytes[33];
        hdr.block_payload_bytes = u16::from_le_bytes(bytes[34..36].try_into().unwrap());
        if hdr.block_total == 0
            || hdr.block_total > K_MAX_LAN_V2_BLOCKS_PER_FRAME
            || hdr.block_index >= hdr.block_total
            || hdr.block_payload_bytes == 0
            || hdr.block_payload_bytes as u32 > hdr.frame_total_bytes
            || hdr.block_payload_bytes as u32
                > hdr.data_shards as u32 * K_LAN_MAX_SHARD_PAYLOAD as u32
        {
            return None;
        }
    }

    let flag_parity = (hdr.flags & K_LAN_VIDEO_SHARD_FLAG_FEC_PARITY) != 0;
    let idx_parity = hdr.shard_index >= hdr.data_shards;
    if flag_parity != idx_parity {
        return None;
    }
    Some(hdr)
}

/// Video v1 nonce domain: bytes `[10..11] == 0x0000`.
#[must_use]
pub fn build_shard_nonce(
    session_nonce: u32,
    key_epoch: u8,
    frame_seq: u32,
    shard_index: u8,
) -> [u8; AEAD_NONCE_SIZE] {
    let mut nonce = [0u8; AEAD_NONCE_SIZE];
    let mixed = session_nonce ^ ((key_epoch as u32) << 24);
    nonce[0..4].copy_from_slice(&mixed.to_le_bytes());
    nonce[4..8].copy_from_slice(&frame_seq.to_le_bytes());
    nonce[8..10].copy_from_slice(&(shard_index as u16).to_le_bytes());
    nonce[10..12].copy_from_slice(&0u16.to_le_bytes());
    nonce
}

/// Video v2 nonce domain: bytes `[10..11] == 0x8000 | block_index`.
#[must_use]
pub fn build_shard_nonce_v2(
    session_nonce: u32,
    key_epoch: u8,
    frame_seq: u32,
    block_index: u8,
    shard_index: u8,
) -> [u8; AEAD_NONCE_SIZE] {
    let mut nonce = [0u8; AEAD_NONCE_SIZE];
    let mixed = session_nonce ^ ((key_epoch as u32) << 24);
    nonce[0..4].copy_from_slice(&mixed.to_le_bytes());
    nonce[4..8].copy_from_slice(&frame_seq.to_le_bytes());
    nonce[8..10].copy_from_slice(&(shard_index as u16).to_le_bytes());
    nonce[10..12].copy_from_slice(&(0x8000u16 | block_index as u16).to_le_bytes());
    nonce
}

#[derive(Debug, Clone, Copy, PartialEq, Eq, Hash, Default)]
#[repr(u8)]
pub enum LanFragmentStatus {
    #[default]
    Ok = 0,
    EmptyPayload = 1,
    InvalidArgument = 2,
    ExceedsUdpBlockLimit = 3,
}

#[derive(Debug, Clone, PartialEq, Eq)]
pub struct LanFragmentResult {
    pub status: LanFragmentStatus,
    pub datagrams: Vec<Vec<u8>>,
    pub pacing_interval_us: u32,
    pub data_shards: u8,
    pub parity_shards: u8,
    pub total_data_shards: u16,
    pub total_parity_shards: u16,
    pub block_count: u8,
}

impl Default for LanFragmentResult {
    fn default() -> Self {
        Self {
            status: LanFragmentStatus::Ok,
            datagrams: Vec::new(),
            pacing_interval_us: 0,
            data_shards: 0,
            parity_shards: 0,
            total_data_shards: 0,
            total_parity_shards: 0,
            block_count: 1,
        }
    }
}

pub struct LanVideoFragmenter {
    key: [u8; AEAD_KEY_SIZE],
    session_nonce: u32,
    video_stream_id: u32,
    key_epoch: u8,
    max_shard_payload: usize,
    multi_block_enabled: bool,
    data_scratch: Vec<Vec<u8>>,
    parity_scratch: Vec<Vec<u8>>,
}

impl LanVideoFragmenter {
    #[must_use]
    pub fn new(
        udp_video_key: [u8; AEAD_KEY_SIZE],
        session_nonce: u32,
        video_stream_id: u32,
        key_epoch: u8,
        max_shard_payload: usize,
    ) -> Self {
        Self {
            key: udp_video_key,
            session_nonce,
            video_stream_id,
            key_epoch,
            max_shard_payload: max_shard_payload.clamp(
                K_LAN_MIN_SHARD_PAYLOAD as usize,
                K_LAN_MAX_SHARD_PAYLOAD as usize,
            ),
            multi_block_enabled: false,
            data_scratch: Vec::new(),
            parity_scratch: Vec::new(),
        }
    }

    pub fn update_stream(&mut self, video_stream_id: u32, key_epoch: u8) {
        self.video_stream_id = video_stream_id;
        self.key_epoch = key_epoch;
    }

    pub fn set_max_shard_payload(&mut self, max_shard_payload: usize) {
        self.max_shard_payload = max_shard_payload.clamp(
            K_LAN_MIN_SHARD_PAYLOAD as usize,
            K_LAN_MAX_SHARD_PAYLOAD as usize,
        );
    }

    pub fn set_multi_block_enabled(&mut self, enabled: bool) {
        self.multi_block_enabled = enabled;
    }

    #[must_use]
    pub const fn multi_block_enabled(&self) -> bool {
        self.multi_block_enabled
    }

    #[must_use]
    pub const fn max_udp_frame_bytes(&self) -> usize {
        if self.multi_block_enabled {
            K_MAX_LAN_V2_BLOCKS_PER_FRAME as usize
                * K_MAX_LAN_V2_BLOCK_DATA_SHARDS as usize
                * self.max_shard_payload
        } else {
            K_MAX_LAN_DATA_SHARDS as usize * self.max_shard_payload
        }
    }

    #[allow(clippy::too_many_arguments)]
    fn encode_block(
        &mut self,
        block_bytes: &[u8],
        frame_total_bytes: usize,
        frame_seq: u32,
        timestamp_us: u64,
        base_flags: u8,
        k: u8,
        m: u8,
        block_index: u8,
        block_total: u8,
        use_v2: bool,
        out: &mut Vec<Vec<u8>>,
    ) -> bool {
        let k_usize = k as usize;
        let m_usize = m as usize;
        let shard_size = if k == 1 && m == 0 {
            block_bytes.len()
        } else {
            block_bytes.len().div_ceil(k_usize)
        };

        if self.data_scratch.len() < k_usize {
            self.data_scratch.resize_with(k_usize, Vec::new);
        }
        for (i, buf) in self.data_scratch.iter_mut().enumerate().take(k_usize) {
            buf.resize(shard_size, 0);
            let offset = i * shard_size;
            if offset < block_bytes.len() {
                let copy_len = shard_size.min(block_bytes.len() - offset);
                buf[..copy_len].copy_from_slice(&block_bytes[offset..offset + copy_len]);
                if copy_len < shard_size {
                    buf[copy_len..].fill(0);
                }
            } else {
                buf.fill(0);
            }
        }

        if m_usize > 0 {
            if self.parity_scratch.len() < m_usize {
                self.parity_scratch.resize_with(m_usize, Vec::new);
            }
            for parity in self.parity_scratch.iter_mut().take(m_usize) {
                parity.resize(shard_size, 0);
            }
            let data_slices: Vec<&[u8]> = self.data_scratch[..k_usize]
                .iter()
                .map(|v| &v[..shard_size])
                .collect();
            let mut parity_slices: Vec<&mut [u8]> = self.parity_scratch[..m_usize]
                .iter_mut()
                .map(|v| &mut v[..shard_size])
                .collect();
            if !encode_parity(&data_slices, &mut parity_slices, shard_size) {
                return false;
            }
        }

        let total = k_usize + m_usize;
        let hdr_size = if use_v2 {
            K_LAN_VIDEO_SHARD_HEADER_SIZE_V2
        } else {
            K_LAN_VIDEO_SHARD_HEADER_SIZE
        };

        for idx in 0..total {
            let is_parity = idx >= k_usize;
            let hdr = LanVideoShardHeader {
                magic: *b"DV",
                version: if use_v2 {
                    K_LAN_VIDEO_SHARD_VERSION_V2
                } else {
                    K_LAN_VIDEO_SHARD_VERSION
                },
                flags: base_flags
                    | if is_parity {
                        K_LAN_VIDEO_SHARD_FLAG_FEC_PARITY
                    } else {
                        0
                    },
                session_nonce: self.session_nonce,
                video_stream_id: self.video_stream_id,
                frame_seq,
                shard_index: idx as u8,
                data_shards: k,
                parity_shards: m,
                key_epoch: self.key_epoch,
                frame_total_bytes: frame_total_bytes as u32,
                timestamp_us,
                block_index,
                block_total,
                block_payload_bytes: if use_v2 { block_bytes.len() as u16 } else { 0 },
            };

            let mut dgram = vec![0u8; hdr_size + K_LAN_VIDEO_SHARD_TAG_SIZE + shard_size];
            let nonce = if use_v2 {
                dgram[..hdr_size].copy_from_slice(&encode_shard_header_v2(&hdr));
                build_shard_nonce_v2(
                    self.session_nonce,
                    self.key_epoch,
                    frame_seq,
                    block_index,
                    hdr.shard_index,
                )
            } else {
                dgram[..hdr_size].copy_from_slice(&encode_shard_header(&hdr));
                build_shard_nonce(
                    self.session_nonce,
                    self.key_epoch,
                    frame_seq,
                    hdr.shard_index,
                )
            };

            let plain = if is_parity {
                &self.parity_scratch[idx - k_usize][..shard_size]
            } else {
                &self.data_scratch[idx][..shard_size]
            };
            let (hdr_and_tag, ct) = dgram.split_at_mut(hdr_size + K_LAN_VIDEO_SHARD_TAG_SIZE);
            let (aad, tag_slice) = hdr_and_tag.split_at_mut(hdr_size);
            let tag_arr: &mut [u8; K_LAN_VIDEO_SHARD_TAG_SIZE] = tag_slice.try_into().unwrap();
            aead_seal(&self.key, &nonce, aad, plain, ct, tag_arr);
            out.push(dgram);
        }
        true
    }

    #[allow(clippy::too_many_arguments)]
    pub fn fragment_and_encrypt(
        &mut self,
        annex_b_frame: &[u8],
        frame_seq: u32,
        timestamp_us: u64,
        is_keyframe: bool,
        is_recovery_idr: bool,
        loss_ppm: u32,
        fec_mode: LanFecMode,
    ) -> LanFragmentResult {
        let mut result = LanFragmentResult::default();
        if annex_b_frame.is_empty() {
            result.status = LanFragmentStatus::EmptyPayload;
            return result;
        }
        if self.session_nonce == 0 || self.video_stream_id == 0 {
            result.status = LanFragmentStatus::InvalidArgument;
            return result;
        }
        if annex_b_frame.len() > self.max_udp_frame_bytes() {
            result.status = LanFragmentStatus::ExceedsUdpBlockLimit;
            return result;
        }

        let base_flags = (if is_keyframe {
            K_LAN_VIDEO_SHARD_FLAG_KEY_FRAME
        } else {
            0
        }) | (if is_recovery_idr {
            K_LAN_VIDEO_SHARD_FLAG_RECOVERY_IDR
        } else {
            0
        });

        let total_k = annex_b_frame.len().div_ceil(self.max_shard_payload);
        if !self.multi_block_enabled {
            let k = total_k as u8;
            let m = LanFecPolicy::compute_parity_shards(
                k,
                is_keyframe || is_recovery_idr,
                loss_ppm,
                fec_mode,
            );
            result.datagrams.reserve(k as usize + m as usize);
            if !self.encode_block(
                annex_b_frame,
                annex_b_frame.len(),
                frame_seq,
                timestamp_us,
                base_flags,
                k,
                m,
                0,
                1,
                false,
                &mut result.datagrams,
            ) {
                result.status = LanFragmentStatus::InvalidArgument;
                return result;
            }
            result.data_shards = k;
            result.parity_shards = m;
            result.total_data_shards = k as u16;
            result.total_parity_shards = m as u16;
            result.block_count = 1;
        } else {
            let block_total = total_k.div_ceil(K_MAX_LAN_V2_BLOCK_DATA_SHARDS as usize);
            if block_total == 0 || block_total > K_MAX_LAN_V2_BLOCKS_PER_FRAME as usize {
                result.status = LanFragmentStatus::ExceedsUdpBlockLimit;
                return result;
            }
            let base_k = total_k / block_total;
            let rem_k = total_k % block_total;
            let mut sum_k = 0u16;
            let mut sum_m = 0u16;
            result
                .datagrams
                .reserve(total_k + (total_k * 2) / 5 + block_total * 4);

            let mut offset = 0usize;
            for b in 0..block_total {
                let k_b = (base_k + usize::from(b < rem_k)) as u8;
                let remaining = annex_b_frame.len() - offset;
                let block_bytes = if b + 1 == block_total {
                    remaining
                } else {
                    k_b as usize * self.max_shard_payload
                };
                let m_b = LanFecPolicy::compute_parity_shards(
                    k_b,
                    is_keyframe || is_recovery_idr,
                    loss_ppm,
                    fec_mode,
                );
                if !self.encode_block(
                    &annex_b_frame[offset..offset + block_bytes],
                    annex_b_frame.len(),
                    frame_seq,
                    timestamp_us,
                    base_flags,
                    k_b,
                    m_b,
                    b as u8,
                    block_total as u8,
                    true,
                    &mut result.datagrams,
                ) {
                    result.status = LanFragmentStatus::InvalidArgument;
                    return result;
                }
                offset += block_bytes;
                sum_k = sum_k.wrapping_add(k_b as u16);
                sum_m = sum_m.wrapping_add(m_b as u16);
            }
            result.total_data_shards = sum_k;
            result.total_parity_shards = sum_m;
            result.block_count = block_total as u8;
            result.data_shards = sum_k.min(255) as u8;
            result.parity_shards = sum_m.min(255) as u8;
        }

        result.status = LanFragmentStatus::Ok;
        let total = result.datagrams.len();
        result.pacing_interval_us = if total > K_LAN_PACING_SHARD_THRESHOLD {
            (K_LAN_PACING_MAX_SPREAD_US / (total as u64 - 1)) as u32
        } else {
            0
        };
        result
    }
}

impl Drop for LanVideoFragmenter {
    fn drop(&mut self) {
        secure_zero(&mut self.key);
    }
}

// --- LanVideoReassembler ---

#[derive(Debug, Clone, PartialEq, Eq, Default)]
pub struct LanReassembledFrame {
    pub video_stream_id: u32,
    pub frame_seq: u32,
    pub timestamp_us: u64,
    pub is_keyframe: bool,
    pub is_recovery_idr: bool,
    pub recovered_by_fec: bool,
    pub payload: Vec<u8>,
}

#[derive(Debug, Clone, Copy, PartialEq, Eq, Hash, Default)]
#[repr(u8)]
pub enum LanReassembleStatus {
    Incomplete = 0,
    Completed = 1,
    #[default]
    Dropped = 2,
}

#[derive(Debug, Clone, PartialEq, Eq, Default)]
pub struct LanReassembleResult {
    pub status: LanReassembleStatus,
    pub frame: Option<LanReassembledFrame>,
    pub extra_frames: Vec<LanReassembledFrame>,
    pub should_request_idr: bool,
    pub reference_loss_detected: bool,
    pub used_fast_path: bool,
}

#[derive(Debug, Clone, Copy, PartialEq, Eq, Default)]
pub struct LanTransportStats {
    pub received_shards: u64,
    pub expected_shards: u64,
    pub duplicate_shards: u64,
    pub rejected_shards: u64,
    pub accepted_datagrams: u64,
    pub accepted_bytes: u64,
    pub accepted_data_bytes: u64,
    pub accepted_fec_bytes: u64,
    pub completed_frames: u64,
    pub fast_path_frames: u64,
    pub fec_recovered_frames: u64,
    pub unrecoverable_frames: u64,
    pub jitter_us: u32,
}

#[derive(Debug, Clone, Default)]
struct BlockReceipt {
    shard_size: usize,
    block_payload_bytes: usize,
    data_shards: u8,
    parity_shards: u8,
    received_count: u16,
    initialized: bool,
    present: Vec<u8>,
}

#[derive(Debug, Clone, Default)]
struct BlockState {
    receipt: BlockReceipt,
    completed: bool,
    recovered: bool,
    shards: Vec<Vec<u8>>,
}

#[derive(Debug, Clone)]
struct FrameSlot {
    active: bool,
    frame_seq: u32,
    timestamp_us: u64,
    frame_total_bytes: u32,
    version: u8,
    block_total: u8,
    completed_blocks: u8,
    total_expected: usize,
    total_received: usize,
    initialized_block_bytes: usize,
    first_arrival_us: u64,
    is_keyframe: bool,
    is_recovery_idr: bool,
    any_block_recovered: bool,
    blocks: Vec<BlockState>,
}

impl Default for FrameSlot {
    fn default() -> Self {
        Self {
            active: false,
            frame_seq: 0,
            timestamp_us: 0,
            frame_total_bytes: 0,
            version: K_LAN_VIDEO_SHARD_VERSION,
            block_total: 1,
            completed_blocks: 0,
            total_expected: 0,
            total_received: 0,
            initialized_block_bytes: 0,
            first_arrival_us: 0,
            is_keyframe: false,
            is_recovery_idr: false,
            any_block_recovered: false,
            blocks: Vec::new(),
        }
    }
}

#[derive(Debug, Clone)]
struct PendingReceipt {
    frame_seq: u32,
    timestamp_us: u64,
    frame_total_bytes: u32,
    version: u8,
    block_total: u8,
    total_expected: usize,
    total_received: usize,
    blocks: Vec<BlockReceipt>,
    completed_us: u64,
    recovered: bool,
}

impl Default for PendingReceipt {
    fn default() -> Self {
        Self {
            frame_seq: 0,
            timestamp_us: 0,
            frame_total_bytes: 0,
            version: K_LAN_VIDEO_SHARD_VERSION,
            block_total: 1,
            total_expected: 0,
            total_received: 0,
            blocks: Vec::new(),
            completed_us: 0,
            recovered: false,
        }
    }
}

#[derive(Debug, Clone)]
struct HeldFrame {
    frame: LanReassembledFrame,
    held_at_us: u64,
}

pub struct LanVideoReassembler {
    key: [u8; AEAD_KEY_SIZE],
    session_nonce: u32,
    video_stream_id: u32,
    key_epoch: u8,
    reorder_grace_us: u64,

    slots: [FrameSlot; K_MAX_IN_FLIGHT_LAN_VIDEO_FRAMES],
    held_frames: Vec<HeldFrame>,
    last_retired_seq: Option<u32>,
    tcp_since_last_udp: bool,
    pending: [PendingReceipt; 16],
    next_receipt: usize,
    last_idr_request_us: Option<u64>,
    pending_deferred_idr: bool,
    last_reference_loss_detected: bool,

    has_prev_transit: bool,
    prev_transit_us: i64,
    jitter_ewma_us: f64,

    decrypt_scratch: Vec<u8>,

    stats: LanTransportStats,
    win_received_shards: u64,
    win_expected_shards: u64,
    win_fec_recovered: u32,
    win_unrecoverable: u32,
}

impl LanVideoReassembler {
    #[must_use]
    pub fn new(
        udp_video_key: [u8; AEAD_KEY_SIZE],
        session_nonce: u32,
        video_stream_id: u32,
        key_epoch: u8,
    ) -> Self {
        Self {
            key: udp_video_key,
            session_nonce,
            video_stream_id,
            key_epoch,
            reorder_grace_us: 0,
            slots: std::array::from_fn(|_| FrameSlot::default()),
            held_frames: Vec::new(),
            last_retired_seq: None,
            tcp_since_last_udp: false,
            pending: std::array::from_fn(|_| PendingReceipt::default()),
            next_receipt: 0,
            last_idr_request_us: None,
            pending_deferred_idr: false,
            last_reference_loss_detected: false,
            has_prev_transit: false,
            prev_transit_us: 0,
            jitter_ewma_us: 0.0,
            decrypt_scratch: Vec::new(),
            stats: LanTransportStats::default(),
            win_received_shards: 0,
            win_expected_shards: 0,
            win_fec_recovered: 0,
            win_unrecoverable: 0,
        }
    }

    pub fn reset_stream(&mut self, video_stream_id: u32, key_epoch: u8) {
        self.video_stream_id = video_stream_id;
        self.key_epoch = key_epoch;
        for slot in &mut self.slots {
            *slot = FrameSlot::default();
        }
        self.held_frames.clear();
        for p in &mut self.pending {
            *p = PendingReceipt::default();
        }
        self.next_receipt = 0;
        self.last_retired_seq = None;
        self.tcp_since_last_udp = false;
        self.pending_deferred_idr = false;
        self.last_reference_loss_detected = false;
        self.win_received_shards = 0;
        self.win_expected_shards = 0;
        self.win_fec_recovered = 0;
        self.win_unrecoverable = 0;
        self.has_prev_transit = false;
        self.prev_transit_us = 0;
        self.jitter_ewma_us = 0.0;
        self.stats.jitter_us = 0;
    }

    pub fn set_reorder_grace_us(&mut self, grace_us: u64) {
        self.reorder_grace_us = grace_us;
    }

    #[must_use]
    pub const fn reorder_grace_us(&self) -> u64 {
        self.reorder_grace_us
    }

    pub fn note_tcp_frame(&mut self) {
        self.tcp_since_last_udp = true;
    }

    #[must_use]
    pub const fn stats(&self) -> &LanTransportStats {
        &self.stats
    }

    #[must_use]
    pub const fn has_window_samples(&self) -> bool {
        self.win_expected_shards != 0 || self.win_unrecoverable != 0
    }

    fn retire(&mut self, seq: u32) {
        if self
            .last_retired_seq
            .is_none_or(|prev| seq_is_older(prev, seq))
        {
            self.last_retired_seq = Some(seq);
        }
    }

    fn account_shards(&mut self, expected: usize, received: usize) {
        self.stats.expected_shards += expected as u64;
        self.stats.received_shards += received as u64;
        self.win_expected_shards += expected as u64;
        self.win_received_shards += received as u64;
    }

    fn finish_receipt(&mut self, idx: usize) {
        if self.pending[idx].blocks.is_empty() {
            return;
        }
        let expected = self.pending[idx].total_expected;
        let received = self.pending[idx].total_received;
        let recovered = self.pending[idx].recovered;
        self.account_shards(expected, received);
        if recovered {
            self.win_fec_recovered += 1;
        }
        self.pending[idx] = PendingReceipt::default();
    }

    fn maybe_trigger_idr(&mut self, now_us: u64) -> bool {
        if self
            .last_idr_request_us
            .is_none_or(|last| now_us >= last.saturating_add(K_LAN_IDR_THROTTLE_US))
        {
            self.last_idr_request_us = Some(now_us);
            return true;
        }
        false
    }

    fn record_reference_loss(
        &mut self,
        now_us: u64,
        request_idr: &mut bool,
        reference_loss: &mut bool,
    ) {
        *reference_loss = true;
        self.last_reference_loss_detected = true;
        if self.maybe_trigger_idr(now_us) {
            self.pending_deferred_idr = false;
            *request_idr = true;
        } else {
            self.pending_deferred_idr = true;
        }
    }

    #[must_use]
    pub fn take_reference_loss_detected(&mut self) -> bool {
        std::mem::take(&mut self.last_reference_loss_detected)
    }

    #[must_use]
    pub const fn has_pending_deferred_idr(&self) -> bool {
        self.pending_deferred_idr
    }

    /// Emits a deferred IDR request once the 250ms throttle window has elapsed
    /// and no recovery keyframe has resolved the pending reference loss.
    pub fn poll_deferred_idr(&mut self, now_us: u64) -> bool {
        if !self.pending_deferred_idr {
            return false;
        }
        if self.maybe_trigger_idr(now_us) {
            self.pending_deferred_idr = false;
            return true;
        }
        false
    }

    fn drop_slot_unrecoverable(
        &mut self,
        slot_idx: usize,
        now_us: u64,
        request_idr: &mut bool,
        reference_loss: &mut bool,
        suppress_idr: bool,
    ) {
        if !self.slots[slot_idx].active {
            return;
        }
        let seq = self.slots[slot_idx].frame_seq;
        let expected = self.slots[slot_idx].total_expected;
        let received = self.slots[slot_idx].total_received;
        self.slots[slot_idx] = FrameSlot::default();
        self.retire(seq);
        self.account_shards(expected, received);
        self.stats.unrecoverable_frames += 1;
        self.win_unrecoverable += 1;
        if !suppress_idr {
            self.record_reference_loss(now_us, request_idr, reference_loss);
        }
    }

    fn has_fresh_older_slot(&self, seq: u32, now_us: u64) -> bool {
        if self.reorder_grace_us == 0 {
            return false;
        }
        for slot in &self.slots {
            if !slot.active || !seq_is_older(slot.frame_seq, seq) {
                continue;
            }
            let age_us = now_us.saturating_sub(slot.first_arrival_us);
            if age_us <= self.reorder_grace_us {
                return true;
            }
        }
        false
    }

    fn has_newer_held_frame(&self, seq: u32) -> bool {
        self.held_frames
            .iter()
            .any(|hf| seq_is_older(seq, hf.frame.frame_seq))
    }

    fn commit_released_frame(
        &mut self,
        released_seq: u32,
        is_keyframe: bool,
        now_us: u64,
        request_idr: &mut bool,
        reference_loss: &mut bool,
        pre_cleared_held: u32,
    ) {
        let gap = if !self.tcp_since_last_udp {
            match self.last_retired_seq {
                Some(last) if seq_is_older(last, released_seq) => {
                    released_seq.wrapping_sub(last).wrapping_sub(1)
                }
                _ => 0,
            }
        } else {
            0
        };
        let mut missing = gap.saturating_sub(pre_cleared_held);
        self.tcp_since_last_udp = false;
        self.retire(released_seq);

        let suppress_idr = is_keyframe && self.reorder_grace_us > 0;
        for i in 0..self.slots.len() {
            if self.slots[i].active && seq_is_older(self.slots[i].frame_seq, released_seq) {
                if released_seq.wrapping_sub(self.slots[i].frame_seq) <= gap {
                    missing = missing.saturating_sub(1);
                }
                self.drop_slot_unrecoverable(i, now_us, request_idr, reference_loss, suppress_idr);
            }
        }
        if missing != 0 {
            self.stats.unrecoverable_frames += missing as u64;
            self.win_unrecoverable += missing;
            if !is_keyframe {
                self.record_reference_loss(now_us, request_idr, reference_loss);
            }
        }
        if is_keyframe {
            self.pending_deferred_idr = false;
        }
    }

    fn append_ready_held_frames(
        &mut self,
        now_us: u64,
        force_flush_all: bool,
        out: &mut Vec<LanReassembledFrame>,
        request_idr: &mut bool,
        reference_loss: &mut bool,
    ) {
        while !self.held_frames.is_empty() {
            let expired = now_us >= self.held_frames[0].held_at_us
                && (now_us - self.held_frames[0].held_at_us) > self.reorder_grace_us;
            let front_seq = self.held_frames[0].frame.frame_seq;
            if !force_flush_all && !expired && self.has_fresh_older_slot(front_seq, now_us) {
                break;
            }
            let hf = self.held_frames.remove(0).frame;
            self.commit_released_frame(
                hf.frame_seq,
                hf.is_keyframe,
                now_us,
                request_idr,
                reference_loss,
                0,
            );
            out.push(hf);
        }
    }

    pub fn drain_ready_held_frames(
        &mut self,
        now_us: u64,
        should_request_idr: &mut bool,
    ) -> Vec<LanReassembledFrame> {
        let mut out = Vec::new();
        let mut reference_loss = false;
        if !self.held_frames.is_empty() {
            self.append_ready_held_frames(
                now_us,
                false,
                &mut out,
                should_request_idr,
                &mut reference_loss,
            );
        }
        if self.poll_deferred_idr(now_us) {
            *should_request_idr = true;
        }
        out
    }

    fn update_jitter(&mut self, now_us: u64, sender_ts_us: u64) {
        let transit = (now_us as i64).wrapping_sub(sender_ts_us as i64);
        if self.has_prev_transit {
            let diff = transit.wrapping_sub(self.prev_transit_us);
            let abs_diff = diff.unsigned_abs() as f64;
            self.jitter_ewma_us += (abs_diff - self.jitter_ewma_us) / 16.0;
            self.stats.jitter_us = self.jitter_ewma_us.round() as u32;
        }
        self.prev_transit_us = transit;
        self.has_prev_transit = true;
    }

    pub fn feed_datagram(&mut self, datagram: &[u8], now_us: u64) -> LanReassembleResult {
        let mut result = LanReassembleResult::default();
        if datagram.len() <= K_LAN_VIDEO_SHARD_HEADER_SIZE + K_LAN_VIDEO_SHARD_TAG_SIZE {
            self.stats.rejected_shards += 1;
            return result;
        }
        let Some(hdr) = decode_shard_header(datagram) else {
            self.stats.rejected_shards += 1;
            return result;
        };
        if hdr.session_nonce != self.session_nonce
            || hdr.video_stream_id != self.video_stream_id
            || hdr.key_epoch != self.key_epoch
        {
            self.stats.rejected_shards += 1;
            return result;
        }
        let is_v2 = hdr.version == K_LAN_VIDEO_SHARD_VERSION_V2;
        let hdr_size = if is_v2 {
            K_LAN_VIDEO_SHARD_HEADER_SIZE_V2
        } else {
            K_LAN_VIDEO_SHARD_HEADER_SIZE
        };
        if datagram.len() <= hdr_size + K_LAN_VIDEO_SHARD_TAG_SIZE {
            self.stats.rejected_shards += 1;
            return result;
        }
        let block_payload_bytes = if is_v2 {
            hdr.block_payload_bytes as usize
        } else {
            hdr.frame_total_bytes as usize
        };
        let shard_size = datagram.len() - hdr_size - K_LAN_VIDEO_SHARD_TAG_SIZE;
        let min_expected_shard = block_payload_bytes.div_ceil(hdr.data_shards as usize);
        if shard_size < min_expected_shard || shard_size > K_LAN_MAX_SHARD_PAYLOAD as usize {
            self.stats.rejected_shards += 1;
            return result;
        }

        let mut target_idx = self
            .slots
            .iter()
            .position(|s| s.active && s.frame_seq == hdr.frame_seq);
        let mut late_idx: Option<usize> = None;
        let is_held_frame = self
            .held_frames
            .iter()
            .any(|hf| hf.frame.frame_seq == hdr.frame_seq);
        if target_idx.is_none()
            && (is_held_frame
                || self
                    .last_retired_seq
                    .is_some_and(|last| seq_is_older_or_equal(hdr.frame_seq, last)))
        {
            for (idx, receipt) in self.pending.iter().enumerate() {
                if !receipt.blocks.is_empty()
                    && receipt.frame_seq == hdr.frame_seq
                    && now_us >= receipt.completed_us
                    && now_us - receipt.completed_us <= K_MAX_LAN_FRAME_WAIT_US
                {
                    late_idx = Some(idx);
                    break;
                }
            }
            if late_idx.is_none() {
                self.stats.rejected_shards += 1;
                return result;
            }
        }

        // Authenticate before mutating any slot state.
        self.decrypt_scratch.resize(shard_size, 0);
        let nonce = if is_v2 {
            build_shard_nonce_v2(
                hdr.session_nonce,
                hdr.key_epoch,
                hdr.frame_seq,
                hdr.block_index,
                hdr.shard_index,
            )
        } else {
            build_shard_nonce(
                hdr.session_nonce,
                hdr.key_epoch,
                hdr.frame_seq,
                hdr.shard_index,
            )
        };
        let aad = &datagram[..hdr_size];
        let tag: &[u8; K_LAN_VIDEO_SHARD_TAG_SIZE] = datagram
            [hdr_size..hdr_size + K_LAN_VIDEO_SHARD_TAG_SIZE]
            .try_into()
            .unwrap();
        let ct = &datagram[hdr_size + K_LAN_VIDEO_SHARD_TAG_SIZE..];
        if !aead_open(&self.key, &nonce, aad, ct, tag, &mut self.decrypt_scratch) {
            self.stats.rejected_shards += 1;
            return result;
        }

        let dgram_len = datagram.len() as u64;
        let is_parity = hdr.shard_index >= hdr.data_shards;

        // Late shard receipt path.
        if let Some(l_idx) = late_idx {
            let (valid_meta, is_dup, finished) = {
                let late = &mut self.pending[l_idx];
                if late.version != hdr.version
                    || late.frame_total_bytes != hdr.frame_total_bytes
                    || late.timestamp_us != hdr.timestamp_us
                    || late.block_total != hdr.block_total
                    || hdr.block_index as usize >= late.blocks.len()
                {
                    (false, false, false)
                } else {
                    let br = &mut late.blocks[hdr.block_index as usize];
                    if !br.initialized
                        || br.data_shards != hdr.data_shards
                        || br.parity_shards != hdr.parity_shards
                        || br.block_payload_bytes != block_payload_bytes
                        || br.shard_size != shard_size
                    {
                        (false, false, false)
                    } else if br.present[hdr.shard_index as usize] != 0 {
                        (true, true, false)
                    } else {
                        br.present[hdr.shard_index as usize] = 1;
                        br.received_count += 1;
                        late.total_received += 1;
                        (true, false, late.total_received == late.total_expected)
                    }
                }
            };
            if !valid_meta {
                self.stats.rejected_shards += 1;
                return result;
            }
            if is_dup {
                self.stats.duplicate_shards += 1;
                result.status = LanReassembleStatus::Incomplete;
                return result;
            }
            self.stats.accepted_datagrams += 1;
            self.stats.accepted_bytes += dgram_len;
            if is_parity {
                self.stats.accepted_fec_bytes += dgram_len;
            } else {
                self.stats.accepted_data_bytes += dgram_len;
            }
            if finished {
                self.finish_receipt(l_idx);
            }
            result.status = LanReassembleStatus::Incomplete;
            return result;
        }

        let slot_idx = if let Some(idx) = target_idx {
            let slot = &self.slots[idx];
            if slot.version != hdr.version
                || slot.frame_total_bytes != hdr.frame_total_bytes
                || slot.timestamp_us != hdr.timestamp_us
                || slot.block_total != hdr.block_total
                || hdr.block_index as usize >= slot.blocks.len()
            {
                self.stats.rejected_shards += 1;
                return result;
            }
            idx
        } else {
            if let Some(free_idx) = self.slots.iter().position(|s| !s.active) {
                target_idx = Some(free_idx);
            } else {
                let mut oldest_idx = 0usize;
                for i in 1..self.slots.len() {
                    if seq_is_older(self.slots[i].frame_seq, self.slots[oldest_idx].frame_seq) {
                        oldest_idx = i;
                    }
                }
                if seq_is_older(hdr.frame_seq, self.slots[oldest_idx].frame_seq) {
                    self.stats.rejected_shards += 1;
                    return result;
                }
                self.drop_slot_unrecoverable(
                    oldest_idx,
                    now_us,
                    &mut result.should_request_idr,
                    &mut result.reference_loss_detected,
                    false,
                );
                target_idx = Some(oldest_idx);
            }
            let idx = target_idx.unwrap();
            let slot = &mut self.slots[idx];
            slot.active = true;
            slot.frame_seq = hdr.frame_seq;
            slot.first_arrival_us = now_us;
            slot.timestamp_us = hdr.timestamp_us;
            slot.frame_total_bytes = hdr.frame_total_bytes;
            slot.version = hdr.version;
            slot.block_total = hdr.block_total;
            slot.completed_blocks = 0;
            slot.total_expected = 0;
            slot.total_received = 0;
            slot.initialized_block_bytes = 0;
            slot.is_keyframe = (hdr.flags & K_LAN_VIDEO_SHARD_FLAG_KEY_FRAME) != 0;
            slot.is_recovery_idr = (hdr.flags & K_LAN_VIDEO_SHARD_FLAG_RECOVERY_IDR) != 0;
            slot.any_block_recovered = false;
            slot.blocks.clear();
            slot.blocks
                .resize_with(hdr.block_total as usize, BlockState::default);
            idx
        };

        let total_blk_shards = hdr.data_shards as usize + hdr.parity_shards as usize;
        {
            let slot = &mut self.slots[slot_idx];
            let blk = &mut slot.blocks[hdr.block_index as usize];
            if blk.receipt.initialized {
                if blk.receipt.data_shards != hdr.data_shards
                    || blk.receipt.parity_shards != hdr.parity_shards
                    || blk.receipt.block_payload_bytes != block_payload_bytes
                    || blk.receipt.shard_size != shard_size
                {
                    self.stats.rejected_shards += 1;
                    return result;
                }
                if blk.receipt.present[hdr.shard_index as usize] != 0 {
                    self.stats.duplicate_shards += 1;
                    result.status = LanReassembleStatus::Incomplete;
                    return result;
                }
            } else {
                if slot.initialized_block_bytes + block_payload_bytes
                    > slot.frame_total_bytes as usize
                {
                    self.stats.rejected_shards += 1;
                    return result;
                }
                blk.receipt.initialized = true;
                blk.completed = false;
                blk.recovered = false;
                blk.receipt.shard_size = shard_size;
                blk.receipt.block_payload_bytes = block_payload_bytes;
                blk.receipt.data_shards = hdr.data_shards;
                blk.receipt.parity_shards = hdr.parity_shards;
                blk.receipt.received_count = 0;
                blk.receipt.present = vec![0u8; total_blk_shards];
                blk.shards.clear();
                blk.shards.resize_with(total_blk_shards, Vec::new);
                slot.initialized_block_bytes += block_payload_bytes;
                slot.total_expected += total_blk_shards;
            }
            blk.receipt.present[hdr.shard_index as usize] = 1;
            blk.receipt.received_count += 1;
            slot.total_received += 1;
        }

        self.stats.accepted_datagrams += 1;
        self.stats.accepted_bytes += dgram_len;
        if is_parity {
            self.stats.accepted_fec_bytes += dgram_len;
        } else {
            self.stats.accepted_data_bytes += dgram_len;
        }
        self.update_jitter(now_us, hdr.timestamp_us);

        let all_blocks_done = {
            let slot = &mut self.slots[slot_idx];
            let blk = &mut slot.blocks[hdr.block_index as usize];
            if blk.completed {
                result.status = LanReassembleStatus::Incomplete;
                return result;
            }
            let dst = &mut blk.shards[hdr.shard_index as usize];
            dst.resize(shard_size, 0);
            dst.copy_from_slice(&self.decrypt_scratch);

            if (blk.receipt.received_count as usize) < blk.receipt.data_shards as usize {
                result.status = LanReassembleStatus::Incomplete;
                return result;
            }

            let k = blk.receipt.data_shards as usize;
            let m = blk.receipt.parity_shards as usize;
            let total = k + m;
            let mut present_stack = [false; MAX_FEC_TOTAL_SHARDS];
            let mut all_data_present = true;
            for i in 0..total {
                present_stack[i] = blk.receipt.present[i] != 0;
                if i < k && !present_stack[i] {
                    all_data_present = false;
                }
            }

            let mut dec_stats = FecDecodeStats::default();
            if all_data_present {
                dec_stats.used_fast_path = true;
            } else {
                for s in blk.shards.iter_mut().take(total) {
                    if s.len() != blk.receipt.shard_size {
                        s.resize(blk.receipt.shard_size, 0);
                    }
                }
                let mut spans: Vec<&mut [u8]> = blk.shards[..total]
                    .iter_mut()
                    .map(|v| &mut v[..blk.receipt.shard_size])
                    .collect();
                if !decode_missing(
                    &mut spans,
                    &present_stack[..total],
                    k,
                    m,
                    blk.receipt.shard_size,
                    Some(&mut dec_stats),
                ) {
                    result.status = LanReassembleStatus::Incomplete;
                    return result;
                }
            }

            blk.completed = true;
            blk.recovered = !dec_stats.used_fast_path;
            slot.any_block_recovered |= blk.recovered;
            slot.completed_blocks += 1;
            slot.completed_blocks >= slot.block_total
        };

        if !all_blocks_done {
            result.status = LanReassembleStatus::Incomplete;
            return result;
        }

        if self.slots[slot_idx].initialized_block_bytes
            != self.slots[slot_idx].frame_total_bytes as usize
        {
            self.drop_slot_unrecoverable(
                slot_idx,
                now_us,
                &mut result.should_request_idr,
                &mut result.reference_loss_detected,
                false,
            );
            result.status = LanReassembleStatus::Dropped;
            if self.poll_deferred_idr(now_us) {
                result.should_request_idr = true;
            }
            return result;
        }

        let completed_slot = std::mem::take(&mut self.slots[slot_idx]);
        let mut payload = Vec::with_capacity(completed_slot.frame_total_bytes as usize);
        for b in &completed_slot.blocks {
            let mut copied = 0usize;
            for i in 0..b.receipt.data_shards as usize {
                if copied >= b.receipt.block_payload_bytes {
                    break;
                }
                let take = b
                    .receipt
                    .shard_size
                    .min(b.receipt.block_payload_bytes - copied);
                payload.extend_from_slice(&b.shards[i][..take]);
                copied += take;
            }
        }

        let frame = LanReassembledFrame {
            video_stream_id: self.video_stream_id,
            frame_seq: completed_slot.frame_seq,
            timestamp_us: completed_slot.timestamp_us,
            is_keyframe: completed_slot.is_keyframe,
            is_recovery_idr: completed_slot.is_recovery_idr,
            recovered_by_fec: completed_slot.any_block_recovered,
            payload,
        };

        self.stats.completed_frames += 1;
        if frame.recovered_by_fec {
            self.stats.fec_recovered_frames += 1;
        } else {
            self.stats.fast_path_frames += 1;
        }

        let completed_seq = frame.frame_seq;
        if completed_slot.total_received == completed_slot.total_expected {
            self.account_shards(completed_slot.total_expected, completed_slot.total_received);
        } else {
            let p_idx = self.next_receipt;
            self.next_receipt = (self.next_receipt + 1) % self.pending.len();
            self.finish_receipt(p_idx);
            self.pending[p_idx] = PendingReceipt {
                frame_seq: completed_slot.frame_seq,
                timestamp_us: completed_slot.timestamp_us,
                frame_total_bytes: completed_slot.frame_total_bytes,
                version: completed_slot.version,
                block_total: completed_slot.block_total,
                total_expected: completed_slot.total_expected,
                total_received: completed_slot.total_received,
                blocks: completed_slot
                    .blocks
                    .into_iter()
                    .map(|b| b.receipt)
                    .collect(),
                completed_us: now_us,
                recovered: frame.recovered_by_fec,
            };
        }

        if self.reorder_grace_us > 0
            && !frame.is_keyframe
            && self.held_frames.len() < K_MAX_LAN_HELD_FRAMES
            && self.has_fresh_older_slot(completed_seq, now_us)
        {
            let pos = self
                .held_frames
                .iter()
                .position(|hf| !seq_is_older(hf.frame.frame_seq, completed_seq))
                .unwrap_or(self.held_frames.len());
            self.held_frames.insert(
                pos,
                HeldFrame {
                    frame,
                    held_at_us: now_us,
                },
            );
            result.status = LanReassembleStatus::Incomplete;
            return result;
        }

        let mut emitted = Vec::new();
        if frame.is_keyframe {
            let mut cleared_held = 0u32;
            if !self.held_frames.is_empty() {
                let prev_retired = if !self.tcp_since_last_udp {
                    self.last_retired_seq
                } else {
                    None
                };
                self.held_frames.retain(|hf| {
                    if !seq_is_older(hf.frame.frame_seq, completed_seq) {
                        return true;
                    }
                    if let Some(prev) = prev_retired {
                        if seq_is_older(prev, hf.frame.frame_seq) {
                            cleared_held += 1;
                        }
                    }
                    false
                });
            }
            self.commit_released_frame(
                completed_seq,
                true,
                now_us,
                &mut result.should_request_idr,
                &mut result.reference_loss_detected,
                cleared_held,
            );
            emitted.push(frame);
            if !self.held_frames.is_empty() {
                self.append_ready_held_frames(
                    now_us,
                    false,
                    &mut emitted,
                    &mut result.should_request_idr,
                    &mut result.reference_loss_detected,
                );
            }
        } else {
            let queue_full =
                self.reorder_grace_us > 0 && self.held_frames.len() >= K_MAX_LAN_HELD_FRAMES;
            while let Some(front) = self.held_frames.first() {
                if !seq_is_older(front.frame.frame_seq, completed_seq) {
                    break;
                }
                let expired = now_us >= front.held_at_us
                    && (now_us - front.held_at_us) > self.reorder_grace_us;
                if !queue_full
                    && !expired
                    && self.has_fresh_older_slot(front.frame.frame_seq, now_us)
                {
                    break;
                }
                let hf = self.held_frames.remove(0).frame;
                self.commit_released_frame(
                    hf.frame_seq,
                    hf.is_keyframe,
                    now_us,
                    &mut result.should_request_idr,
                    &mut result.reference_loss_detected,
                    0,
                );
                emitted.push(hf);
            }
            self.commit_released_frame(
                completed_seq,
                false,
                now_us,
                &mut result.should_request_idr,
                &mut result.reference_loss_detected,
                0,
            );
            emitted.push(frame);
            if !self.held_frames.is_empty() {
                self.append_ready_held_frames(
                    now_us,
                    false,
                    &mut emitted,
                    &mut result.should_request_idr,
                    &mut result.reference_loss_detected,
                );
            }
        }

        if self.poll_deferred_idr(now_us) {
            result.should_request_idr = true;
        }
        result.status = LanReassembleStatus::Completed;
        let first = emitted.remove(0);
        result.used_fast_path = !first.recovered_by_fec;
        result.frame = Some(first);
        result.extra_frames = emitted;
        result
    }

    pub fn expire_stale_frames(&mut self, now_us: u64, target_frame_interval_us: u64) -> bool {
        for idx in 0..self.pending.len() {
            if !self.pending[idx].blocks.is_empty()
                && now_us >= self.pending[idx].completed_us
                && now_us - self.pending[idx].completed_us > K_MAX_LAN_FRAME_WAIT_US
            {
                self.finish_receipt(idx);
            }
        }
        let max_wait = if target_frame_interval_us == 0 {
            K_MAX_LAN_FRAME_WAIT_US
        } else {
            target_frame_interval_us
                .saturating_mul(3)
                .clamp(25_000, 35_000)
        };
        let mut request_idr = false;
        let mut reference_loss = false;
        for i in 0..self.slots.len() {
            if !self.slots[i].active {
                continue;
            }
            let effective_wait = if self.reorder_grace_us > 0
                && self.has_newer_held_frame(self.slots[i].frame_seq)
            {
                max_wait.min(self.reorder_grace_us)
            } else {
                max_wait
            };
            if now_us >= self.slots[i].first_arrival_us
                && (now_us - self.slots[i].first_arrival_us) > effective_wait
            {
                self.drop_slot_unrecoverable(
                    i,
                    now_us,
                    &mut request_idr,
                    &mut reference_loss,
                    false,
                );
            }
        }
        if self.poll_deferred_idr(now_us) {
            request_idr = true;
        }
        request_idr
    }

    pub fn take_window_feedback(
        &mut self,
        rtt_us: u32,
        rx_bitrate_kbps: u32,
    ) -> LanTransportFeedbackMessage {
        let loss_ppm = if self.win_expected_shards > 0
            && self.win_received_shards < self.win_expected_shards
        {
            let lost = self.win_expected_shards - self.win_received_shards;
            let ppm = (lost.saturating_mul(1_000_000)) / self.win_expected_shards;
            ppm.min(K_LAN_MAX_LOSS_PPM as u64) as u32
        } else {
            0
        };
        let fb = LanTransportFeedbackMessage {
            version: K_LAN_TRANSPORT_FEEDBACK_ENCODING_VERSION,
            flags: 0,
            rtt_us,
            jitter_us: self.stats.jitter_us,
            loss_ppm,
            fec_recovered_frames: self.win_fec_recovered,
            unrecoverable_frames: self.win_unrecoverable,
            rx_bitrate_kbps,
        };
        self.win_received_shards = 0;
        self.win_expected_shards = 0;
        self.win_fec_recovered = 0;
        self.win_unrecoverable = 0;
        fb
    }
}

impl Drop for LanVideoReassembler {
    fn drop(&mut self) {
        secure_zero(&mut self.key);
    }
}

// --- LanAbrController ---

/// AIMD adaptive bitrate controller fed every 250 ms with [`LanTransportFeedbackMessage`].
#[derive(Debug, Clone)]
pub struct LanAbrController {
    min_bitrate_kbps: u32,
    max_bitrate_kbps: u32,
    target_bitrate_kbps: u32,
    consecutive_bad: u32,
    consecutive_good: u32,
}

impl LanAbrController {
    #[must_use]
    pub fn new(initial_bitrate_kbps: u32, max_bitrate_kbps: u32, min_bitrate_kbps: u32) -> Self {
        let min_b = min_bitrate_kbps.max(1000);
        let max_b = max_bitrate_kbps.max(min_b);
        Self {
            min_bitrate_kbps: min_b,
            max_bitrate_kbps: max_b,
            target_bitrate_kbps: initial_bitrate_kbps.clamp(min_b, max_b),
            consecutive_bad: 0,
            consecutive_good: 0,
        }
    }

    #[must_use]
    pub fn with_default_min(initial_bitrate_kbps: u32, max_bitrate_kbps: u32) -> Self {
        Self::new(initial_bitrate_kbps, max_bitrate_kbps, 6000)
    }

    pub fn set_max_bitrate_kbps(&mut self, max_bitrate_kbps: u32) {
        self.max_bitrate_kbps = max_bitrate_kbps.max(1000);
        let effective_min = self.min_bitrate_kbps();
        self.target_bitrate_kbps = self
            .target_bitrate_kbps
            .clamp(effective_min, self.max_bitrate_kbps);
    }

    pub fn update(&mut self, feedback: &LanTransportFeedbackMessage) -> u32 {
        if feedback.rx_bitrate_kbps == 0
            && feedback.loss_ppm == 0
            && feedback.fec_recovered_frames == 0
            && feedback.unrecoverable_frames == 0
        {
            return self.target_bitrate_kbps;
        }
        let is_bad = feedback.unrecoverable_frames > 0
            || feedback.loss_ppm > 40_000
            || feedback.jitter_us > 25_000;
        if is_bad {
            self.consecutive_bad += 1;
            self.consecutive_good = 0;
            if self.consecutive_bad >= 2 {
                let reduced = (self.target_bitrate_kbps as u64 * 17) / 20;
                self.target_bitrate_kbps = self.min_bitrate_kbps().max(reduced as u32);
                self.consecutive_bad = 0;
            }
            return self.target_bitrate_kbps;
        }

        self.consecutive_bad = 0;
        let is_good = feedback.unrecoverable_frames == 0 && feedback.loss_ppm < 10_000;
        if is_good {
            self.consecutive_good += 1;
            if self.consecutive_good >= 4 {
                let step = (self.target_bitrate_kbps / 10).max(1);
                let increased = self.target_bitrate_kbps as u64 + step as u64;
                self.target_bitrate_kbps = increased.min(self.max_bitrate_kbps as u64) as u32;
                self.consecutive_good = 0;
            }
        } else {
            self.consecutive_good = 0;
        }
        self.target_bitrate_kbps
    }

    #[must_use]
    pub const fn target_bitrate_kbps(&self) -> u32 {
        self.target_bitrate_kbps
    }

    #[must_use]
    pub fn min_bitrate_kbps(&self) -> u32 {
        self.min_bitrate_kbps.min(self.max_bitrate_kbps)
    }

    #[must_use]
    pub const fn max_bitrate_kbps(&self) -> u32 {
        self.max_bitrate_kbps
    }
}

// --- Independent LAN UDP Audio Channel ('D','A') ---

pub const K_LAN_UDP_AUDIO_HEADER_SIZE: usize = 28;
pub const K_LAN_UDP_AUDIO_TAG_SIZE: usize = 16;
pub const K_LAN_UDP_AUDIO_VERSION: u8 = 1;
pub const K_LAN_UDP_AUDIO_FLAG_REDUNDANT: u8 = 0x01;
pub const K_LAN_UDP_AUDIO_VALID_FLAGS_MASK: u8 = K_LAN_UDP_AUDIO_FLAG_REDUNDANT;
pub const K_MAX_LAN_UDP_AUDIO_PAYLOAD_BYTES: usize = 4088;
pub const K_LAN_UDP_AUDIO_REDUNDANCY_MAX_GAP_NS: u64 = 50_000_000;
pub const K_LAN_UDP_AUDIO_REORDER_TIMEOUT_NS: u64 = 12_000_000;

#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub struct LanUdpAudioHeader {
    pub magic: [u8; 2],
    pub version: u8,
    pub flags: u8,
    pub key_epoch: u8,
    pub channels: u8,
    pub reserved: u16,
    pub sample_rate_hz: u32,
    pub seq: u32,
    pub timestamp_us: u64,
    pub payload_bytes: u16,
    pub reserved2: u16,
}

impl Default for LanUdpAudioHeader {
    fn default() -> Self {
        Self {
            magic: *b"DA",
            version: K_LAN_UDP_AUDIO_VERSION,
            flags: 0,
            key_epoch: 0,
            channels: K_DEFAULT_AUDIO_CHANNELS,
            reserved: 0,
            sample_rate_hz: K_DEFAULT_AUDIO_SAMPLE_RATE_HZ,
            seq: 0,
            timestamp_us: 0,
            payload_bytes: 0,
            reserved2: 0,
        }
    }
}

#[must_use]
pub fn encode_audio_datagram_header(
    header: &LanUdpAudioHeader,
) -> [u8; K_LAN_UDP_AUDIO_HEADER_SIZE] {
    let mut out = [0u8; K_LAN_UDP_AUDIO_HEADER_SIZE];
    out[0] = header.magic[0];
    out[1] = header.magic[1];
    out[2] = header.version;
    out[3] = header.flags;
    out[4] = header.key_epoch;
    out[5] = header.channels;
    out[6..8].copy_from_slice(&header.reserved.to_le_bytes());
    out[8..12].copy_from_slice(&header.sample_rate_hz.to_le_bytes());
    out[12..16].copy_from_slice(&header.seq.to_le_bytes());
    out[16..24].copy_from_slice(&header.timestamp_us.to_le_bytes());
    out[24..26].copy_from_slice(&header.payload_bytes.to_le_bytes());
    out[26..28].copy_from_slice(&header.reserved2.to_le_bytes());
    out
}

#[must_use]
pub fn decode_audio_datagram_header(bytes: &[u8]) -> Option<LanUdpAudioHeader> {
    if bytes.len() < K_LAN_UDP_AUDIO_HEADER_SIZE
        || bytes[0] != b'D'
        || bytes[1] != b'A'
        || bytes[2] != K_LAN_UDP_AUDIO_VERSION
        || (bytes[3] & !K_LAN_UDP_AUDIO_VALID_FLAGS_MASK) != 0
    {
        return None;
    }
    let channels = bytes[5];
    let reserved = u16::from_le_bytes(bytes[6..8].try_into().unwrap());
    let sample_rate_hz = u32::from_le_bytes(bytes[8..12].try_into().unwrap());
    let payload_bytes = u16::from_le_bytes(bytes[24..26].try_into().unwrap());
    let reserved2 = u16::from_le_bytes(bytes[26..28].try_into().unwrap());

    if (channels != 1 && channels != 2) || reserved != 0 || reserved2 != 0 {
        return None;
    }
    if !(K_MIN_AUDIO_SAMPLE_RATE_HZ..=K_MAX_AUDIO_SAMPLE_RATE_HZ).contains(&sample_rate_hz) {
        return None;
    }
    if payload_bytes == 0 || payload_bytes as usize > K_MAX_LAN_UDP_AUDIO_PAYLOAD_BYTES {
        return None;
    }
    let frame_stride = channels as usize * 2;
    if !(payload_bytes as usize).is_multiple_of(frame_stride) {
        return None;
    }

    Some(LanUdpAudioHeader {
        magic: [bytes[0], bytes[1]],
        version: bytes[2],
        flags: bytes[3],
        key_epoch: bytes[4],
        channels,
        reserved,
        sample_rate_hz,
        seq: u32::from_le_bytes(bytes[12..16].try_into().unwrap()),
        timestamp_us: u64::from_le_bytes(bytes[16..24].try_into().unwrap()),
        payload_bytes,
        reserved2,
    })
}

/// Disjoint nonce domain from video shards: bytes `[10..11] == 0x4000`
/// (video v1 uses `0x0000`; video v2 uses `0x8000..0x803F`).
///
/// NOTE: `key_epoch` is NOT XORed into `session_nonce`.
#[must_use]
pub fn build_audio_nonce(
    session_nonce: u32,
    key_epoch: u8,
    seq: u32,
    is_redundant: bool,
) -> [u8; AEAD_NONCE_SIZE] {
    let mut nonce = [0u8; AEAD_NONCE_SIZE];
    nonce[0..4].copy_from_slice(&session_nonce.to_le_bytes());
    nonce[4..8].copy_from_slice(&seq.to_le_bytes());
    nonce[8] = key_epoch;
    nonce[9] = u8::from(is_redundant);
    nonce[10..12].copy_from_slice(&0x4000u16.to_le_bytes());
    nonce
}

#[must_use]
pub fn is_lan_udp_audio_datagram(datagram: &[u8]) -> bool {
    datagram.len() >= K_LAN_UDP_AUDIO_HEADER_SIZE + K_LAN_UDP_AUDIO_TAG_SIZE
        && datagram[0] == b'D'
        && datagram[1] == b'A'
}

#[must_use]
pub fn encrypt_lan_udp_audio_datagram(
    key: &[u8; AEAD_KEY_SIZE],
    session_nonce: u32,
    key_epoch: u8,
    seq: u32,
    is_redundant: bool,
    timestamp_us: u64,
    frame: &AudioFrame,
) -> Option<Vec<u8>> {
    if session_nonce == 0
        || frame.codec != AudioCodec::PcmS16Le
        || (frame.channels != 1 && frame.channels != 2)
        || !(K_MIN_AUDIO_SAMPLE_RATE_HZ..=K_MAX_AUDIO_SAMPLE_RATE_HZ)
            .contains(&frame.sample_rate_hz)
        || (frame.flags & !K_AUDIO_FLAG_VALID_MASK) != 0
        || (frame.flags & K_AUDIO_FLAG_UPLINK_MIC) != 0
        || frame.data.is_empty()
        || frame.data.len() > K_MAX_LAN_UDP_AUDIO_PAYLOAD_BYTES
    {
        return None;
    }
    let frame_stride = frame.channels as usize * 2;
    if !frame.data.len().is_multiple_of(frame_stride) {
        return None;
    }

    let hdr = LanUdpAudioHeader {
        magic: *b"DA",
        version: K_LAN_UDP_AUDIO_VERSION,
        flags: if is_redundant {
            K_LAN_UDP_AUDIO_FLAG_REDUNDANT
        } else {
            0
        },
        key_epoch,
        channels: frame.channels,
        reserved: 0,
        sample_rate_hz: frame.sample_rate_hz,
        seq,
        timestamp_us,
        payload_bytes: frame.data.len() as u16,
        reserved2: 0,
    };
    let encoded_hdr = encode_audio_datagram_header(&hdr);
    let mut dgram =
        vec![0u8; K_LAN_UDP_AUDIO_HEADER_SIZE + K_LAN_UDP_AUDIO_TAG_SIZE + frame.data.len()];
    dgram[..K_LAN_UDP_AUDIO_HEADER_SIZE].copy_from_slice(&encoded_hdr);

    let nonce = build_audio_nonce(session_nonce, key_epoch, seq, is_redundant);
    let (hdr_and_tag, ct) =
        dgram.split_at_mut(K_LAN_UDP_AUDIO_HEADER_SIZE + K_LAN_UDP_AUDIO_TAG_SIZE);
    let (aad, tag_slice) = hdr_and_tag.split_at_mut(K_LAN_UDP_AUDIO_HEADER_SIZE);
    let tag_arr: &mut [u8; K_LAN_UDP_AUDIO_TAG_SIZE] = tag_slice.try_into().unwrap();
    aead_seal(key, &nonce, aad, &frame.data, ct, tag_arr);
    Some(dgram)
}

#[derive(Debug, Clone, Copy, PartialEq, Eq, Default)]
pub struct LanUdpAudioStats {
    pub accepted_datagrams: u64,
    pub rejected_datagrams: u64,
    pub emitted_frames: u64,
    pub duplicates_dropped: u64,
    pub recovered_frames: u64,
    pub timeout_flushes: u64,
}

pub struct LanUdpAudioReceiver {
    key: [u8; AEAD_KEY_SIZE],
    session_nonce: u32,
    key_epoch: u8,
    initialized: bool,
    expected_seq: u32,
    pending: Option<ReceivedAudioFrame>,
    pending_seq: u32,
    pending_arrival_ns: u64,
    decrypt_scratch: Vec<u8>,
    stats: LanUdpAudioStats,
}

impl LanUdpAudioReceiver {
    #[must_use]
    pub fn new(udp_key: [u8; AEAD_KEY_SIZE], session_nonce: u32, key_epoch: u8) -> Self {
        Self {
            key: udp_key,
            session_nonce,
            key_epoch,
            initialized: false,
            expected_seq: 0,
            pending: None,
            pending_seq: 0,
            pending_arrival_ns: 0,
            decrypt_scratch: Vec::new(),
            stats: LanUdpAudioStats::default(),
        }
    }

    pub fn reset(&mut self, key_epoch: u8) {
        self.key_epoch = key_epoch;
        self.initialized = false;
        self.expected_seq = 0;
        self.pending = None;
        self.pending_seq = 0;
        self.pending_arrival_ns = 0;
    }

    fn maybe_flush_expired_pending(&mut self, now_ns: u64, out: &mut Vec<ReceivedAudioFrame>) {
        if self.pending.is_some()
            && now_ns >= self.pending_arrival_ns
            && now_ns - self.pending_arrival_ns > K_LAN_UDP_AUDIO_REORDER_TIMEOUT_NS
        {
            if let Some(frame) = self.pending.take() {
                out.push(frame);
                self.expected_seq = self.pending_seq.wrapping_add(1);
                self.stats.emitted_frames += 1;
                self.stats.timeout_flushes += 1;
            }
        }
    }

    pub fn feed_datagram(&mut self, datagram: &[u8], now_ns: u64) -> Vec<ReceivedAudioFrame> {
        let out = Vec::new();
        if datagram.len() < K_LAN_UDP_AUDIO_HEADER_SIZE + K_LAN_UDP_AUDIO_TAG_SIZE {
            self.stats.rejected_datagrams += 1;
            return out;
        }
        let Some(hdr) = decode_audio_datagram_header(datagram) else {
            self.stats.rejected_datagrams += 1;
            return out;
        };
        if hdr.key_epoch != self.key_epoch {
            self.stats.rejected_datagrams += 1;
            return out;
        }
        let expected_size =
            K_LAN_UDP_AUDIO_HEADER_SIZE + K_LAN_UDP_AUDIO_TAG_SIZE + hdr.payload_bytes as usize;
        if datagram.len() != expected_size {
            self.stats.rejected_datagrams += 1;
            return out;
        }

        let is_redundant = (hdr.flags & K_LAN_UDP_AUDIO_FLAG_REDUNDANT) != 0;
        self.decrypt_scratch.resize(hdr.payload_bytes as usize, 0);
        let nonce = build_audio_nonce(self.session_nonce, hdr.key_epoch, hdr.seq, is_redundant);
        let aad = &datagram[..K_LAN_UDP_AUDIO_HEADER_SIZE];
        let tag: &[u8; K_LAN_UDP_AUDIO_TAG_SIZE] = datagram
            [K_LAN_UDP_AUDIO_HEADER_SIZE..K_LAN_UDP_AUDIO_HEADER_SIZE + K_LAN_UDP_AUDIO_TAG_SIZE]
            .try_into()
            .unwrap();
        let ct = &datagram[K_LAN_UDP_AUDIO_HEADER_SIZE + K_LAN_UDP_AUDIO_TAG_SIZE..];
        if !aead_open(&self.key, &nonce, aad, ct, tag, &mut self.decrypt_scratch) {
            self.stats.rejected_datagrams += 1;
            return out;
        }

        self.stats.accepted_datagrams += 1;
        let received = ReceivedAudioFrame {
            header: Header {
                magic: *b"DA",
                version: hdr.version,
                msg_type: MessageType::Audio as u8,
                flags: u16::from(hdr.flags),
                session_nonce: self.session_nonce,
                video_stream_id: 0,
                seq: hdr.seq,
                payload_len: hdr.payload_bytes as u32,
                fragment_index: 0,
                fragment_total: 1,
                timestamp_us: hdr.timestamp_us,
            },
            frame: AudioFrame {
                codec: AudioCodec::PcmS16Le,
                channels: hdr.channels,
                flags: 0,
                sample_rate_hz: hdr.sample_rate_hz,
                data: self.decrypt_scratch.clone(),
            },
        };
        self.feed_decoded_frame(hdr.seq, is_redundant, received, now_ns)
    }

    pub fn feed_decoded_frame(
        &mut self,
        seq: u32,
        is_redundant: bool,
        frame: ReceivedAudioFrame,
        now_ns: u64,
    ) -> Vec<ReceivedAudioFrame> {
        let mut out = Vec::new();
        self.maybe_flush_expired_pending(now_ns, &mut out);

        if !self.initialized {
            self.initialized = true;
            self.expected_seq = seq.wrapping_add(1);
            if is_redundant {
                self.stats.recovered_frames += 1;
            }
            self.stats.emitted_frames += 1;
            out.push(frame);
            return out;
        }

        if seq_is_older(seq, self.expected_seq) {
            self.stats.duplicates_dropped += 1;
            return out;
        }

        if seq == self.expected_seq {
            if is_redundant {
                self.stats.recovered_frames += 1;
            }
            self.stats.emitted_frames += 1;
            out.push(frame);
            self.expected_seq = seq.wrapping_add(1);
            if self.pending.is_some() && self.pending_seq == self.expected_seq {
                if let Some(p) = self.pending.take() {
                    out.push(p);
                    self.expected_seq = self.pending_seq.wrapping_add(1);
                    self.stats.emitted_frames += 1;
                }
            }
            return out;
        }

        if seq == self.expected_seq.wrapping_add(1) {
            if self.pending.is_some() {
                self.stats.duplicates_dropped += 1;
                return out;
            }
            self.pending = Some(frame);
            self.pending_seq = seq;
            self.pending_arrival_ns = now_ns;
            return out;
        }

        // Fast-forward past burst loss so audio latency never accumulates.
        if let Some(p) = self.pending.take() {
            out.push(p);
            self.stats.emitted_frames += 1;
        }
        self.stats.emitted_frames += 1;
        out.push(frame);
        self.expected_seq = seq.wrapping_add(1);
        out
    }

    pub fn poll_timeout(&mut self, now_ns: u64) -> Vec<ReceivedAudioFrame> {
        let mut out = Vec::new();
        self.maybe_flush_expired_pending(now_ns, &mut out);
        out
    }

    #[must_use]
    pub const fn stats(&self) -> &LanUdpAudioStats {
        &self.stats
    }

    #[must_use]
    pub const fn key_epoch(&self) -> u8 {
        self.key_epoch
    }
}

impl Drop for LanUdpAudioReceiver {
    fn drop(&mut self) {
        secure_zero(&mut self.key);
    }
}
