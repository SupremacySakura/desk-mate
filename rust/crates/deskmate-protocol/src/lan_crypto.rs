//! Portable zero-dependency LAN cryptography primitives.
//!
//! 1:1 port of `core/include/deskmate/lan_crypto.hpp` and
//! `core/src/lan_crypto.cpp`: SHA-256/512, HMAC-SHA256, HKDF-SHA256 (RFC 5869),
//! PBKDF2-HMAC-SHA256 (RFC 8018), ChaCha20-Poly1305 AEAD (RFC 8439) with NEON /
//! SSE2 4-block SIMD acceleration, X25519 (RFC 7748), Ed25519 (RFC 8032),
//! device fingerprint, and hex encoding/decoding.

use core::sync::atomic::{compiler_fence, Ordering};

pub const SHA256_DIGEST_SIZE: usize = 32;
pub const SHA512_DIGEST_SIZE: usize = 64;
pub const AEAD_KEY_SIZE: usize = 32;
pub const AEAD_NONCE_SIZE: usize = 12;
pub const AEAD_TAG_SIZE: usize = 16;
pub const X25519_KEY_SIZE: usize = 32;
pub const ED25519_SEED_SIZE: usize = 32;
pub const ED25519_PUBLIC_KEY_SIZE: usize = 32;
pub const ED25519_SIGNATURE_SIZE: usize = 64;
pub const DEVICE_FINGERPRINT_HEX_LEN: usize = 16;

const SHA256_K: [u32; 64] = [
    0x428a2f98, 0x71374491, 0xb5c0fbcf, 0xe9b5dba5, 0x3956c25b, 0x59f111f1, 0x923f82a4, 0xab1c5ed5,
    0xd807aa98, 0x12835b01, 0x243185be, 0x550c7dc3, 0x72be5d74, 0x80deb1fe, 0x9bdc06a7, 0xc19bf174,
    0xe49b69c1, 0xefbe4786, 0x0fc19dc6, 0x240ca1cc, 0x2de92c6f, 0x4a7484aa, 0x5cb0a9dc, 0x76f988da,
    0x983e5152, 0xa831c66d, 0xb00327c8, 0xbf597fc7, 0xc6e00bf3, 0xd5a79147, 0x06ca6351, 0x14292967,
    0x27b70a85, 0x2e1b2138, 0x4d2c6dfc, 0x53380d13, 0x650a7354, 0x766a0abb, 0x81c2c92e, 0x92722c85,
    0xa2bfe8a1, 0xa81a664b, 0xc24b8b70, 0xc76c51a3, 0xd192e819, 0xd6990624, 0xf40e3585, 0x106aa070,
    0x19a4c116, 0x1e376c08, 0x2748774c, 0x34b0bcb5, 0x391c0cb3, 0x4ed8aa4a, 0x5b9cca4f, 0x682e6ff3,
    0x748f82ee, 0x78a5636f, 0x84c87814, 0x8cc70208, 0x90befffa, 0xa4506ceb, 0xbef9a3f7, 0xc67178f2,
];

const SHA512_K: [u64; 80] = [
    0x428a2f98d728ae22,
    0x7137449123ef65cd,
    0xb5c0fbcfec4d3b2f,
    0xe9b5dba58189dbbc,
    0x3956c25bf348b538,
    0x59f111f1b605d019,
    0x923f82a4af194f9b,
    0xab1c5ed5da6d8118,
    0xd807aa98a3030242,
    0x12835b0145706fbe,
    0x243185be4ee4b28c,
    0x550c7dc3d5ffb4e2,
    0x72be5d74f27b896f,
    0x80deb1fe3b1696b1,
    0x9bdc06a725c71235,
    0xc19bf174cf692694,
    0xe49b69c19ef14ad2,
    0xefbe4786384f25e3,
    0x0fc19dc68b8cd5b5,
    0x240ca1cc77ac9c65,
    0x2de92c6f592b0275,
    0x4a7484aa6ea6e483,
    0x5cb0a9dcbd41fbd4,
    0x76f988da831153b5,
    0x983e5152ee66dfab,
    0xa831c66d2db43210,
    0xb00327c898fb213f,
    0xbf597fc7beef0ee4,
    0xc6e00bf33da88fc2,
    0xd5a79147930aa725,
    0x06ca6351e003826f,
    0x142929670a0e6e70,
    0x27b70a8546d22ffc,
    0x2e1b21385c26c926,
    0x4d2c6dfc5ac42aed,
    0x53380d139d95b3df,
    0x650a73548baf63de,
    0x766a0abb3c77b2a8,
    0x81c2c92e47edaee6,
    0x92722c851482353b,
    0xa2bfe8a14cf10364,
    0xa81a664bbc423001,
    0xc24b8b70d0f89791,
    0xc76c51a30654be30,
    0xd192e819d6ef5218,
    0xd69906245565a910,
    0xf40e35855771202a,
    0x106aa07032bbd1b8,
    0x19a4c116b8d2d0c8,
    0x1e376c085141ab53,
    0x2748774cdf8eeb99,
    0x34b0bcb5e19b48a8,
    0x391c0cb3c5c95a63,
    0x4ed8aa4ae3418acb,
    0x5b9cca4f7763e373,
    0x682e6ff3d6b2b8a3,
    0x748f82ee5defb2fc,
    0x78a5636f43172f60,
    0x84c87814a1f0ab72,
    0x8cc702081a6439ec,
    0x90befffa23631e28,
    0xa4506cebde82bde9,
    0xbef9a3f7b2c67915,
    0xc67178f2e372532b,
    0xca273eceea26619c,
    0xd186b8c721c0c207,
    0xeada7dd6cde0eb1e,
    0xf57d4f7fee6ed178,
    0x06f067aa72176fba,
    0x0a637dc5a2c898a6,
    0x113f9804bef90dae,
    0x1b710b35131c471b,
    0x28db77f523047d84,
    0x32caab7b40c72493,
    0x3c9ebe0a15c9bebc,
    0x431d67c49c100d4c,
    0x4cc5d4becb3e42b6,
    0x597f299cfc657e2a,
    0x5fcb6fab3ad6faec,
    0x6c44198c4a475817,
];

/// Erases sensitive memory in a way that cannot be optimized away.
pub fn secure_zero(buf: &mut [u8]) {
    for b in buf.iter_mut() {
        // SAFETY: `b` is a valid unique mutable reference to a live byte.
        unsafe { core::ptr::write_volatile(b, 0u8) };
    }
    compiler_fence(Ordering::SeqCst);
}

#[inline]
fn secure_zero_words<T: Copy + Default>(buf: &mut [T]) {
    let zero = T::default();
    for w in buf.iter_mut() {
        // SAFETY: `w` is a valid unique mutable reference to a live value.
        unsafe { core::ptr::write_volatile(w, zero) };
    }
    compiler_fence(Ordering::SeqCst);
}

/// Constant-time byte slice comparison; returns `false` if lengths differ.
#[must_use]
pub fn constant_time_equal(a: &[u8], b: &[u8]) -> bool {
    if a.len() != b.len() {
        return false;
    }
    let mut diff = 0u8;
    for (&x, &y) in a.iter().zip(b.iter()) {
        diff |= x ^ y;
    }
    core::hint::black_box(diff) == 0
}

#[inline]
fn load_be32(p: &[u8]) -> u32 {
    u32::from_be_bytes([p[0], p[1], p[2], p[3]])
}

#[inline]
fn load_be64(p: &[u8]) -> u64 {
    u64::from_be_bytes([p[0], p[1], p[2], p[3], p[4], p[5], p[6], p[7]])
}

#[inline]
fn load_le32(p: &[u8]) -> u32 {
    u32::from_le_bytes([p[0], p[1], p[2], p[3]])
}

#[inline]
fn store_le32(p: &mut [u8], v: u32) {
    p[..4].copy_from_slice(&v.to_le_bytes());
}

#[inline]
fn store_le64(p: &mut [u8], v: u64) {
    p[..8].copy_from_slice(&v.to_le_bytes());
}

// --- SHA-256 ---

pub struct Sha256 {
    state: [u32; 8],
    buffer: [u8; 64],
    buffer_used: usize,
    total_bytes: u64,
}

impl Default for Sha256 {
    fn default() -> Self {
        Self::new()
    }
}

impl Drop for Sha256 {
    fn drop(&mut self) {
        secure_zero_words(&mut self.state);
        secure_zero(&mut self.buffer);
    }
}

impl Sha256 {
    #[must_use]
    pub const fn new() -> Self {
        Self {
            state: [
                0x6a09e667, 0xbb67ae85, 0x3c6ef372, 0xa54ff53a, 0x510e527f, 0x9b05688c, 0x1f83d9ab,
                0x5be0cd19,
            ],
            buffer: [0u8; 64],
            buffer_used: 0,
            total_bytes: 0,
        }
    }

    fn process_block(&mut self, block: &[u8]) {
        let mut w = [0u32; 64];
        for i in 0..16 {
            w[i] = load_be32(&block[i * 4..]);
        }
        for i in 16..64 {
            let s0 = w[i - 15].rotate_right(7) ^ w[i - 15].rotate_right(18) ^ (w[i - 15] >> 3);
            let s1 = w[i - 2].rotate_right(17) ^ w[i - 2].rotate_right(19) ^ (w[i - 2] >> 10);
            w[i] = w[i - 16]
                .wrapping_add(s0)
                .wrapping_add(w[i - 7])
                .wrapping_add(s1);
        }

        let [mut a, mut b, mut c, mut d, mut e, mut f, mut g, mut h] = self.state;
        for i in 0..64 {
            let big_s1 = e.rotate_right(6) ^ e.rotate_right(11) ^ e.rotate_right(25);
            let ch = (e & f) ^ ((!e) & g);
            let temp1 = h
                .wrapping_add(big_s1)
                .wrapping_add(ch)
                .wrapping_add(SHA256_K[i])
                .wrapping_add(w[i]);
            let big_s0 = a.rotate_right(2) ^ a.rotate_right(13) ^ a.rotate_right(22);
            let maj = (a & b) ^ (a & c) ^ (b & c);
            let temp2 = big_s0.wrapping_add(maj);

            h = g;
            g = f;
            f = e;
            e = d.wrapping_add(temp1);
            d = c;
            c = b;
            b = a;
            a = temp1.wrapping_add(temp2);
        }

        self.state[0] = self.state[0].wrapping_add(a);
        self.state[1] = self.state[1].wrapping_add(b);
        self.state[2] = self.state[2].wrapping_add(c);
        self.state[3] = self.state[3].wrapping_add(d);
        self.state[4] = self.state[4].wrapping_add(e);
        self.state[5] = self.state[5].wrapping_add(f);
        self.state[6] = self.state[6].wrapping_add(g);
        self.state[7] = self.state[7].wrapping_add(h);
    }

