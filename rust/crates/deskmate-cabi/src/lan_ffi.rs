//! C-ABI bindings for `lan_policy`, `lan_crypto`, `lan_fec`, `lan_transport`,
//! and `lan_video` backed by `deskmate_protocol`.

use std::ffi::c_void;
use std::ptr;
use std::sync::Arc;

use deskmate_protocol::io::{ByteIo, WriteCompletion};
use deskmate_protocol::lan_crypto::{
    aead_open, aead_open_in_place, aead_seal, aead_seal_in_place, chacha20_xor,
    chacha20_xor_in_place, compute_device_fingerprint, constant_time_equal,
    ed25519_derive_public_key, ed25519_sign, ed25519_verify, hex_decode, hex_encode, hkdf_sha256,
    hkdf_sha256_expand, hkdf_sha256_extract, hmac_sha256, pbkdf2_hmac_sha256, secure_zero, sha256,
    sha512, x25519, x25519_public_key, Sha256, Sha512, AEAD_KEY_SIZE, AEAD_NONCE_SIZE,
    AEAD_TAG_SIZE, ED25519_PUBLIC_KEY_SIZE, ED25519_SEED_SIZE, ED25519_SIGNATURE_SIZE,
    SHA256_DIGEST_SIZE, SHA512_DIGEST_SIZE, X25519_KEY_SIZE,
};
use deskmate_protocol::lan_fec::{
    decode_missing, encode_parity, gf256_inv, gf256_mul, FecDecodeStats, LanFecPolicy,
    MAX_FEC_TOTAL_SHARDS,
};
use deskmate_protocol::lan_policy::{
    encode_pairing_uri, is_cgnat_lan_ipv4, lan_policy_error_name, parse_pairing_uri,
    validate_lan_address, LanPairingEndpoint, LanPolicyError, ValidatedLanAddress,
};
use deskmate_protocol::lan_transport::{
    DeviceLinkState, DeviceTransportArbiter, EncryptedByteIo, LanHandshake, LanHandshakeConfig,
    LanHandshakeError, LanHandshakeMode, LanHandshakeRole, PinAttemptGuard, PinAttemptTracker,
    TransportPreference,
};
use deskmate_protocol::lan_video::{
    build_audio_nonce, build_shard_nonce, build_shard_nonce_v2, decode_audio_datagram_header,
    decode_shard_header, encode_audio_datagram_header, encode_shard_header, encode_shard_header_v2,
    encrypt_lan_udp_audio_datagram, is_lan_udp_audio_datagram, LanAbrController, LanFragmentStatus,
    LanReassembleStatus, LanTransportStats, LanUdpAudioHeader, LanUdpAudioReceiver,
    LanUdpAudioStats, LanVideoFragmenter, LanVideoReassembler, LanVideoShardHeader,
    K_LAN_UDP_AUDIO_HEADER_SIZE, K_LAN_VIDEO_SHARD_HEADER_SIZE, K_LAN_VIDEO_SHARD_HEADER_SIZE_V2,
};
use deskmate_protocol::protocol::{AudioFrame, LanFecMode};

use crate::ffi_util::{byte_ranges_overlap, is_valid_slice_len, DmOwnedBytes, DmSlice};
use crate::protocol_ffi::{lan_fec_mode_from_u8, DmAudioFrame, DmLanTransportFeedbackMessage};
use crate::session_ffi::{
    client_platform_from_u8, io_status_to_u8, CallbackByteIo, CallbackClock, DmByteIoVTable,
    DmClockVTable, DmIoResult, DmReceivedAudioFrame, DmWriteCompletion,
};

// ---------------------------------------------------------------------------
// lan_policy
// ---------------------------------------------------------------------------

#[repr(C)]
#[derive(Debug, Clone, Copy)]
pub struct DmLanPairingEndpoint {
    pub ip: DmSlice,
    pub port: u16,
    pub fingerprint_hex: DmSlice,
    pub token: [u8; 16],
    pub name: DmSlice,
}

fn lan_policy_error_from_u8(v: u8) -> Option<LanPolicyError> {
    match v {
        0 => Some(LanPolicyError::Ok),
        1 => Some(LanPolicyError::InvalidAddress),
        2 => Some(LanPolicyError::PublicAddressForbidden),
        3 => Some(LanPolicyError::InvalidPort),
        4 => Some(LanPolicyError::InvalidPairingUri),
        _ => None,
    }
}

#[no_mangle]
pub extern "C" fn dm_lan_policy_error_name(error: u8) -> DmSlice {
    match lan_policy_error_from_u8(error) {
        Some(e) => DmSlice::from_str(lan_policy_error_name(e)),
        None => DmSlice::from_str("unknown"),
    }
}

#[no_mangle]
pub unsafe extern "C" fn dm_lan_validate_address_full(
    ip: DmSlice,
    allow_loopback: bool,
    out_family: *mut u8,
    out_address: *mut DmOwnedBytes,
    out_zone_id: *mut DmOwnedBytes,
    out_is_loopback: *mut bool,
) -> u8 {
    let Ok(ip_str) = (unsafe { ip.as_str() }) else {
        return LanPolicyError::InvalidAddress as u8;
    };
    let mut validated = ValidatedLanAddress::default();
    let err = validate_lan_address(ip_str, allow_loopback, Some(&mut validated));
    if !out_family.is_null() {
        unsafe { *out_family = validated.family as u8 };
    }
    if !out_address.is_null() {
        unsafe { *out_address = DmOwnedBytes::from_string(validated.address) };
    }
    if !out_zone_id.is_null() {
        unsafe { *out_zone_id = DmOwnedBytes::from_string(validated.zone_id) };
    }
    if !out_is_loopback.is_null() {
        unsafe { *out_is_loopback = validated.is_loopback };
    }
    err as u8
}

#[no_mangle]
pub unsafe extern "C" fn dm_lan_is_cgnat_ipv4(ip: DmSlice) -> bool {
    let Ok(ip_str) = (unsafe { ip.as_str() }) else {
        return false;
    };
    is_cgnat_lan_ipv4(ip_str)
}

#[no_mangle]
pub unsafe extern "C" fn dm_lan_encode_pairing_uri(
    endpoint: *const DmLanPairingEndpoint,
    allow_loopback: bool,
    out_uri: *mut DmOwnedBytes,
) -> bool {
    let (Some(ep), Some(out)) = (unsafe { endpoint.as_ref() }, unsafe { out_uri.as_mut() }) else {
        return false;
    };
    let (Ok(ip), Ok(fp), Ok(name)) = (
        unsafe { ep.ip.as_str() },
        unsafe { ep.fingerprint_hex.as_str() },
        unsafe { ep.name.as_str() },
    ) else {
        return false;
    };
    let rust_ep = LanPairingEndpoint {
        ip: ip.to_string(),
        port: ep.port,
        fingerprint_hex: fp.to_string(),
        token: ep.token,
        name: name.to_string(),
    };
    let uri = encode_pairing_uri(&rust_ep, allow_loopback);
    *out = DmOwnedBytes::from_string(uri);
    true
}

#[no_mangle]
pub unsafe extern "C" fn dm_lan_parse_pairing_uri(
    uri: DmSlice,
    allow_loopback: bool,
    ctx: *mut c_void,
    cb: Option<unsafe extern "C" fn(*mut c_void, *const DmLanPairingEndpoint)>,
) -> u8 {
    let Ok(uri_str) = (unsafe { uri.as_str() }) else {
        return LanPolicyError::InvalidPairingUri as u8;
    };
    let mut ep = LanPairingEndpoint::default();
    let err = parse_pairing_uri(uri_str, &mut ep, allow_loopback);
    if err == LanPolicyError::Ok {
        if let Some(cb) = cb {
            let view = DmLanPairingEndpoint {
                ip: DmSlice::from_str(&ep.ip),
                port: ep.port,
                fingerprint_hex: DmSlice::from_str(&ep.fingerprint_hex),
                token: ep.token,
                name: DmSlice::from_str(&ep.name),
            };
            unsafe { cb(ctx, &view) };
        }
    }
    err as u8
}

// ---------------------------------------------------------------------------
// lan_crypto
// ---------------------------------------------------------------------------

#[no_mangle]
pub unsafe extern "C" fn dm_lan_secure_zero(ptr: *mut u8, len: usize) {
    if len == 0 || ptr.is_null() || len > isize::MAX as usize {
        return;
    }
    let slice = unsafe { std::slice::from_raw_parts_mut(ptr, len) };
    secure_zero(slice);
}

#[no_mangle]
pub unsafe extern "C" fn dm_lan_constant_time_equal(a: DmSlice, b: DmSlice) -> bool {
    let (Ok(sa), Ok(sb)) = (unsafe { a.as_bytes() }, unsafe { b.as_bytes() }) else {
        return false;
    };
    constant_time_equal(sa, sb)
}

pub struct DmSha256 {
    inner: Sha256,
}

#[no_mangle]
pub extern "C" fn dm_lan_sha256_new() -> *mut DmSha256 {
    Box::into_raw(Box::new(DmSha256 {
        inner: Sha256::new(),
    }))
}

#[no_mangle]
pub unsafe extern "C" fn dm_lan_sha256_free(ptr: *mut DmSha256) {
    if !ptr.is_null() {
        drop(unsafe { Box::from_raw(ptr) });
    }
}

#[no_mangle]
pub unsafe extern "C" fn dm_lan_sha256_update(ptr: *mut DmSha256, data: DmSlice) {
    if let (Some(h), Ok(bytes)) = (unsafe { ptr.as_mut() }, unsafe { data.as_bytes() }) {
        h.inner.update(bytes);
    }
}

#[no_mangle]
pub unsafe extern "C" fn dm_lan_sha256_finalize(ptr: *mut DmSha256, out_32: *mut u8) -> bool {
    let (Some(h), false) = (unsafe { ptr.as_mut() }, out_32.is_null()) else {
        return false;
    };
    let digest = std::mem::replace(&mut h.inner, Sha256::new()).finalize();
    unsafe { ptr::copy_nonoverlapping(digest.as_ptr(), out_32, SHA256_DIGEST_SIZE) };
    true
}

pub struct DmSha512 {
    inner: Sha512,
}

#[no_mangle]
pub extern "C" fn dm_lan_sha512_new() -> *mut DmSha512 {
    Box::into_raw(Box::new(DmSha512 {
        inner: Sha512::new(),
    }))
}

