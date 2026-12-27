//! GF(2^8) Systematic Cauchy Reed-Solomon FEC and adaptive parity policy.
//!
//! 1:1 port of `core/include/deskmate/lan_fec.hpp` and `core/src/lan_fec.cpp`
//! with zero external crate dependencies.

use std::cell::RefCell;

use crate::protocol::LanFecMode;

pub const MAX_FEC_TOTAL_SHARDS: usize = 255;
pub const MAX_LAN_FEC_DATA_SHARDS: u8 = 200;
pub const MAX_LAN_FEC_PARITY_SHARDS: u8 = 55;

const STACK_MATRIX_DIM: usize = 32;

#[derive(Debug, Clone, Copy, PartialEq, Eq, Default)]
pub struct FecDecodeStats {
    pub used_fast_path: bool,
    pub recovered_shards: usize,
}

#[cfg(any(
    target_arch = "x86",
    target_arch = "x86_64",
    all(target_arch = "aarch64", target_feature = "neon")
))]
#[repr(align(16))]
struct AlignedNibbleTable([[u8; 16]; 256]);

struct Gf256Tables {
    exp: [u8; 512],
    log: [u8; 256],
    mul: [[u8; 256]; 256],
    #[cfg(any(
        target_arch = "x86",
        target_arch = "x86_64",
        all(target_arch = "aarch64", target_feature = "neon")
    ))]
    lo_mul: AlignedNibbleTable,
    #[cfg(any(
        target_arch = "x86",
        target_arch = "x86_64",
        all(target_arch = "aarch64", target_feature = "neon")
    ))]
    hi_mul: AlignedNibbleTable,
}

impl Gf256Tables {
    const fn build() -> Self {
        let mut exp = [0u8; 512];
        let mut log = [0u8; 256];
        let mut mul = [[0u8; 256]; 256];
        #[cfg(any(
            target_arch = "x86",
            target_arch = "x86_64",
            all(target_arch = "aarch64", target_feature = "neon")
        ))]
        let mut lo_mul = [[0u8; 16]; 256];
        #[cfg(any(
            target_arch = "x86",
            target_arch = "x86_64",
            all(target_arch = "aarch64", target_feature = "neon")
        ))]
        let mut hi_mul = [[0u8; 16]; 256];

        let mut x: u16 = 1;
        let mut i = 0usize;
        while i < 255 {
            exp[i] = x as u8;
            log[x as usize] = i as u8;
            x <<= 1;
            if (x & 0x100) != 0 {
                x ^= 0x11D; // x^8 + x^4 + x^3 + x^2 + 1
            }
            i += 1;
        }
        i = 255;
        while i < 512 {
            exp[i] = exp[i - 255];
            i += 1;
        }
        log[0] = 0;

        let mut a = 0usize;
        while a < 256 {
            let mut b = 0usize;
            while b < 256 {
                if a == 0 || b == 0 {
                    mul[a][b] = 0;
                } else {
                    mul[a][b] = exp[log[a] as usize + log[b] as usize];
                }
                b += 1;
            }
            #[cfg(any(
                target_arch = "x86",
                target_arch = "x86_64",
                all(target_arch = "aarch64", target_feature = "neon")
            ))]
            {
                let mut n = 0usize;
                while n < 16 {
                    lo_mul[a][n] = mul[a][n];
                    hi_mul[a][n] = mul[a][n << 4];
                    n += 1;
                }
            }
            a += 1;
        }

        Self {
            exp,
            log,
            mul,
            #[cfg(any(
                target_arch = "x86",
                target_arch = "x86_64",
                all(target_arch = "aarch64", target_feature = "neon")
            ))]
            lo_mul: AlignedNibbleTable(lo_mul),
            #[cfg(any(
                target_arch = "x86",
                target_arch = "x86_64",
                all(target_arch = "aarch64", target_feature = "neon")
            ))]
            hi_mul: AlignedNibbleTable(hi_mul),
        }
    }
}

static GF_TABLES: Gf256Tables = Gf256Tables::build();