    pub fn update(&mut self, data: &[u8]) {
        if data.is_empty() {
            return;
        }
        let mut offset = 0usize;
        let mut rem = data.len();
        self.total_bytes = self.total_bytes.wrapping_add(rem as u64);

        if self.buffer_used > 0 {
            let take = rem.min(64 - self.buffer_used);
            self.buffer[self.buffer_used..self.buffer_used + take]
                .copy_from_slice(&data[offset..offset + take]);
            self.buffer_used += take;
            offset += take;
            rem -= take;
            if self.buffer_used == 64 {
                let block = self.buffer;
                self.process_block(&block);
                self.buffer_used = 0;
            }
        }
        while rem >= 64 {
            self.process_block(&data[offset..offset + 64]);
            offset += 64;
            rem -= 64;
        }
        if rem > 0 {
            self.buffer[..rem].copy_from_slice(&data[offset..offset + rem]);
            self.buffer_used = rem;
        }
    }

    #[must_use]
    pub fn finalize(mut self) -> [u8; SHA256_DIGEST_SIZE] {
        let bit_len = self.total_bytes.wrapping_mul(8);
        self.buffer[self.buffer_used] = 0x80;
        self.buffer_used += 1;
        if self.buffer_used > 56 {
            self.buffer[self.buffer_used..64].fill(0);
            let block = self.buffer;
            self.process_block(&block);
            self.buffer_used = 0;
        }
        self.buffer[self.buffer_used..56].fill(0);
        self.buffer[56..64].copy_from_slice(&bit_len.to_be_bytes());
        let block = self.buffer;
        self.process_block(&block);

        let mut digest = [0u8; SHA256_DIGEST_SIZE];
        for (i, &word) in self.state.iter().enumerate() {
            digest[i * 4..(i + 1) * 4].copy_from_slice(&word.to_be_bytes());
        }
        digest
    }
}

// --- SHA-512 ---

pub struct Sha512 {
    state: [u64; 8],
    buffer: [u8; 128],
    buffer_used: usize,
    total_bytes_lo: u64,
    total_bytes_hi: u64,
}

impl Default for Sha512 {
    fn default() -> Self {
        Self::new()
    }
}

impl Drop for Sha512 {
    fn drop(&mut self) {
        secure_zero_words(&mut self.state);
        secure_zero(&mut self.buffer);
    }
}

impl Sha512 {
    #[must_use]
    pub const fn new() -> Self {
        Self {
            state: [
                0x6a09e667f3bcc908,
                0xbb67ae8584caa73b,
                0x3c6ef372fe94f82b,
                0xa54ff53a5f1d36f1,
                0x510e527fade682d1,
                0x9b05688c2b3e6c1f,
                0x1f83d9abfb41bd6b,
                0x5be0cd19137e2179,
            ],
            buffer: [0u8; 128],
            buffer_used: 0,
            total_bytes_lo: 0,
            total_bytes_hi: 0,
        }
    }

    fn process_block(&mut self, block: &[u8]) {
        let mut w = [0u64; 80];
        for i in 0..16 {
            w[i] = load_be64(&block[i * 8..]);
        }
        for i in 16..80 {
            let s0 = w[i - 15].rotate_right(1) ^ w[i - 15].rotate_right(8) ^ (w[i - 15] >> 7);
            let s1 = w[i - 2].rotate_right(19) ^ w[i - 2].rotate_right(61) ^ (w[i - 2] >> 6);
            w[i] = w[i - 16]
                .wrapping_add(s0)
                .wrapping_add(w[i - 7])
                .wrapping_add(s1);
        }

        let [mut a, mut b, mut c, mut d, mut e, mut f, mut g, mut h] = self.state;
        for i in 0..80 {
            let big_s1 = e.rotate_right(14) ^ e.rotate_right(18) ^ e.rotate_right(41);
            let ch = (e & f) ^ ((!e) & g);
            let temp1 = h
                .wrapping_add(big_s1)
                .wrapping_add(ch)
                .wrapping_add(SHA512_K[i])
                .wrapping_add(w[i]);
            let big_s0 = a.rotate_right(28) ^ a.rotate_right(34) ^ a.rotate_right(39);
            let maj = (a & b) ^ (a & c) ^ (b & c);
            let temp2 = big_s0.wrapping_add(maj);

            h = g;
            g = f;
            f = e;
            e = d.wrapping_add(temp1);
            d = c;
            c = b;
            b = a;
            a = temp1.wrapping_add(temp2);
        }

        self.state[0] = self.state[0].wrapping_add(a);
        self.state[1] = self.state[1].wrapping_add(b);
        self.state[2] = self.state[2].wrapping_add(c);
        self.state[3] = self.state[3].wrapping_add(d);
        self.state[4] = self.state[4].wrapping_add(e);
        self.state[5] = self.state[5].wrapping_add(f);
        self.state[6] = self.state[6].wrapping_add(g);
        self.state[7] = self.state[7].wrapping_add(h);
        secure_zero_words(&mut w);
    }

    pub fn update(&mut self, data: &[u8]) {
        if data.is_empty() {
            return;
        }
        let mut offset = 0usize;
        let mut rem = data.len();
        let prev_lo = self.total_bytes_lo;
        self.total_bytes_lo = self.total_bytes_lo.wrapping_add(rem as u64);
        if self.total_bytes_lo < prev_lo {
            self.total_bytes_hi = self.total_bytes_hi.wrapping_add(1);
        }

        if self.buffer_used > 0 {
            let take = rem.min(128 - self.buffer_used);
            self.buffer[self.buffer_used..self.buffer_used + take]
                .copy_from_slice(&data[offset..offset + take]);
            self.buffer_used += take;
            offset += take;
            rem -= take;
            if self.buffer_used == 128 {
                let block = self.buffer;
                self.process_block(&block);
                self.buffer_used = 0;
            }
        }
        while rem >= 128 {
            self.process_block(&data[offset..offset + 128]);
            offset += 128;
            rem -= 128;
        }
        if rem > 0 {
            self.buffer[..rem].copy_from_slice(&data[offset..offset + rem]);
            self.buffer_used = rem;
        }
    }

    #[must_use]
    pub fn finalize(mut self) -> [u8; SHA512_DIGEST_SIZE] {
        let bit_hi = (self.total_bytes_hi << 3) | (self.total_bytes_lo >> 61);
        let bit_lo = self.total_bytes_lo << 3;

        self.buffer[self.buffer_used] = 0x80;
        self.buffer_used += 1;
        if self.buffer_used > 112 {
            self.buffer[self.buffer_used..128].fill(0);
            let block = self.buffer;
            self.process_block(&block);
            self.buffer_used = 0;
        }
        self.buffer[self.buffer_used..112].fill(0);
        self.buffer[112..120].copy_from_slice(&bit_hi.to_be_bytes());
        self.buffer[120..128].copy_from_slice(&bit_lo.to_be_bytes());
        let block = self.buffer;
        self.process_block(&block);

        let mut digest = [0u8; SHA512_DIGEST_SIZE];
        for (i, &word) in self.state.iter().enumerate() {
            digest[i * 8..(i + 1) * 8].copy_from_slice(&word.to_be_bytes());
        }
        digest
    }
}

#[must_use]
pub fn sha256(data: &[u8]) -> [u8; SHA256_DIGEST_SIZE] {
    let mut h = Sha256::new();
    h.update(data);
    h.finalize()
}

#[must_use]
pub fn sha512(data: &[u8]) -> [u8; SHA512_DIGEST_SIZE] {
    let mut h = Sha512::new();
    h.update(data);
    h.finalize()
}

// --- HMAC-SHA256 ---

#[must_use]
pub fn hmac_sha256(key: &[u8], data: &[u8]) -> [u8; SHA256_DIGEST_SIZE] {
    let mut key_block = [0u8; 64];
    if key.len() > 64 {
        let hashed = sha256(key);
        key_block[..SHA256_DIGEST_SIZE].copy_from_slice(&hashed);
    } else if !key.is_empty() {
        key_block[..key.len()].copy_from_slice(key);
    }

    let mut ipad = [0u8; 64];
    let mut opad = [0u8; 64];
    for i in 0..64 {
        ipad[i] = key_block[i] ^ 0x36;
        opad[i] = key_block[i] ^ 0x5c;
    }

    let mut inner = Sha256::new();
    inner.update(&ipad);
    inner.update(data);
    let mut inner_hash = inner.finalize();

    let mut outer = Sha256::new();
    outer.update(&opad);
    outer.update(&inner_hash);
    let mac = outer.finalize();

    secure_zero(&mut key_block);
    secure_zero(&mut ipad);
    secure_zero(&mut opad);
    secure_zero(&mut inner_hash);
    mac
}

// --- HKDF-SHA256 (RFC 5869) ---

#[must_use]
pub fn hkdf_sha256_extract(salt: &[u8], ikm: &[u8]) -> [u8; SHA256_DIGEST_SIZE] {
    static ZERO_SALT: [u8; SHA256_DIGEST_SIZE] = [0u8; SHA256_DIGEST_SIZE];
    let effective_salt = if salt.is_empty() {
        &ZERO_SALT[..]
    } else {
        salt
    };
    hmac_sha256(effective_salt, ikm)
}