#[no_mangle]
pub unsafe extern "C" fn dm_lan_sha512_free(ptr: *mut DmSha512) {
    if !ptr.is_null() {
        drop(unsafe { Box::from_raw(ptr) });
    }
}

#[no_mangle]
pub unsafe extern "C" fn dm_lan_sha512_update(ptr: *mut DmSha512, data: DmSlice) {
    if let (Some(h), Ok(bytes)) = (unsafe { ptr.as_mut() }, unsafe { data.as_bytes() }) {
        h.inner.update(bytes);
    }
}

#[no_mangle]
pub unsafe extern "C" fn dm_lan_sha512_finalize(ptr: *mut DmSha512, out_64: *mut u8) -> bool {
    let (Some(h), false) = (unsafe { ptr.as_mut() }, out_64.is_null()) else {
        return false;
    };
    let digest = std::mem::replace(&mut h.inner, Sha512::new()).finalize();
    unsafe { ptr::copy_nonoverlapping(digest.as_ptr(), out_64, SHA512_DIGEST_SIZE) };
    true
}

#[no_mangle]
pub unsafe extern "C" fn dm_lan_sha256_oneshot(data: DmSlice, out_32: *mut u8) -> bool {
    if out_32.is_null() {
        return false;
    }
    let Ok(bytes) = (unsafe { data.as_bytes() }) else {
        return false;
    };
    let d = sha256(bytes);
    unsafe { ptr::copy_nonoverlapping(d.as_ptr(), out_32, SHA256_DIGEST_SIZE) };
    true
}

#[no_mangle]
pub unsafe extern "C" fn dm_lan_sha512_oneshot(data: DmSlice, out_64: *mut u8) -> bool {
    if out_64.is_null() {
        return false;
    }
    let Ok(bytes) = (unsafe { data.as_bytes() }) else {
        return false;
    };
    let d = sha512(bytes);
    unsafe { ptr::copy_nonoverlapping(d.as_ptr(), out_64, SHA512_DIGEST_SIZE) };
    true
}

#[no_mangle]
pub unsafe extern "C" fn dm_lan_hmac_sha256(key: DmSlice, data: DmSlice, out_32: *mut u8) -> bool {
    if out_32.is_null() {
        return false;
    }
    let (Ok(k), Ok(d)) = (unsafe { key.as_bytes() }, unsafe { data.as_bytes() }) else {
        return false;
    };
    let mac = hmac_sha256(k, d);
    unsafe { ptr::copy_nonoverlapping(mac.as_ptr(), out_32, SHA256_DIGEST_SIZE) };
    true
}

#[no_mangle]
pub unsafe extern "C" fn dm_lan_hkdf_sha256_extract(
    salt: DmSlice,
    ikm: DmSlice,
    out_32: *mut u8,
) -> bool {
    if out_32.is_null() {
        return false;
    }
    let (Ok(s), Ok(i)) = (unsafe { salt.as_bytes() }, unsafe { ikm.as_bytes() }) else {
        return false;
    };
    let prk = hkdf_sha256_extract(s, i);
    unsafe { ptr::copy_nonoverlapping(prk.as_ptr(), out_32, SHA256_DIGEST_SIZE) };
    true
}

#[no_mangle]
pub unsafe extern "C" fn dm_lan_hkdf_sha256_expand(
    prk_32: *const u8,
    info: DmSlice,
    okm: *mut u8,
    okm_len: usize,
) -> bool {
    if prk_32.is_null() || (okm_len > 0 && (okm.is_null() || okm_len > isize::MAX as usize)) {
        return false;
    }
    let Ok(info_bytes) = (unsafe { info.as_bytes() }) else {
        return false;
    };
    let prk: &[u8; SHA256_DIGEST_SIZE] = unsafe { &*(prk_32 as *const [u8; SHA256_DIGEST_SIZE]) };
    let out = if okm_len == 0 {
        &mut [][..]
    } else {
        unsafe { std::slice::from_raw_parts_mut(okm, okm_len) }
    };
    hkdf_sha256_expand(prk, info_bytes, out)
}

#[no_mangle]
pub unsafe extern "C" fn dm_lan_hkdf_sha256(
    salt: DmSlice,
    ikm: DmSlice,
    info: DmSlice,
    okm: *mut u8,
    okm_len: usize,
) -> bool {
    if okm_len > 0 && (okm.is_null() || okm_len > isize::MAX as usize) {
        return false;
    }
    let (Ok(s), Ok(i), Ok(inf)) = (
        unsafe { salt.as_bytes() },
        unsafe { ikm.as_bytes() },
        unsafe { info.as_bytes() },
    ) else {
        return false;
    };
    let out = if okm_len == 0 {
        &mut [][..]
    } else {
        unsafe { std::slice::from_raw_parts_mut(okm, okm_len) }
    };
    hkdf_sha256(s, i, inf, out)
}

#[no_mangle]
pub unsafe extern "C" fn dm_lan_pbkdf2_hmac_sha256(
    password: DmSlice,
    salt: DmSlice,
    iterations: u32,
    derived_key: *mut u8,
    derived_key_len: usize,
) -> bool {
    if derived_key_len > 0 && (derived_key.is_null() || derived_key_len > isize::MAX as usize) {
        return false;
    }
    let (Ok(pw), Ok(s)) = (unsafe { password.as_bytes() }, unsafe { salt.as_bytes() }) else {
        return false;
    };
    let out = if derived_key_len == 0 {
        &mut [][..]
    } else {
        unsafe { std::slice::from_raw_parts_mut(derived_key, derived_key_len) }
    };
    pbkdf2_hmac_sha256(pw, s, iterations, out)
}

#[no_mangle]
pub unsafe extern "C" fn dm_lan_chacha20_xor(
    key_32: *const u8,
    nonce_12: *const u8,
    initial_counter: u32,
    input: DmSlice,
    output: *mut u8,
    output_len: usize,
) -> bool {
    if key_32.is_null() || nonce_12.is_null() || input.len > output_len {
        return false;
    }
    let len = input.len;
    if len > 0 && (input.ptr.is_null() || output.is_null() || len > isize::MAX as usize) {
        return false;
    }
    if len == 0 {
        return true;
    }
    let key: &[u8; AEAD_KEY_SIZE] = unsafe { &*(key_32 as *const [u8; AEAD_KEY_SIZE]) };
    let nonce: &[u8; AEAD_NONCE_SIZE] = unsafe { &*(nonce_12 as *const [u8; AEAD_NONCE_SIZE]) };
    if std::ptr::eq(input.ptr, output) {
        let buf = unsafe { std::slice::from_raw_parts_mut(output, len) };
        chacha20_xor_in_place(key, nonce, initial_counter, buf);
        return true;
    }
    if byte_ranges_overlap(input.ptr, len, output as *const u8, len) {
        return false;
    }
    let inp = unsafe { std::slice::from_raw_parts(input.ptr, len) };
    let out = unsafe { std::slice::from_raw_parts_mut(output, len) };
    chacha20_xor(key, nonce, initial_counter, inp, out);
    true
}

#[no_mangle]
pub unsafe extern "C" fn dm_lan_x25519(
    scalar_32: *const u8,
    peer_public_32: *const u8,
    shared_secret_32: *mut u8,
) -> bool {
    if scalar_32.is_null() || peer_public_32.is_null() || shared_secret_32.is_null() {
        return false;
    }
    let s: &[u8; X25519_KEY_SIZE] = unsafe { &*(scalar_32 as *const [u8; X25519_KEY_SIZE]) };
    let p: &[u8; X25519_KEY_SIZE] = unsafe { &*(peer_public_32 as *const [u8; X25519_KEY_SIZE]) };
    let out: &mut [u8; X25519_KEY_SIZE] =
        unsafe { &mut *(shared_secret_32 as *mut [u8; X25519_KEY_SIZE]) };
    x25519(s, p, out)
}

#[no_mangle]
pub unsafe extern "C" fn dm_lan_x25519_public_key(
    private_key_32: *const u8,
    public_key_32: *mut u8,
) -> bool {
    if private_key_32.is_null() || public_key_32.is_null() {
        return false;
    }
    let priv_k: &[u8; X25519_KEY_SIZE] =
        unsafe { &*(private_key_32 as *const [u8; X25519_KEY_SIZE]) };
    let pub_k: &mut [u8; X25519_KEY_SIZE] =
        unsafe { &mut *(public_key_32 as *mut [u8; X25519_KEY_SIZE]) };
    x25519_public_key(priv_k, pub_k);
    true
}

#[no_mangle]
pub unsafe extern "C" fn dm_lan_ed25519_derive_public_key(
    seed_32: *const u8,
    public_key_32: *mut u8,
) -> bool {
    if seed_32.is_null() || public_key_32.is_null() {
        return false;
    }
    let seed: &[u8; ED25519_SEED_SIZE] = unsafe { &*(seed_32 as *const [u8; ED25519_SEED_SIZE]) };
    let pub_k: &mut [u8; ED25519_PUBLIC_KEY_SIZE] =
        unsafe { &mut *(public_key_32 as *mut [u8; ED25519_PUBLIC_KEY_SIZE]) };
    ed25519_derive_public_key(seed, pub_k);
    true
}

#[no_mangle]
pub unsafe extern "C" fn dm_lan_ed25519_sign(
    seed_32: *const u8,
    public_key_32: *const u8,
    message: DmSlice,
    signature_64: *mut u8,
) -> bool {
    if seed_32.is_null() || public_key_32.is_null() || signature_64.is_null() {
        return false;
    }
    let Ok(msg) = (unsafe { message.as_bytes() }) else {
        return false;
    };
    let seed: &[u8; ED25519_SEED_SIZE] = unsafe { &*(seed_32 as *const [u8; ED25519_SEED_SIZE]) };
    let pub_k: &[u8; ED25519_PUBLIC_KEY_SIZE] =
        unsafe { &*(public_key_32 as *const [u8; ED25519_PUBLIC_KEY_SIZE]) };
    let sig: &mut [u8; ED25519_SIGNATURE_SIZE] =
        unsafe { &mut *(signature_64 as *mut [u8; ED25519_SIGNATURE_SIZE]) };
    ed25519_sign(seed, pub_k, msg, sig);
    true
}

