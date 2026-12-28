//! Phase 4A integration & regression test suite for `deskmate-mobile-engine`.
//!
//! Ports tests from:
//! - `qr_decoder_test.cpp`
//! - `session_reconnect_policy_test.cpp`
//! - `mic_capture_lifecycle_test.cpp`
//! - `lan_video_recovery_test.cpp`
//! - `accessory_io_test.cpp`
//!
//! Plus adaptive SPSC `AudioPcmRingBuffer` tests.

use std::sync::atomic::{AtomicBool, AtomicI64, AtomicUsize, Ordering};
use std::sync::{Arc, Mutex};
use std::thread;
use std::time::{Duration, Instant};

use deskmate_mobile_engine::audio_ring_buffer::*;
use deskmate_mobile_engine::mic_lifecycle::*;
use deskmate_mobile_engine::qr_decoder::decode_qr_luma;
use deskmate_mobile_engine::reconnect_policy::*;
use deskmate_mobile_engine::video_recovery_policy::*;
use deskmate_protocol::protocol::MicControlCommand;
use deskmate_transport::performance_diagnostics::RecoveryRequestSource;

// ============================================================================
// 1. QR Decoder tests (ported from qr_decoder_test.cpp)
// ============================================================================

struct RefGf {
    exp: [u8; 512],
    log: [u8; 256],
}

impl RefGf {
    const fn new() -> Self {
        let mut exp = [0u8; 512];
        let mut log = [0u8; 256];
        let mut x = 1usize;
        let mut i = 0usize;
        while i < 255 {
            exp[i] = x as u8;
            exp[i + 255] = x as u8;
            log[x] = i as u8;
            x <<= 1;
            if (x & 0x100) != 0 {
                x ^= 0x11D;
            }
            i += 1;
        }
        Self { exp, log }
    }

    const fn mul(&self, a: u8, b: u8) -> u8 {
        if a == 0 || b == 0 {
            0
        } else {
            self.exp[self.log[a as usize] as usize + self.log[b as usize] as usize]
        }
    }
}

const REF_GF: RefGf = RefGf::new();

#[derive(Clone, Copy)]
struct RefBlockSpec {
    ec_per_block: usize,
    g1_blocks: usize,
    g1_data: usize,
    g2_blocks: usize,
    g2_data: usize,
}

const fn rspec(
    ec_per_block: usize,
    g1_blocks: usize,
    g1_data: usize,
    g2_blocks: usize,
    g2_data: usize,
) -> RefBlockSpec {
    RefBlockSpec {
        ec_per_block,
        g1_blocks,
        g1_data,
        g2_blocks,
        g2_data,
    }
}

const REF_SPECS: [[RefBlockSpec; 4]; 10] = [
    [
        rspec(7, 1, 19, 0, 0),
        rspec(10, 1, 16, 0, 0),
        rspec(13, 1, 13, 0, 0),
        rspec(17, 1, 9, 0, 0),
    ],
    [
        rspec(10, 1, 34, 0, 0),
        rspec(16, 1, 28, 0, 0),
        rspec(22, 1, 22, 0, 0),
        rspec(28, 1, 16, 0, 0),
    ],
    [
        rspec(15, 1, 55, 0, 0),
        rspec(26, 1, 44, 0, 0),
        rspec(18, 2, 17, 0, 0),
        rspec(22, 2, 13, 0, 0),
    ],
    [
        rspec(20, 1, 80, 0, 0),
        rspec(18, 2, 32, 0, 0),
        rspec(26, 2, 24, 0, 0),
        rspec(16, 4, 9, 0, 0),
    ],
    [
        rspec(26, 1, 108, 0, 0),
        rspec(24, 2, 43, 0, 0),
        rspec(18, 2, 15, 2, 16),
        rspec(22, 2, 11, 2, 12),
    ],
    [
        rspec(18, 2, 68, 0, 0),
        rspec(16, 4, 27, 0, 0),
        rspec(24, 4, 19, 0, 0),
        rspec(28, 4, 15, 0, 0),
    ],
    [
        rspec(20, 2, 78, 0, 0),
        rspec(18, 4, 31, 0, 0),
        rspec(18, 2, 14, 4, 15),
        rspec(26, 4, 13, 1, 14),
    ],
    [
        rspec(24, 2, 97, 0, 0),
        rspec(22, 2, 38, 2, 39),
        rspec(22, 4, 18, 2, 19),
        rspec(26, 4, 14, 2, 15),
    ],
    [
        rspec(30, 2, 116, 0, 0),
        rspec(22, 3, 36, 2, 37),
        rspec(20, 4, 16, 4, 17),
        rspec(24, 4, 12, 4, 13),
    ],
    [
        rspec(18, 2, 68, 2, 69),
        rspec(26, 4, 43, 1, 44),
        rspec(24, 6, 19, 2, 20),
        rspec(28, 6, 15, 2, 16),
    ],
];

const REF_ALIGN: [[usize; 3]; 10] = [
    [0, 0, 0],
    [6, 18, 0],
    [6, 22, 0],
    [6, 26, 0],
    [6, 30, 0],
    [6, 34, 0],
    [6, 22, 38],
    [6, 24, 42],
    [6, 26, 46],
    [6, 28, 50],
];

fn rs_gen_poly(deg: usize) -> Vec<u8> {
    let mut p = vec![1u8];
    for &root in REF_GF.exp.iter().take(deg) {
        let mut next = vec![0u8; p.len() + 1];
        for (j, &pj) in p.iter().enumerate() {
            next[j] ^= pj;
            next[j + 1] ^= REF_GF.mul(pj, root);
        }
        p = next;
    }
    p
}

fn rs_remainder(data: &[u8], n_ec: usize) -> Vec<u8> {
    let gen = rs_gen_poly(n_ec);
    let mut rem = vec![0u8; n_ec];
    for &b in data {
        let factor = b ^ rem[0];
        rem.copy_within(1.., 0);
        rem[n_ec - 1] = 0;
        for i in 0..n_ec {
            rem[i] ^= REF_GF.mul(gen[i + 1], factor);
        }
    }
    rem
}

struct QrMatrix {
    dim: usize,
    mods: Vec<u8>,
}