#[must_use]
pub fn hkdf_sha256_expand(prk: &[u8; SHA256_DIGEST_SIZE], info: &[u8], okm: &mut [u8]) -> bool {
    if okm.len() > 255 * SHA256_DIGEST_SIZE {
        return false;
    }
    if okm.is_empty() {
        return true;
    }

    let mut t = [0u8; SHA256_DIGEST_SIZE];
    let mut t_len = 0usize;
    let mut offset = 0usize;
    let mut counter: u8 = 1;

    let mut msg = Vec::with_capacity(SHA256_DIGEST_SIZE + info.len() + 1);
    while offset < okm.len() {
        msg.clear();
        if t_len > 0 {
            msg.extend_from_slice(&t[..t_len]);
        }
        msg.extend_from_slice(info);
        msg.push(counter);
        t = hmac_sha256(prk, &msg);
        t_len = SHA256_DIGEST_SIZE;

        let take = SHA256_DIGEST_SIZE.min(okm.len() - offset);
        okm[offset..offset + take].copy_from_slice(&t[..take]);
        offset += take;
        counter = counter.wrapping_add(1);
    }

    secure_zero(&mut t);
    if !msg.is_empty() {
        secure_zero(&mut msg);
    }
    true
}

#[must_use]
pub fn hkdf_sha256(salt: &[u8], ikm: &[u8], info: &[u8], okm: &mut [u8]) -> bool {
    let mut prk = hkdf_sha256_extract(salt, ikm);
    let ok = hkdf_sha256_expand(&prk, info, okm);
    secure_zero(&mut prk);
    ok
}

// --- PBKDF2-HMAC-SHA256 (RFC 8018) ---

#[must_use]
pub fn pbkdf2_hmac_sha256(
    password: &[u8],
    salt: &[u8],
    iterations: u32,
    derived_key: &mut [u8],
) -> bool {
    if iterations == 0 || derived_key.is_empty() {
        return false;
    }

    let mut salt_block = vec![0u8; salt.len() + 4];
    if !salt.is_empty() {
        salt_block[..salt.len()].copy_from_slice(salt);
    }

    let mut offset = 0usize;
    let mut block_index: u32 = 1;
    while offset < derived_key.len() {
        salt_block[salt.len()..salt.len() + 4].copy_from_slice(&block_index.to_be_bytes());

        let mut u = hmac_sha256(password, &salt_block);
        let mut acc = u;
        for _ in 1..iterations {
            u = hmac_sha256(password, &u);
            for j in 0..SHA256_DIGEST_SIZE {
                acc[j] ^= u[j];
            }
        }

        let take = SHA256_DIGEST_SIZE.min(derived_key.len() - offset);
        derived_key[offset..offset + take].copy_from_slice(&acc[..take]);
        offset += take;
        block_index = block_index.wrapping_add(1);

        secure_zero(&mut u);
        secure_zero(&mut acc);
    }

    secure_zero(&mut salt_block);
    true
}

// --- ChaCha20 (RFC 8439) ---

#[inline]
fn chacha_quarter_round(state: &mut [u32; 16], a: usize, b: usize, c: usize, d: usize) {
    state[a] = state[a].wrapping_add(state[b]);
    state[d] ^= state[a];
    state[d] = state[d].rotate_left(16);
    state[c] = state[c].wrapping_add(state[d]);
    state[b] ^= state[c];
    state[b] = state[b].rotate_left(12);
    state[a] = state[a].wrapping_add(state[b]);
    state[d] ^= state[a];
    state[d] = state[d].rotate_left(8);
    state[c] = state[c].wrapping_add(state[d]);
    state[b] ^= state[c];
    state[b] = state[b].rotate_left(7);
}

fn chacha20_block(
    key: &[u8; AEAD_KEY_SIZE],
    nonce: &[u8; AEAD_NONCE_SIZE],
    counter: u32,
    out: &mut [u8; 64],
) {
    let mut state: [u32; 16] = [
        0x61707865,
        0x3320646e,
        0x79622d32,
        0x6b206574,
        load_le32(&key[0..]),
        load_le32(&key[4..]),
        load_le32(&key[8..]),
        load_le32(&key[12..]),
        load_le32(&key[16..]),
        load_le32(&key[20..]),
        load_le32(&key[24..]),
        load_le32(&key[28..]),
        counter,
        load_le32(&nonce[0..]),
        load_le32(&nonce[4..]),
        load_le32(&nonce[8..]),
    ];

    let mut working = state;
    for _ in 0..10 {
        chacha_quarter_round(&mut working, 0, 4, 8, 12);
        chacha_quarter_round(&mut working, 1, 5, 9, 13);
        chacha_quarter_round(&mut working, 2, 6, 10, 14);
        chacha_quarter_round(&mut working, 3, 7, 11, 15);

        chacha_quarter_round(&mut working, 0, 5, 10, 15);
        chacha_quarter_round(&mut working, 1, 6, 11, 12);
        chacha_quarter_round(&mut working, 2, 7, 8, 13);
        chacha_quarter_round(&mut working, 3, 4, 9, 14);
    }

    for i in 0..16 {
        store_le32(&mut out[i * 4..], working[i].wrapping_add(state[i]));
    }
    secure_zero_words(&mut state);
    secure_zero_words(&mut working);
}

#[cfg(all(target_arch = "aarch64", target_feature = "neon"))]
#[inline]
unsafe fn chacha_rotl_neon(
    x: core::arch::aarch64::uint32x4_t,
    n: u32,
) -> core::arch::aarch64::uint32x4_t {
    use core::arch::aarch64::{
        vorrq_u32, vreinterpretq_u16_u32, vreinterpretq_u32_u16, vrev32q_u16, vshlq_n_u32,
        vshrq_n_u32,
    };
    match n {
        16 => vreinterpretq_u32_u16(vrev32q_u16(vreinterpretq_u16_u32(x))),
        12 => vorrq_u32(vshlq_n_u32::<12>(x), vshrq_n_u32::<20>(x)),
        8 => vorrq_u32(vshlq_n_u32::<8>(x), vshrq_n_u32::<24>(x)),
        _ => vorrq_u32(vshlq_n_u32::<7>(x), vshrq_n_u32::<25>(x)),
    }
}

#[cfg(all(target_arch = "aarch64", target_feature = "neon"))]
#[inline]
unsafe fn chacha_qr_neon(
    w: &mut [core::arch::aarch64::uint32x4_t; 16],
    a: usize,
    b: usize,
    c: usize,
    d: usize,
) {
    use core::arch::aarch64::{vaddq_u32, veorq_u32};
    w[a] = vaddq_u32(w[a], w[b]);
    w[d] = veorq_u32(w[d], w[a]);
    w[d] = chacha_rotl_neon(w[d], 16);
    w[c] = vaddq_u32(w[c], w[d]);
    w[b] = veorq_u32(w[b], w[c]);
    w[b] = chacha_rotl_neon(w[b], 12);
    w[a] = vaddq_u32(w[a], w[b]);
    w[d] = veorq_u32(w[d], w[a]);
    w[d] = chacha_rotl_neon(w[d], 8);
    w[c] = vaddq_u32(w[c], w[d]);
    w[b] = veorq_u32(w[b], w[c]);
    w[b] = chacha_rotl_neon(w[b], 7);
}

#[cfg(all(target_arch = "aarch64", target_feature = "neon"))]
#[inline]
unsafe fn chacha_xor_transpose4_neon(
    w0: core::arch::aarch64::uint32x4_t,
    w1: core::arch::aarch64::uint32x4_t,
    w2: core::arch::aarch64::uint32x4_t,
    w3: core::arch::aarch64::uint32x4_t,
    input: *const u8,
    output: *mut u8,
    col_offset: usize,
) {
    use core::arch::aarch64::{
        vcombine_u32, veorq_u8, vget_high_u32, vget_low_u32, vld1q_u8, vreinterpretq_u8_u32,
        vst1q_u8, vtrnq_u32,
    };
    let t01 = vtrnq_u32(w0, w1);
    let t23 = vtrnq_u32(w2, w3);
    let r0 = vcombine_u32(vget_low_u32(t01.0), vget_low_u32(t23.0));
    let r1 = vcombine_u32(vget_low_u32(t01.1), vget_low_u32(t23.1));
    let r2 = vcombine_u32(vget_high_u32(t01.0), vget_high_u32(t23.0));
    let r3 = vcombine_u32(vget_high_u32(t01.1), vget_high_u32(t23.1));

    let k0 = vreinterpretq_u8_u32(r0);
    let k1 = vreinterpretq_u8_u32(r1);
    let k2 = vreinterpretq_u8_u32(r2);
    let k3 = vreinterpretq_u8_u32(r3);

    vst1q_u8(
        output.add(col_offset),
        veorq_u8(vld1q_u8(input.add(col_offset)), k0),
    );
    vst1q_u8(
        output.add(64 + col_offset),
        veorq_u8(vld1q_u8(input.add(64 + col_offset)), k1),
    );
    vst1q_u8(
        output.add(2 * 64 + col_offset),
        veorq_u8(vld1q_u8(input.add(2 * 64 + col_offset)), k2),
    );
    vst1q_u8(
        output.add(3 * 64 + col_offset),
        veorq_u8(vld1q_u8(input.add(3 * 64 + col_offset)), k3),
    );
}