#[no_mangle]
pub unsafe extern "C" fn dm_lan_ed25519_verify(
    public_key_32: *const u8,
    message: DmSlice,
    signature_64: *const u8,
) -> bool {
    if public_key_32.is_null() || signature_64.is_null() {
        return false;
    }
    let Ok(msg) = (unsafe { message.as_bytes() }) else {
        return false;
    };
    let pub_k: &[u8; ED25519_PUBLIC_KEY_SIZE] =
        unsafe { &*(public_key_32 as *const [u8; ED25519_PUBLIC_KEY_SIZE]) };
    let sig: &[u8; ED25519_SIGNATURE_SIZE] =
        unsafe { &*(signature_64 as *const [u8; ED25519_SIGNATURE_SIZE]) };
    ed25519_verify(pub_k, msg, sig)
}

#[no_mangle]
pub unsafe extern "C" fn dm_lan_compute_device_fingerprint(
    ed25519_pub_32: *const u8,
    out_hex: *mut DmOwnedBytes,
) -> bool {
    if ed25519_pub_32.is_null() || out_hex.is_null() {
        return false;
    }
    let pub_k: &[u8; ED25519_PUBLIC_KEY_SIZE] =
        unsafe { &*(ed25519_pub_32 as *const [u8; ED25519_PUBLIC_KEY_SIZE]) };
    unsafe { *out_hex = DmOwnedBytes::from_string(compute_device_fingerprint(pub_k)) };
    true
}

#[no_mangle]
pub unsafe extern "C" fn dm_lan_hex_encode(bytes: DmSlice, out_hex: *mut DmOwnedBytes) -> bool {
    if out_hex.is_null() {
        return false;
    }
    let Ok(b) = (unsafe { bytes.as_bytes() }) else {
        return false;
    };
    unsafe { *out_hex = DmOwnedBytes::from_string(hex_encode(b)) };
    true
}

#[no_mangle]
pub unsafe extern "C" fn dm_lan_hex_decode(hex: DmSlice, out_bytes: *mut DmOwnedBytes) -> bool {
    if out_bytes.is_null() {
        return false;
    }
    let Ok(s) = (unsafe { hex.as_str() }) else {
        return false;
    };
    let mut vec = Vec::new();
    if !hex_decode(s, &mut vec) {
        return false;
    }
    unsafe { *out_bytes = DmOwnedBytes::from_vec(vec) };
    true
}

#[no_mangle]
pub unsafe extern "C" fn dm_lan_aead_seal(
    key_32: *const u8,
    nonce_12: *const u8,
    aad: DmSlice,
    plaintext: DmSlice,
    ciphertext_out: *mut u8,
    tag_out_16: *mut u8,
) -> bool {
    if key_32.is_null() || nonce_12.is_null() || tag_out_16.is_null() {
        return false;
    }
    let Ok(aad_b) = (unsafe { aad.as_bytes() }) else {
        return false;
    };
    let len = plaintext.len;
    if len > 0 && (plaintext.ptr.is_null() || ciphertext_out.is_null() || len > isize::MAX as usize)
    {
        return false;
    }
    if len > 0
        && (byte_ranges_overlap(
            aad_b.as_ptr(),
            aad_b.len(),
            ciphertext_out as *const u8,
            len,
        ) || (!std::ptr::eq(plaintext.ptr, ciphertext_out)
            && byte_ranges_overlap(plaintext.ptr, len, ciphertext_out as *const u8, len)))
    {
        return false;
    }
    let key: &[u8; AEAD_KEY_SIZE] = unsafe { &*(key_32 as *const [u8; AEAD_KEY_SIZE]) };
    let nonce: &[u8; AEAD_NONCE_SIZE] = unsafe { &*(nonce_12 as *const [u8; AEAD_NONCE_SIZE]) };
    let tag: &mut [u8; AEAD_TAG_SIZE] = unsafe { &mut *(tag_out_16 as *mut [u8; AEAD_TAG_SIZE]) };
    if len == 0 {
        aead_seal(key, nonce, aad_b, &[], &mut [], tag);
    } else if std::ptr::eq(plaintext.ptr, ciphertext_out) {
        let buf = unsafe { std::slice::from_raw_parts_mut(ciphertext_out, len) };
        aead_seal_in_place(key, nonce, aad_b, buf, tag);
    } else {
        let pt_b = unsafe { std::slice::from_raw_parts(plaintext.ptr, len) };
        let ct = unsafe { std::slice::from_raw_parts_mut(ciphertext_out, len) };
        aead_seal(key, nonce, aad_b, pt_b, ct, tag);
    }
    true
}

#[no_mangle]
pub unsafe extern "C" fn dm_lan_aead_open(
    key_32: *const u8,
    nonce_12: *const u8,
    aad: DmSlice,
    ciphertext: DmSlice,
    tag_16: *const u8,
    plaintext_out: *mut u8,
) -> bool {
    if key_32.is_null() || nonce_12.is_null() || tag_16.is_null() {
        return false;
    }
    let Ok(aad_b) = (unsafe { aad.as_bytes() }) else {
        return false;
    };
    let len = ciphertext.len;
    if len > 0 && (ciphertext.ptr.is_null() || plaintext_out.is_null() || len > isize::MAX as usize)
    {
        return false;
    }
    if len > 0
        && (byte_ranges_overlap(aad_b.as_ptr(), aad_b.len(), plaintext_out as *const u8, len)
            || (!std::ptr::eq(ciphertext.ptr, plaintext_out)
                && byte_ranges_overlap(ciphertext.ptr, len, plaintext_out as *const u8, len)))
    {
        return false;
    }
    let key: &[u8; AEAD_KEY_SIZE] = unsafe { &*(key_32 as *const [u8; AEAD_KEY_SIZE]) };
    let nonce: &[u8; AEAD_NONCE_SIZE] = unsafe { &*(nonce_12 as *const [u8; AEAD_NONCE_SIZE]) };
    let tag: &[u8; AEAD_TAG_SIZE] = unsafe { &*(tag_16 as *const [u8; AEAD_TAG_SIZE]) };
    if len == 0 {
        aead_open(key, nonce, aad_b, &[], tag, &mut [])
    } else if std::ptr::eq(ciphertext.ptr, plaintext_out) {
        let buf = unsafe { std::slice::from_raw_parts_mut(plaintext_out, len) };
        aead_open_in_place(key, nonce, aad_b, buf, tag)
    } else {
        let ct_b = unsafe { std::slice::from_raw_parts(ciphertext.ptr, len) };
        let pt = unsafe { std::slice::from_raw_parts_mut(plaintext_out, len) };
        aead_open(key, nonce, aad_b, ct_b, tag, pt)
    }
}

// ---------------------------------------------------------------------------
// lan_fec
// ---------------------------------------------------------------------------

#[no_mangle]
pub extern "C" fn dm_lan_gf256_mul(a: u8, b: u8) -> u8 {
    gf256_mul(a, b)
}

#[no_mangle]
pub extern "C" fn dm_lan_gf256_inv(a: u8) -> u8 {
    gf256_inv(a)
}

#[no_mangle]
pub unsafe extern "C" fn dm_lan_fec_encode_parity(
    data_ptrs: *const *const u8,
    k: usize,
    parity_ptrs: *const *mut u8,
    m: usize,
    shard_size: usize,
) -> bool {
    if k == 0
        || k.checked_add(m).is_none_or(|t| t > MAX_FEC_TOTAL_SHARDS)
        || !is_valid_slice_len::<*const u8>(k, MAX_FEC_TOTAL_SHARDS)
        || !is_valid_slice_len::<*mut u8>(m, MAX_FEC_TOTAL_SHARDS)
        || !is_valid_slice_len::<u8>(shard_size, isize::MAX as usize)
        || (m > 0 && parity_ptrs.is_null())
        || data_ptrs.is_null()
    {
        return false;
    }
    let mut data_slices = Vec::with_capacity(k);
    for i in 0..k {
        let p = unsafe { *data_ptrs.add(i) };
        if shard_size > 0 && p.is_null() {
            return false;
        }
        data_slices.push(if shard_size == 0 {
            &[][..]
        } else {
            unsafe { std::slice::from_raw_parts(p, shard_size) }
        });
    }
    let mut parity_slices = Vec::with_capacity(m);
    for i in 0..m {
        let p = unsafe { *parity_ptrs.add(i) };
        if shard_size > 0 && p.is_null() {
            return false;
        }
        parity_slices.push(if shard_size == 0 {
            &mut [][..]
        } else {
            unsafe { std::slice::from_raw_parts_mut(p, shard_size) }
        });
    }
    encode_parity(&data_slices, &mut parity_slices, shard_size)
}

#[no_mangle]
pub unsafe extern "C" fn dm_lan_fec_decode_missing(
    shard_ptrs: *const *mut u8,
    present_mask: *const bool,
    k: usize,
    m: usize,
    shard_size: usize,
    out_used_fast_path: *mut bool,
    out_recovered_shards: *mut usize,
) -> bool {
    let total = match k.checked_add(m) {
        Some(t)
            if t > 0
                && t <= MAX_FEC_TOTAL_SHARDS
                && is_valid_slice_len::<*mut u8>(t, MAX_FEC_TOTAL_SHARDS)
                && is_valid_slice_len::<bool>(t, MAX_FEC_TOTAL_SHARDS) =>
        {
            t
        }
        _ => return false,
    };
    if shard_ptrs.is_null()
        || present_mask.is_null()
        || !is_valid_slice_len::<u8>(shard_size, isize::MAX as usize)
    {
        return false;
    }
    let mut shards = Vec::with_capacity(total);
    for i in 0..total {
        let p = unsafe { *shard_ptrs.add(i) };
        if shard_size > 0 && p.is_null() {
            return false;
        }
        shards.push(if shard_size == 0 {
            &mut [][..]
        } else {
            unsafe { std::slice::from_raw_parts_mut(p, shard_size) }
        });
    }
    let mask = unsafe { std::slice::from_raw_parts(present_mask, total) };
    let mut stats = FecDecodeStats::default();
    let ok = decode_missing(&mut shards, mask, k, m, shard_size, Some(&mut stats));
    if let Some(o) = unsafe { out_used_fast_path.as_mut() } {
        *o = stats.used_fast_path;
    }
    if let Some(o) = unsafe { out_recovered_shards.as_mut() } {
        *o = stats.recovered_shards;
    }
    ok
}

#[no_mangle]
pub extern "C" fn dm_lan_fec_compute_parity_shards(
    data_shards: u8,
    is_keyframe: bool,
    loss_ppm: u32,
    mode: u8,
) -> u8 {
    let m = lan_fec_mode_from_u8(mode).unwrap_or(LanFecMode::Auto);
    LanFecPolicy::compute_parity_shards(data_shards, is_keyframe, loss_ppm, m)
}