fn encode_qr_byte(text: &str, version: usize, ec_level: usize, mask: u8) -> QrMatrix {
    let spec = REF_SPECS[version - 1][ec_level];
    let total_data = spec.g1_blocks * spec.g1_data + spec.g2_blocks * spec.g2_data;

    let mut bits = Vec::new();
    let push_bits = |bits: &mut Vec<u8>, val: usize, n: usize| {
        for i in (0..n).rev() {
            bits.push(((val >> i) & 1) as u8);
        }
    };
    push_bits(&mut bits, 0b0100, 4);
    push_bits(&mut bits, text.len(), if version <= 9 { 8 } else { 16 });
    for ch in text.bytes() {
        push_bits(&mut bits, ch as usize, 8);
    }
    let cap_bits = total_data * 8;
    let term = 4.min(cap_bits - bits.len());
    push_bits(&mut bits, 0, term);
    while !bits.len().is_multiple_of(8) {
        bits.push(0);
    }
    let pads = [0xECusize, 0x11];
    let mut pad_i = 0usize;
    while bits.len() < cap_bits {
        push_bits(&mut bits, pads[pad_i & 1], 8);
        pad_i += 1;
    }

    let mut data_cw = vec![0u8; total_data];
    for (i, slot) in data_cw.iter_mut().enumerate() {
        let mut b = 0u8;
        for k in 0..8 {
            b = (b << 1) | bits[i * 8 + k];
        }
        *slot = b;
    }

    let total_blocks = spec.g1_blocks + spec.g2_blocks;
    let mut dblocks = Vec::with_capacity(total_blocks);
    let mut eblocks = Vec::with_capacity(total_blocks);
    let mut off = 0usize;
    for b in 0..total_blocks {
        let dlen = if b < spec.g1_blocks {
            spec.g1_data
        } else {
            spec.g2_data
        };
        let slice = data_cw[off..off + dlen].to_vec();
        off += dlen;
        eblocks.push(rs_remainder(&slice, spec.ec_per_block));
        dblocks.push(slice);
    }

    let mut final_cw = Vec::new();
    let max_d = spec.g1_data.max(spec.g2_data);
    for i in 0..max_d {
        for blk in &dblocks {
            if i < blk.len() {
                final_cw.push(blk[i]);
            }
        }
    }
    for i in 0..spec.ec_per_block {
        for blk in &eblocks {
            final_cw.push(blk[i]);
        }
    }

    let dim = version * 4 + 17;
    let mut mods = vec![0u8; dim * dim];
    let mut is_fn = vec![false; dim * dim];
    let set_fn = |mods: &mut [u8], is_fn: &mut [bool], x: isize, y: isize, dark: bool| {
        if x >= 0 && y >= 0 && (x as usize) < dim && (y as usize) < dim {
            let idx = y as usize * dim + x as usize;
            mods[idx] = u8::from(dark);
            is_fn[idx] = true;
        }
    };
    let mut draw_finder = |x0: isize, y0: isize| {
        for dy in -1isize..=7 {
            for dx in -1isize..=7 {
                let x = x0 + dx;
                let y = y0 + dy;
                if x < 0 || y < 0 || (x as usize) >= dim || (y as usize) >= dim {
                    continue;
                }
                let dark = (0..=6).contains(&dx)
                    && (0..=6).contains(&dy)
                    && (dx == 0
                        || dx == 6
                        || dy == 0
                        || dy == 6
                        || ((2..=4).contains(&dx) && (2..=4).contains(&dy)));
                set_fn(&mut mods, &mut is_fn, x, y, dark);
            }
        }
    };
    draw_finder(0, 0);
    draw_finder(dim as isize - 7, 0);
    draw_finder(0, dim as isize - 7);

    for i in 8..dim - 8 {
        set_fn(&mut mods, &mut is_fn, i as isize, 6, (i & 1) == 0);
        set_fn(&mut mods, &mut is_fn, 6, i as isize, (i & 1) == 0);
    }
    set_fn(&mut mods, &mut is_fn, 8, dim as isize - 8, true);

    for i in 0..9 {
        if i != 6 {
            is_fn[8 * dim + i] = true;
            is_fn[i * dim + 8] = true;
        }
    }
    for i in dim - 8..dim {
        is_fn[8 * dim + i] = true;
        is_fn[i * dim + 8] = true;
    }

    for &cy in &REF_ALIGN[version - 1] {
        if cy == 0 {
            break;
        }
        for &cx in &REF_ALIGN[version - 1] {
            if cx == 0 {
                break;
            }
            if (cx == 6 && cy == 6) || (cx == 6 && cy == dim - 7) || (cx == dim - 7 && cy == 6) {
                continue;
            }
            for dy in -2isize..=2 {
                for dx in -2isize..=2 {
                    let dark = dx.abs() == 2 || dy.abs() == 2 || (dx == 0 && dy == 0);
                    set_fn(
                        &mut mods,
                        &mut is_fn,
                        cx as isize + dx,
                        cy as isize + dy,
                        dark,
                    );
                }
            }
        }
    }

    if version >= 7 {
        let mut d = version << 12;
        for i in (12..=17).rev() {
            if (d & (1 << i)) != 0 {
                d ^= 0x1F25 << (i - 12);
            }
        }
        let ver_bits = (version << 12) | d;
        for i in 0..18 {
            let dark = ((ver_bits >> i) & 1) != 0;
            let x = (i / 3) as isize;
            let y = (dim - 11 + (i % 3)) as isize;
            set_fn(&mut mods, &mut is_fn, x, y, dark);
            set_fn(&mut mods, &mut is_fn, y, x, dark);
        }
    }

    let ec_map = [1usize, 0, 3, 2];
    let data5 = (ec_map[ec_level] << 3) | (mask as usize & 7);
    let mut fd = data5 << 10;
    for i in (10..=14).rev() {
        if (fd & (1 << i)) != 0 {
            fd ^= 0x537 << (i - 10);
        }
    }
    let fmt_bits = ((data5 << 10) | fd) ^ 0x5412;
    for i in 0..=5 {
        set_fn(
            &mut mods,
            &mut is_fn,
            8,
            i as isize,
            ((fmt_bits >> i) & 1) != 0,
        );
    }
    set_fn(&mut mods, &mut is_fn, 8, 7, ((fmt_bits >> 6) & 1) != 0);
    set_fn(&mut mods, &mut is_fn, 8, 8, ((fmt_bits >> 7) & 1) != 0);
    set_fn(&mut mods, &mut is_fn, 7, 8, ((fmt_bits >> 8) & 1) != 0);
    for i in 9..15 {
        set_fn(
            &mut mods,
            &mut is_fn,
            (14 - i) as isize,
            8,
            ((fmt_bits >> i) & 1) != 0,
        );
    }
    for i in 0..8 {
        set_fn(
            &mut mods,
            &mut is_fn,
            (dim - 1 - i) as isize,
            8,
            ((fmt_bits >> i) & 1) != 0,
        );
    }
    for i in 8..15 {
        set_fn(
            &mut mods,
            &mut is_fn,
            8,
            (dim - 15 + i) as isize,
            ((fmt_bits >> i) & 1) != 0,
        );
    }

    let eval_mask = |r: usize, c: usize| -> bool {
        match mask {
            0 => ((r + c) & 1) == 0,
            1 => (r & 1) == 0,
            2 => c.is_multiple_of(3),
            3 => (r + c).is_multiple_of(3),
            4 => ((r >> 1) + (c / 3)).is_multiple_of(2),
            5 => ((r * c) & 1) + ((r * c) % 3) == 0,
            6 => ((((r * c) & 1) + ((r * c) % 3)) & 1) == 0,
            7 => ((((r + c) & 1) + ((r * c) % 3)) & 1) == 0,
            _ => false,
        }
    };

    let mut bit_idx = 0usize;
    let total_bits = final_cw.len() * 8;
    let mut up = true;
    let mut right = dim as isize - 1;
    while right > 0 {
        if right == 6 {
            right -= 1;
        }
        for step in 0..dim {
            let row = if up { dim - 1 - step } else { step };
            for dc in 0..=1isize {
                let col = (right - dc) as usize;
                if is_fn[row * dim + col] {
                    continue;
                }
                let mut bit = 0u8;
                if bit_idx < total_bits {
                    bit = (final_cw[bit_idx >> 3] >> (7 - (bit_idx & 7))) & 1;
                    bit_idx += 1;
                }
                if eval_mask(row, col) {
                    bit ^= 1;
                }
                mods[row * dim + col] = bit;
            }
        }
        up = !up;
        right -= 2;
    }

    QrMatrix { dim, mods }
}

fn pick_min_version(payload_len: usize, ec_level: usize) -> usize {
    for v in 1..=10 {
        let spec = REF_SPECS[v - 1][ec_level];
        let data_bytes = spec.g1_blocks * spec.g1_data + spec.g2_blocks * spec.g2_data;
        let overhead_bits = 4 + if v <= 9 { 8 } else { 16 };
        let avail_bytes = (data_bytes * 8 - overhead_bits) / 8;
        if payload_len <= avail_bytes {
            return v;
        }
    }
    10
}

struct GrayImage {
    width: usize,
    height: usize,
    stride: usize,
    data: Vec<u8>,
}

#[allow(clippy::too_many_arguments)]
fn render_qr_frame(
    qr: &QrMatrix,
    frame_w: usize,
    frame_h: usize,
    extra_stride: usize,
    mod_px: f32,
    angle_deg: f32,
    lighting_gradient: bool,
    perspective_skew: f32,
) -> GrayImage {
    let stride = frame_w + extra_stride;
    let mut data = vec![235u8; stride * frame_h];
    let rad = (angle_deg as f64) * std::f64::consts::PI / 180.0;
    let cos_a = rad.cos();
    let sin_a = rad.sin();
    let cx_img = frame_w as f64 * 0.5;
    let cy_img = frame_h as f64 * 0.5;
    let half_qr = (qr.dim as f64 * mod_px as f64) * 0.5;

    for y in 0..frame_h {
        for x in 0..frame_w {
            let dx = x as f64 - cx_img;
            let dy = y as f64 - cy_img;
            let denom = 1.0 + perspective_skew as f64 * (dx / frame_w as f64);
            let rx = (dx * cos_a + dy * sin_a) / denom;
            let ry = (-dx * sin_a + dy * cos_a) / denom;
            let u = (rx + half_qr) / mod_px as f64;
            let v = (ry + half_qr) / mod_px as f64;
            let iu = u.floor() as isize;
            let iv = v.floor() as isize;
            let shade = if lighting_gradient {
                0.55 + 0.45 * (x as f64 / frame_w as f64)
            } else {
                1.0
            };
            let mut val = (240.0 * shade) as u8;
            if iu >= 0 && iu < qr.dim as isize && iv >= 0 && iv < qr.dim as isize {
                let dark = qr.mods[iv as usize * qr.dim + iu as usize] != 0;
                val = ((if dark { 22.0 } else { 240.0 }) * shade) as u8;
            }
            data[y * stride + x] = val;
        }
    }
    GrayImage {
        width: frame_w,
        height: frame_h,
        stride,
        data,
    }
}

#[test]
fn qr_v1_to_v10_all_ecc_and_masks() {
    for ver in 1..=10 {
        for (ec, spec) in REF_SPECS[ver - 1].iter().enumerate() {
            let cap = (spec.g1_blocks * spec.g1_data + spec.g2_blocks * spec.g2_data) - 3;
            let mut payload =
                String::from("deskmate://pair?v=2&ip=192.168.50.12&port=19820&fp=0123456789abcdef");
            if payload.len() > cap {
                payload.truncate(cap.max(4));
            } else {
                let target = cap.min(ver * 14);
                while payload.len() < target {
                    payload.push((b'a' + (payload.len() % 26) as u8) as char);
                }
            }
            let mask = ((ver + ec) % 8) as u8;
            let qr = encode_qr_byte(&payload, ver, ec, mask);
            let frame = render_qr_frame(&qr, 480, 480, 16, 5.0, 0.0, false, 0.0);
            let decoded = decode_qr_luma(&frame.data, frame.width, frame.height, frame.stride);
            assert_eq!(
                decoded.as_deref(),
                Some(payload.as_str()),
                "V{ver} EC={ec} mask={mask}"
            );
        }
    }
}