#[cfg(all(target_arch = "aarch64", target_feature = "neon"))]
unsafe fn chacha20_xor_4blocks_neon(
    key: &[u8; AEAD_KEY_SIZE],
    nonce: &[u8; AEAD_NONCE_SIZE],
    counter: u32,
    input: *const u8,
    output: *mut u8,
) {
    use core::arch::aarch64::{vaddq_u32, vdupq_n_u32, vld1q_u32};

    let init_ctr: [u32; 4] = [
        counter,
        counter.wrapping_add(1),
        counter.wrapping_add(2),
        counter.wrapping_add(3),
    ];
    let mut s = [
        vdupq_n_u32(0x61707865),
        vdupq_n_u32(0x3320646e),
        vdupq_n_u32(0x79622d32),
        vdupq_n_u32(0x6b206574),
        vdupq_n_u32(load_le32(&key[0..])),
        vdupq_n_u32(load_le32(&key[4..])),
        vdupq_n_u32(load_le32(&key[8..])),
        vdupq_n_u32(load_le32(&key[12..])),
        vdupq_n_u32(load_le32(&key[16..])),
        vdupq_n_u32(load_le32(&key[20..])),
        vdupq_n_u32(load_le32(&key[24..])),
        vdupq_n_u32(load_le32(&key[28..])),
        vld1q_u32(init_ctr.as_ptr()),
        vdupq_n_u32(load_le32(&nonce[0..])),
        vdupq_n_u32(load_le32(&nonce[4..])),
        vdupq_n_u32(load_le32(&nonce[8..])),
    ];

    let mut w = s;
    for _ in 0..10 {
        chacha_qr_neon(&mut w, 0, 4, 8, 12);
        chacha_qr_neon(&mut w, 1, 5, 9, 13);
        chacha_qr_neon(&mut w, 2, 6, 10, 14);
        chacha_qr_neon(&mut w, 3, 7, 11, 15);

        chacha_qr_neon(&mut w, 0, 5, 10, 15);
        chacha_qr_neon(&mut w, 1, 6, 11, 12);
        chacha_qr_neon(&mut w, 2, 7, 8, 13);
        chacha_qr_neon(&mut w, 3, 4, 9, 14);
    }
    for i in 0..16 {
        w[i] = vaddq_u32(w[i], s[i]);
    }
    chacha_xor_transpose4_neon(w[0], w[1], w[2], w[3], input, output, 0);
    chacha_xor_transpose4_neon(w[4], w[5], w[6], w[7], input, output, 16);
    chacha_xor_transpose4_neon(w[8], w[9], w[10], w[11], input, output, 32);
    chacha_xor_transpose4_neon(w[12], w[13], w[14], w[15], input, output, 48);

    let zero = vdupq_n_u32(0);
    for v in &mut s {
        core::ptr::write_volatile(v, zero);
    }
    for v in &mut w {
        core::ptr::write_volatile(v, zero);
    }
    compiler_fence(Ordering::SeqCst);
}

#[cfg(any(target_arch = "x86", target_arch = "x86_64"))]
#[target_feature(enable = "sse2")]
unsafe fn chacha20_xor_4blocks_sse2(
    key: &[u8; AEAD_KEY_SIZE],
    nonce: &[u8; AEAD_NONCE_SIZE],
    counter: u32,
    input: *const u8,
    output: *mut u8,
) {
    #[cfg(target_arch = "x86")]
    use core::arch::x86::{
        __m128i, _mm_add_epi32, _mm_loadu_si128, _mm_or_si128, _mm_set1_epi32, _mm_setr_epi32,
        _mm_setzero_si128, _mm_slli_epi32, _mm_srli_epi32, _mm_storeu_si128, _mm_unpackhi_epi32,
        _mm_unpackhi_epi64, _mm_unpacklo_epi32, _mm_unpacklo_epi64, _mm_xor_si128,
    };
    #[cfg(target_arch = "x86_64")]
    use core::arch::x86_64::{
        __m128i, _mm_add_epi32, _mm_loadu_si128, _mm_or_si128, _mm_set1_epi32, _mm_setr_epi32,
        _mm_setzero_si128, _mm_slli_epi32, _mm_srli_epi32, _mm_storeu_si128, _mm_unpackhi_epi32,
        _mm_unpackhi_epi64, _mm_unpacklo_epi32, _mm_unpacklo_epi64, _mm_xor_si128,
    };

    #[inline(always)]
    unsafe fn rotl16(x: __m128i) -> __m128i {
        _mm_or_si128(_mm_slli_epi32(x, 16), _mm_srli_epi32(x, 16))
    }
    #[inline(always)]
    unsafe fn rotl12(x: __m128i) -> __m128i {
        _mm_or_si128(_mm_slli_epi32(x, 12), _mm_srli_epi32(x, 20))
    }
    #[inline(always)]
    unsafe fn rotl8(x: __m128i) -> __m128i {
        _mm_or_si128(_mm_slli_epi32(x, 8), _mm_srli_epi32(x, 24))
    }
    #[inline(always)]
    unsafe fn rotl7(x: __m128i) -> __m128i {
        _mm_or_si128(_mm_slli_epi32(x, 7), _mm_srli_epi32(x, 25))
    }
    #[inline(always)]
    unsafe fn qr(w: &mut [__m128i; 16], a: usize, b: usize, c: usize, d: usize) {
        w[a] = _mm_add_epi32(w[a], w[b]);
        w[d] = rotl16(_mm_xor_si128(w[d], w[a]));
        w[c] = _mm_add_epi32(w[c], w[d]);
        w[b] = rotl12(_mm_xor_si128(w[b], w[c]));
        w[a] = _mm_add_epi32(w[a], w[b]);
        w[d] = rotl8(_mm_xor_si128(w[d], w[a]));
        w[c] = _mm_add_epi32(w[c], w[d]);
        w[b] = rotl7(_mm_xor_si128(w[b], w[c]));
    }
    #[inline(always)]
    unsafe fn transpose_xor(
        w0: __m128i,
        w1: __m128i,
        w2: __m128i,
        w3: __m128i,
        input: *const u8,
        output: *mut u8,
        col_offset: usize,
    ) {
        let t0 = _mm_unpacklo_epi32(w0, w1);
        let t1 = _mm_unpackhi_epi32(w0, w1);
        let t2 = _mm_unpacklo_epi32(w2, w3);
        let t3 = _mm_unpackhi_epi32(w2, w3);
        let ks = [
            _mm_unpacklo_epi64(t0, t2),
            _mm_unpackhi_epi64(t0, t2),
            _mm_unpacklo_epi64(t1, t3),
            _mm_unpackhi_epi64(t1, t3),
        ];
        for (block_idx, k) in ks.into_iter().enumerate() {
            let off = block_idx * 64 + col_offset;
            let src = _mm_loadu_si128(input.add(off) as *const __m128i);
            _mm_storeu_si128(output.add(off) as *mut __m128i, _mm_xor_si128(src, k));
        }
    }

    let ctr = _mm_setr_epi32(
        counter as i32,
        counter.wrapping_add(1) as i32,
        counter.wrapping_add(2) as i32,
        counter.wrapping_add(3) as i32,
    );
    let mut s = [
        _mm_set1_epi32(0x61707865_u32 as i32),
        _mm_set1_epi32(0x3320646e_u32 as i32),
        _mm_set1_epi32(0x79622d32_u32 as i32),
        _mm_set1_epi32(0x6b206574_u32 as i32),
        _mm_set1_epi32(load_le32(&key[0..]) as i32),
        _mm_set1_epi32(load_le32(&key[4..]) as i32),
        _mm_set1_epi32(load_le32(&key[8..]) as i32),
        _mm_set1_epi32(load_le32(&key[12..]) as i32),
        _mm_set1_epi32(load_le32(&key[16..]) as i32),
        _mm_set1_epi32(load_le32(&key[20..]) as i32),
        _mm_set1_epi32(load_le32(&key[24..]) as i32),
        _mm_set1_epi32(load_le32(&key[28..]) as i32),
        ctr,
        _mm_set1_epi32(load_le32(&nonce[0..]) as i32),
        _mm_set1_epi32(load_le32(&nonce[4..]) as i32),
        _mm_set1_epi32(load_le32(&nonce[8..]) as i32),
    ];

    let mut w = s;
    for _ in 0..10 {
        qr(&mut w, 0, 4, 8, 12);
        qr(&mut w, 1, 5, 9, 13);
        qr(&mut w, 2, 6, 10, 14);
        qr(&mut w, 3, 7, 11, 15);

        qr(&mut w, 0, 5, 10, 15);
        qr(&mut w, 1, 6, 11, 12);
        qr(&mut w, 2, 7, 8, 13);
        qr(&mut w, 3, 4, 9, 14);
    }
    for i in 0..16 {
        w[i] = _mm_add_epi32(w[i], s[i]);
    }
    transpose_xor(w[0], w[1], w[2], w[3], input, output, 0);
    transpose_xor(w[4], w[5], w[6], w[7], input, output, 16);
    transpose_xor(w[8], w[9], w[10], w[11], input, output, 32);
    transpose_xor(w[12], w[13], w[14], w[15], input, output, 48);

    let zero = _mm_setzero_si128();
    for v in &mut s {
        core::ptr::write_volatile(v, zero);
    }
    for v in &mut w {
        core::ptr::write_volatile(v, zero);
    }
    compiler_fence(Ordering::SeqCst);
}

fn chacha20_xor_scalar(
    key: &[u8; AEAD_KEY_SIZE],
    nonce: &[u8; AEAD_NONCE_SIZE],
    initial_counter: u32,
    input: &[u8],
    output: &mut [u8],
) {
    let len = input.len().min(output.len());
    #[cfg_attr(
        not(any(
            target_arch = "x86",
            target_arch = "x86_64",
            all(target_arch = "aarch64", target_feature = "neon")
        )),
        allow(unused_mut)
    )]
    let mut counter = initial_counter;
    #[cfg_attr(
        not(any(
            target_arch = "x86",
            target_arch = "x86_64",
            all(target_arch = "aarch64", target_feature = "neon")
        )),
        allow(unused_mut)
    )]
    let mut offset = 0usize;
    let mut keystream = [0u8; 64];
    while offset < len {
        chacha20_block(key, nonce, counter, &mut keystream);
        counter = counter.wrapping_add(1);
        let take = 64usize.min(len - offset);
        for i in 0..take {
            output[offset + i] = input[offset + i] ^ keystream[i];
        }
        offset += take;
    }
    secure_zero(&mut keystream);
}

fn chacha20_xor_scalar_in_place(
    key: &[u8; AEAD_KEY_SIZE],
    nonce: &[u8; AEAD_NONCE_SIZE],
    initial_counter: u32,
    buf: &mut [u8],
) {
    let len = buf.len();
    let mut counter = initial_counter;
    let mut offset = 0usize;
    let mut keystream = [0u8; 64];
    while offset < len {
        chacha20_block(key, nonce, counter, &mut keystream);
        counter = counter.wrapping_add(1);
        let take = 64usize.min(len - offset);
        for i in 0..take {
            buf[offset + i] ^= keystream[i];
        }
        offset += take;
    }
    secure_zero(&mut keystream);
}