// ---------------------------------------------------------------------------
// lan_transport: PinAttemptGuard, LanHandshake, EncryptedByteIo, Arbiter
// ---------------------------------------------------------------------------

pub struct DmPinAttemptGuard {
    inner: Arc<PinAttemptGuard<CallbackClock>>,
}

#[no_mangle]
pub extern "C" fn dm_lan_pin_guard_new(
    clock: DmClockVTable,
    max_failures: u32,
    cooldown_ns: u64,
) -> *mut DmPinAttemptGuard {
    Box::into_raw(Box::new(DmPinAttemptGuard {
        inner: Arc::new(PinAttemptGuard::new(
            CallbackClock { vtable: clock },
            max_failures,
            cooldown_ns,
        )),
    }))
}

#[no_mangle]
pub unsafe extern "C" fn dm_lan_pin_guard_free(ptr: *mut DmPinAttemptGuard) {
    if !ptr.is_null() {
        drop(unsafe { Box::from_raw(ptr) });
    }
}

#[no_mangle]
pub unsafe extern "C" fn dm_lan_pin_guard_can_attempt(ptr: *const DmPinAttemptGuard) -> bool {
    unsafe { ptr.as_ref() }.is_some_and(|g| g.inner.can_attempt())
}

#[no_mangle]
pub unsafe extern "C" fn dm_lan_pin_guard_is_locked_out(ptr: *const DmPinAttemptGuard) -> bool {
    unsafe { ptr.as_ref() }.is_some_and(|g| g.inner.is_locked_out())
}

#[no_mangle]
pub unsafe extern "C" fn dm_lan_pin_guard_pin_invalidated(ptr: *const DmPinAttemptGuard) -> bool {
    unsafe { ptr.as_ref() }.is_some_and(|g| g.inner.pin_invalidated())
}

#[no_mangle]
pub unsafe extern "C" fn dm_lan_pin_guard_failed_attempts(ptr: *const DmPinAttemptGuard) -> u32 {
    unsafe { ptr.as_ref() }.map_or(0, |g| g.inner.failed_attempts())
}

#[no_mangle]
pub unsafe extern "C" fn dm_lan_pin_guard_cooldown_remaining_ns(
    ptr: *const DmPinAttemptGuard,
) -> u64 {
    unsafe { ptr.as_ref() }.map_or(0, |g| g.inner.cooldown_remaining_ns())
}

#[no_mangle]
pub unsafe extern "C" fn dm_lan_pin_guard_record_failure(ptr: *const DmPinAttemptGuard) -> bool {
    unsafe { ptr.as_ref() }.is_some_and(|g| g.inner.record_failure())
}

#[no_mangle]
pub unsafe extern "C" fn dm_lan_pin_guard_record_success(ptr: *const DmPinAttemptGuard) {
    if let Some(g) = unsafe { ptr.as_ref() } {
        g.inner.record_success();
    }
}

#[no_mangle]
pub unsafe extern "C" fn dm_lan_pin_guard_reset_for_new_pin(ptr: *const DmPinAttemptGuard) {
    if let Some(g) = unsafe { ptr.as_ref() } {
        g.inner.reset_for_new_pin();
    }
}

#[repr(C)]
#[derive(Debug, Clone, Copy)]
pub struct DmLanPeerIdentity {
    pub ed25519_public: [u8; ED25519_PUBLIC_KEY_SIZE],
    pub fingerprint: DmSlice,
    pub device_name: DmSlice,
    pub platform: u8,
}

#[repr(C)]
#[derive(Debug, Clone, Copy)]
pub struct DmLanSessionKeys {
    pub k_tcp_h2c: [u8; AEAD_KEY_SIZE],
    pub k_tcp_c2h: [u8; AEAD_KEY_SIZE],
    pub k_udp_video: [u8; AEAD_KEY_SIZE],
    pub session_nonce: u32,
    pub peer: DmLanPeerIdentity,
}

#[repr(C)]
#[derive(Clone, Copy)]
pub struct DmLanHandshakeConfig {
    pub role: u8,
    pub mode: u8,
    pub ed25519_seed: [u8; ED25519_SEED_SIZE],
    pub ed25519_public: [u8; ED25519_PUBLIC_KEY_SIZE],
    pub ephemeral_x25519_private: [u8; X25519_KEY_SIZE],
    pub random_nonce: [u8; 32],
    pub device_name: DmSlice,
    pub platform: u8,
    pub pin: DmSlice,
    pub pbkdf2_iterations: u32,
    pub pin_guard: *const DmPinAttemptGuard,
    pub qr_token: [u8; 16],
    pub trust_ctx: *mut c_void,
    pub trust_verifier: Option<unsafe extern "C" fn(*mut c_void, *const u8) -> bool>,
}

struct SendTrustCtx(*mut c_void);
unsafe impl Send for SendTrustCtx {}

pub struct DmLanHandshake {
    inner: LanHandshake,
    io: CallbackByteIo,
}

fn handshake_error_from_u8(v: u8) -> LanHandshakeError {
    match v {
        0 => LanHandshakeError::None,
        1 => LanHandshakeError::InvalidConfiguration,
        2 => LanHandshakeError::IoError,
        3 => LanHandshakeError::MalformedMessage,
        4 => LanHandshakeError::ModeMismatch,
        5 => LanHandshakeError::KeyExchangeFailed,
        6 => LanHandshakeError::AuthenticationFailed,
        7 => LanHandshakeError::UntrustedPeer,
        8 => LanHandshakeError::PinLockedOut,
        9 => LanHandshakeError::Timeout,
        _ => LanHandshakeError::IoError,
    }
}

#[no_mangle]
pub unsafe extern "C" fn dm_lan_handshake_new(
    io: DmByteIoVTable,
    config: *const DmLanHandshakeConfig,
) -> *mut DmLanHandshake {
    let Some(cfg) = (unsafe { config.as_ref() }) else {
        return ptr::null_mut();
    };
    let role = match cfg.role {
        1 => LanHandshakeRole::Host,
        2 => LanHandshakeRole::Device,
        _ => return ptr::null_mut(),
    };
    let mode = match cfg.mode {
        1 => LanHandshakeMode::FirstPairPin,
        2 => LanHandshakeMode::FirstPairQr,
        3 => LanHandshakeMode::TrustedReconnect,
        _ => return ptr::null_mut(),
    };
    let (Ok(dev_name), Ok(pin)) = (unsafe { cfg.device_name.as_str() }, unsafe {
        cfg.pin.as_str()
    }) else {
        return ptr::null_mut();
    };
    let pin_guard: Option<Arc<dyn PinAttemptTracker>> = unsafe { cfg.pin_guard.as_ref() }
        .map(|g| Arc::clone(&g.inner) as Arc<dyn PinAttemptTracker>);
    let trust_verifier = cfg.trust_verifier.map(|f| {
        let ctx = SendTrustCtx(cfg.trust_ctx);
        Box::new(move |pub_key: &[u8; ED25519_PUBLIC_KEY_SIZE]| -> bool {
            let ctx = &ctx;
            unsafe { f(ctx.0, pub_key.as_ptr()) }
        }) as Box<dyn Fn(&[u8; ED25519_PUBLIC_KEY_SIZE]) -> bool + Send>
    });
    let rust_cfg = LanHandshakeConfig {
        role,
        mode,
        ed25519_seed: cfg.ed25519_seed,
        ed25519_public: cfg.ed25519_public,
        ephemeral_x25519_private: cfg.ephemeral_x25519_private,
        random_nonce: cfg.random_nonce,
        device_name: dev_name.to_string(),
        platform: client_platform_from_u8(cfg.platform),
        pin: pin.to_string(),
        pbkdf2_iterations: cfg.pbkdf2_iterations,
        pin_guard,
        qr_token: cfg.qr_token,
        trust_verifier,
    };
    Box::into_raw(Box::new(DmLanHandshake {
        inner: LanHandshake::new(rust_cfg),
        io: CallbackByteIo { vtable: io },
    }))
}

#[no_mangle]
pub unsafe extern "C" fn dm_lan_handshake_free(ptr: *mut DmLanHandshake) {
    if !ptr.is_null() {
        drop(unsafe { Box::from_raw(ptr) });
    }
}

#[no_mangle]
pub unsafe extern "C" fn dm_lan_handshake_start(ptr: *mut DmLanHandshake) {
    if let Some(h) = unsafe { ptr.as_mut() } {
        h.inner.start();
    }
}

#[no_mangle]
pub unsafe extern "C" fn dm_lan_handshake_pump(ptr: *mut DmLanHandshake) {
    if let Some(h) = unsafe { ptr.as_mut() } {
        h.inner.pump(&mut h.io);
    }
}

#[no_mangle]
pub unsafe extern "C" fn dm_lan_handshake_abort(ptr: *mut DmLanHandshake, err: u8) {
    if let Some(h) = unsafe { ptr.as_mut() } {
        h.inner.abort(handshake_error_from_u8(err));
    }
}

#[no_mangle]
pub unsafe extern "C" fn dm_lan_handshake_cancel_pin_session(ptr: *mut DmLanHandshake) {
    if let Some(h) = unsafe { ptr.as_mut() } {
        h.inner.cancel_pin_session();
    }
}

#[no_mangle]
pub unsafe extern "C" fn dm_lan_handshake_state(ptr: *const DmLanHandshake) -> u8 {
    unsafe { ptr.as_ref() }.map_or(0, |h| h.inner.state() as u8)
}

#[no_mangle]
pub unsafe extern "C" fn dm_lan_handshake_error(ptr: *const DmLanHandshake) -> u8 {
    unsafe { ptr.as_ref() }.map_or(0, |h| h.inner.error() as u8)
}

#[no_mangle]
pub unsafe extern "C" fn dm_lan_handshake_session_keys(
    ptr: *const DmLanHandshake,
    ctx: *mut c_void,
    cb: Option<unsafe extern "C" fn(*mut c_void, *const DmLanSessionKeys)>,
) -> bool {
    let Some(h) = (unsafe { ptr.as_ref() }) else {
        return false;
    };
    match h.inner.session_keys() {
        Some(keys) => {
            if let Some(cb) = cb {
                let view = DmLanSessionKeys {
                    k_tcp_h2c: keys.k_tcp_h2c,
                    k_tcp_c2h: keys.k_tcp_c2h,
                    k_udp_video: keys.k_udp_video,
                    session_nonce: keys.session_nonce,
                    peer: DmLanPeerIdentity {
                        ed25519_public: keys.peer.ed25519_public,
                        fingerprint: DmSlice::from_str(&keys.peer.fingerprint),
                        device_name: DmSlice::from_str(&keys.peer.device_name),
                        platform: keys.peer.platform as u8,
                    },
                };
                unsafe { cb(ctx, &view) };
            }
            true
        }
        None => false,
    }
}