#[test]
fn qr_rotations_downscale_small_scale_rs_recovery_and_negatives() {
    let dm_uri = "deskmate://pair?v=2&ip=192.168.31.88&port=19820&fp=c49b9e5d64a1b2c3&tok=9f8e7d6c5b4a39281716151413121110&name=Supremacy%27s%20MacBook%20Air";
    let dm_ver = pick_min_version(dm_uri.len(), 1);
    let dm_qr = encode_qr_byte(dm_uri, dm_ver, 1, 3);

    for ang in [0.0f32, 90.0, 180.0, 270.0, 11.0, -13.0] {
        let frame = render_qr_frame(&dm_qr, 640, 480, 32, 6.0, ang, false, 0.0);
        assert_eq!(
            decode_qr_luma(&frame.data, frame.width, frame.height, frame.stride).as_deref(),
            Some(dm_uri),
            "angle={ang}"
        );
    }

    // 1280x720 downsampled + lighting gradient + perspective skew
    let hi_frame = render_qr_frame(&dm_qr, 1280, 720, 64, 9.0, 5.0, true, 0.14);
    assert_eq!(
        decode_qr_luma(
            &hi_frame.data,
            hi_frame.width,
            hi_frame.height,
            hi_frame.stride
        )
        .as_deref(),
        Some(dm_uri)
    );

    // Small scale 3.2px/module + gradient lighting
    let q_ver = pick_min_version(dm_uri.len(), 2);
    let q_qr = encode_qr_byte(dm_uri, q_ver, 2, 5);
    let sm_frame = render_qr_frame(&q_qr, 400, 400, 0, 3.2, 0.0, true, 0.0);
    assert_eq!(
        decode_qr_luma(
            &sm_frame.data,
            sm_frame.width,
            sm_frame.height,
            sm_frame.stride
        )
        .as_deref(),
        Some(dm_uri)
    );

    // RS bit-error recovery
    let mut noisy_qr = encode_qr_byte(dm_uri, q_ver, 2, 5);
    for k in 0..8 {
        let idx = (noisy_qr.dim / 2) * noisy_qr.dim + (10 + k * 2);
        noisy_qr.mods[idx] ^= 1;
    }
    let noisy_frame = render_qr_frame(&noisy_qr, 480, 480, 0, 5.0, 0.0, false, 0.0);
    assert_eq!(
        decode_qr_luma(
            &noisy_frame.data,
            noisy_frame.width,
            noisy_frame.height,
            noisy_frame.stride
        )
        .as_deref(),
        Some(dm_uri)
    );

    // Negatives
    let blank = vec![255u8; 640 * 480];
    assert_eq!(decode_qr_luma(&blank, 640, 480, 640), None);
    assert_eq!(decode_qr_luma(&[], 640, 480, 640), None);
    assert_eq!(decode_qr_luma(&blank, 16, 16, 16), None);
    assert_eq!(decode_qr_luma(&blank, 640, 480, 639), None);
    let mut noise = vec![0u8; 320 * 240];
    let mut rng = 0x1234_5678u32;
    for b in &mut noise {
        rng = rng.wrapping_mul(1_664_525).wrapping_add(1_013_904_223);
        *b = (rng >> 24) as u8;
    }
    assert_eq!(decode_qr_luma(&noise, 320, 240, 320), None);
}

// ============================================================================
// 2. AudioPcmRingBuffer tests
// ============================================================================

#[test]
fn audio_ring_transport_modes_prefill_underrun_trim_and_decay() {
    let mut ring = AudioPcmRingBuffer::default();
    assert_eq!(ring.capacity_bytes(), DEFAULT_CAPACITY_BYTES);
    assert_eq!(ring.sample_rate_hz(), 48_000);
    assert_eq!(ring.channels(), 2);

    // USB baseline target = 12 ms, LAN baseline target = 18 ms.
    let d_usb = ring.diagnostics();
    assert!(!d_usb.is_lan);
    assert!((d_usb.target_ms - 12.0).abs() < 1e-6);

    ring.set_transport_mode(true);
    let d_lan = ring.diagnostics();
    assert!(d_lan.is_lan);
    assert!((d_lan.target_ms - 18.0).abs() < 1e-6);

    ring.set_transport_mode(false);
    ring.reset();

    // Below 8 ms USB prefill (192 bytes/ms -> 1536 bytes), pop returns silence (0 real bytes).
    let sample_frame = [0x00u8, 0x10, 0x00, 0x10]; // +4096 stereo S16LE
    let mut small = Vec::new();
    for _ in 0..(48 * 4) {
        // 4 ms
        small.extend_from_slice(&sample_frame);
    }
    assert_eq!(ring.push(&small), small.len());
    let mut out = vec![0xFFu8; 48 * 4 * 2]; // 2 ms
    assert_eq!(ring.pop_or_silence(&mut out), 0);
    assert!(out.iter().all(|&b| b == 0));

    // Push another 8 ms (total 12 ms >= 8 ms prefill) -> drains real PCM.
    let mut more = Vec::new();
    for _ in 0..(48 * 8) {
        more.extend_from_slice(&sample_frame);
    }
    ring.push(&more);
    assert_eq!(ring.pop_or_silence(&mut out), out.len());

    // Drain until underrun occurs -> target bumps +4 ms (12 -> 16 ms), fade-out emitted.
    let mut underrun_seen = false;
    for _ in 0..20 {
        let got = ring.pop_or_silence(&mut out);
        if got < out.len() {
            underrun_seen = true;
            break;
        }
    }
    assert!(underrun_seen);
    let after_ur = ring.diagnostics();
    assert_eq!(after_ur.underrun_count, 1);
    assert!((after_ur.target_ms - 16.0).abs() < 0.05);

    // Overflow drop accounting.
    ring.reset();
    let big = vec![0x11u8; DEFAULT_CAPACITY_BYTES + 2048];
    let pushed = ring.push(&big);
    assert_eq!(pushed, DEFAULT_CAPACITY_BYTES);
    assert_eq!(ring.diagnostics().overflow_drop_count, 2048);

    // High-water backlog trim with 2.5 ms crossfade.
    assert!(ring.pop_or_silence(&mut out) > 0);
    assert!(ring.diagnostics().trim_count >= 1);

    // Continuous clean playback past 6 s decays target by -2 ms.
    ring.reset();
    let _ = ring.push(&vec![0u8; 48 * 4 * 12]);
    let mut tmp = vec![0u8; 48 * 4 * 2];
    assert!(ring.pop_or_silence(&mut tmp) > 0);
    // Force an underrun bump to 16 ms.
    for _ in 0..10 {
        if ring.pop_or_silence(&mut tmp) == 0 {
            break;
        }
    }
    assert!((ring.diagnostics().target_ms - 16.0).abs() < 0.05);
    let chunk_10ms = vec![0u8; 48 * 4 * 10];
    let mut out_10ms = vec![0u8; 48 * 4 * 10];
    for _ in 0..650 {
        // 6.5 s of 10 ms chunks
        ring.push(&chunk_10ms);
        let _ = ring.pop_or_silence(&mut out_10ms);
    }
    assert!(ring.diagnostics().target_ms < 16.0);
}

#[test]
fn audio_ring_pi_micro_resampling_and_spsc_split() {
    let mut ring = AudioPcmRingBuffer::default();
    // Fill to 24 ms (above 12 ms + 2 ms deadband) so PI increases read rate positively.
    let data = vec![0x00u8; 48 * 4 * 24];
    ring.push(&data);
    let mut out = vec![0u8; 48 * 4 * 2];
    let _ = ring.pop_or_silence(&mut out);
    let d = ring.diagnostics();
    assert!(d.rate_ppm > 0.0 && d.rate_ppm <= 10_000.0);

    // Concurrent SPSC split test across two threads using thread::scope.
    ring.reset();
    let (prod, mut cons) = ring.split();
    let done = AtomicBool::new(false);
    let mut total_real = 0usize;
    thread::scope(|s| {
        s.spawn(|| {
            let block = vec![0x22u8; 192]; // 1 ms
            for _ in 0..500 {
                let _ = prod.push(&block);
                thread::sleep(Duration::from_micros(200));
            }
            done.store(true, Ordering::Release);
        });
        let mut buf = vec![0u8; 192];
        while !done.load(Ordering::Acquire) {
            total_real += cons.pop_or_silence(&mut buf);
        }
        loop {
            let bytes = cons.pop_or_silence(&mut buf);
            if bytes == 0 {
                break;
            }
            total_real += bytes;
        }
    });
    assert!(total_real > 0);
}

// ============================================================================
// 3. Reconnect policy & DecoderJitterTracker tests
// ============================================================================