#[inline(always)]
fn gf_tables() -> &'static Gf256Tables {
    &GF_TABLES
}

#[inline(always)]
fn cauchy_coeff(k: usize, parity_row: usize, col: usize) -> u8 {
    let x = (k + parity_row) as u8;
    let y = col as u8;
    gf256_inv(x ^ y)
}

/// GF(2^8) multiplication under primitive polynomial 0x11D.
#[must_use]
#[inline]
pub fn gf256_mul(a: u8, b: u8) -> u8 {
    gf_tables().mul[a as usize][b as usize]
}

/// GF(2^8) multiplicative inverse under primitive polynomial 0x11D (`inv(0) == 0`).
#[must_use]
#[inline]
pub fn gf256_inv(a: u8) -> u8 {
    if a == 0 {
        return 0;
    }
    let t = gf_tables();
    t.exp[255 - t.log[a as usize] as usize]
}

fn xor_row_scalar(dst: &mut [u8], src: &[u8]) {
    let len = dst.len();
    let mut i = 0usize;
    while i + 8 <= len {
        let d = u64::from_ne_bytes(dst[i..i + 8].try_into().unwrap());
        let s = u64::from_ne_bytes(src[i..i + 8].try_into().unwrap());
        dst[i..i + 8].copy_from_slice(&(d ^ s).to_ne_bytes());
        i += 8;
    }
    while i < len {
        dst[i] ^= src[i];
        i += 1;
    }
}

#[cfg(all(target_arch = "aarch64", target_feature = "neon"))]
unsafe fn xor_row_neon(dst: &mut [u8], src: &[u8]) {
    use core::arch::aarch64::{veorq_u8, vld1q_u8, vst1q_u8};

    let len = dst.len();
    let dp = dst.as_mut_ptr();
    let sp = src.as_ptr();
    let mut i = 0usize;
    while i + 64 <= len {
        let d0 = vld1q_u8(dp.add(i));
        let s0 = vld1q_u8(sp.add(i));
        let d1 = vld1q_u8(dp.add(i + 16));
        let s1 = vld1q_u8(sp.add(i + 16));
        let d2 = vld1q_u8(dp.add(i + 32));
        let s2 = vld1q_u8(sp.add(i + 32));
        let d3 = vld1q_u8(dp.add(i + 48));
        let s3 = vld1q_u8(sp.add(i + 48));
        vst1q_u8(dp.add(i), veorq_u8(d0, s0));
        vst1q_u8(dp.add(i + 16), veorq_u8(d1, s1));
        vst1q_u8(dp.add(i + 32), veorq_u8(d2, s2));
        vst1q_u8(dp.add(i + 48), veorq_u8(d3, s3));
        i += 64;
    }
    while i + 16 <= len {
        let d = vld1q_u8(dp.add(i));
        let s = vld1q_u8(sp.add(i));
        vst1q_u8(dp.add(i), veorq_u8(d, s));
        i += 16;
    }
    while i < len {
        *dp.add(i) ^= *sp.add(i);
        i += 1;
    }
}