pub struct DmEncryptedByteIo {
    inner: EncryptedByteIo<CallbackByteIo>,
}

struct OwnedCompletionCtx {
    ctx: *mut c_void,
    on_complete: Option<unsafe extern "C" fn(*mut c_void, DmWriteCompletion)>,
    on_drop: Option<unsafe extern "C" fn(*mut c_void)>,
}

impl Drop for OwnedCompletionCtx {
    fn drop(&mut self) {
        if let Some(d) = self.on_drop {
            unsafe { d(self.ctx) };
        }
    }
}

#[no_mangle]
pub unsafe extern "C" fn dm_lan_encrypted_io_new(
    inner: DmByteIoVTable,
    tx_key_32: *const u8,
    rx_key_32: *const u8,
    session_nonce: u32,
) -> *mut DmEncryptedByteIo {
    if tx_key_32.is_null() || rx_key_32.is_null() {
        return ptr::null_mut();
    }
    let tx_k: [u8; AEAD_KEY_SIZE] = unsafe { *(tx_key_32 as *const [u8; AEAD_KEY_SIZE]) };
    let rx_k: [u8; AEAD_KEY_SIZE] = unsafe { *(rx_key_32 as *const [u8; AEAD_KEY_SIZE]) };
    Box::into_raw(Box::new(DmEncryptedByteIo {
        inner: EncryptedByteIo::new(CallbackByteIo { vtable: inner }, tx_k, rx_k, session_nonce),
    }))
}

#[no_mangle]
pub unsafe extern "C" fn dm_lan_encrypted_io_free(ptr: *mut DmEncryptedByteIo) {
    if !ptr.is_null() {
        drop(unsafe { Box::from_raw(ptr) });
    }
}

#[no_mangle]
pub unsafe extern "C" fn dm_lan_encrypted_io_read(
    ptr: *mut DmEncryptedByteIo,
    dst: *mut u8,
    len: usize,
) -> DmIoResult {
    let Some(e) = (unsafe { ptr.as_mut() }) else {
        return DmIoResult {
            status: 3,
            bytes: 0,
        };
    };
    let slice = if len == 0 {
        &mut [][..]
    } else if dst.is_null() || len > isize::MAX as usize {
        return DmIoResult {
            status: 3,
            bytes: 0,
        };
    } else {
        unsafe { std::slice::from_raw_parts_mut(dst, len) }
    };
    let res = e.inner.read(slice);
    DmIoResult {
        status: io_status_to_u8(res.status),
        bytes: res.bytes,
    }
}

#[no_mangle]
pub unsafe extern "C" fn dm_lan_encrypted_io_write(
    ptr: *mut DmEncryptedByteIo,
    src: DmSlice,
) -> DmIoResult {
    let (Some(e), Ok(bytes)) = (unsafe { ptr.as_mut() }, unsafe { src.as_bytes() }) else {
        return DmIoResult {
            status: 3,
            bytes: 0,
        };
    };
    let res = e.inner.write(bytes);
    DmIoResult {
        status: io_status_to_u8(res.status),
        bytes: res.bytes,
    }
}

#[no_mangle]
pub unsafe extern "C" fn dm_lan_encrypted_io_write_with_completion(
    ptr: *mut DmEncryptedByteIo,
    src: DmSlice,
    cb_ctx: *mut c_void,
    on_complete: Option<unsafe extern "C" fn(*mut c_void, DmWriteCompletion)>,
    on_drop: Option<unsafe extern "C" fn(*mut c_void)>,
) -> DmIoResult {
    let (Some(e), Ok(bytes)) = (unsafe { ptr.as_mut() }, unsafe { src.as_bytes() }) else {
        if let Some(d) = on_drop {
            unsafe { d(cb_ctx) };
        }
        return DmIoResult {
            status: 3,
            bytes: 0,
        };
    };
    let cb: Option<Box<dyn FnMut(WriteCompletion)>> = on_complete.map(|f| {
        let mut holder = Some(OwnedCompletionCtx {
            ctx: cb_ctx,
            on_complete: Some(f),
            on_drop,
        });
        Box::new(move |c: WriteCompletion| {
            if let Some(mut h) = holder.take() {
                if let Some(cb_fn) = h.on_complete.take() {
                    unsafe {
                        cb_fn(
                            h.ctx,
                            DmWriteCompletion {
                                status: io_status_to_u8(c.status),
                                requested_bytes: c.requested_bytes,
                                completed_bytes: c.completed_bytes,
                            },
                        )
                    };
                }
            }
        }) as Box<dyn FnMut(WriteCompletion)>
    });
    if cb.is_none() {
        if let Some(d) = on_drop {
            unsafe { d(cb_ctx) };
        }
    }
    let res = e.inner.write_with_owned_completion(bytes, cb);
    DmIoResult {
        status: io_status_to_u8(res.status),
        bytes: res.bytes,
    }
}

#[no_mangle]
pub unsafe extern "C" fn dm_lan_encrypted_io_cancel(ptr: *mut DmEncryptedByteIo) {
    if let Some(e) = unsafe { ptr.as_mut() } {
        e.inner.cancel();
    }
}

#[no_mangle]
pub unsafe extern "C" fn dm_lan_encrypted_io_flush_tx(ptr: *mut DmEncryptedByteIo) -> u8 {
    unsafe { ptr.as_mut() }.map_or(3, |e| io_status_to_u8(e.inner.flush_tx()))
}

#[no_mangle]
pub unsafe extern "C" fn dm_lan_encrypted_io_has_pending_tx(ptr: *const DmEncryptedByteIo) -> bool {
    unsafe { ptr.as_ref() }.is_some_and(|e| e.inner.has_pending_tx())
}

#[no_mangle]
pub unsafe extern "C" fn dm_lan_encrypted_io_failed(ptr: *const DmEncryptedByteIo) -> bool {
    unsafe { ptr.as_ref() }.is_some_and(|e| e.inner.failed())
}

#[no_mangle]
pub unsafe extern "C" fn dm_lan_encrypted_io_tx_record_seq(ptr: *const DmEncryptedByteIo) -> u64 {
    unsafe { ptr.as_ref() }.map_or(0, |e| e.inner.tx_record_seq())
}

#[no_mangle]
pub unsafe extern "C" fn dm_lan_encrypted_io_rx_record_seq(ptr: *const DmEncryptedByteIo) -> u64 {
    unsafe { ptr.as_ref() }.map_or(0, |e| e.inner.rx_record_seq())
}

// DeviceTransportArbiter
#[repr(C)]
#[derive(Debug, Clone, Copy, Default)]
pub struct DmDeviceLinkState {
    pub usb_connected: bool,
    pub lan_connected: bool,
    pub lan_silenced: bool,
    pub active: u8,
    pub preference: u8,
}

impl From<DeviceLinkState> for DmDeviceLinkState {
    fn from(s: DeviceLinkState) -> Self {
        Self {
            usb_connected: s.usb_connected,
            lan_connected: s.lan_connected,
            lan_silenced: s.lan_silenced,
            active: s.active as u8,
            preference: s.preference as u8,
        }
    }
}

pub struct DmDeviceTransportArbiter {
    inner: DeviceTransportArbiter,
}

#[no_mangle]
pub extern "C" fn dm_lan_arbiter_new() -> *mut DmDeviceTransportArbiter {
    Box::into_raw(Box::new(DmDeviceTransportArbiter {
        inner: DeviceTransportArbiter::new(),
    }))
}

#[no_mangle]
pub unsafe extern "C" fn dm_lan_arbiter_free(ptr: *mut DmDeviceTransportArbiter) {
    if !ptr.is_null() {
        drop(unsafe { Box::from_raw(ptr) });
    }
}

#[no_mangle]
pub unsafe extern "C" fn dm_lan_arbiter_on_usb_connected(
    ptr: *mut DmDeviceTransportArbiter,
    device_id: DmSlice,
) -> u8 {
    let (Some(a), Ok(id)) = (unsafe { ptr.as_mut() }, unsafe { device_id.as_str() }) else {
        return 0;
    };
    a.inner.on_usb_connected(id) as u8
}

#[no_mangle]
pub unsafe extern "C" fn dm_lan_arbiter_on_usb_disconnected(
    ptr: *mut DmDeviceTransportArbiter,
    device_id: DmSlice,
    auto_fallback_lan: bool,
) -> u8 {
    let (Some(a), Ok(id)) = (unsafe { ptr.as_mut() }, unsafe { device_id.as_str() }) else {
        return 0;
    };
    a.inner.on_usb_disconnected(id, auto_fallback_lan) as u8
}

#[no_mangle]
pub unsafe extern "C" fn dm_lan_arbiter_on_lan_connected(
    ptr: *mut DmDeviceTransportArbiter,
    device_id: DmSlice,
) -> u8 {
    let (Some(a), Ok(id)) = (unsafe { ptr.as_mut() }, unsafe { device_id.as_str() }) else {
        return 0;
    };
    a.inner.on_lan_connected(id) as u8
}

#[no_mangle]
pub unsafe extern "C" fn dm_lan_arbiter_on_lan_disconnected(
    ptr: *mut DmDeviceTransportArbiter,
    device_id: DmSlice,
) -> u8 {
    let (Some(a), Ok(id)) = (unsafe { ptr.as_mut() }, unsafe { device_id.as_str() }) else {
        return 0;
    };
    a.inner.on_lan_disconnected(id) as u8
}

#[no_mangle]
pub unsafe extern "C" fn dm_lan_arbiter_set_preference(
    ptr: *mut DmDeviceTransportArbiter,
    device_id: DmSlice,
    preference: u8,
) -> u8 {
    let (Some(a), Ok(id)) = (unsafe { ptr.as_mut() }, unsafe { device_id.as_str() }) else {
        return 0;
    };
    let pref = match preference {
        0 => TransportPreference::UsbFirst,
        1 => TransportPreference::LanPreferred,
        2 => TransportPreference::UsbOnly,
        3 => TransportPreference::LanOnly,
        _ => return 0,
    };
    a.inner.set_preference(id, pref) as u8
}