#[test]
fn render_stall_backoff_cap_and_reset() {
    assert_eq!(render_stall_timeout_ms_for_attempt(0), 1500);
    assert_eq!(render_stall_timeout_ms_for_attempt(1), 3000);
    assert_eq!(render_stall_timeout_ms_for_attempt(2), 5000);
    assert_eq!(render_stall_timeout_ms_for_attempt(9), 5000);

    let mut policy = RenderStallRecoveryPolicy::new();
    policy.reset(1000, 10, 10, true);

    assert_eq!(policy.evaluate(10000, 10, 10), RenderStallDecision::None);

    // Attempt 1: 1500ms backoff
    assert_eq!(policy.evaluate(10100, 11, 10), RenderStallDecision::None);
    assert_eq!(policy.evaluate(11499, 12, 10), RenderStallDecision::None);
    assert_eq!(
        policy.evaluate(11500, 13, 10),
        RenderStallDecision::RecoverDecoder
    );
    policy.note_recovery_triggered(11500, 13, 10);
    assert_eq!(policy.consecutive_recoveries(), 1);

    // < 5 rendered frames does NOT reset consecutive_recoveries
    assert_eq!(policy.evaluate(11600, 14, 14), RenderStallDecision::None);
    assert_eq!(policy.consecutive_recoveries(), 1);
    assert_eq!(policy.rendered_progress_since_recovery(), 4);

    // Attempt 2: 3000ms backoff
    assert_eq!(policy.evaluate(14599, 20, 14), RenderStallDecision::None);
    assert_eq!(
        policy.evaluate(14600, 21, 14),
        RenderStallDecision::RecoverDecoder
    );
    policy.note_recovery_triggered(14600, 21, 14);
    assert_eq!(policy.consecutive_recoveries(), 2);

    // Attempt 3: 5000ms backoff
    assert_eq!(policy.evaluate(19599, 30, 14), RenderStallDecision::None);
    assert_eq!(
        policy.evaluate(19600, 31, 14),
        RenderStallDecision::RecoverDecoder
    );
    policy.note_recovery_triggered(19600, 31, 14);
    assert_eq!(
        policy.consecutive_recoveries(),
        MAX_CONSECUTIVE_RENDER_STALL_RECOVERIES
    );

    // Cap hit: LimitReached emitted exactly once
    assert_eq!(
        policy.evaluate(19700, 32, 14),
        RenderStallDecision::LimitReached
    );
    assert_eq!(policy.evaluate(25000, 40, 14), RenderStallDecision::None);

    // >= 5 rendered frames resets counter and limit_logged
    assert_eq!(policy.evaluate(25100, 41, 18), RenderStallDecision::None);
    assert_eq!(
        policy.consecutive_recoveries(),
        MAX_CONSECUTIVE_RENDER_STALL_RECOVERIES
    );
    assert_eq!(policy.evaluate(25200, 42, 19), RenderStallDecision::None);
    assert_eq!(policy.consecutive_recoveries(), 0);
    assert!(!policy.limit_logged());

    // Stale rx outside 1500ms window does not trigger recovery
    assert_eq!(policy.evaluate(25300, 43, 19), RenderStallDecision::None);
    assert_eq!(policy.evaluate(26801, 43, 19), RenderStallDecision::None);
}

#[test]
fn evaluate_session_rebuild_caps_all_auto_rebuilds() {
    let stop_dec = evaluate_session_rebuild(true, true, true, false, false, true, 0);
    assert!(!stop_dec.rebuild && !stop_dec.enter_disconnected_hold);
    let hup_dec = evaluate_session_rebuild(true, true, true, false, true, false, 0);
    assert!(!hup_dec.rebuild && !hup_dec.enter_disconnected_hold);

    let user_dec =
        evaluate_session_rebuild(true, false, false, true, false, false, MAX_SESSION_REBUILDS);
    assert!(user_dec.rebuild && !user_dec.hit_limit && user_dec.sleep_ms == 0);
    assert_eq!(user_dec.next_rebuilds, MAX_SESSION_REBUILDS);

    let mut rebuilds = 0;
    for i in 0..MAX_SESSION_REBUILDS {
        let d = evaluate_session_rebuild(true, false, false, false, false, false, rebuilds);
        assert!(d.rebuild && !d.hit_limit && !d.enter_disconnected_hold);
        assert_eq!(d.sleep_ms, 400);
        assert_eq!(d.next_rebuilds, i + 1);
        rebuilds = d.next_rebuilds;
    }
    let capped = evaluate_session_rebuild(true, false, false, false, false, false, rebuilds);
    assert!(!capped.rebuild && capped.hit_limit && capped.enter_disconnected_hold);
    assert_eq!(capped.next_rebuilds, MAX_SESSION_REBUILDS);
}

#[test]
fn decoder_jitter_tracker_5s_and_active_windows() {
    let mut tracker = DecoderJitterTracker::default();
    tracker.reset(60.0);
    const MS: i64 = 1_000_000;
    tracker.on_push(0);
    tracker.on_push(20 * MS);
    tracker.on_push(60 * MS);
    tracker.on_push(120 * MS);

    assert!(!tracker.on_output(0));
    assert!(!tracker.on_output(17 * MS));
    assert!(!tracker.on_output(55 * MS));
    assert!(!tracker.on_output(120 * MS));

    let active = tracker.snapshot();
    assert_eq!(active.push_jitter_3x_frames, 0);
    assert_eq!(active.out_jitter_3x_frames, 0);
    assert_eq!(active.win_push_jitter_2x_frames, 2);
    assert_eq!(active.win_push_jitter_3x_frames, 1);
    assert_eq!(active.win_out_jitter_2x_frames, 2);
    assert_eq!(active.win_out_jitter_3x_frames, 1);

    assert!(tracker.on_output(5100 * MS));
    let rolled = tracker.snapshot();
    assert_eq!(rolled.push_jitter_2x_frames, 2);
    assert_eq!(rolled.push_jitter_3x_frames, 1);
    assert_eq!(rolled.out_jitter_2x_frames, 3);
    assert_eq!(rolled.out_jitter_3x_frames, 2);
    assert_eq!(rolled.win_frames, 0);
    assert_eq!(rolled.win_out_jitter_3x_frames, 0);
    assert_eq!(rolled.win_push_jitter_3x_frames, 0);
}

// ============================================================================
// 4. Mic capture lifecycle tests (ported from mic_capture_lifecycle_test.cpp)
// ============================================================================

#[derive(Default)]
struct FakeBackendStats {
    created: AtomicUsize,
    open_calls: AtomicUsize,
    close_calls: AtomicUsize,
    destroyed: AtomicUsize,
    last_muted: AtomicBool,
    captured_callbacks: Mutex<Vec<PcmCallback>>,
}

struct FakeMicBackend {
    stats: Arc<FakeBackendStats>,
    open_result: bool,
    on_open_hook: Option<Box<dyn Fn() + Send>>,
}

impl FakeMicBackend {
    fn new(
        stats: Arc<FakeBackendStats>,
        open_result: bool,
        on_open_hook: Option<Box<dyn Fn() + Send>>,
    ) -> Self {
        stats.created.fetch_add(1, Ordering::SeqCst);
        Self {
            stats,
            open_result,
            on_open_hook,
        }
    }
}

impl Drop for FakeMicBackend {
    fn drop(&mut self) {
        self.stats.destroyed.fetch_add(1, Ordering::SeqCst);
    }
}

impl MicCapturerBackend for FakeMicBackend {
    fn open(
        &mut self,
        _sample_rate_hz: u32,
        _channels: u8,
        _aec_ns_enabled: bool,
        on_pcm: PcmCallback,
    ) -> bool {
        self.stats.open_calls.fetch_add(1, Ordering::SeqCst);
        self.stats.captured_callbacks.lock().unwrap().push(on_pcm);
        if let Some(ref hook) = self.on_open_hook {
            hook();
        }
        self.open_result
    }

    fn close(&mut self) {
        self.stats.close_calls.fetch_add(1, Ordering::SeqCst);
    }

    fn set_muted(&mut self, muted: bool) {
        self.stats.last_muted.store(muted, Ordering::SeqCst);
    }

    fn aec_ns_enabled(&self) -> bool {
        false
    }
}

fn emit_sample_pcm(cb: &PcmCallback) {
    let pcm = [0x2Au8; 960];
    cb(&pcm, 48_000, 1);
}

fn drain_mic_for_test(ctx: &Arc<MicCaptureContext>) {
    let mut state = ctx.state.lock().unwrap();
    drain_mic_pcm_queue(&mut state, &ctx.has_pending_uplink, false);
}