#[cfg(any(target_arch = "x86", target_arch = "x86_64"))]
#[target_feature(enable = "sse2")]
unsafe fn xor_row_sse2(dst: &mut [u8], src: &[u8]) {
    #[cfg(target_arch = "x86")]
    use core::arch::x86::{__m128i, _mm_loadu_si128, _mm_storeu_si128, _mm_xor_si128};
    #[cfg(target_arch = "x86_64")]
    use core::arch::x86_64::{__m128i, _mm_loadu_si128, _mm_storeu_si128, _mm_xor_si128};

    let len = dst.len();
    let dp = dst.as_mut_ptr();
    let sp = src.as_ptr();
    let mut i = 0usize;
    while i + 64 <= len {
        let d0 = _mm_loadu_si128(dp.add(i) as *const __m128i);
        let s0 = _mm_loadu_si128(sp.add(i) as *const __m128i);
        let d1 = _mm_loadu_si128(dp.add(i + 16) as *const __m128i);
        let s1 = _mm_loadu_si128(sp.add(i + 16) as *const __m128i);
        let d2 = _mm_loadu_si128(dp.add(i + 32) as *const __m128i);
        let s2 = _mm_loadu_si128(sp.add(i + 32) as *const __m128i);
        let d3 = _mm_loadu_si128(dp.add(i + 48) as *const __m128i);
        let s3 = _mm_loadu_si128(sp.add(i + 48) as *const __m128i);
        _mm_storeu_si128(dp.add(i) as *mut __m128i, _mm_xor_si128(d0, s0));
        _mm_storeu_si128(dp.add(i + 16) as *mut __m128i, _mm_xor_si128(d1, s1));
        _mm_storeu_si128(dp.add(i + 32) as *mut __m128i, _mm_xor_si128(d2, s2));
        _mm_storeu_si128(dp.add(i + 48) as *mut __m128i, _mm_xor_si128(d3, s3));
        i += 64;
    }
    while i + 16 <= len {
        let d = _mm_loadu_si128(dp.add(i) as *const __m128i);
        let s = _mm_loadu_si128(sp.add(i) as *const __m128i);
        _mm_storeu_si128(dp.add(i) as *mut __m128i, _mm_xor_si128(d, s));
        i += 16;
    }
    while i < len {
        *dp.add(i) ^= *sp.add(i);
        i += 1;
    }
}

#[inline]
fn xor_row(dst: &mut [u8], src: &[u8]) {
    debug_assert_eq!(dst.len(), src.len());
    #[cfg(all(target_arch = "aarch64", target_feature = "neon"))]
    {
        // SAFETY: NEON is guaranteed by the cfg target_feature and bounds are checked in loop.
        unsafe { xor_row_neon(dst, src) };
        return;
    }
    #[cfg(any(target_arch = "x86", target_arch = "x86_64"))]
    {
        if std::is_x86_feature_detected!("sse2") {
            // SAFETY: SSE2 feature checked dynamically and bounds are checked in loop.
            unsafe { xor_row_sse2(dst, src) };
            return;
        }
    }
    #[allow(unreachable_code)]
    xor_row_scalar(dst, src);
}

fn mul_add_row_scalar(dst: &mut [u8], src: &[u8], coeff: u8) {
    debug_assert_eq!(dst.len(), src.len());
    if coeff == 0 || dst.is_empty() {
        return;
    }
    if coeff == 1 {
        xor_row_scalar(dst, src);
        return;
    }
    let row = &gf_tables().mul[coeff as usize];
    for (d, &s) in dst.iter_mut().zip(src.iter()) {
        *d ^= row[s as usize];
    }
}