#[no_mangle]
pub unsafe extern "C" fn dm_lan_arbiter_active_transport(
    ptr: *const DmDeviceTransportArbiter,
    device_id: DmSlice,
) -> u8 {
    let (Some(a), Ok(id)) = (unsafe { ptr.as_ref() }, unsafe { device_id.as_str() }) else {
        return 0;
    };
    a.inner.active_transport(id) as u8
}

#[no_mangle]
pub unsafe extern "C" fn dm_lan_arbiter_is_lan_silenced(
    ptr: *const DmDeviceTransportArbiter,
    device_id: DmSlice,
) -> bool {
    let (Some(a), Ok(id)) = (unsafe { ptr.as_ref() }, unsafe { device_id.as_str() }) else {
        return false;
    };
    a.inner.is_lan_silenced(id)
}

#[no_mangle]
pub unsafe extern "C" fn dm_lan_arbiter_link_state(
    ptr: *const DmDeviceTransportArbiter,
    device_id: DmSlice,
    out: *mut DmDeviceLinkState,
) -> bool {
    let (Some(a), Ok(id), Some(o)) = (
        unsafe { ptr.as_ref() },
        unsafe { device_id.as_str() },
        unsafe { out.as_mut() },
    ) else {
        return false;
    };
    match a.inner.link_state(id) {
        Some(s) => {
            *o = s.into();
            true
        }
        None => false,
    }
}

// ---------------------------------------------------------------------------
// lan_video
// ---------------------------------------------------------------------------

#[repr(C)]
#[derive(Debug, Clone, Copy, Default)]
pub struct DmLanVideoShardHeader {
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
    pub block_index: u8,
    pub block_total: u8,
    pub block_payload_bytes: u16,
}

impl From<LanVideoShardHeader> for DmLanVideoShardHeader {
    fn from(h: LanVideoShardHeader) -> Self {
        Self {
            magic: h.magic,
            version: h.version,
            flags: h.flags,
            session_nonce: h.session_nonce,
            video_stream_id: h.video_stream_id,
            frame_seq: h.frame_seq,
            shard_index: h.shard_index,
            data_shards: h.data_shards,
            parity_shards: h.parity_shards,
            key_epoch: h.key_epoch,
            frame_total_bytes: h.frame_total_bytes,
            timestamp_us: h.timestamp_us,
            block_index: h.block_index,
            block_total: h.block_total,
            block_payload_bytes: h.block_payload_bytes,
        }
    }
}

impl From<DmLanVideoShardHeader> for LanVideoShardHeader {
    fn from(h: DmLanVideoShardHeader) -> Self {
        Self {
            magic: h.magic,
            version: h.version,
            flags: h.flags,
            session_nonce: h.session_nonce,
            video_stream_id: h.video_stream_id,
            frame_seq: h.frame_seq,
            shard_index: h.shard_index,
            data_shards: h.data_shards,
            parity_shards: h.parity_shards,
            key_epoch: h.key_epoch,
            frame_total_bytes: h.frame_total_bytes,
            timestamp_us: h.timestamp_us,
            block_index: h.block_index,
            block_total: h.block_total,
            block_payload_bytes: h.block_payload_bytes,
        }
    }
}

#[no_mangle]
pub unsafe extern "C" fn dm_lan_video_encode_shard_header(
    header: *const DmLanVideoShardHeader,
    out_32: *mut u8,
) -> bool {
    if header.is_null() || out_32.is_null() {
        return false;
    }
    let h: LanVideoShardHeader = unsafe { (*header).into() };
    let bytes = encode_shard_header(&h);
    unsafe { ptr::copy_nonoverlapping(bytes.as_ptr(), out_32, K_LAN_VIDEO_SHARD_HEADER_SIZE) };
    true
}

#[no_mangle]
pub unsafe extern "C" fn dm_lan_video_encode_shard_header_v2(
    header: *const DmLanVideoShardHeader,
    out_36: *mut u8,
) -> bool {
    if header.is_null() || out_36.is_null() {
        return false;
    }
    let h: LanVideoShardHeader = unsafe { (*header).into() };
    let bytes = encode_shard_header_v2(&h);
    unsafe { ptr::copy_nonoverlapping(bytes.as_ptr(), out_36, K_LAN_VIDEO_SHARD_HEADER_SIZE_V2) };
    true
}

#[no_mangle]
pub unsafe extern "C" fn dm_lan_video_decode_shard_header(
    bytes: DmSlice,
    out: *mut DmLanVideoShardHeader,
) -> bool {
    let (Ok(b), Some(o)) = (unsafe { bytes.as_bytes() }, unsafe { out.as_mut() }) else {
        return false;
    };
    match decode_shard_header(b) {
        Some(h) => {
            *o = h.into();
            true
        }
        None => false,
    }
}

#[no_mangle]
pub unsafe extern "C" fn dm_lan_video_build_shard_nonce(
    session_nonce: u32,
    key_epoch: u8,
    frame_seq: u32,
    shard_index: u8,
    out_12: *mut u8,
) -> bool {
    if out_12.is_null() {
        return false;
    }
    let n = build_shard_nonce(session_nonce, key_epoch, frame_seq, shard_index);
    unsafe { ptr::copy_nonoverlapping(n.as_ptr(), out_12, AEAD_NONCE_SIZE) };
    true
}

#[no_mangle]
pub unsafe extern "C" fn dm_lan_video_build_shard_nonce_v2(
    session_nonce: u32,
    key_epoch: u8,
    frame_seq: u32,
    block_index: u8,
    shard_index: u8,
    out_12: *mut u8,
) -> bool {
    if out_12.is_null() {
        return false;
    }
    let n = build_shard_nonce_v2(
        session_nonce,
        key_epoch,
        frame_seq,
        block_index,
        shard_index,
    );
    unsafe { ptr::copy_nonoverlapping(n.as_ptr(), out_12, AEAD_NONCE_SIZE) };
    true
}

#[repr(C)]
#[derive(Debug, Clone, Copy, Default)]
pub struct DmLanFragmentMeta {
    pub status: u8,
    pub pacing_interval_us: u32,
    pub data_shards: u8,
    pub parity_shards: u8,
    pub total_data_shards: u16,
    pub total_parity_shards: u16,
    pub block_count: u8,
}

pub struct DmLanVideoFragmenter {
    inner: LanVideoFragmenter,
}

#[no_mangle]
pub unsafe extern "C" fn dm_lan_video_fragmenter_new(
    udp_video_key_32: *const u8,
    session_nonce: u32,
    video_stream_id: u32,
    key_epoch: u8,
    max_shard_payload: usize,
) -> *mut DmLanVideoFragmenter {
    if udp_video_key_32.is_null() {
        return ptr::null_mut();
    }
    let key: [u8; AEAD_KEY_SIZE] = unsafe { *(udp_video_key_32 as *const [u8; AEAD_KEY_SIZE]) };
    Box::into_raw(Box::new(DmLanVideoFragmenter {
        inner: LanVideoFragmenter::new(
            key,
            session_nonce,
            video_stream_id,
            key_epoch,
            max_shard_payload,
        ),
    }))
}

#[no_mangle]
pub unsafe extern "C" fn dm_lan_video_fragmenter_free(ptr: *mut DmLanVideoFragmenter) {
    if !ptr.is_null() {
        drop(unsafe { Box::from_raw(ptr) });
    }
}

#[no_mangle]
pub unsafe extern "C" fn dm_lan_video_fragmenter_update_stream(
    ptr: *mut DmLanVideoFragmenter,
    video_stream_id: u32,
    key_epoch: u8,
) {
    if let Some(f) = unsafe { ptr.as_mut() } {
        f.inner.update_stream(video_stream_id, key_epoch);
    }
}

#[no_mangle]
pub unsafe extern "C" fn dm_lan_video_fragmenter_set_max_shard_payload(
    ptr: *mut DmLanVideoFragmenter,
    max_shard_payload: usize,
) {
    if let Some(f) = unsafe { ptr.as_mut() } {
        f.inner.set_max_shard_payload(max_shard_payload);
    }
}

#[no_mangle]
pub unsafe extern "C" fn dm_lan_video_fragmenter_set_multi_block_enabled(
    ptr: *mut DmLanVideoFragmenter,
    enabled: bool,
) {
    if let Some(f) = unsafe { ptr.as_mut() } {
        f.inner.set_multi_block_enabled(enabled);
    }
}

#[no_mangle]
pub unsafe extern "C" fn dm_lan_video_fragmenter_multi_block_enabled(
    ptr: *const DmLanVideoFragmenter,
) -> bool {
    unsafe { ptr.as_ref() }.is_some_and(|f| f.inner.multi_block_enabled())
}

#[no_mangle]
pub unsafe extern "C" fn dm_lan_video_fragmenter_max_udp_frame_bytes(
    ptr: *const DmLanVideoFragmenter,
) -> usize {
    unsafe { ptr.as_ref() }.map_or(0, |f| f.inner.max_udp_frame_bytes())
}

#[no_mangle]
pub unsafe extern "C" fn dm_lan_video_fragmenter_fragment_and_encrypt(
    ptr: *mut DmLanVideoFragmenter,
    annex_b_frame: DmSlice,
    frame_seq: u32,
    timestamp_us: u64,
    is_keyframe: bool,
    is_recovery_idr: bool,
    loss_ppm: u32,
    fec_mode: u8,
    out_meta: *mut DmLanFragmentMeta,
    ctx: *mut c_void,
    on_datagram: Option<unsafe extern "C" fn(*mut c_void, DmSlice)>,
) -> u8 {
    let Some(f) = (unsafe { ptr.as_mut() }) else {
        return LanFragmentStatus::InvalidArgument as u8;
    };
    let Ok(frame_bytes) = (unsafe { annex_b_frame.as_bytes() }) else {
        return LanFragmentStatus::InvalidArgument as u8;
    };
    let Some(mode) = lan_fec_mode_from_u8(fec_mode) else {
        return LanFragmentStatus::InvalidArgument as u8;
    };
    let res = f.inner.fragment_and_encrypt(
        frame_bytes,
        frame_seq,
        timestamp_us,
        is_keyframe,
        is_recovery_idr,
        loss_ppm,
        mode,
    );
    if let Some(o) = unsafe { out_meta.as_mut() } {
        *o = DmLanFragmentMeta {
            status: res.status as u8,
            pacing_interval_us: res.pacing_interval_us,
            data_shards: res.data_shards,
            parity_shards: res.parity_shards,
            total_data_shards: res.total_data_shards,
            total_parity_shards: res.total_parity_shards,
            block_count: res.block_count,
        };
    }
    if let Some(cb) = on_datagram {
        for dg in &res.datagrams {
            unsafe { cb(ctx, DmSlice::from_bytes(dg)) };
        }
    }
    res.status as u8
}