#[test]
fn mic_open_false_cleans_old_and_new_state_and_notifies_host() {
    let ctx = MicCaptureContext::new();
    let stats = Arc::new(FakeBackendStats::default());
    let wake_count = Arc::new(AtomicUsize::new(0));
    {
        let mut s = ctx.state.lock().unwrap();
        s.session_gen = 1;
        s.request_gen = 1;
        s.requested = true;
    }

    let stats_c = Arc::clone(&stats);
    let wake_c = Arc::clone(&wake_count);
    let hooks = MicCaptureHooks {
        is_session_ready: Arc::new(|| true),
        is_background: Arc::new(|| false),
        wake_worker: Arc::new(move || {
            wake_c.fetch_add(1, Ordering::SeqCst);
        }),
        create_backend: Arc::new(move || {
            Some(Box::new(FakeMicBackend::new(
                Arc::clone(&stats_c),
                true,
                None,
            )))
        }),
    };

    assert!(start_mic_capture_with_cleanup(&ctx, &hooks, 1, 1));
    let cb0 = stats.captured_callbacks.lock().unwrap()[0].clone();
    emit_sample_pcm(&cb0);
    drain_mic_for_test(&ctx);
    {
        let mut s = ctx.state.lock().unwrap();
        assert!(s.active && s.active_session_gen == 1 && s.active_request_gen == 1);
        assert!(!ctx.has_pending_uplink.load(Ordering::Acquire));
        assert_eq!(s.uplink_queue.len(), 1);
        s.control_outbound_queue.clear();
        ctx.has_pending_control.store(false, Ordering::Release);
        s.request_gen += 1;
    }

    let stats_fail = Arc::clone(&stats);
    let fail_hooks = MicCaptureHooks {
        is_session_ready: Arc::new(|| true),
        is_background: Arc::new(|| false),
        wake_worker: Arc::clone(&hooks.wake_worker),
        create_backend: Arc::new(move || {
            Some(Box::new(FakeMicBackend::new(
                Arc::clone(&stats_fail),
                false,
                None,
            )))
        }),
    };
    assert!(!start_mic_capture_with_cleanup(&ctx, &fail_hooks, 1, 2));
    assert_eq!(stats.open_calls.load(Ordering::SeqCst), 2);
    assert_eq!(stats.close_calls.load(Ordering::SeqCst), 2);
    assert_eq!(stats.destroyed.load(Ordering::SeqCst), 2);
    {
        let s = ctx.state.lock().unwrap();
        assert!(s.capturer.is_none() && !s.active && !s.requested);
        assert_eq!(s.active_session_gen, 0);
        assert_eq!(s.active_request_gen, 0);
        assert!(s.uplink_queue.is_empty() && !ctx.has_pending_uplink.load(Ordering::Acquire));
        assert!(ctx.has_pending_control.load(Ordering::Acquire));
        assert_eq!(s.control_outbound_queue.len(), 1);
        assert_eq!(
            s.control_outbound_queue[0].command,
            MicControlCommand::StatusReport
        );
        assert_eq!(s.control_outbound_queue[0].flags, 0);
    }
    emit_sample_pcm(&cb0);
    drain_mic_for_test(&ctx);
    assert!(ctx.state.lock().unwrap().uplink_queue.is_empty());
}

#[test]
fn mic_stop_during_open_cleans_up_and_invalidates_callbacks() {
    let ctx = MicCaptureContext::new();
    let stats = Arc::new(FakeBackendStats::default());
    {
        let mut s = ctx.state.lock().unwrap();
        s.session_gen = 3;
        s.request_gen = 10;
        s.requested = true;
    }
    let ctx_hook = Arc::clone(&ctx);
    let stats_c = Arc::clone(&stats);
    let hooks = MicCaptureHooks {
        is_session_ready: Arc::new(|| true),
        is_background: Arc::new(|| false),
        wake_worker: Arc::new(|| {}),
        create_backend: Arc::new(move || {
            let ctx_inner = Arc::clone(&ctx_hook);
            Some(Box::new(FakeMicBackend::new(
                Arc::clone(&stats_c),
                true,
                Some(Box::new(move || {
                    let mut s = ctx_inner.state.lock().unwrap();
                    s.requested = false;
                    s.request_gen += 1;
                })),
            )))
        }),
    };

    assert!(!start_mic_capture_with_cleanup(&ctx, &hooks, 3, 10));
    assert_eq!(stats.close_calls.load(Ordering::SeqCst), 1);
    assert_eq!(stats.destroyed.load(Ordering::SeqCst), 1);
    let cb = stats
        .captured_callbacks
        .lock()
        .unwrap()
        .last()
        .unwrap()
        .clone();
    emit_sample_pcm(&cb);
    drain_mic_for_test(&ctx);
    let s = ctx.state.lock().unwrap();
    assert!(s.capturer.is_none() && !s.active);
    assert!(s.uplink_queue.is_empty() && !ctx.has_pending_uplink.load(Ordering::Acquire));
    assert_eq!(
        s.control_outbound_queue.back().unwrap().command,
        MicControlCommand::StatusReport
    );
    assert_eq!(s.control_outbound_queue.back().unwrap().flags, 0);
}

#[test]
fn mic_start_stop_start_drops_late_old_callback_and_recovers() {
    let ctx = MicCaptureContext::new();
    let stats = Arc::new(FakeBackendStats::default());
    {
        let mut s = ctx.state.lock().unwrap();
        s.session_gen = 5;
        s.request_gen = 1;
        s.requested = true;
    }
    let stats_c = Arc::clone(&stats);
    let hooks = MicCaptureHooks {
        is_session_ready: Arc::new(|| true),
        is_background: Arc::new(|| false),
        wake_worker: Arc::new(|| {}),
        create_backend: Arc::new(move || {
            Some(Box::new(FakeMicBackend::new(
                Arc::clone(&stats_c),
                true,
                None,
            )))
        }),
    };

    assert!(start_mic_capture_with_cleanup(&ctx, &hooks, 5, 1));
    let old_cb = stats
        .captured_callbacks
        .lock()
        .unwrap()
        .last()
        .unwrap()
        .clone();
    {
        let mut s = ctx.state.lock().unwrap();
        s.requested = false;
        s.request_gen += 1;
    }
    stop_and_cleanup_mic_capture(&ctx, None, false);
    {
        let mut s = ctx.state.lock().unwrap();
        s.requested = true;
        s.request_gen += 1;
    }
    assert!(start_mic_capture_with_cleanup(&ctx, &hooks, 5, 3));
    let new_cb = stats
        .captured_callbacks
        .lock()
        .unwrap()
        .last()
        .unwrap()
        .clone();

    emit_sample_pcm(&old_cb);
    drain_mic_for_test(&ctx);
    assert!(ctx.state.lock().unwrap().uplink_queue.is_empty());
    emit_sample_pcm(&new_cb);
    drain_mic_for_test(&ctx);
    assert_eq!(ctx.state.lock().unwrap().uplink_queue.len(), 1);
    emit_sample_pcm(&old_cb);
    drain_mic_for_test(&ctx);
    assert_eq!(ctx.state.lock().unwrap().uplink_queue.len(), 1);

    ctx.state.lock().unwrap().request_gen += 1;
    assert!(start_mic_capture_with_cleanup(&ctx, &hooks, 5, 4));
    assert_eq!(stats.close_calls.load(Ordering::SeqCst), 2);
    assert_eq!(stats.destroyed.load(Ordering::SeqCst), 2);
    emit_sample_pcm(&new_cb);
    drain_mic_for_test(&ctx);
    assert!(ctx.state.lock().unwrap().uplink_queue.is_empty());
    let third_cb = stats
        .captured_callbacks
        .lock()
        .unwrap()
        .last()
        .unwrap()
        .clone();
    emit_sample_pcm(&third_cb);
    drain_mic_for_test(&ctx);
    assert_eq!(ctx.state.lock().unwrap().uplink_queue.len(), 1);

    stop_and_cleanup_mic_capture(&ctx, None, false);
    assert_eq!(stats.close_calls.load(Ordering::SeqCst), 3);
    assert_eq!(stats.destroyed.load(Ordering::SeqCst), 3);
}

#[test]
fn mic_vibe_hot_standby_reuse_and_duplicate_start_and_driver_unavailable() {
    // 1. Vibe hot-standby reuse
    let ctx = MicCaptureContext::new();
    let stats = Arc::new(FakeBackendStats::default());
    {
        let mut s = ctx.state.lock().unwrap();
        s.session_gen = 7;
        s.request_gen = 1;
        s.requested = true;
    }
    let stats_c = Arc::clone(&stats);
    let hooks = MicCaptureHooks {
        is_session_ready: Arc::new(|| true),
        is_background: Arc::new(|| false),
        wake_worker: Arc::new(|| {}),
        create_backend: Arc::new(move || {
            Some(Box::new(FakeMicBackend::new(
                Arc::clone(&stats_c),
                true,
                None,
            )))
        }),
    };
    assert!(start_mic_capture_with_cleanup(&ctx, &hooks, 7, 1));
    let live_cb = stats
        .captured_callbacks
        .lock()
        .unwrap()
        .last()
        .unwrap()
        .clone();
    emit_sample_pcm(&live_cb);
    drain_mic_for_test(&ctx);
    {
        let mut s = ctx.state.lock().unwrap();
        let gen_before = s.request_gen;
        let seq_before = s.control_seq;
        assert!(reuse_active_mic_capture_locked(
            &mut s,
            &ctx.has_pending_uplink,
            true
        ));
        assert!(s.muted && stats.last_muted.load(Ordering::SeqCst));
        assert_eq!(s.request_gen, gen_before);
        assert_eq!(s.control_seq, seq_before + 1);
        assert!(s.uplink_queue.is_empty());
    }
    emit_sample_pcm(&live_cb);
    drain_mic_for_test(&ctx);
    assert!(ctx.state.lock().unwrap().uplink_queue.is_empty());
    {
        let mut s = ctx.state.lock().unwrap();
        s.muted = false;
        s.rt.muted.store(false, Ordering::Release);
        s.capturer.as_mut().unwrap().set_muted(false);
    }
    let mut enqueued = 0;
    for _ in 0..10 {
        emit_sample_pcm(&live_cb);
        drain_mic_for_test(&ctx);
        let mut s = ctx.state.lock().unwrap();
        enqueued += s.uplink_queue.len();
        s.uplink_queue.clear();
        ctx.has_pending_uplink.store(false, Ordering::Release);
    }
    assert_eq!(enqueued, 10);

    // Mismatched request_gen rejects reuse and detaches stale capturer cleanly.
    let detached = {
        let mut s = ctx.state.lock().unwrap();
        s.request_gen += 1;
        assert!(!reuse_active_mic_capture_locked(
            &mut s,
            &ctx.has_pending_uplink,
            false
        ));
        detach_invalid_active_capturer_locked(&mut s)
    };
    let mut det = detached.unwrap();
    det.close();
    drop(det);
    assert_eq!(stats.close_calls.load(Ordering::SeqCst), 1);

    // 2. DriverUnavailable stops capturer and preserves latch.
    let flags = MicDriverStatusFlags::new();
    flags.host_ack.store(true, Ordering::Release);
    flags.vibe_standby.store(true, Ordering::Release);
    flags.set_rms_level(0.65);
    {
        let mut s = ctx.state.lock().unwrap();
        s.session_gen = 11;
        s.request_gen = 4;
        s.requested = true;
    }
    assert!(start_mic_capture_with_cleanup(&ctx, &hooks, 11, 4));
    ctx.state.lock().unwrap().control_outbound_queue.clear();
    ctx.has_pending_control.store(false, Ordering::Release);
    {
        let mut s = ctx.state.lock().unwrap();
        handle_mic_driver_unavailable_locked(&mut s, &ctx.has_pending_uplink, &flags);
        assert!(flags.driver_unavailable.load(Ordering::Acquire));
        assert!(!flags.host_ack.load(Ordering::Acquire));
        assert!(!flags.vibe_standby.load(Ordering::Acquire));
        assert_eq!(flags.rms_level(), 0.0);
        assert!(!s.requested && s.muted);
    }
    stop_and_cleanup_mic_capture(&ctx, None, false);
    assert!(flags.driver_unavailable.load(Ordering::Acquire));
    assert!(!ctx.has_pending_control.load(Ordering::Acquire));
}