/// RFC 8439 ChaCha20 stream cipher XOR in place with 4-block NEON / SSE2 acceleration.
pub fn chacha20_xor_in_place(
    key: &[u8; AEAD_KEY_SIZE],
    nonce: &[u8; AEAD_NONCE_SIZE],
    initial_counter: u32,
    buf: &mut [u8],
) {
    let len = buf.len();
    #[cfg_attr(
        not(any(
            target_arch = "x86",
            target_arch = "x86_64",
            all(target_arch = "aarch64", target_feature = "neon")
        )),
        allow(unused_mut)
    )]
    let mut counter = initial_counter;
    #[cfg_attr(
        not(any(
            target_arch = "x86",
            target_arch = "x86_64",
            all(target_arch = "aarch64", target_feature = "neon")
        )),
        allow(unused_mut)
    )]
    let mut offset = 0usize;

    #[cfg(all(target_arch = "aarch64", target_feature = "neon"))]
    {
        let ptr = buf.as_mut_ptr();
        while len - offset >= 256 {
            // SAFETY: NEON guaranteed by cfg; `len - offset >= 256` ensures `ptr.add(offset)`
            // has at least 256 valid bytes. Raw pointers derived from the same `buf` avoid
            // aliasing `&[u8]`/`&mut [u8]` references, and the NEON kernel loads each 16-byte
            // lane before storing the XORed result back to the same address.
            unsafe {
                let p = ptr.add(offset);
                chacha20_xor_4blocks_neon(key, nonce, counter, p as *const u8, p);
            }
            counter = counter.wrapping_add(4);
            offset += 256;
        }
    }
    #[cfg(any(target_arch = "x86", target_arch = "x86_64"))]
    {
        if std::is_x86_feature_detected!("sse2") {
            let ptr = buf.as_mut_ptr();
            while len - offset >= 256 {
                // SAFETY: SSE2 verified dynamically; `len - offset >= 256` ensures bounds.
                // Raw pointers derived from the same `buf` avoid aliasing references, and the
                // SSE2 kernel loads each 16-byte lane before storing back to the same address.
                unsafe {
                    let p = ptr.add(offset);
                    chacha20_xor_4blocks_sse2(key, nonce, counter, p as *const u8, p);
                }
                counter = counter.wrapping_add(4);
                offset += 256;
            }
        }
    }

    if offset < len {
        chacha20_xor_scalar_in_place(key, nonce, counter, &mut buf[offset..len]);
    }
}

/// RFC 8439 ChaCha20 stream cipher XOR with 4-block NEON / SSE2 acceleration.
pub fn chacha20_xor(
    key: &[u8; AEAD_KEY_SIZE],
    nonce: &[u8; AEAD_NONCE_SIZE],
    initial_counter: u32,
    input: &[u8],
    output: &mut [u8],
) {
    let len = input.len().min(output.len());
    #[cfg_attr(
        not(any(
            target_arch = "x86",
            target_arch = "x86_64",
            all(target_arch = "aarch64", target_feature = "neon")
        )),
        allow(unused_mut)
    )]
    let mut counter = initial_counter;
    #[cfg_attr(
        not(any(
            target_arch = "x86",
            target_arch = "x86_64",
            all(target_arch = "aarch64", target_feature = "neon")
        )),
        allow(unused_mut)
    )]
    let mut offset = 0usize;

    #[cfg(all(target_arch = "aarch64", target_feature = "neon"))]
    {
        while len - offset >= 256 {
            // SAFETY: NEON guaranteed by cfg; `len - offset >= 256` ensures both input and output
            // have at least 256 valid bytes remaining.
            unsafe {
                chacha20_xor_4blocks_neon(
                    key,
                    nonce,
                    counter,
                    input.as_ptr().add(offset),
                    output.as_mut_ptr().add(offset),
                );
            }
            counter = counter.wrapping_add(4);
            offset += 256;
        }
    }
    #[cfg(any(target_arch = "x86", target_arch = "x86_64"))]
    {
        if std::is_x86_feature_detected!("sse2") {
            while len - offset >= 256 {
                // SAFETY: SSE2 verified dynamically; `len - offset >= 256` ensures bounds.
                unsafe {
                    chacha20_xor_4blocks_sse2(
                        key,
                        nonce,
                        counter,
                        input.as_ptr().add(offset),
                        output.as_mut_ptr().add(offset),
                    );
                }
                counter = counter.wrapping_add(4);
                offset += 256;
            }
        }
    }

    if offset < len {
        chacha20_xor_scalar(
            key,
            nonce,
            counter,
            &input[offset..len],
            &mut output[offset..len],
        );
    }
}

#[cfg(test)]
pub(crate) fn test_chacha20_xor_scalar(
    key: &[u8; AEAD_KEY_SIZE],
    nonce: &[u8; AEAD_NONCE_SIZE],
    initial_counter: u32,
    input: &[u8],
    output: &mut [u8],
) {
    chacha20_xor_scalar(key, nonce, initial_counter, input, output);
}

// --- Portable 26-bit limb Poly1305 (RFC 8439) ---

struct Poly1305 {
    r: [u32; 5],
    h: [u32; 5],
    pad: [u32; 4],
    buf: [u8; 16],
    leftover: usize,
}

impl Drop for Poly1305 {
    fn drop(&mut self) {
        secure_zero_words(&mut self.r);
        secure_zero_words(&mut self.h);
        secure_zero_words(&mut self.pad);
        secure_zero(&mut self.buf);
    }
}

impl Poly1305 {
    fn new(key: &[u8; 32]) -> Self {
        Self {
            r: [
                load_le32(&key[0..]) & 0x03ffffff,
                (load_le32(&key[3..]) >> 2) & 0x03ffff03,
                (load_le32(&key[6..]) >> 4) & 0x03ffc0ff,
                (load_le32(&key[9..]) >> 6) & 0x03f03fff,
                (load_le32(&key[12..]) >> 8) & 0x000fffff,
            ],
            h: [0u32; 5],
            pad: [
                load_le32(&key[16..]),
                load_le32(&key[20..]),
                load_le32(&key[24..]),
                load_le32(&key[28..]),
            ],
            buf: [0u8; 16],
            leftover: 0,
        }
    }

    fn process_block(&mut self, block: &[u8], is_final: bool) {
        let hibit = if is_final { 0u32 } else { 1u32 << 24 };
        let [r0, r1, r2, r3, r4] = self.r;
        let s1 = r1 * 5;
        let s2 = r2 * 5;
        let s3 = r3 * 5;
        let s4 = r4 * 5;

        let mut h0 = self.h[0].wrapping_add(load_le32(&block[0..]) & 0x03ffffff);
        let mut h1 = self.h[1].wrapping_add((load_le32(&block[3..]) >> 2) & 0x03ffffff);
        let mut h2 = self.h[2].wrapping_add((load_le32(&block[6..]) >> 4) & 0x03ffffff);
        let mut h3 = self.h[3].wrapping_add((load_le32(&block[9..]) >> 6) & 0x03ffffff);
        let mut h4 = self.h[4].wrapping_add((load_le32(&block[12..]) >> 8) | hibit);

        let d0 = (h0 as u64) * (r0 as u64)
            + (h1 as u64) * (s4 as u64)
            + (h2 as u64) * (s3 as u64)
            + (h3 as u64) * (s2 as u64)
            + (h4 as u64) * (s1 as u64);
        let mut d1 = (h0 as u64) * (r1 as u64)
            + (h1 as u64) * (r0 as u64)
            + (h2 as u64) * (s4 as u64)
            + (h3 as u64) * (s3 as u64)
            + (h4 as u64) * (s2 as u64);
        let mut d2 = (h0 as u64) * (r2 as u64)
            + (h1 as u64) * (r1 as u64)
            + (h2 as u64) * (r0 as u64)
            + (h3 as u64) * (s4 as u64)
            + (h4 as u64) * (s3 as u64);
        let mut d3 = (h0 as u64) * (r3 as u64)
            + (h1 as u64) * (r2 as u64)
            + (h2 as u64) * (r1 as u64)
            + (h3 as u64) * (r0 as u64)
            + (h4 as u64) * (s4 as u64);
        let mut d4 = (h0 as u64) * (r4 as u64)
            + (h1 as u64) * (r3 as u64)
            + (h2 as u64) * (r2 as u64)
            + (h3 as u64) * (r1 as u64)
            + (h4 as u64) * (r0 as u64);

        let mut c = (d0 >> 26) as u32;
        h0 = (d0 as u32) & 0x03ffffff;
        d1 += c as u64;
        c = (d1 >> 26) as u32;
        h1 = (d1 as u32) & 0x03ffffff;
        d2 += c as u64;
        c = (d2 >> 26) as u32;
        h2 = (d2 as u32) & 0x03ffffff;
        d3 += c as u64;
        c = (d3 >> 26) as u32;
        h3 = (d3 as u32) & 0x03ffffff;
        d4 += c as u64;
        c = (d4 >> 26) as u32;
        h4 = (d4 as u32) & 0x03ffffff;
        h0 = h0.wrapping_add(c.wrapping_mul(5));
        c = h0 >> 26;
        h0 &= 0x03ffffff;
        h1 = h1.wrapping_add(c);

        self.h = [h0, h1, h2, h3, h4];
    }

    fn update(&mut self, data: &[u8]) {
        let mut offset = 0usize;
        let mut rem = data.len();

        if self.leftover > 0 {
            let want = (16 - self.leftover).min(rem);
            self.buf[self.leftover..self.leftover + want]
                .copy_from_slice(&data[offset..offset + want]);
            self.leftover += want;
            offset += want;
            rem -= want;
            if self.leftover < 16 {
                return;
            }
            let block = self.buf;
            self.process_block(&block, false);
            self.leftover = 0;
        }

        while rem >= 16 {
            self.process_block(&data[offset..offset + 16], false);
            offset += 16;
            rem -= 16;
        }

        if rem > 0 {
            self.buf[..rem].copy_from_slice(&data[offset..offset + rem]);
            self.leftover = rem;
        }
    }