#[repr(C)]
#[derive(Debug, Clone, Copy)]
pub struct DmLanReassembledFrame {
    pub video_stream_id: u32,
    pub frame_seq: u32,
    pub timestamp_us: u64,
    pub is_keyframe: bool,
    pub is_recovery_idr: bool,
    pub recovered_by_fec: bool,
    pub payload: DmSlice,
}

#[repr(C)]
#[derive(Debug, Clone, Copy, Default)]
pub struct DmLanTransportStats {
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

impl From<LanTransportStats> for DmLanTransportStats {
    fn from(s: LanTransportStats) -> Self {
        Self {
            received_shards: s.received_shards,
            expected_shards: s.expected_shards,
            duplicate_shards: s.duplicate_shards,
            rejected_shards: s.rejected_shards,
            accepted_datagrams: s.accepted_datagrams,
            accepted_bytes: s.accepted_bytes,
            accepted_data_bytes: s.accepted_data_bytes,
            accepted_fec_bytes: s.accepted_fec_bytes,
            completed_frames: s.completed_frames,
            fast_path_frames: s.fast_path_frames,
            fec_recovered_frames: s.fec_recovered_frames,
            unrecoverable_frames: s.unrecoverable_frames,
            jitter_us: s.jitter_us,
        }
    }
}

pub struct DmLanVideoReassembler {
    inner: LanVideoReassembler,
}

#[no_mangle]
pub unsafe extern "C" fn dm_lan_video_reassembler_new(
    udp_video_key_32: *const u8,
    session_nonce: u32,
    video_stream_id: u32,
    key_epoch: u8,
) -> *mut DmLanVideoReassembler {
    if udp_video_key_32.is_null() {
        return ptr::null_mut();
    }
    let key: [u8; AEAD_KEY_SIZE] = unsafe { *(udp_video_key_32 as *const [u8; AEAD_KEY_SIZE]) };
    Box::into_raw(Box::new(DmLanVideoReassembler {
        inner: LanVideoReassembler::new(key, session_nonce, video_stream_id, key_epoch),
    }))
}

#[no_mangle]
pub unsafe extern "C" fn dm_lan_video_reassembler_free(ptr: *mut DmLanVideoReassembler) {
    if !ptr.is_null() {
        drop(unsafe { Box::from_raw(ptr) });
    }
}

#[no_mangle]
pub unsafe extern "C" fn dm_lan_video_reassembler_reset_stream(
    ptr: *mut DmLanVideoReassembler,
    video_stream_id: u32,
    key_epoch: u8,
) {
    if let Some(r) = unsafe { ptr.as_mut() } {
        r.inner.reset_stream(video_stream_id, key_epoch);
    }
}

#[no_mangle]
pub unsafe extern "C" fn dm_lan_video_reassembler_set_reorder_grace_us(
    ptr: *mut DmLanVideoReassembler,
    grace_us: u64,
) {
    if let Some(r) = unsafe { ptr.as_mut() } {
        r.inner.set_reorder_grace_us(grace_us);
    }
}

#[no_mangle]
pub unsafe extern "C" fn dm_lan_video_reassembler_reorder_grace_us(
    ptr: *const DmLanVideoReassembler,
) -> u64 {
    unsafe { ptr.as_ref() }.map_or(0, |r| r.inner.reorder_grace_us())
}

#[no_mangle]
pub unsafe extern "C" fn dm_lan_video_reassembler_note_tcp_frame(ptr: *mut DmLanVideoReassembler) {
    if let Some(r) = unsafe { ptr.as_mut() } {
        r.inner.note_tcp_frame();
    }
}

#[no_mangle]
pub unsafe extern "C" fn dm_lan_video_reassembler_feed_datagram(
    ptr: *mut DmLanVideoReassembler,
    datagram: DmSlice,
    now_us: u64,
    out_should_request_idr: *mut bool,
    out_used_fast_path: *mut bool,
    ctx: *mut c_void,
    on_frame: Option<unsafe extern "C" fn(*mut c_void, *const DmLanReassembledFrame, bool)>,
) -> u8 {
    let Some(r) = (unsafe { ptr.as_mut() }) else {
        return LanReassembleStatus::Dropped as u8;
    };
    let Ok(bytes) = (unsafe { datagram.as_bytes() }) else {
        return LanReassembleStatus::Dropped as u8;
    };
    let res = r.inner.feed_datagram(bytes, now_us);
    if let Some(o) = unsafe { out_should_request_idr.as_mut() } {
        *o = res.should_request_idr;
    }
    if let Some(o) = unsafe { out_used_fast_path.as_mut() } {
        *o = res.used_fast_path;
    }
    if let Some(cb) = on_frame {
        if let Some(ref f) = res.frame {
            let view = DmLanReassembledFrame {
                video_stream_id: f.video_stream_id,
                frame_seq: f.frame_seq,
                timestamp_us: f.timestamp_us,
                is_keyframe: f.is_keyframe,
                is_recovery_idr: f.is_recovery_idr,
                recovered_by_fec: f.recovered_by_fec,
                payload: DmSlice::from_bytes(&f.payload),
            };
            unsafe { cb(ctx, &view, false) };
        }
        for f in &res.extra_frames {
            let view = DmLanReassembledFrame {
                video_stream_id: f.video_stream_id,
                frame_seq: f.frame_seq,
                timestamp_us: f.timestamp_us,
                is_keyframe: f.is_keyframe,
                is_recovery_idr: f.is_recovery_idr,
                recovered_by_fec: f.recovered_by_fec,
                payload: DmSlice::from_bytes(&f.payload),
            };
            unsafe { cb(ctx, &view, true) };
        }
    }
    res.status as u8
}

#[no_mangle]
pub unsafe extern "C" fn dm_lan_video_reassembler_expire_stale_frames(
    ptr: *mut DmLanVideoReassembler,
    now_us: u64,
    target_frame_interval_us: u64,
) -> bool {
    unsafe { ptr.as_mut() }.is_some_and(|r| {
        r.inner
            .expire_stale_frames(now_us, target_frame_interval_us)
    })
}

#[no_mangle]
pub unsafe extern "C" fn dm_lan_video_reassembler_drain_ready_held_frames(
    ptr: *mut DmLanVideoReassembler,
    now_us: u64,
    out_should_request_idr: *mut bool,
    ctx: *mut c_void,
    on_frame: Option<unsafe extern "C" fn(*mut c_void, *const DmLanReassembledFrame)>,
) {
    let Some(r) = (unsafe { ptr.as_mut() }) else {
        return;
    };
    let mut should_idr = false;
    let frames = r.inner.drain_ready_held_frames(now_us, &mut should_idr);
    if let Some(o) = unsafe { out_should_request_idr.as_mut() } {
        *o = should_idr;
    }
    if let Some(cb) = on_frame {
        for f in &frames {
            let view = DmLanReassembledFrame {
                video_stream_id: f.video_stream_id,
                frame_seq: f.frame_seq,
                timestamp_us: f.timestamp_us,
                is_keyframe: f.is_keyframe,
                is_recovery_idr: f.is_recovery_idr,
                recovered_by_fec: f.recovered_by_fec,
                payload: DmSlice::from_bytes(&f.payload),
            };
            unsafe { cb(ctx, &view) };
        }
    }
}

#[no_mangle]
pub unsafe extern "C" fn dm_lan_video_reassembler_stats(
    ptr: *const DmLanVideoReassembler,
) -> DmLanTransportStats {
    unsafe { ptr.as_ref() }.map_or_else(DmLanTransportStats::default, |r| (*r.inner.stats()).into())
}

#[no_mangle]
pub unsafe extern "C" fn dm_lan_video_reassembler_has_window_samples(
    ptr: *const DmLanVideoReassembler,
) -> bool {
    unsafe { ptr.as_ref() }.is_some_and(|r| r.inner.has_window_samples())
}

#[no_mangle]
pub unsafe extern "C" fn dm_lan_video_reassembler_take_window_feedback(
    ptr: *mut DmLanVideoReassembler,
    rtt_us: u32,
    rx_bitrate_kbps: u32,
) -> DmLanTransportFeedbackMessage {
    unsafe { ptr.as_mut() }.map_or_else(DmLanTransportFeedbackMessage::default, |r| {
        r.inner.take_window_feedback(rtt_us, rx_bitrate_kbps).into()
    })
}

// LanAbrController
pub struct DmLanAbrController {
    inner: LanAbrController,
}

#[no_mangle]
pub extern "C" fn dm_lan_abr_new(
    initial_bitrate_kbps: u32,
    max_bitrate_kbps: u32,
    min_bitrate_kbps: u32,
) -> *mut DmLanAbrController {
    Box::into_raw(Box::new(DmLanAbrController {
        inner: LanAbrController::new(initial_bitrate_kbps, max_bitrate_kbps, min_bitrate_kbps),
    }))
}

#[no_mangle]
pub unsafe extern "C" fn dm_lan_abr_free(ptr: *mut DmLanAbrController) {
    if !ptr.is_null() {
        drop(unsafe { Box::from_raw(ptr) });
    }
}

#[no_mangle]
pub unsafe extern "C" fn dm_lan_abr_update(
    ptr: *mut DmLanAbrController,
    feedback: *const DmLanTransportFeedbackMessage,
) -> u32 {
    let (Some(a), Some(f)) = (unsafe { ptr.as_mut() }, unsafe { feedback.as_ref() }) else {
        return 0;
    };
    a.inner.update(&(*f).into())
}

#[no_mangle]
pub unsafe extern "C" fn dm_lan_abr_set_max_bitrate_kbps(
    ptr: *mut DmLanAbrController,
    max_bitrate_kbps: u32,
) {
    if let Some(a) = unsafe { ptr.as_mut() } {
        a.inner.set_max_bitrate_kbps(max_bitrate_kbps);
    }
}

#[no_mangle]
pub unsafe extern "C" fn dm_lan_abr_target_bitrate_kbps(ptr: *const DmLanAbrController) -> u32 {
    unsafe { ptr.as_ref() }.map_or(0, |a| a.inner.target_bitrate_kbps())
}

#[no_mangle]
pub unsafe extern "C" fn dm_lan_abr_min_bitrate_kbps(ptr: *const DmLanAbrController) -> u32 {
    unsafe { ptr.as_ref() }.map_or(0, |a| a.inner.min_bitrate_kbps())
}

#[no_mangle]
pub unsafe extern "C" fn dm_lan_abr_max_bitrate_kbps(ptr: *const DmLanAbrController) -> u32 {
    unsafe { ptr.as_ref() }.map_or(0, |a| a.inner.max_bitrate_kbps())
}

// LAN UDP Audio
#[repr(C)]
#[derive(Debug, Clone, Copy, Default)]
pub struct DmLanUdpAudioHeader {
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

impl From<LanUdpAudioHeader> for DmLanUdpAudioHeader {
    fn from(h: LanUdpAudioHeader) -> Self {
        Self {
            magic: h.magic,
            version: h.version,
            flags: h.flags,
            key_epoch: h.key_epoch,
            channels: h.channels,
            reserved: h.reserved,
            sample_rate_hz: h.sample_rate_hz,
            seq: h.seq,
            timestamp_us: h.timestamp_us,
            payload_bytes: h.payload_bytes,
            reserved2: h.reserved2,
        }
    }
}

impl From<DmLanUdpAudioHeader> for LanUdpAudioHeader {
    fn from(h: DmLanUdpAudioHeader) -> Self {
        Self {
            magic: h.magic,
            version: h.version,
            flags: h.flags,
            key_epoch: h.key_epoch,
            channels: h.channels,
            reserved: h.reserved,
            sample_rate_hz: h.sample_rate_hz,
            seq: h.seq,
            timestamp_us: h.timestamp_us,
            payload_bytes: h.payload_bytes,
            reserved2: h.reserved2,
        }
    }
}

#[no_mangle]
pub unsafe extern "C" fn dm_lan_audio_encode_header(
    header: *const DmLanUdpAudioHeader,
    out_28: *mut u8,
) -> bool {
    if header.is_null() || out_28.is_null() {
        return false;
    }
    let h: LanUdpAudioHeader = unsafe { (*header).into() };
    let bytes = encode_audio_datagram_header(&h);
    unsafe { ptr::copy_nonoverlapping(bytes.as_ptr(), out_28, K_LAN_UDP_AUDIO_HEADER_SIZE) };
    true
}

#[no_mangle]
pub unsafe extern "C" fn dm_lan_audio_decode_header(
    bytes: DmSlice,
    out: *mut DmLanUdpAudioHeader,
) -> bool {
    let (Ok(b), Some(o)) = (unsafe { bytes.as_bytes() }, unsafe { out.as_mut() }) else {
        return false;
    };
    match decode_audio_datagram_header(b) {
        Some(h) => {
            *o = h.into();
            true
        }
        None => false,
    }
}

#[no_mangle]
pub unsafe extern "C" fn dm_lan_audio_build_nonce(
    session_nonce: u32,
    key_epoch: u8,
    seq: u32,
    is_redundant: bool,
    out_12: *mut u8,
) -> bool {
    if out_12.is_null() {
        return false;
    }
    let n = build_audio_nonce(session_nonce, key_epoch, seq, is_redundant);
    unsafe { ptr::copy_nonoverlapping(n.as_ptr(), out_12, AEAD_NONCE_SIZE) };
    true
}

#[no_mangle]
pub unsafe extern "C" fn dm_lan_audio_is_datagram(datagram: DmSlice) -> bool {
    unsafe { datagram.as_bytes() }.is_ok_and(is_lan_udp_audio_datagram)
}

#[no_mangle]
pub unsafe extern "C" fn dm_lan_audio_encrypt_datagram(
    key_32: *const u8,
    session_nonce: u32,
    key_epoch: u8,
    seq: u32,
    is_redundant: bool,
    timestamp_us: u64,
    frame: *const DmAudioFrame,
    out_bytes: *mut DmOwnedBytes,
) -> bool {
    if key_32.is_null() || frame.is_null() || out_bytes.is_null() {
        return false;
    }
    let Ok(proto_frame) = (unsafe { (*frame).to_proto() }) else {
        return false;
    };
    let key: &[u8; AEAD_KEY_SIZE] = unsafe { &*(key_32 as *const [u8; AEAD_KEY_SIZE]) };
    match encrypt_lan_udp_audio_datagram(
        key,
        session_nonce,
        key_epoch,
        seq,
        is_redundant,
        timestamp_us,
        &proto_frame,
    ) {
        Some(dg) => {
            unsafe { *out_bytes = DmOwnedBytes::from_vec(dg) };
            true
        }
        None => false,
    }
}

#[repr(C)]
#[derive(Debug, Clone, Copy, Default)]
pub struct DmLanUdpAudioStats {
    pub accepted_datagrams: u64,
    pub rejected_datagrams: u64,
    pub emitted_frames: u64,
    pub duplicates_dropped: u64,
    pub recovered_frames: u64,
    pub timeout_flushes: u64,
}

impl From<LanUdpAudioStats> for DmLanUdpAudioStats {
    fn from(s: LanUdpAudioStats) -> Self {
        Self {
            accepted_datagrams: s.accepted_datagrams,
            rejected_datagrams: s.rejected_datagrams,
            emitted_frames: s.emitted_frames,
            duplicates_dropped: s.duplicates_dropped,
            recovered_frames: s.recovered_frames,
            timeout_flushes: s.timeout_flushes,
        }
    }
}

pub struct DmLanUdpAudioReceiver {
    inner: LanUdpAudioReceiver,
}

#[no_mangle]
pub unsafe extern "C" fn dm_lan_audio_receiver_new(
    udp_key_32: *const u8,
    session_nonce: u32,
    key_epoch: u8,
) -> *mut DmLanUdpAudioReceiver {
    if udp_key_32.is_null() {
        return ptr::null_mut();
    }
    let key: [u8; AEAD_KEY_SIZE] = unsafe { *(udp_key_32 as *const [u8; AEAD_KEY_SIZE]) };
    Box::into_raw(Box::new(DmLanUdpAudioReceiver {
        inner: LanUdpAudioReceiver::new(key, session_nonce, key_epoch),
    }))
}

#[no_mangle]
pub unsafe extern "C" fn dm_lan_audio_receiver_free(ptr: *mut DmLanUdpAudioReceiver) {
    if !ptr.is_null() {
        drop(unsafe { Box::from_raw(ptr) });
    }
}

#[no_mangle]
pub unsafe extern "C" fn dm_lan_audio_receiver_reset(
    ptr: *mut DmLanUdpAudioReceiver,
    key_epoch: u8,
) {
    if let Some(r) = unsafe { ptr.as_mut() } {
        r.inner.reset(key_epoch);
    }
}

fn emit_audio_frames(
    frames: &[deskmate_protocol::session::ReceivedAudioFrame],
    ctx: *mut c_void,
    cb: Option<unsafe extern "C" fn(*mut c_void, *const DmReceivedAudioFrame)>,
) {
    let Some(cb) = cb else { return };
    for item in frames {
        let view = DmReceivedAudioFrame {
            header: item.header,
            frame: DmAudioFrame {
                codec: item.frame.codec as u8,
                channels: item.frame.channels,
                flags: item.frame.flags,
                sample_rate_hz: item.frame.sample_rate_hz,
                data: DmSlice::from_bytes(&item.frame.data),
            },
        };
        unsafe { cb(ctx, &view) };
    }
}

#[no_mangle]
pub unsafe extern "C" fn dm_lan_audio_receiver_feed_datagram(
    ptr: *mut DmLanUdpAudioReceiver,
    datagram: DmSlice,
    now_ns: u64,
    ctx: *mut c_void,
    cb: Option<unsafe extern "C" fn(*mut c_void, *const DmReceivedAudioFrame)>,
) {
    let (Some(r), Ok(bytes)) = (unsafe { ptr.as_mut() }, unsafe { datagram.as_bytes() }) else {
        return;
    };
    let frames = r.inner.feed_datagram(bytes, now_ns);
    emit_audio_frames(&frames, ctx, cb);
}

#[no_mangle]
pub unsafe extern "C" fn dm_lan_audio_receiver_feed_decoded_frame(
    ptr: *mut DmLanUdpAudioReceiver,
    seq: u32,
    is_redundant: bool,
    header: *const deskmate_protocol::protocol::Header,
    frame: *const DmAudioFrame,
    now_ns: u64,
    ctx: *mut c_void,
    cb: Option<unsafe extern "C" fn(*mut c_void, *const DmReceivedAudioFrame)>,
) {
    let (Some(r), Some(h), Some(f)) = (
        unsafe { ptr.as_mut() },
        unsafe { header.as_ref() },
        unsafe { frame.as_ref() },
    ) else {
        return;
    };
    let Ok(proto_frame): Result<AudioFrame, _> = (unsafe { f.to_proto() }) else {
        return;
    };
    let rec = deskmate_protocol::session::ReceivedAudioFrame {
        header: *h,
        frame: proto_frame,
    };
    let frames = r.inner.feed_decoded_frame(seq, is_redundant, rec, now_ns);
    emit_audio_frames(&frames, ctx, cb);
}

#[no_mangle]
pub unsafe extern "C" fn dm_lan_audio_receiver_poll_timeout(
    ptr: *mut DmLanUdpAudioReceiver,
    now_ns: u64,
    ctx: *mut c_void,
    cb: Option<unsafe extern "C" fn(*mut c_void, *const DmReceivedAudioFrame)>,
) {
    let Some(r) = (unsafe { ptr.as_mut() }) else {
        return;
    };
    let frames = r.inner.poll_timeout(now_ns);
    emit_audio_frames(&frames, ctx, cb);
}

#[no_mangle]
pub unsafe extern "C" fn dm_lan_audio_receiver_stats(
    ptr: *const DmLanUdpAudioReceiver,
) -> DmLanUdpAudioStats {
    unsafe { ptr.as_ref() }.map_or_else(DmLanUdpAudioStats::default, |r| (*r.inner.stats()).into())
}

#[no_mangle]
pub unsafe extern "C" fn dm_lan_audio_receiver_key_epoch(ptr: *const DmLanUdpAudioReceiver) -> u8 {
    unsafe { ptr.as_ref() }.map_or(0, |r| r.inner.key_epoch())
}