#[cfg(all(target_arch = "aarch64", target_feature = "neon"))]
unsafe fn mul_add_row_neon(dst: &mut [u8], src: &[u8], coeff: u8) {
    use core::arch::aarch64::{
        vandq_u8, vdupq_n_u8, veorq_u8, vld1q_u8, vqtbl1q_u8, vshrq_n_u8, vst1q_u8,
    };

    let tables = gf_tables();
    let len = dst.len();
    let lo_tbl = vld1q_u8(tables.lo_mul.0[coeff as usize].as_ptr());
    let hi_tbl = vld1q_u8(tables.hi_mul.0[coeff as usize].as_ptr());
    let nibble_mask = vdupq_n_u8(0x0F);

    let dp = dst.as_mut_ptr();
    let sp = src.as_ptr();
    let mut i = 0usize;
    while i + 64 <= len {
        let v0 = vld1q_u8(sp.add(i));
        let v1 = vld1q_u8(sp.add(i + 16));
        let v2 = vld1q_u8(sp.add(i + 32));
        let v3 = vld1q_u8(sp.add(i + 48));

        let p0 = veorq_u8(
            vqtbl1q_u8(lo_tbl, vandq_u8(v0, nibble_mask)),
            vqtbl1q_u8(hi_tbl, vshrq_n_u8::<4>(v0)),
        );
        let p1 = veorq_u8(
            vqtbl1q_u8(lo_tbl, vandq_u8(v1, nibble_mask)),
            vqtbl1q_u8(hi_tbl, vshrq_n_u8::<4>(v1)),
        );
        let p2 = veorq_u8(
            vqtbl1q_u8(lo_tbl, vandq_u8(v2, nibble_mask)),
            vqtbl1q_u8(hi_tbl, vshrq_n_u8::<4>(v2)),
        );
        let p3 = veorq_u8(
            vqtbl1q_u8(lo_tbl, vandq_u8(v3, nibble_mask)),
            vqtbl1q_u8(hi_tbl, vshrq_n_u8::<4>(v3)),
        );

        let d0 = vld1q_u8(dp.add(i));
        let d1 = vld1q_u8(dp.add(i + 16));
        let d2 = vld1q_u8(dp.add(i + 32));
        let d3 = vld1q_u8(dp.add(i + 48));

        vst1q_u8(dp.add(i), veorq_u8(d0, p0));
        vst1q_u8(dp.add(i + 16), veorq_u8(d1, p1));
        vst1q_u8(dp.add(i + 32), veorq_u8(d2, p2));
        vst1q_u8(dp.add(i + 48), veorq_u8(d3, p3));
        i += 64;
    }
    while i + 16 <= len {
        let v = vld1q_u8(sp.add(i));
        let lo = vandq_u8(v, nibble_mask);
        let hi = vshrq_n_u8::<4>(v);
        let prod = veorq_u8(vqtbl1q_u8(lo_tbl, lo), vqtbl1q_u8(hi_tbl, hi));
        let d = vld1q_u8(dp.add(i));
        vst1q_u8(dp.add(i), veorq_u8(d, prod));
        i += 16;
    }

    let row = &tables.mul[coeff as usize];
    while i < len {
        *dp.add(i) ^= row[*sp.add(i) as usize];
        i += 1;
    }
}