    fn finalize(mut self, mac: &mut [u8; AEAD_TAG_SIZE]) {
        if self.leftover > 0 {
            self.buf[self.leftover] = 1;
            self.buf[self.leftover + 1..16].fill(0);
            let block = self.buf;
            self.process_block(&block, true);
            self.leftover = 0;
        }

        // Full carry chain.
        let [mut h0, mut h1, mut h2, mut h3, mut h4] = self.h;
        let mut c = h1 >> 26;
        h1 &= 0x03ffffff;
        h2 = h2.wrapping_add(c);
        c = h2 >> 26;
        h2 &= 0x03ffffff;
        h3 = h3.wrapping_add(c);
        c = h3 >> 26;
        h3 &= 0x03ffffff;
        h4 = h4.wrapping_add(c);
        c = h4 >> 26;
        h4 &= 0x03ffffff;
        h0 = h0.wrapping_add(c.wrapping_mul(5));
        c = h0 >> 26;
        h0 &= 0x03ffffff;
        h1 = h1.wrapping_add(c);

        // Compute h + (-p) = h + 5 - 2^130.
        let mut g0 = h0.wrapping_add(5);
        c = g0 >> 26;
        g0 &= 0x03ffffff;
        let mut g1 = h1.wrapping_add(c);
        c = g1 >> 26;
        g1 &= 0x03ffffff;
        let mut g2 = h2.wrapping_add(c);
        c = g2 >> 26;
        g2 &= 0x03ffffff;
        let mut g3 = h3.wrapping_add(c);
        c = g3 >> 26;
        g3 &= 0x03ffffff;
        let mut g4 = h4.wrapping_add(c).wrapping_sub(1 << 26);

        // Select h if h < p, or g if h >= p.
        let mut mask = (g4 >> 31).wrapping_sub(1);
        g0 &= mask;
        g1 &= mask;
        g2 &= mask;
        g3 &= mask;
        g4 &= mask;
        mask = !mask;
        h0 = (h0 & mask) | g0;
        h1 = (h1 & mask) | g1;
        h2 = (h2 & mask) | g2;
        h3 = (h3 & mask) | g3;
        h4 = (h4 & mask) | g4;

        // Convert 26-bit limbs to 32-bit words.
        h0 |= h1 << 26;
        h1 = (h1 >> 6) | (h2 << 20);
        h2 = (h2 >> 12) | (h3 << 14);
        h3 = (h3 >> 18) | (h4 << 8);

        // mac = (h + pad) mod 2^128.
        let mut f = (h0 as u64) + (self.pad[0] as u64);
        h0 = f as u32;
        f = (h1 as u64) + (self.pad[1] as u64) + (f >> 32);
        h1 = f as u32;
        f = (h2 as u64) + (self.pad[2] as u64) + (f >> 32);
        h2 = f as u32;
        f = (h3 as u64) + (self.pad[3] as u64) + (f >> 32);
        h3 = f as u32;

        store_le32(&mut mac[0..], h0);
        store_le32(&mut mac[4..], h1);
        store_le32(&mut mac[8..], h2);
        store_le32(&mut mac[12..], h3);
    }
}

fn compute_aead_tag(
    key: &[u8; AEAD_KEY_SIZE],
    nonce: &[u8; AEAD_NONCE_SIZE],
    aad: &[u8],
    ciphertext: &[u8],
    tag: &mut [u8; AEAD_TAG_SIZE],
) {
    let mut otk_block = [0u8; 64];
    chacha20_block(key, nonce, 0, &mut otk_block);
    let otk: &[u8; 32] = otk_block[..32].try_into().unwrap();
    let mut poly = Poly1305::new(otk);
    secure_zero(&mut otk_block);

    static ZEROS: [u8; 16] = [0u8; 16];
    if !aad.is_empty() {
        poly.update(aad);
        let rem = aad.len() & 15;
        if rem != 0 {
            poly.update(&ZEROS[..16 - rem]);
        }
    }
    if !ciphertext.is_empty() {
        poly.update(ciphertext);
        let rem = ciphertext.len() & 15;
        if rem != 0 {
            poly.update(&ZEROS[..16 - rem]);
        }
    }

    let mut lengths = [0u8; 16];
    store_le64(&mut lengths[0..], aad.len() as u64);
    store_le64(&mut lengths[8..], ciphertext.len() as u64);
    poly.update(&lengths);
    poly.finalize(tag);
}

/// RFC 8439 ChaCha20-Poly1305 authenticated encryption in place.
pub fn aead_seal_in_place(
    key: &[u8; AEAD_KEY_SIZE],
    nonce: &[u8; AEAD_NONCE_SIZE],
    aad: &[u8],
    buf: &mut [u8],
    tag: &mut [u8; AEAD_TAG_SIZE],
) {
    chacha20_xor_in_place(key, nonce, 1, buf);
    compute_aead_tag(key, nonce, aad, buf, tag);
}

/// RFC 8439 ChaCha20-Poly1305 authenticated decryption in place.
///
/// Verifies the Poly1305 tag in constant time. On failure, zeroes `buf`
/// and returns `false`.
#[must_use]
pub fn aead_open_in_place(
    key: &[u8; AEAD_KEY_SIZE],
    nonce: &[u8; AEAD_NONCE_SIZE],
    aad: &[u8],
    buf: &mut [u8],
    tag: &[u8; AEAD_TAG_SIZE],
) -> bool {
    let mut expected_tag = [0u8; AEAD_TAG_SIZE];
    compute_aead_tag(key, nonce, aad, buf, &mut expected_tag);
    let valid = constant_time_equal(&expected_tag, tag);
    secure_zero(&mut expected_tag);

    if !valid {
        secure_zero(buf);
        return false;
    }
    chacha20_xor_in_place(key, nonce, 1, buf);
    true
}

/// RFC 8439 ChaCha20-Poly1305 authenticated encryption.
pub fn aead_seal(
    key: &[u8; AEAD_KEY_SIZE],
    nonce: &[u8; AEAD_NONCE_SIZE],
    aad: &[u8],
    plaintext: &[u8],
    ciphertext: &mut [u8],
    tag: &mut [u8; AEAD_TAG_SIZE],
) {
    chacha20_xor(key, nonce, 1, plaintext, ciphertext);
    compute_aead_tag(key, nonce, aad, &ciphertext[..plaintext.len()], tag);
}

/// RFC 8439 ChaCha20-Poly1305 authenticated decryption.
///
/// Verifies the Poly1305 tag in constant time. On failure, zeroes `plaintext`
/// and returns `false`.
#[must_use]
pub fn aead_open(
    key: &[u8; AEAD_KEY_SIZE],
    nonce: &[u8; AEAD_NONCE_SIZE],
    aad: &[u8],
    ciphertext: &[u8],
    tag: &[u8; AEAD_TAG_SIZE],
    plaintext: &mut [u8],
) -> bool {
    if plaintext.len() < ciphertext.len() {
        secure_zero(plaintext);
        return false;
    }
    let mut expected_tag = [0u8; AEAD_TAG_SIZE];
    compute_aead_tag(key, nonce, aad, ciphertext, &mut expected_tag);
    let valid = constant_time_equal(&expected_tag, tag);
    secure_zero(&mut expected_tag);

    if !valid {
        secure_zero(&mut plaintext[..ciphertext.len()]);
        return false;
    }
    chacha20_xor(key, nonce, 1, ciphertext, plaintext);
    true
}

// --- Portable Curve25519 / Ed25519 field arithmetic (i64[16], no i128) ---

type Gf = [i64; 16];

const GF_ZERO: Gf = [0; 16];
const GF_ONE: Gf = [1, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0];
const GF_121665: Gf = [0xdb41, 1, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0];
const CURVE_D: Gf = [
    0x78a3, 0x1359, 0x4dca, 0x75eb, 0xd8ab, 0x4141, 0x0a4d, 0x0070, 0xe898, 0x7779, 0x4079, 0x8cc7,
    0xfe73, 0x2b6f, 0x6cee, 0x5203,
];
const CURVE_D2: Gf = [
    0xf159, 0x26b2, 0x9b94, 0xebd6, 0xb156, 0x8283, 0x149a, 0x00e0, 0xd130, 0xeef3, 0x80f2, 0x198e,
    0xfce7, 0x56df, 0xd9dc, 0x2406,
];
const CURVE_X: Gf = [
    0xd51a, 0x8f25, 0x2d60, 0xc956, 0xa7b2, 0x9525, 0xc760, 0x692c, 0xdc5c, 0xfdd6, 0xe231, 0xc0a4,
    0x53fe, 0xcd6e, 0x36d3, 0x2169,
];
const CURVE_Y: Gf = [
    0x6658, 0x6666, 0x6666, 0x6666, 0x6666, 0x6666, 0x6666, 0x6666, 0x6666, 0x6666, 0x6666, 0x6666,
    0x6666, 0x6666, 0x6666, 0x6666,
];
const SQRT_M1: Gf = [
    0xa0b0, 0x4a0e, 0x1b27, 0xc4ee, 0xe478, 0xad2f, 0x1806, 0x2f43, 0xd7a7, 0x3dfb, 0x0099, 0x2b4d,
    0xdf0b, 0x4fc1, 0x2480, 0x2b83,
];

#[inline]
fn gf_add(a: &Gf, b: &Gf) -> Gf {
    let mut o = [0i64; 16];
    for i in 0..16 {
        o[i] = a[i] + b[i];
    }
    o
}

#[inline]
fn gf_sub(a: &Gf, b: &Gf) -> Gf {
    let mut o = [0i64; 16];
    for i in 0..16 {
        o[i] = a[i] - b[i];
    }
    o
}

#[inline]
fn gf_carry(o: &mut Gf) {
    for i in 0..16 {
        o[i] += 1i64 << 16;
        let c = o[i] >> 16;
        let next = if i < 15 { i + 1 } else { 0 };
        let wrap = if i == 15 { 37 * (c - 1) } else { 0 };
        o[next] += c - 1 + wrap;
        o[i] -= c << 16;
    }
}

#[inline]
fn gf_sel(p: &mut Gf, q: &mut Gf, b: i32) {
    let c = !((b as i64) - 1);
    for i in 0..16 {
        let t = c & (p[i] ^ q[i]);
        p[i] ^= t;
        q[i] ^= t;
    }
}