// ============================================================================
// 5. Video recovery policy tests (ported from lan_video_recovery_test.cpp)
// ============================================================================

const fn ms_to_ns(ms: i64) -> i64 {
    ms * 1_000_000
}

#[test]
fn video_policy_second_overflow_defers_and_emits_without_storm() {
    let mut policy = VideoQueueRecoveryPolicy::new();
    let mut q = 0usize;
    let mut t_ms = 1000i64;
    let out = policy.on_push(q, ms_to_ns(t_ms), true);
    assert_eq!(out.decision, VideoPushDecision::Enqueue);
    q += 1;
    for _ in 0..47 {
        t_ms += 8;
        assert_eq!(
            policy.on_push(q, ms_to_ns(t_ms), false).decision,
            VideoPushDecision::Enqueue
        );
        q += 1;
    }
    assert_eq!(q, VIDEO_MAX_QUEUED_FRAMES);

    let t0 = 1400i64;
    let out1 = policy.on_push(q, ms_to_ns(t0), false);
    assert_eq!(out1.decision, VideoPushDecision::DropOverflow);
    assert!(policy.stats().waiting_for_keyframe);
    assert!(policy.consume_keyframe_request(ms_to_ns(t0)));
    assert!(!policy.consume_keyframe_request(ms_to_ns(t0 + 10)));

    let t1 = t0 + 300;
    let kf = policy.on_push(q, ms_to_ns(t1), true);
    assert!(kf.clear_stale_queue && kf.stale_dropped == 48);
    q = 1;
    policy.on_frame_rendered();
    for i in 0..47 {
        let _ = policy.on_push(q, ms_to_ns(t1 + (i + 1) * 8), false);
        q += 1;
    }

    let t2 = t0 + 900;
    assert_eq!(
        policy.on_push(q, ms_to_ns(t2), false).decision,
        VideoPushDecision::DropOverflow
    );
    assert!(policy.stats().deferred_idr_pending);
    assert!(!policy.consume_keyframe_request(ms_to_ns(t2)));

    let mut ms = t0 + 1100;
    while ms <= t0 + 1900 {
        assert_eq!(
            policy.on_push(q, ms_to_ns(ms), false).decision,
            VideoPushDecision::DropWaitingKeyframe
        );
        assert!(!policy.consume_keyframe_request(ms_to_ns(ms)));
        ms += 100;
    }

    let t_due = t0 + 2000;
    assert!(policy.consume_keyframe_request(ms_to_ns(t_due)));
    assert!(!policy.stats().deferred_idr_pending);
    assert_eq!(policy.stats().idr_requests_emitted, 2);
}

#[test]
fn video_policy_deferred_idr_cancelled_and_stage_counters() {
    let mut policy = VideoQueueRecoveryPolicy::new();
    let t0 = 5000i64;
    let _ = policy.on_push(VIDEO_MAX_QUEUED_FRAMES, ms_to_ns(t0), false);
    assert!(policy.consume_keyframe_request(ms_to_ns(t0)));
    let _ = policy.on_push(VIDEO_MAX_QUEUED_FRAMES, ms_to_ns(t0 + 200), true);
    let _ = policy.on_push(VIDEO_MAX_QUEUED_FRAMES, ms_to_ns(t0 + 700), false);
    assert!(policy.stats().deferred_idr_pending);
    let _ = policy.on_push(VIDEO_MAX_QUEUED_FRAMES, ms_to_ns(t0 + 1300), true);
    assert!(!policy.stats().waiting_for_keyframe && !policy.stats().deferred_idr_pending);
    assert!(!policy.consume_keyframe_request(ms_to_ns(t0 + 2000)));
    assert_eq!(policy.stats().idr_requests_emitted, 1);

    // Stage counters + apply_video_decoder_push
    let mut p2 = VideoQueueRecoveryPolicy::new();
    let mut c = VideoDecoderPushCounters::default();
    let _ = apply_video_decoder_push(&mut p2, &mut c, 0, ms_to_ns(10000), true, true);
    let _ = apply_video_decoder_push(&mut p2, &mut c, 1, ms_to_ns(10008), false, true);
    let _ = apply_video_decoder_push(&mut p2, &mut c, 2, ms_to_ns(10016), false, true);
    p2.on_frame_rendered();
    p2.on_frame_rendered();
    for i in 0..5 {
        let _ = apply_video_decoder_push(
            &mut p2,
            &mut c,
            VIDEO_MAX_QUEUED_FRAMES,
            ms_to_ns(10100 + i * 8),
            false,
            true,
        );
    }
    let _ = apply_video_decoder_push(
        &mut p2,
        &mut c,
        VIDEO_MAX_QUEUED_FRAMES,
        ms_to_ns(10300),
        true,
        true,
    );
    p2.on_frame_rendered();
    let s = p2.stats();
    assert_eq!(s.frames_received, 9);
    assert_eq!(s.frames_dropped_waiting_keyframe, 5);
    assert_eq!(s.frames_submitted, 4);
    assert_eq!(s.frames_rendered, 3);
    assert_eq!(c.queue_overflow_drops, 1);
    assert_eq!(c.idr_wait_rejects, 4);
    assert_eq!(
        map_decoder_recovery_reason(Some("render_stall")),
        RecoveryRequestSource::RenderStall
    );
    assert_eq!(
        map_decoder_recovery_reason(Some("foreground_resume")),
        RecoveryRequestSource::ForegroundResume
    );
    assert_eq!(
        map_decoder_recovery_reason(Some("other")),
        RecoveryRequestSource::DecoderError
    );
}

