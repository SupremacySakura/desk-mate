//! Update artifact hashing and signature verification backed by `deskmate-protocol`'s
//! pure-Rust cryptographic primitives.
//!
//! Equivalent to `apps/common/include/deskmate/platform/update_crypto.hpp` and
//! `apps/common/src/update_crypto.cpp`.

use std::fs::File;
use std::io::{self, ErrorKind, Read};
use std::path::Path;

use deskmate_protocol::lan_crypto::{self, Sha256};

/// Streaming SHA-256 hasher wrapper.
pub struct Sha256Hasher {
    hasher: Sha256,
}

impl Default for Sha256Hasher {
    fn default() -> Self {
        Self::new()
    }
}

impl Sha256Hasher {
    #[must_use]
    pub const fn new() -> Self {
        Self {
            hasher: Sha256::new(),
        }
    }

    pub fn update(&mut self, data: &[u8]) {
        if !data.is_empty() {
            self.hasher.update(data);
        }
    }

    #[must_use]
    pub fn finalize(self) -> [u8; 32] {
        self.hasher.finalize()
    }
}

#[must_use]
pub fn sha256(data: &[u8]) -> [u8; 32] {
    lan_crypto::sha256(data)
}

/// Computes the streaming SHA-256 digest and byte size of the file at `path`.
pub fn sha256_file(path: impl AsRef<Path>) -> io::Result<([u8; 32], u64)> {
    let mut file = File::open(path)?;
    let mut hasher = Sha256Hasher::new();
    let mut total_size: u64 = 0;
    let mut buf = [0u8; 65536];
    loop {
        match file.read(&mut buf) {
            Ok(0) => break,
            Ok(n) => {
                total_size += n as u64;
                hasher.update(&buf[..n]);
            }
            Err(err) if err.kind() == ErrorKind::Interrupted => continue,
            Err(err) => return Err(err),
        }
    }
    Ok((hasher.finalize(), total_size))
}

#[must_use]
pub fn sha512(data: &[u8]) -> [u8; 64] {
    lan_crypto::sha512(data)
}

#[must_use]
pub fn ed25519_verify(pubkey: &[u8; 32], message: &[u8], signature: &[u8; 64]) -> bool {
    lan_crypto::ed25519_verify(pubkey, message, signature)
}

#[must_use]
pub fn hex_encode(bytes: &[u8]) -> String {
    lan_crypto::hex_encode(bytes)
}

#[must_use]
pub fn hex_decode(hex: &str, out: &mut Vec<u8>) -> bool {
    lan_crypto::hex_decode(hex, out)
}