#[cfg(any(target_arch = "x86", target_arch = "x86_64"))]
#[target_feature(enable = "ssse3")]
unsafe fn mul_add_row_ssse3(dst: &mut [u8], src: &[u8], coeff: u8) {
    #[cfg(target_arch = "x86")]
    use core::arch::x86::{
        __m128i, _mm_and_si128, _mm_load_si128, _mm_loadu_si128, _mm_set1_epi8, _mm_shuffle_epi8,
        _mm_srli_epi16, _mm_storeu_si128, _mm_xor_si128,
    };
    #[cfg(target_arch = "x86_64")]
    use core::arch::x86_64::{
        __m128i, _mm_and_si128, _mm_load_si128, _mm_loadu_si128, _mm_set1_epi8, _mm_shuffle_epi8,
        _mm_srli_epi16, _mm_storeu_si128, _mm_xor_si128,
    };

    let tables = gf_tables();
    let len = dst.len();
    let lo_tbl = _mm_load_si128(tables.lo_mul.0[coeff as usize].as_ptr() as *const __m128i);
    let hi_tbl = _mm_load_si128(tables.hi_mul.0[coeff as usize].as_ptr() as *const __m128i);
    let nibble_mask = _mm_set1_epi8(0x0F);

    let dp = dst.as_mut_ptr();
    let sp = src.as_ptr();
    let mut i = 0usize;
    while i + 64 <= len {
        let v0 = _mm_loadu_si128(sp.add(i) as *const __m128i);
        let v1 = _mm_loadu_si128(sp.add(i + 16) as *const __m128i);
        let v2 = _mm_loadu_si128(sp.add(i + 32) as *const __m128i);
        let v3 = _mm_loadu_si128(sp.add(i + 48) as *const __m128i);

        let p0 = _mm_xor_si128(
            _mm_shuffle_epi8(lo_tbl, _mm_and_si128(v0, nibble_mask)),
            _mm_shuffle_epi8(hi_tbl, _mm_and_si128(_mm_srli_epi16(v0, 4), nibble_mask)),
        );
        let p1 = _mm_xor_si128(
            _mm_shuffle_epi8(lo_tbl, _mm_and_si128(v1, nibble_mask)),
            _mm_shuffle_epi8(hi_tbl, _mm_and_si128(_mm_srli_epi16(v1, 4), nibble_mask)),
        );
        let p2 = _mm_xor_si128(
            _mm_shuffle_epi8(lo_tbl, _mm_and_si128(v2, nibble_mask)),
            _mm_shuffle_epi8(hi_tbl, _mm_and_si128(_mm_srli_epi16(v2, 4), nibble_mask)),
        );
        let p3 = _mm_xor_si128(
            _mm_shuffle_epi8(lo_tbl, _mm_and_si128(v3, nibble_mask)),
            _mm_shuffle_epi8(hi_tbl, _mm_and_si128(_mm_srli_epi16(v3, 4), nibble_mask)),
        );

        let d0 = _mm_loadu_si128(dp.add(i) as *const __m128i);
        let d1 = _mm_loadu_si128(dp.add(i + 16) as *const __m128i);
        let d2 = _mm_loadu_si128(dp.add(i + 32) as *const __m128i);
        let d3 = _mm_loadu_si128(dp.add(i + 48) as *const __m128i);

        _mm_storeu_si128(dp.add(i) as *mut __m128i, _mm_xor_si128(d0, p0));
        _mm_storeu_si128(dp.add(i + 16) as *mut __m128i, _mm_xor_si128(d1, p1));
        _mm_storeu_si128(dp.add(i + 32) as *mut __m128i, _mm_xor_si128(d2, p2));
        _mm_storeu_si128(dp.add(i + 48) as *mut __m128i, _mm_xor_si128(d3, p3));
        i += 64;
    }
    while i + 16 <= len {
        let v = _mm_loadu_si128(sp.add(i) as *const __m128i);
        let lo = _mm_and_si128(v, nibble_mask);
        let hi = _mm_and_si128(_mm_srli_epi16(v, 4), nibble_mask);
        let prod = _mm_xor_si128(_mm_shuffle_epi8(lo_tbl, lo), _mm_shuffle_epi8(hi_tbl, hi));
        let d = _mm_loadu_si128(dp.add(i) as *const __m128i);
        _mm_storeu_si128(dp.add(i) as *mut __m128i, _mm_xor_si128(d, prod));
        i += 16;
    }

    let row = &tables.mul[coeff as usize];
    while i < len {
        *dp.add(i) ^= row[*sp.add(i) as usize];
        i += 1;
    }
}

#[inline]
fn mul_add_row(dst: &mut [u8], src: &[u8], coeff: u8) {
    debug_assert_eq!(dst.len(), src.len());
    if coeff == 0 || dst.is_empty() {
        return;
    }
    if coeff == 1 {
        xor_row(dst, src);
        return;
    }
    #[cfg(all(target_arch = "aarch64", target_feature = "neon"))]
    {
        // SAFETY: NEON is guaranteed by cfg target_feature and tables are initialized.
        unsafe { mul_add_row_neon(dst, src, coeff) };
        return;
    }
    #[cfg(any(target_arch = "x86", target_arch = "x86_64"))]
    {
        if std::is_x86_feature_detected!("ssse3") {
            // SAFETY: SSSE3 checked dynamically and AlignedNibbleTable guarantees 16B alignment.
            unsafe { mul_add_row_ssse3(dst, src, coeff) };
            return;
        }
    }
    #[allow(unreachable_code)]
    mul_add_row_scalar(dst, src, coeff);
}

#[cfg(test)]
pub(crate) fn test_mul_add_row_scalar(dst: &mut [u8], src: &[u8], coeff: u8) {
    mul_add_row_scalar(dst, src, coeff);
}

#[cfg(test)]
pub(crate) fn test_mul_add_row_dispatch(dst: &mut [u8], src: &[u8], coeff: u8) {
    mul_add_row(dst, src, coeff);
}