#[test]
fn video_watchdogs_coordinator_and_frame_pacer() {
    // LAN stall watchdog
    let mut wd = LanStallRecoveryWatchdog::new();
    wd.reset(1000);
    let mut s = LanWatchdogSample {
        now_ms: 1000,
        is_streaming: true,
        is_video_work_mode: true,
        surface_attached: true,
        frames_received: 100,
        frames_submitted: 100,
        frames_rendered: 100,
        ..LanWatchdogSample::default()
    };
    assert_eq!(wd.evaluate(&s), LanRecoveryAction::None);
    s.now_ms = 6000;
    assert_eq!(wd.evaluate(&s), LanRecoveryAction::None); // static desktop
    s.now_ms = 6500;
    s.frames_received = 160;
    s.frames_submitted = 160;
    assert_eq!(wd.evaluate(&s), LanRecoveryAction::None);
    s.now_ms = 7500;
    s.frames_received = 280;
    s.frames_submitted = 280;
    assert_eq!(wd.evaluate(&s), LanRecoveryAction::RecoverDecoder);

    // DisplayRecoveryWatchdog LAN grace vs USB
    let mut dwd = DisplayRecoveryWatchdog::new();
    dwd.reset(1000);
    let mut ds = DisplayWatchdogSample {
        now_ms: 1000,
        is_lan_transport: true,
        is_streaming: true,
        in_foreground_with_surface: true,
        fps: 120,
        frames_received: 100,
        frames_submitted: 100,
        frames_rendered: 100,
        ..DisplayWatchdogSample::default()
    };
    assert_eq!(dwd.evaluate(&ds), DisplayWatchdogAction::None);
    ds.now_ms = 2600;
    ds.fps = 0;
    ds.frames_received = 250;
    ds.decoder_recoveries = 1;
    assert_eq!(dwd.evaluate(&ds), DisplayWatchdogAction::None);
    ds.now_ms = 5000;
    ds.frames_received = 400;
    assert_eq!(dwd.evaluate(&ds), DisplayWatchdogAction::None); // within 2.5s grace
    ds.now_ms = 5200;
    assert_eq!(dwd.evaluate(&ds), DisplayWatchdogAction::TriggerReconnect);

    // Coordinator + execute_lan_idr_request + execute_lan_idr_request_with_accounting + rebuild
    let mut coord = LanVideoRecoveryCoordinator::new();
    coord.on_decoder_opened(1, ms_to_ns(1000));
    let mut calls = 0;
    let out = execute_lan_idr_request_with_accounting(
        &mut coord,
        ms_to_ns(3500),
        true,
        false,
        None,
        RecoveryRequestSource::FirstFrame,
        || {
            calls += 1;
            IdrRequestResult::Accepted
        },
        || Some(42),
        |src, id, _| src == RecoveryRequestSource::FirstFrame && id == 42,
        || {},
    );
    assert_eq!(calls, 1);
    assert!(out.observed_recovery && out.observed_recovery_id == 42);

    // Suppressed while recovery gate is active (logs once)
    let sup1 = execute_lan_idr_request(
        &mut coord,
        ms_to_ns(3600),
        true,
        true,
        Some(42),
        || {
            calls += 1;
            IdrRequestResult::Accepted
        },
        || Some(42),
    );
    assert_eq!(sup1.result, IdrRequestResult::SuppressedInFlight);
    assert!(!sup1.called_session && !sup1.should_log);
    assert_eq!(calls, 1);

    let now_ns = AtomicI64::new(ms_to_ns(4000));
    let reb = execute_lan_decoder_rebuild(
        &mut wd,
        || now_ns.load(Ordering::Relaxed),
        || {
            now_ns.fetch_add(ms_to_ns(200), Ordering::Relaxed);
            true
        },
        || true,
        |t| {
            assert_eq!(t, ms_to_ns(4200));
            IdrRequestResult::Duplicate
        },
        |_, _| {},
    );
    assert!(reb.reopened && reb.idr_request_time_ns == ms_to_ns(4200));

    // LanFramePacer USB & Wi-Fi jitter
    let period120 = 8_333_333i64;
    let mut pacer = LanFramePacer::new();
    for i in 0..6 {
        let now = 100_000_000 + i * period120;
        assert_eq!(pacer.next_render_target_ns(now, 120.0, true, 0), now);
    }
    pacer.reset();
    let t0 = 200_000_000i64;
    assert_eq!(pacer.next_render_target_ns(t0, 120.0, true, 1), t0);
    let r1 = pacer.next_render_target_ns(t0 + 500_000, 120.0, true, 1);
    assert_eq!(r1, t0 + (period120 * 75) / 100);
    pacer.reset();
    pacer.next_render_target_ns(t0, 120.0, true, 3);
    assert_eq!(
        pacer.next_render_target_ns(t0 + 500_000, 120.0, true, 3),
        t0 + (period120 * 45) / 100
    );
    pacer.reset();
    pacer.next_render_target_ns(t0, 120.0, true, 0);
    let stale = t0 + 5 * period120;
    assert_eq!(pacer.next_render_target_ns(stale, 120.0, true, 0), stale);
    pacer.reset();
    assert_eq!(pacer.next_render_target_ns(t0, 120.0, false, 0), t0);
    assert_eq!(
        pacer.next_render_target_ns(t0 + 500_000, 120.0, false, 0),
        t0 + (period120 * 30) / 100
    );
}

// ============================================================================
// 6. FdByteIo POSIX contract tests (ported from accessory_io_test.cpp)
// ============================================================================

#[cfg(unix)]
mod fd_io_tests {
    use super::*;
    use deskmate_mobile_engine::fd_byte_io::{poll_fds, FdByteIo, PollFd, POLLIN};
    use deskmate_protocol::{ByteIo, IoStatus};
    use std::ffi::{c_int, c_void};

    extern "C" {
        fn pipe(fds: *mut c_int) -> c_int;
        fn read(fd: c_int, buf: *mut c_void, count: usize) -> isize;
        fn write(fd: c_int, buf: *const c_void, count: usize) -> isize;
        fn close(fd: c_int) -> c_int;
        fn fcntl(fd: c_int, cmd: c_int, ...) -> c_int;
    }

    struct Pipe {
        read_fd: c_int,
        write_fd: c_int,
    }

    impl Pipe {
        fn new() -> Self {
            let mut fds = [-1 as c_int; 2];
            assert_eq!(unsafe { pipe(fds.as_mut_ptr()) }, 0);
            Self {
                read_fd: fds[0],
                write_fd: fds[1],
            }
        }
        fn close_read(&mut self) {
            if self.read_fd >= 0 {
                unsafe {
                    close(self.read_fd);
                }
                self.read_fd = -1;
            }
        }
        fn close_write(&mut self) {
            if self.write_fd >= 0 {
                unsafe {
                    close(self.write_fd);
                }
                self.write_fd = -1;
            }
        }
    }

    impl Drop for Pipe {
        fn drop(&mut self) {
            self.close_read();
            self.close_write();
        }
    }

    fn wait_wake_fd(wake_fd: c_int, timeout_ms: c_int) -> bool {
        let mut fds = [PollFd {
            fd: wake_fd,
            events: POLLIN,
            revents: 0,
        }];
        let ready = poll_fds(&mut fds, timeout_ms);
        if ready > 0 && (fds[0].revents & POLLIN) != 0 {
            let mut buf = [0u8; 8];
            while unsafe { read(wake_fd, buf.as_mut_ptr().cast::<c_void>(), buf.len()) } > 0 {}
            return true;
        }
        false
    }

    #[test]
    fn fd_borrowed_never_closed_on_drop() {
        let p = Pipe::new();
        {
            let io = FdByteIo::new(p.read_fd);
            assert!(io.valid());
            assert_eq!(io.descriptor(), p.read_fd);
        }
        // F_GETFL (3) must still succeed after FdByteIo is dropped.
        assert!(unsafe { fcntl(p.read_fd, 3, 0 as c_int) } >= 0);
    }

    #[test]
    fn fd_pollin_gates_read_and_single_permit() {
        let p = Pipe::new();
        let mut io = FdByteIo::new(p.read_fd);
        let mut buf = [0u8; 64];
        assert_eq!(io.read(&mut buf).status, IoStatus::WouldBlock);

        let payload = [1u8, 2, 3, 4];
        assert_eq!(
            unsafe { write(p.write_fd, payload.as_ptr().cast::<c_void>(), payload.len()) },
            4
        );
        let mut fds = [PollFd {
            fd: p.read_fd,
            events: POLLIN,
            revents: 0,
        }];
        assert!(poll_fds(&mut fds, 1000) > 0);
        io.note_poll(fds[0].revents as u32);

        let first = io.read(&mut buf);
        assert_eq!(first.status, IoStatus::Ok);
        assert_eq!(first.bytes, 4);
        assert_eq!(&buf[..4], &payload);

        // Second packet pending in kernel must stay gated until next note_poll().
        let pkt2 = [5u8, 6, 7, 8];
        assert_eq!(
            unsafe { write(p.write_fd, pkt2.as_ptr().cast::<c_void>(), pkt2.len()) },
            4
        );
        assert_eq!(io.read(&mut buf).status, IoStatus::WouldBlock);
        fds[0].revents = 0;
        assert!(poll_fds(&mut fds, 1000) > 0);
        io.note_poll(fds[0].revents as u32);
        let second = io.read(&mut buf);
        assert_eq!(second.status, IoStatus::Ok);
        assert_eq!(&buf[..4], &pkt2);
    }

    #[test]
    fn fd_partial_write_and_cancel_wakes_and_blocks_read() {
        let p = Pipe::new();
        // Fill pipe so non-blocking write returns short prefix or WouldBlock.
        let mut io_w = FdByteIo::new(p.write_fd);
        let filler = vec![0xAAu8; 65536];
        loop {
            let res = io_w.write(&filler);
            if res.status == IoStatus::WouldBlock {
                break;
            }
            assert_eq!(res.status, IoStatus::Ok);
            assert!(res.bytes <= filler.len());
        }

        // Cancel wakes wake_fd and blocks sync read even with POLLIN permit.
        let mut io = FdByteIo::new(p.read_fd);
        assert!(io.wake_fd() >= 0);
        io.note_poll(POLLIN as u32);
        io.cancel();
        assert!(wait_wake_fd(io.wake_fd(), 1000));
        let mut buf = [0u8; 16];
        assert_eq!(io.read(&mut buf).status, IoStatus::Closed);
        assert_eq!(io.stats().bytes_read, 0);
    }