fn gf_mul(a: &Gf, b: &Gf) -> Gf {
    let mut t = [0i64; 31];
    for i in 0..16 {
        for j in 0..16 {
            t[i + j] += a[i] * b[j];
        }
    }
    for i in 0..15 {
        t[i] += 38 * t[i + 16];
    }
    let mut o = [0i64; 16];
    o.copy_from_slice(&t[..16]);
    gf_carry(&mut o);
    gf_carry(&mut o);
    o
}

#[inline]
fn gf_sq(a: &Gf) -> Gf {
    gf_mul(a, a)
}

fn gf_inv(i_in: &Gf) -> Gf {
    let mut c = *i_in;
    for a in (0..=253).rev() {
        c = gf_sq(&c);
        if a != 2 && a != 4 {
            c = gf_mul(&c, i_in);
        }
    }
    c
}

fn gf_pow2523(i_in: &Gf) -> Gf {
    let mut c = *i_in;
    for a in (0..=250).rev() {
        c = gf_sq(&c);
        if a != 1 {
            c = gf_mul(&c, i_in);
        }
    }
    c
}

fn gf_pack(o: &mut [u8], n: &Gf) {
    let mut m = [0i64; 16];
    let mut t = *n;
    gf_carry(&mut t);
    gf_carry(&mut t);
    gf_carry(&mut t);
    for _ in 0..2 {
        m[0] = t[0] - 0xffed;
        for i in 1..15 {
            m[i] = t[i] - 0xffff - ((m[i - 1] >> 16) & 1);
            m[i - 1] &= 0xffff;
        }
        m[15] = t[15] - 0x7fff - ((m[14] >> 16) & 1);
        let b = ((m[15] >> 16) & 1) as i32;
        m[14] &= 0xffff;
        gf_sel(&mut t, &mut m, 1 - b);
    }
    for i in 0..16 {
        o[2 * i] = (t[i] & 0xff) as u8;
        o[2 * i + 1] = ((t[i] >> 8) & 0xff) as u8;
    }
}

fn gf_unpack(n: &[u8]) -> Gf {
    let mut o = [0i64; 16];
    for i in 0..16 {
        o[i] = (n[2 * i] as i64) + ((n[2 * i + 1] as i64) << 8);
    }
    o[15] &= 0x7fff;
    o
}

fn gf_neq(a: &Gf, b: &Gf) -> bool {
    let mut c = [0u8; 32];
    let mut d = [0u8; 32];
    gf_pack(&mut c, a);
    gf_pack(&mut d, b);
    let mut diff = 0u8;
    for i in 0..32 {
        diff |= c[i] ^ d[i];
    }
    diff != 0
}

fn gf_parity(a: &Gf) -> i32 {
    let mut d = [0u8; 32];
    gf_pack(&mut d, a);
    (d[0] & 1) as i32
}

fn point_add(p: &mut [Gf; 4], q: &[Gf; 4]) {
    let a = gf_mul(&gf_sub(&p[1], &p[0]), &gf_sub(&q[1], &q[0]));
    let b = gf_mul(&gf_add(&p[0], &p[1]), &gf_add(&q[0], &q[1]));
    let c = gf_mul(&gf_mul(&p[3], &q[3]), &CURVE_D2);
    let d0 = gf_mul(&p[2], &q[2]);
    let d = gf_add(&d0, &d0);
    let e = gf_sub(&b, &a);
    let f = gf_sub(&d, &c);
    let g = gf_add(&d, &c);
    let h = gf_add(&b, &a);

    p[0] = gf_mul(&e, &f);
    p[1] = gf_mul(&h, &g);
    p[2] = gf_mul(&g, &f);
    p[3] = gf_mul(&e, &h);
}

fn point_cswap(p: &mut [Gf; 4], q: &mut [Gf; 4], b: i32) {
    for i in 0..4 {
        gf_sel(&mut p[i], &mut q[i], b);
    }
}

fn point_pack(r: &mut [u8], p: &[Gf; 4]) {
    let zi = gf_inv(&p[2]);
    let tx = gf_mul(&p[0], &zi);
    let ty = gf_mul(&p[1], &zi);
    gf_pack(r, &ty);
    r[31] ^= (gf_parity(&tx) << 7) as u8;
}

fn point_scalarmult(q: &[Gf; 4], s: &[u8]) -> [Gf; 4] {
    let mut q_copy = *q;
    let mut p = [GF_ZERO, GF_ONE, GF_ONE, GF_ZERO];
    for i in (0..=255).rev() {
        let b = ((s[i / 8] >> (i & 7)) & 1) as i32;
        point_cswap(&mut p, &mut q_copy, b);
        point_add(&mut q_copy, &p);
        let p_copy = p;
        point_add(&mut p, &p_copy);
        point_cswap(&mut p, &mut q_copy, b);
    }
    p
}

fn point_scalarbase(s: &[u8]) -> [Gf; 4] {
    let q = [CURVE_X, CURVE_Y, GF_ONE, gf_mul(&CURVE_X, &CURVE_Y)];
    point_scalarmult(&q, s)
}

fn encoded_y_is_canonical(enc: &[u8]) -> bool {
    const PRIME_LE: [u8; 32] = [
        0xed, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff,
        0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff,
        0xff, 0x7f,
    ];
    let mut y = [0u8; 32];
    y.copy_from_slice(&enc[..32]);
    y[31] &= 0x7f;
    for i in (0..32).rev() {
        if y[i] < PRIME_LE[i] {
            return true;
        }
        if y[i] > PRIME_LE[i] {
            return false;
        }
    }
    false
}

fn point_unpackneg(p: &[u8]) -> Option<[Gf; 4]> {
    if !encoded_y_is_canonical(p) {
        return None;
    }
    let z = GF_ONE;
    let y = gf_unpack(p);
    let y2 = gf_sq(&y);
    let num = gf_sub(&y2, &z);
    let den = gf_add(&z, &gf_mul(&y2, &CURVE_D));

    let den2 = gf_sq(&den);
    let den4 = gf_sq(&den2);
    let den6 = gf_mul(&den4, &den2);
    let t = gf_mul(&gf_mul(&den6, &den), &num);
    let t = gf_pow2523(&t);
    let t = gf_mul(&t, &num);
    let t = gf_mul(&t, &den);
    let t = gf_mul(&t, &den);
    let mut x = gf_mul(&t, &den);

    let chk = gf_mul(&gf_sq(&x), &den);
    if gf_neq(&chk, &num) {
        x = gf_mul(&x, &SQRT_M1);
    }

    let chk = gf_mul(&gf_sq(&x), &den);
    if gf_neq(&chk, &num) {
        return None;
    }

    let sign = (p[31] >> 7) as i32;
    if !gf_neq(&x, &GF_ZERO) && sign == 1 {
        return None;
    }
    if gf_parity(&x) == sign {
        x = gf_sub(&GF_ZERO, &x);
    }
    let t_coord = gf_mul(&x, &y);
    Some([x, y, z, t_coord])
}

fn scalar_is_canonical(s: &[u8]) -> bool {
    const ORDER_LE: [u8; 32] = [
        0xed, 0xd3, 0xf5, 0x5c, 0x1a, 0x63, 0x12, 0x58, 0xd6, 0x9c, 0xf7, 0xa2, 0xde, 0xf9, 0xde,
        0x14, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
        0x00, 0x10,
    ];
    for i in (0..32).rev() {
        if s[i] < ORDER_LE[i] {
            return true;
        }
        if s[i] > ORDER_LE[i] {
            return false;
        }
    }
    false
}

fn reduce_mod_l(r: &mut [u8], x: &mut [i64; 64]) {
    const L: [u8; 32] = [
        0xed, 0xd3, 0xf5, 0x5c, 0x1a, 0x63, 0x12, 0x58, 0xd6, 0x9c, 0xf7, 0xa2, 0xde, 0xf9, 0xde,
        0x14, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
        0x00, 0x10,
    ];
    for i in (32..=63).rev() {
        let mut carry = 0i64;
        let j_end = i - 12;
        for j in (i - 32)..j_end {
            x[j] += carry - 16 * x[i] * (L[j - (i - 32)] as i64);
            carry = (x[j] + 128) >> 8;
            x[j] -= carry * 256;
        }
        x[j_end] += carry;
        x[i] = 0;
    }
    let mut carry = 0i64;
    for j in 0..32 {
        x[j] += carry - (x[31] >> 4) * (L[j] as i64);
        carry = x[j] >> 8;
        x[j] &= 255;
    }
    for j in 0..32 {
        x[j] -= carry * (L[j] as i64);
    }
    for i in 0..32 {
        x[i + 1] += x[i] >> 8;
        r[i] = (x[i] & 255) as u8;
    }
}

fn mod_l(r: &mut [u8], h64: &[u8; 64]) {
    let mut x = [0i64; 64];
    for i in 0..64 {
        x[i] = h64[i] as i64;
    }
    reduce_mod_l(r, &mut x);
}

// --- X25519 (RFC 7748) ---