#[cfg(test)]
pub(crate) fn test_xor_row_scalar(dst: &mut [u8], src: &[u8]) {
    xor_row_scalar(dst, src);
}

#[cfg(test)]
pub(crate) fn test_xor_row_dispatch(dst: &mut [u8], src: &[u8]) {
    xor_row(dst, src);
}

fn invert_gf256_matrix(mat: &mut [u8], n: usize, inv: &mut [u8]) -> bool {
    inv[..n * n].fill(0);
    for i in 0..n {
        inv[i * n + i] = 1;
    }

    let tables = gf_tables();
    for col in 0..n {
        let mut pivot = col;
        while pivot < n && mat[pivot * n + col] == 0 {
            pivot += 1;
        }
        if pivot == n {
            return false;
        }
        if pivot != col {
            for j in 0..n {
                mat.swap(col * n + j, pivot * n + j);
                inv.swap(col * n + j, pivot * n + j);
            }
        }
        let pivot_val = mat[col * n + col];
        if pivot_val != 1 {
            let inv_pivot = gf256_inv(pivot_val);
            let mul_row = &tables.mul[inv_pivot as usize];
            for j in 0..n {
                mat[col * n + j] = mul_row[mat[col * n + j] as usize];
                inv[col * n + j] = mul_row[inv[col * n + j] as usize];
            }
        }
        for row in 0..n {
            if row == col {
                continue;
            }
            let factor = mat[row * n + col];
            if factor == 0 {
                continue;
            }
            // Split rows cleanly for the borrow checker.
            let (row_slice, col_slice) = if row < col {
                let (head, tail) = mat.split_at_mut(col * n);
                (&mut head[row * n..(row + 1) * n], &tail[..n])
            } else {
                let (head, tail) = mat.split_at_mut(row * n);
                (&mut tail[..n], &head[col * n..(col + 1) * n])
            };
            mul_add_row(row_slice, col_slice, factor);

            let (inv_row, inv_col) = if row < col {
                let (head, tail) = inv.split_at_mut(col * n);
                (&mut head[row * n..(row + 1) * n], &tail[..n])
            } else {
                let (head, tail) = inv.split_at_mut(row * n);
                (&mut tail[..n], &head[col * n..(col + 1) * n])
            };
            mul_add_row(inv_row, inv_col, factor);
        }
    }
    true
}

#[inline]
const fn ceil_div_pct(k: u32, pct: u32) -> u32 {
    (k * pct).div_ceil(100)
}

/// Systematic Cauchy Reed-Solomon encoder.
///
/// Leaves `data_shards` untouched and writes `m = parity_shards.len()` parity
/// shards. Requires `k >= 1`, `k + m <= 255`, and every shard has `shard_size` bytes.
#[must_use]
pub fn encode_parity(
    data_shards: &[&[u8]],
    parity_shards: &mut [&mut [u8]],
    shard_size: usize,
) -> bool {
    let k = data_shards.len();
    let m = parity_shards.len();
    if k == 0 || k + m > MAX_FEC_TOTAL_SHARDS {
        return false;
    }
    if data_shards.iter().any(|s| s.len() != shard_size) {
        return false;
    }
    if parity_shards.iter().any(|s| s.len() != shard_size) {
        return false;
    }
    if m == 0 || shard_size == 0 {
        return true;
    }

    for (r, out) in parity_shards.iter_mut().enumerate() {
        out.fill(0);
        for (c, data) in data_shards.iter().enumerate() {
            let coeff = cauchy_coeff(k, r, c);
            mul_add_row(out, data, coeff);
        }
    }
    true
}