    #[test]
    fn fd_staging_splits_large_packet_without_extra_read() {
        let p = Pipe::new();
        let mut io = FdByteIo::new(p.read_fd);
        let pkt: Vec<u8> = (0..100u8).collect();
        assert_eq!(
            unsafe { write(p.write_fd, pkt.as_ptr().cast::<c_void>(), pkt.len()) },
            100
        );
        io.note_poll(POLLIN as u32);
        let mut small = [0u8; 32];
        let mut collected = Vec::new();
        let c1 = io.read(&mut small);
        assert_eq!(c1.bytes, 32);
        collected.extend_from_slice(&small[..32]);
        assert!(io.has_queued_read());
        io.note_poll(POLLIN as u32); // ignored while staging non-empty
        for expected in [32usize, 32, 4] {
            let c = io.read(&mut small);
            assert_eq!(c.status, IoStatus::Ok);
            assert_eq!(c.bytes, expected);
            collected.extend_from_slice(&small[..expected]);
        }
        assert!(!io.has_queued_read());
        assert_eq!(collected, pkt);
        assert_eq!(io.read(&mut small).status, IoStatus::WouldBlock);
    }

    #[test]
    fn fd_async_reader_pollhup_drain_and_fast_stop() {
        let mut p = Pipe::new();
        let mut io = FdByteIo::new(p.read_fd);
        io.start_async_reader();
        assert!(io.async_reader_active());

        // No data -> stays blocked in poll(POLLIN) without spurious would-block reads.
        thread::sleep(Duration::from_millis(80));
        assert_eq!(io.stats().read_would_block, 0);
        assert!(!io.hung_up());

        let stop_start = Instant::now();
        io.stop_async_reader();
        assert!(stop_start.elapsed() < Duration::from_millis(500));

        // Reset + restart + buffered drain before POLLHUP Closed.
        io.reset_for_new_session();
        io.start_async_reader();
        let payload = [9u8, 8, 7, 6, 5];
        assert_eq!(
            unsafe { write(p.write_fd, payload.as_ptr().cast::<c_void>(), payload.len()) },
            5
        );
        p.close_write();

        let deadline = Instant::now() + Duration::from_millis(1000);
        while !io.hung_up() && Instant::now() < deadline {
            let _ = wait_wake_fd(io.wake_fd(), 100);
        }
        assert!(io.hung_up());

        let mut received = Vec::new();
        let mut buf = [0u8; 16];
        loop {
            let r = io.read(&mut buf);
            if r.status == IoStatus::Ok {
                received.extend_from_slice(&buf[..r.bytes]);
                continue;
            }
            assert_eq!(r.status, IoStatus::Closed);
            break;
        }
        assert_eq!(received, payload);
        io.stop_async_reader();
    }

    #[test]
    fn fd_sync_eof_and_write_fatal_errno() {
        let mut p = Pipe::new();
        let mut io = FdByteIo::new(p.read_fd);
        p.close_write();
        io.note_poll(POLLIN as u32);
        let mut buf = [0u8; 16];
        assert_eq!(io.read(&mut buf).status, IoStatus::WouldBlock);
        assert_eq!(io.stats().read_would_block, 1);

        io.note_poll((POLLIN | deskmate_mobile_engine::fd_byte_io::POLLHUP) as u32);
        assert!(io.hung_up());
        assert_eq!(io.read(&mut buf).status, IoStatus::Closed);
        assert_eq!(io.stats().read_would_block, 1);

        let mut p2 = Pipe::new();
        let mut io_w = FdByteIo::new(p2.write_fd);
        p2.close_read();
        let r = io_w.write(&[1, 2, 3, 4]);
        assert_eq!(r.status, IoStatus::Error);
        assert!(io_w.hung_up());
        assert_eq!(io_w.stats().write_errors, 1);
    }
}

#[test]
fn input_queue_preserves_critical_touch_and_frames_under_congestion() {
    use deskmate_mobile_engine::{OrderedInputItem, OrderedInputQueue};
    use deskmate_protocol::protocol::{
        InputEvent, InputKind, K_INPUT_FLAG_FRAME_COMMIT, K_INPUT_FLAG_MULTI_TOUCH_FRAME,
    };

    let mut q = OrderedInputQueue::new();
    // Fill queue with 256 TouchMove events.
    for i in 0..256u32 {
        assert!(q.push_input(InputEvent {
            kind: InputKind::TouchMove,
            x: i as f32,
            ..InputEvent::default()
        }));
    }
    // Additional TouchMove is rejected while queue is full.
    assert!(!q.push_input(InputEvent {
        kind: InputKind::TouchMove,
        x: 999.0,
        ..InputEvent::default()
    }));
    // Critical TouchUp MUST be preserved by evicting oldest TouchMove.
    assert!(q.push_input(InputEvent {
        kind: InputKind::TouchUp,
        x: 123.0,
        ..InputEvent::default()
    }));
    let items = q.drain_ordered();
    assert_eq!(items.len(), 256);
    assert!(matches!(
        items.last(),
        Some(OrderedInputItem::Input(ev)) if ev.kind == InputKind::TouchUp && (ev.x - 123.0).abs() < 1e-6
    ));
    // Oldest TouchMove (x=0.0) was evicted so the first remaining is x=1.0.
    assert!(matches!(
        items.first(),
        Some(OrderedInputItem::Input(ev)) if ev.kind == InputKind::TouchMove && (ev.x - 1.0).abs() < 1e-6
    ));

    // Multi-touch framed TouchMove pairs are evicted atomically as a complete frame.
    let mut framed = OrderedInputQueue::new();
    for pair in 0..128u32 {
        let base_x = (pair * 2) as f32;
        assert!(framed.push_input(InputEvent {
            kind: InputKind::TouchMove,
            pointer_id: 0,
            flags: K_INPUT_FLAG_MULTI_TOUCH_FRAME,
            x: base_x,
            ..InputEvent::default()
        }));
        assert!(framed.push_input(InputEvent {
            kind: InputKind::TouchMove,
            pointer_id: 1,
            flags: K_INPUT_FLAG_MULTI_TOUCH_FRAME | K_INPUT_FLAG_FRAME_COMMIT,
            x: base_x + 1.0,
            ..InputEvent::default()
        }));
    }
    assert!(framed.push_input(InputEvent {
        kind: InputKind::TouchUp,
        pointer_id: 0,
        ..InputEvent::default()
    }));
    let drained = framed.drain_ordered();
    // Both events of pair 0 must have been evicted together (256 - 2 + 1 = 255).
    assert_eq!(drained.len(), 255);
    assert!(matches!(
        drained.first(),
        Some(OrderedInputItem::Input(ev)) if (ev.x - 2.0).abs() < 1e-6 && ev.pointer_id == 0
    ));
    assert!(matches!(
        drained.last(),
        Some(OrderedInputItem::Input(ev)) if ev.kind == InputKind::TouchUp
    ));
}

#[test]
fn pen_queue_preserves_critical_pen_events_under_congestion() {
    use deskmate_mobile_engine::OrderedInputQueue;
    use deskmate_protocol::protocol::{PenInputEvent, PenPhase};

    let mut q = OrderedInputQueue::new();
    for i in 0..256u32 {
        assert!(q.push_pen(PenInputEvent {
            phase: PenPhase::Move,
            x: i as f32,
            ..PenInputEvent::default()
        }));
    }
    // Additional Move is dropped when full.
    assert!(!q.push_pen(PenInputEvent {
        phase: PenPhase::Move,
        x: 999.0,
        ..PenInputEvent::default()
    }));
    // Down, Up, and Cancel MUST all be preserved by evicting oldest Move events.
    for phase in [PenPhase::Down, PenPhase::Up, PenPhase::Cancel] {
        assert!(q.push_pen(PenInputEvent {
            phase,
            ..PenInputEvent::default()
        }));
    }
    let drained = q.drain_pen();
    assert_eq!(drained.len(), 256);
    assert_eq!(drained[0].x, 3.0);
    assert_eq!(drained[253].phase, PenPhase::Down);
    assert_eq!(drained[254].phase, PenPhase::Up);
    assert_eq!(drained[255].phase, PenPhase::Cancel);
}

#[test]
fn clipboard_state_invalidates_dedup_on_local_send_and_keeps_echo_guard() {
    use deskmate_mobile_engine::ClipboardState;
    use deskmate_transport::clipboard_sync::ClipboardOutgoingDecision;

    let seen = Arc::new(Mutex::new(Vec::<String>::new()));
    let seen_cb = Arc::clone(&seen);
    let mut clip = ClipboardState::new();
    clip.set_callback(Some(Arc::new(move |text| {
        seen_cb.lock().unwrap().push(text.to_owned());
    })));

    assert!(clip.handle_inbound("A", 0, 0));
    assert!(!clip.handle_inbound("A", 0, 100));
    // Immediate echo of "A" is suppressed and does NOT clear dedup.
    assert_eq!(
        clip.enqueue_outbound("A", 200),
        ClipboardOutgoingDecision::SuppressLoop
    );
    assert!(!clip.handle_inbound("A", 0, 300));
    // Local change to "B" sends and clears inbound dedup.
    assert_eq!(
        clip.enqueue_outbound("B", 400),
        ClipboardOutgoingDecision::Send
    );
    // After >1500ms, PC->tablet "A" is delivered again.
    assert!(clip.handle_inbound("A", 0, 2000));
    assert_eq!(*seen.lock().unwrap(), vec!["A".to_owned(), "A".to_owned()]);
}