/// RFC 7748 X25519 ECDH (portable `i64[16]`, no `i128`).
///
/// Returns `false` and zeroes `shared_secret` if the result is the all-zero point.
#[must_use]
pub fn x25519(
    scalar: &[u8; X25519_KEY_SIZE],
    peer_public: &[u8; X25519_KEY_SIZE],
    shared_secret: &mut [u8; X25519_KEY_SIZE],
) -> bool {
    let mut k = *scalar;
    k[0] &= 248;
    k[31] &= 127;
    k[31] |= 64;

    let x1 = gf_unpack(peer_public);
    let mut x2 = GF_ONE;
    let mut z2 = GF_ZERO;
    let mut x3 = x1;
    let mut z3 = GF_ONE;

    let mut swap = 0i32;
    for t in (0..=254).rev() {
        let kt = ((k[t / 8] >> (t & 7)) & 1) as i32;
        swap ^= kt;
        gf_sel(&mut x2, &mut x3, swap);
        gf_sel(&mut z2, &mut z3, swap);
        swap = kt;

        let a = gf_add(&x2, &z2);
        let aa = gf_sq(&a);
        let b = gf_sub(&x2, &z2);
        let bb = gf_sq(&b);
        let e = gf_sub(&aa, &bb);
        let c = gf_add(&x3, &z3);
        let d = gf_sub(&x3, &z3);
        let da = gf_mul(&d, &a);
        let cb = gf_mul(&c, &b);

        let t1 = gf_add(&da, &cb);
        x3 = gf_sq(&t1);
        let t2 = gf_sub(&da, &cb);
        let t2_sq = gf_sq(&t2);
        z3 = gf_mul(&x1, &t2_sq);

        x2 = gf_mul(&aa, &bb);
        let e_mul = gf_mul(&e, &GF_121665);
        z2 = gf_mul(&e, &gf_add(&aa, &e_mul));
    }
    gf_sel(&mut x2, &mut x3, swap);
    gf_sel(&mut z2, &mut z3, swap);

    let z2_inv = gf_inv(&z2);
    let res = gf_mul(&x2, &z2_inv);
    gf_pack(shared_secret, &res);

    secure_zero(&mut k);

    let acc = shared_secret.iter().fold(0u8, |acc, &b| acc | b);
    if acc == 0 {
        secure_zero(shared_secret);
        return false;
    }
    true
}

pub fn x25519_public_key(
    private_key: &[u8; X25519_KEY_SIZE],
    public_key: &mut [u8; X25519_KEY_SIZE],
) {
    static BASEPOINT: [u8; X25519_KEY_SIZE] = [
        9, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0,
        0, 0,
    ];
    let _ = x25519(private_key, &BASEPOINT, public_key);
}

// --- Ed25519 (RFC 8032) ---

pub fn ed25519_derive_public_key(
    seed: &[u8; ED25519_SEED_SIZE],
    public_key: &mut [u8; ED25519_PUBLIC_KEY_SIZE],
) {
    let mut h = sha512(seed);
    h[0] &= 248;
    h[31] &= 127;
    h[31] |= 64;

    let a = point_scalarbase(&h);
    point_pack(public_key, &a);
    secure_zero(&mut h);
}

pub fn ed25519_sign(
    seed: &[u8; ED25519_SEED_SIZE],
    public_key: &[u8; ED25519_PUBLIC_KEY_SIZE],
    message: &[u8],
    signature: &mut [u8; ED25519_SIGNATURE_SIZE],
) {
    let mut az = sha512(seed);
    az[0] &= 248;
    az[31] &= 127;
    az[31] |= 64;

    // r = SHA-512(az[32..64] || message) mod L
    let mut r_hasher = Sha512::new();
    r_hasher.update(&az[32..64]);
    r_hasher.update(message);
    let mut r_digest = r_hasher.finalize();
    let mut r_mod = [0u8; 32];
    mod_l(&mut r_mod, &r_digest);

    // R = r * B
    let r_point = point_scalarbase(&r_mod);
    point_pack(&mut signature[..32], &r_point);

    // k = SHA-512(R || A || message) mod L
    let mut k_hasher = Sha512::new();
    k_hasher.update(&signature[..32]);
    k_hasher.update(public_key);
    k_hasher.update(message);
    let mut k_digest = k_hasher.finalize();
    let mut k_mod = [0u8; 32];
    mod_l(&mut k_mod, &k_digest);

    // S = (r + k * a) mod L
    let mut x = [0i64; 64];
    for i in 0..32 {
        x[i] = r_mod[i] as i64;
    }
    for i in 0..32 {
        for j in 0..32 {
            x[i + j] += (k_mod[i] as i64) * (az[j] as i64);
        }
    }
    reduce_mod_l(&mut signature[32..64], &mut x);

    secure_zero(&mut az);
    secure_zero(&mut r_digest);
    secure_zero(&mut r_mod);
    secure_zero(&mut k_digest);
    secure_zero(&mut k_mod);
    secure_zero_words(&mut x);
}

#[must_use]
pub fn ed25519_verify(
    public_key: &[u8; ED25519_PUBLIC_KEY_SIZE],
    message: &[u8],
    signature: &[u8; ED25519_SIGNATURE_SIZE],
) -> bool {
    if !scalar_is_canonical(&signature[32..64]) {
        return false;
    }
    if !encoded_y_is_canonical(&signature[..32]) {
        return false;
    }
    let Some(mut q) = point_unpackneg(public_key) else {
        return false;
    };

    let mut h_hasher = Sha512::new();
    h_hasher.update(&signature[..32]);
    h_hasher.update(public_key);
    h_hasher.update(message);
    let h_digest = h_hasher.finalize();

    let mut h_mod_l = [0u8; 32];
    mod_l(&mut h_mod_l, &h_digest);

    let mut p = point_scalarmult(&q, &h_mod_l);
    q = point_scalarbase(&signature[32..64]);
    point_add(&mut p, &q);

    let mut r_check = [0u8; 32];
    point_pack(&mut r_check, &p);
    constant_time_equal(&r_check, &signature[..32])
}

// --- Device Fingerprint & Hex ---

/// First 8 bytes of SHA-256(ed25519_pub) formatted as 16 lowercase hex chars.
#[must_use]
pub fn compute_device_fingerprint(ed25519_pub: &[u8; ED25519_PUBLIC_KEY_SIZE]) -> String {
    let digest = sha256(ed25519_pub);
    hex_encode(&digest[..8])
}

#[must_use]
pub fn hex_encode(bytes: &[u8]) -> String {
    const HEX: &[u8; 16] = b"0123456789abcdef";
    let mut out = String::with_capacity(bytes.len() * 2);
    for &b in bytes {
        out.push(HEX[((b >> 4) & 0x0f) as usize] as char);
        out.push(HEX[(b & 0x0f) as usize] as char);
    }
    out
}

fn hex_nibble(ch: u8) -> i32 {
    match ch {
        b'0'..=b'9' => (ch - b'0') as i32,
        b'a'..=b'f' => (ch - b'a' + 10) as i32,
        b'A'..=b'F' => (ch - b'A' + 10) as i32,
        _ => -1,
    }
}

#[must_use]
pub fn hex_decode(hex: &str, out: &mut Vec<u8>) -> bool {
    let bytes = hex.as_bytes();
    if bytes.len() % 2 != 0 {
        return false;
    }
    out.clear();
    out.reserve(bytes.len() / 2);
    let mut i = 0usize;
    while i < bytes.len() {
        let hi = hex_nibble(bytes[i]);
        let lo = hex_nibble(bytes[i + 1]);
        if hi < 0 || lo < 0 {
            out.clear();
            return false;
        }
        out.push(((hi << 4) | lo) as u8);
        i += 2;
    }
    true
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn chacha20_simd_matches_scalar_all_lengths() {
        let key: [u8; 32] = core::array::from_fn(|i| i as u8);
        let nonce: [u8; 12] = [
            0x00, 0x00, 0x00, 0x09, 0x00, 0x00, 0x00, 0x4a, 0x00, 0x00, 0x00, 0x00,
        ];
        let input: Vec<u8> = (0..515usize)
            .map(|i| ((i * 37 + 13) & 0xff) as u8)
            .collect();

        for len in 0..=515 {
            for &ctr in &[0u32, 1u32, 0xffff_fffe_u32] {
                let mut out_scalar = vec![0xAAu8; len];
                let mut out_simd = vec![0x55u8; len];
                test_chacha20_xor_scalar(&key, &nonce, ctr, &input[..len], &mut out_scalar);
                chacha20_xor(&key, &nonce, ctr, &input[..len], &mut out_simd);
                assert_eq!(
                    out_simd, out_scalar,
                    "chacha20 SIMD mismatch at len={len}, ctr={ctr:#x}"
                );
            }
        }
    }

    #[test]
    fn in_place_chacha20_and_aead_match_disjoint_all_lengths() {
        let key: [u8; 32] = core::array::from_fn(|i| (i as u8).wrapping_mul(7).wrapping_add(3));
        let nonce: [u8; 12] = core::array::from_fn(|i| i as u8 + 0x10);
        let aad = b"deskmate-aead-aad";

        for len in [0usize, 1, 15, 16, 63, 64, 65, 255, 256, 257, 515] {
            let plain: Vec<u8> = (0..len).map(|i| ((i * 53 + 19) & 0xff) as u8).collect();

            // ChaCha20 in-place vs disjoint
            let mut disjoint_xor = vec![0u8; len];
            chacha20_xor(&key, &nonce, 1, &plain, &mut disjoint_xor);
            let mut inplace_xor = plain.clone();
            chacha20_xor_in_place(&key, &nonce, 1, &mut inplace_xor);
            assert_eq!(inplace_xor, disjoint_xor, "chacha20 in-place len={len}");

            // AEAD seal in-place vs disjoint
            let mut disjoint_ct = vec![0u8; len];
            let mut disjoint_tag = [0u8; AEAD_TAG_SIZE];
            aead_seal(
                &key,
                &nonce,
                aad,
                &plain,
                &mut disjoint_ct,
                &mut disjoint_tag,
            );

            let mut inplace_buf = plain.clone();
            let mut inplace_tag = [0u8; AEAD_TAG_SIZE];
            aead_seal_in_place(&key, &nonce, aad, &mut inplace_buf, &mut inplace_tag);
            assert_eq!(inplace_buf, disjoint_ct, "aead seal ct len={len}");
            assert_eq!(inplace_tag, disjoint_tag, "aead seal tag len={len}");

            // AEAD open in-place success
            assert!(aead_open_in_place(
                &key,
                &nonce,
                aad,
                &mut inplace_buf,
                &inplace_tag
            ));
            assert_eq!(inplace_buf, plain, "aead open plaintext len={len}");

            // AEAD open in-place failure zeroes buffer
            let mut bad_buf = disjoint_ct.clone();
            let mut bad_tag = disjoint_tag;
            bad_tag[0] ^= 0xff;
            assert!(!aead_open_in_place(
                &key,
                &nonce,
                aad,
                &mut bad_buf,
                &bad_tag
            ));
            assert!(
                bad_buf.iter().all(|&b| b == 0),
                "bad open must zero len={len}"
            );
        }
    }
}