fn decode_missing_with_buffers(
    shards: &mut [&mut [u8]],
    present_mask: &[bool],
    shard_size: usize,
    selected: &[usize],
    submat: &mut [u8],
    inv: &mut [u8],
    stats: Option<&mut FecDecodeStats>,
) -> bool {
    let k = selected.len();
    let total = shards.len();
    submat[..k * k].fill(0);
    for (row, &shard_idx) in selected.iter().enumerate() {
        if shard_idx < k {
            submat[row * k + shard_idx] = 1;
        } else {
            let parity_row = shard_idx - k;
            for col in 0..k {
                submat[row * k + col] = cauchy_coeff(k, parity_row, col);
            }
        }
    }

    if !invert_gf256_matrix(submat, k, inv) {
        return false;
    }

    // Collect raw pointers up front; disjointness is guaranteed by `&mut [&mut [u8]]`
    // and by checking `!present_mask[data_idx]` vs `present_mask[selected[j]]`.
    let mut ptrs = [std::ptr::null_mut::<u8>(); MAX_FEC_TOTAL_SHARDS];
    for i in 0..total {
        ptrs[i] = shards[i].as_mut_ptr();
    }

    let mut recovered = 0usize;
    for data_idx in 0..k {
        if present_mask[data_idx] {
            continue;
        }
        // SAFETY: `data_idx` is absent (`!present_mask[data_idx]`) while every
        // `selected[j]` is present (`present_mask[selected[j]]`). All shard slices
        // originate from distinct entries of `shards: &mut [&mut [u8]]` with length
        // `shard_size`, so read and write buffers never alias.
        unsafe {
            let dst = std::slice::from_raw_parts_mut(ptrs[data_idx], shard_size);
            dst.fill(0);
            for (j, &src_idx) in selected.iter().enumerate().take(k) {
                debug_assert_ne!(data_idx, src_idx);
                let coeff = inv[data_idx * k + j];
                if coeff != 0 {
                    let src = std::slice::from_raw_parts(ptrs[src_idx], shard_size);
                    mul_add_row(dst, src, coeff);
                }
            }
        }
        recovered += 1;
    }

    if let Some(st) = stats {
        st.used_fast_path = false;
        st.recovered_shards = recovered;
    }
    true
}

/// Systematic Cauchy Reed-Solomon decoder.
///
/// `shards` has length `k + m` (data shards `0..k` followed by parity shards
/// `k..k+m`), each of length `shard_size`. `present_mask` has length `k + m`.
///
/// Fast path: if all `0..k` data shards are present, returns `true` immediately
/// with zero matrix operations (`stats.used_fast_path = true`).
/// Otherwise, if at least `k` shards are present, reconstructs all missing data
/// shards in-place and returns `true`.
#[must_use]
pub fn decode_missing(
    shards: &mut [&mut [u8]],
    present_mask: &[bool],
    k: usize,
    m: usize,
    shard_size: usize,
    mut stats: Option<&mut FecDecodeStats>,
) -> bool {
    if let Some(st) = stats.as_deref_mut() {
        *st = FecDecodeStats::default();
    }
    if k == 0
        || k + m > MAX_FEC_TOTAL_SHARDS
        || shards.len() != k + m
        || present_mask.len() != k + m
    {
        return false;
    }
    if shards.iter().any(|s| s.len() != shard_size) {
        return false;
    }

    // Zero-loss fast path: all data shards 0..k are present -> zero matrix math.
    if present_mask[..k].iter().all(|&present| present) {
        if let Some(st) = stats {
            st.used_fast_path = true;
            st.recovered_shards = 0;
        }
        return true;
    }

    // Gather exactly k present shard indices (preferring data shards first).
    let mut selected = [0usize; MAX_FEC_TOTAL_SHARDS];
    let mut selected_count = 0usize;
    for (i, &present) in present_mask.iter().enumerate().take(k + m) {
        if present {
            selected[selected_count] = i;
            selected_count += 1;
            if selected_count == k {
                break;
            }
        }
    }
    if selected_count < k {
        return false;
    }

    // Zero-alloc stack matrices for small blocks (k <= 32, e.g. UDP v2 blocks),
    // reusable thread-local buffers for large blocks (v1 up to k = 200).
    if k <= STACK_MATRIX_DIM {
        let mut submat_stack = [0u8; STACK_MATRIX_DIM * STACK_MATRIX_DIM];
        let mut inv_stack = [0u8; STACK_MATRIX_DIM * STACK_MATRIX_DIM];
        decode_missing_with_buffers(
            shards,
            present_mask,
            shard_size,
            &selected[..k],
            &mut submat_stack[..k * k],
            &mut inv_stack[..k * k],
            stats,
        )
    } else {
        thread_local! {
            static MAT_TLS: RefCell<(Vec<u8>, Vec<u8>)> = const { RefCell::new((Vec::new(), Vec::new())) };
        }
        MAT_TLS.with(|cell| {
            let mut bufs = cell.borrow_mut();
            let (submat_tls, inv_tls) = &mut *bufs;
            submat_tls.resize(k * k, 0);
            inv_tls.resize(k * k, 0);
            decode_missing_with_buffers(
                shards,
                present_mask,
                shard_size,
                &selected[..k],
                &mut submat_tls[..k * k],
                &mut inv_tls[..k * k],
                stats,
            )
        })
    }
}

pub struct LanFecPolicy;

impl LanFecPolicy {
    #[must_use]
    pub fn compute_parity_shards(
        data_shards: u8,
        is_keyframe: bool,
        loss_ppm: u32,
        mode: LanFecMode,
    ) -> u8 {
        if data_shards == 0 || mode == LanFecMode::Off {
            return 0;
        }

        let k = data_shards as u32;
        let parity = if mode == LanFecMode::High {
            if is_keyframe {
                3u32.max(ceil_div_pct(k, 40))
            } else {
                2u32.max(ceil_div_pct(k, 30))
            }
        } else {
            // Auto mode
            let mut pct = if loss_ppm >= 30_000 {
                30u32
            } else if loss_ppm >= 5_000 {
                20u32
            } else {
                10u32
            };
            if is_keyframe {
                pct = pct.max(if loss_ppm >= 5_000 { 30 } else { 25 });
                let kf_floor = if data_shards >= 4 { 3u32 } else { 2u32 };
                kf_floor.max(ceil_div_pct(k, pct))
            } else {
                // Guarantee a 2-parity Wi-Fi floor for P-frames with k >= 2 so a typical
                // 2-packet burst drop never kills a P-frame or triggers an IDR storm.
                let p_floor = if data_shards >= 2 { 2u32 } else { 1u32 };
                p_floor.max(ceil_div_pct(k, pct))
            }
        };

        let max_allowed = (MAX_LAN_FEC_PARITY_SHARDS as u32).min(MAX_FEC_TOTAL_SHARDS as u32 - k);
        parity.min(max_allowed) as u8
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn simd_matches_scalar_mul_add_and_xor_all_lengths() {
        let mut seed: u32 = 0x1357_9BDF;
        let mut next_byte = || {
            seed = seed.wrapping_mul(1_664_525).wrapping_add(1_013_904_223);
            (seed >> 24) as u8
        };

        let mut src_full = vec![0u8; 515];
        let mut dst_base = vec![0u8; 515];
        for b in &mut src_full {
            *b = next_byte();
        }
        for b in &mut dst_base {
            *b = next_byte();
        }

        let coeffs: [u8; 10] = [0, 1, 2, 3, 0x1D, 0x53, 0x7F, 0x80, 0xA5, 0xFF];
        for len in 0..=515 {
            let src = &src_full[..len];

            let mut d_scalar = dst_base[..len].to_vec();
            let mut d_simd = dst_base[..len].to_vec();
            test_xor_row_scalar(&mut d_scalar, src);
            test_xor_row_dispatch(&mut d_simd, src);
            assert_eq!(d_simd, d_scalar, "xor_row mismatch at len={len}");

            for &coeff in &coeffs {
                let mut d_scalar = dst_base[..len].to_vec();
                let mut d_simd = dst_base[..len].to_vec();
                test_mul_add_row_scalar(&mut d_scalar, src, coeff);
                test_mul_add_row_dispatch(&mut d_simd, src, coeff);
                assert_eq!(
                    d_simd, d_scalar,
                    "mul_add_row mismatch at len={len}, coeff={coeff:#04x}"
                );
            }
        }
    }
}
