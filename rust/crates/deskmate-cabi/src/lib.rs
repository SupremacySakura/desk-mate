//! C-ABI static library exposing shared DeskMate protocol and transport logic
//! for macOS Host (Objective-C++), Windows Host (Win32 C++20), and cross-language
//! verification seams.
//!
//! # FFI Safety Contract
//! All `pub unsafe extern "C" fn` entrypoints follow the uniform contract
//! documented in `include/deskmate_cabi.h`: non-null pointers passed with
//! non-zero lengths must be valid for the duration of the call, opaque handles
//! must originate from their matching `*_new` constructor and not be used after
//! `*_free`, and borrowed callback slices are only valid during the callback.
#![allow(clippy::missing_safety_doc)]

pub mod ffi_util;
pub mod lan_ffi;
pub mod lan_service_ffi;
pub mod platform_ffi;
pub mod protocol_ffi;
pub mod session_ffi;

#[cfg(feature = "standalone-desktop")]
pub use deskmate_desktop_core as desktop_core;

use std::cmp::Ordering;
use std::hint::black_box;

use deskmate_protocol::lan_crypto::{
    aead_open, aead_open_in_place, aead_seal, aead_seal_in_place, Sha256, AEAD_KEY_SIZE,
    AEAD_NONCE_SIZE, AEAD_TAG_SIZE, SHA256_DIGEST_SIZE,
};
use deskmate_protocol::lan_fec::LanFecPolicy;
use deskmate_protocol::lan_policy::{is_cgnat_lan_ipv4, validate_lan_address, ValidatedLanAddress};
use deskmate_protocol::protocol::{fnv1a_32, is_valid_utf8, LanFecMode};
use deskmate_transport::lan_discovery::{
    build_udp_bind_packet, compute_subnet_broadcast_ipv4, is_usb_lan_ipv4,
    resolve_lan_connect_params, verify_udp_bind_packet, K_LAN_UDP_BIND_PACKET_SIZE,
};
use deskmate_transport::update_semver::{compare_semver, parse_semver};

/// Helper to safely borrow a caller-provided UTF-8 byte slice.
unsafe fn borrow_utf8<'a>(ptr: *const u8, len: usize) -> Option<&'a str> {
    if len == 0 {
        return Some("");
    }
    if ptr.is_null() || len > isize::MAX as usize {
        return None;
    }
    let bytes = unsafe { std::slice::from_raw_parts(ptr, len) };
    std::str::from_utf8(bytes).ok()
}

/// Returns the wire protocol version compiled into `deskmate-cabi`.
#[no_mangle]
pub extern "C" fn dm_cabi_protocol_version() -> u16 {
    deskmate_transport::transport_protocol_version()
}

/// Returns the v1 wire protocol function table used when `DESKMATE_RUST_WIRE_PROTOCOL` is enabled.
#[no_mangle]
pub extern "C" fn dm_wire_v1() -> *const deskmate_protocol::wire_abi::WireApi {
    &deskmate_protocol::wire_abi::WIRE_API
}

/// Converts an access unit using caller-owned buffers.
///
/// # Safety
/// With nonempty input and sufficient capacity, non-null pointers must be
/// valid for reading and writing respectively for `source_len` bytes.
#[no_mangle]
pub unsafe extern "C" fn dm_cabi_to_annex_b(
    source: *const u8,
    source_len: usize,
    destination: *mut u8,
    destination_capacity: usize,
) -> bool {
    if source_len == 0 {
        return true;
    }
    if source_len > isize::MAX as usize
        || source_len > destination_capacity
        || source.is_null()
        || destination.is_null()
    {
        return false;
    }
    let converted = {
        let input = unsafe { std::slice::from_raw_parts(source, source_len) };
        deskmate_transport::annex_b::to_annex_b(input, false)
    };
    if converted.len() != source_len {
        return false;
    }
    unsafe { std::ptr::copy_nonoverlapping(converted.as_ptr(), destination, source_len) };
    true
}

/// Validates a private-LAN IP literal without invoking DNS.
/// Returns `LanPolicyError as u8` (`0` = Ok, `1` = InvalidAddress, `2` = PublicAddressForbidden).
///
/// # Safety
/// `ip` must be readable for `ip_len` bytes if `ip_len > 0`. `out_is_loopback` may be null.
#[no_mangle]
pub unsafe extern "C" fn dm_cabi_validate_lan_address(
    ip: *const u8,
    ip_len: usize,
    allow_loopback: bool,
    out_is_loopback: *mut bool,
) -> u8 {
    let Some(ip_str) = (unsafe { borrow_utf8(ip, ip_len) }) else {
        return deskmate_protocol::lan_policy::LanPolicyError::InvalidAddress as u8;
    };
    let mut validated = ValidatedLanAddress::default();
    let err = validate_lan_address(ip_str, allow_loopback, Some(&mut validated));
    if !out_is_loopback.is_null() {
        unsafe { *out_is_loopback = validated.is_loopback };
    }
    err as u8
}

/// Returns true iff `ip` is in RFC 6598 CGNAT / Tailscale mesh range (`100.64.0.0/10`).
///
/// # Safety
/// `ip` must be readable for `ip_len` bytes if `ip_len > 0`.
#[no_mangle]
pub unsafe extern "C" fn dm_cabi_is_cgnat_lan_ipv4(ip: *const u8, ip_len: usize) -> bool {
    let Some(ip_str) = (unsafe { borrow_utf8(ip, ip_len) }) else {
        return false;
    };
    is_cgnat_lan_ipv4(ip_str)
}

/// Returns true iff `ip` belongs to the DeskMate USB RNDIS/CDC-ECM or Android USB tethering subnet.
///
/// # Safety
/// `ip` must be readable for `ip_len` bytes if `ip_len > 0`.
#[no_mangle]
pub unsafe extern "C" fn dm_cabi_is_usb_lan_ipv4(ip: *const u8, ip_len: usize) -> bool {
    let Some(ip_str) = (unsafe { borrow_utf8(ip, ip_len) }) else {
        return false;
    };
    is_usb_lan_ipv4(ip_str)
}

/// Computes the directed IPv4 subnet broadcast address into `out_buf`.
///
/// # Safety
/// Pointer parameters must be valid for their respective lengths.
#[no_mangle]
pub unsafe extern "C" fn dm_cabi_compute_subnet_broadcast_ipv4(
    ipv4: *const u8,
    ipv4_len: usize,
    mask: *const u8,
    mask_len: usize,
    out_buf: *mut u8,
    out_capacity: usize,
    out_len: *mut usize,
) -> bool {
    let (Some(ip_str), Some(mask_str)) = (unsafe { borrow_utf8(ipv4, ipv4_len) }, unsafe {
        borrow_utf8(mask, mask_len)
    }) else {
        return false;
    };
    let Some(bcast) = compute_subnet_broadcast_ipv4(ip_str, mask_str) else {
        return false;
    };
    let bytes = bcast.as_bytes();
    if out_buf.is_null() || out_len.is_null() || bytes.len() > out_capacity {
        return false;
    }
    unsafe {
        std::ptr::copy_nonoverlapping(bytes.as_ptr(), out_buf, bytes.len());
        *out_len = bytes.len();
    }
    true
}

/// Resolves LAN TCP connect timeout and UDP max shard payload (adapting defaults for CGNAT/Tailscale).
///
/// # Safety
/// `ip` must be readable for `ip_len` bytes; `out_timeout_ms` and `out_max_shard_payload` must be non-null.
#[no_mangle]
pub unsafe extern "C" fn dm_cabi_resolve_lan_connect_params(
    ip: *const u8,
    ip_len: usize,
    requested_timeout_ms: i32,
    requested_max_shard_payload: u16,
    out_timeout_ms: *mut i32,
    out_max_shard_payload: *mut u16,
) -> bool {
    if out_timeout_ms.is_null() || out_max_shard_payload.is_null() {
        return false;
    }
    let Some(ip_str) = (unsafe { borrow_utf8(ip, ip_len) }) else {
        return false;
    };
    let resolved =
        resolve_lan_connect_params(ip_str, requested_timeout_ms, requested_max_shard_payload);
    unsafe {
        *out_timeout_ms = resolved.connect_timeout_ms;
        *out_max_shard_payload = resolved.max_shard_payload;
    }
    true
}

/// Computes SHA-256 digest of `data[..len]` into `out_digest[32]`.
///
/// # Safety
/// `out_digest` must point to 32 writable bytes; `data` must be readable for `len` bytes if `len > 0`.
#[no_mangle]
pub unsafe extern "C" fn dm_cabi_sha256(data: *const u8, len: usize, out_digest: *mut u8) -> bool {
    if out_digest.is_null() || (len > 0 && (data.is_null() || len > isize::MAX as usize)) {
        return false;
    }
    let input = if len == 0 {
        &[][..]
    } else {
        unsafe { std::slice::from_raw_parts(data, len) }
    };
    let mut hasher = Sha256::new();
    hasher.update(input);
    let digest = hasher.finalize();
    unsafe { std::ptr::copy_nonoverlapping(digest.as_ptr(), out_digest, SHA256_DIGEST_SIZE) };
    true
}

/// ChaCha20-Poly1305 AEAD seal.
///
/// # Safety
/// `key` (32B), `nonce` (12B), `tag_out` (16B) must be non-null; `aad`, `plaintext`, `ciphertext_out`
/// must be valid for their respective lengths when non-zero.
#[no_mangle]
pub unsafe extern "C" fn dm_cabi_aead_seal(
    key: *const u8,
    nonce: *const u8,
    aad: *const u8,
    aad_len: usize,
    plaintext: *const u8,
    plaintext_len: usize,
    ciphertext_out: *mut u8,
    tag_out: *mut u8,
) -> bool {
    if key.is_null()
        || nonce.is_null()
        || tag_out.is_null()
        || (aad_len > 0 && (aad.is_null() || aad_len > isize::MAX as usize))
        || (plaintext_len > 0
            && (plaintext.is_null()
                || ciphertext_out.is_null()
                || plaintext_len > isize::MAX as usize))
    {
        return false;
    }
    if plaintext_len > 0
        && (ffi_util::byte_ranges_overlap(aad, aad_len, ciphertext_out as *const u8, plaintext_len)
            || (!std::ptr::eq(plaintext, ciphertext_out)
                && ffi_util::byte_ranges_overlap(
                    plaintext,
                    plaintext_len,
                    ciphertext_out as *const u8,
                    plaintext_len,
                )))
    {
        return false;
    }
    let key_arr: &[u8; AEAD_KEY_SIZE] = unsafe { &*(key as *const [u8; AEAD_KEY_SIZE]) };
    let nonce_arr: &[u8; AEAD_NONCE_SIZE] = unsafe { &*(nonce as *const [u8; AEAD_NONCE_SIZE]) };
    let aad_slice = if aad_len == 0 {
        &[][..]
    } else {
        unsafe { std::slice::from_raw_parts(aad, aad_len) }
    };
    let tag_arr: &mut [u8; AEAD_TAG_SIZE] = unsafe { &mut *(tag_out as *mut [u8; AEAD_TAG_SIZE]) };
    if plaintext_len == 0 {
        aead_seal(key_arr, nonce_arr, aad_slice, &[], &mut [], tag_arr);
    } else if std::ptr::eq(plaintext, ciphertext_out) {
        let buf = unsafe { std::slice::from_raw_parts_mut(ciphertext_out, plaintext_len) };
        aead_seal_in_place(key_arr, nonce_arr, aad_slice, buf, tag_arr);
    } else {
        let pt_slice = unsafe { std::slice::from_raw_parts(plaintext, plaintext_len) };
        let ct_slice = unsafe { std::slice::from_raw_parts_mut(ciphertext_out, plaintext_len) };
        aead_seal(key_arr, nonce_arr, aad_slice, pt_slice, ct_slice, tag_arr);
    }
    true
}

/// ChaCha20-Poly1305 AEAD open (returns false if authentication tag fails).
///
/// # Safety
/// `key` (32B), `nonce` (12B), `tag` (16B) must be non-null; `aad`, `ciphertext`, `plaintext_out`
/// must be valid for their respective lengths when non-zero.
#[no_mangle]
pub unsafe extern "C" fn dm_cabi_aead_open(
    key: *const u8,
    nonce: *const u8,
    aad: *const u8,
    aad_len: usize,
    ciphertext: *const u8,
    ciphertext_len: usize,
    tag: *const u8,
    plaintext_out: *mut u8,
) -> bool {
    if key.is_null()
        || nonce.is_null()
        || tag.is_null()
        || (aad_len > 0 && (aad.is_null() || aad_len > isize::MAX as usize))
        || (ciphertext_len > 0
            && (ciphertext.is_null()
                || plaintext_out.is_null()
                || ciphertext_len > isize::MAX as usize))
    {
        return false;
    }
    if ciphertext_len > 0
        && (ffi_util::byte_ranges_overlap(aad, aad_len, plaintext_out as *const u8, ciphertext_len)
            || (!std::ptr::eq(ciphertext, plaintext_out)
                && ffi_util::byte_ranges_overlap(
                    ciphertext,
                    ciphertext_len,
                    plaintext_out as *const u8,
                    ciphertext_len,
                )))
    {
        return false;
    }
    let key_arr: &[u8; AEAD_KEY_SIZE] = unsafe { &*(key as *const [u8; AEAD_KEY_SIZE]) };
    let nonce_arr: &[u8; AEAD_NONCE_SIZE] = unsafe { &*(nonce as *const [u8; AEAD_NONCE_SIZE]) };
    let tag_arr: &[u8; AEAD_TAG_SIZE] = unsafe { &*(tag as *const [u8; AEAD_TAG_SIZE]) };
    let aad_slice = if aad_len == 0 {
        &[][..]
    } else {
        unsafe { std::slice::from_raw_parts(aad, aad_len) }
    };
    if ciphertext_len == 0 {
        aead_open(key_arr, nonce_arr, aad_slice, &[], tag_arr, &mut [])
    } else if std::ptr::eq(ciphertext, plaintext_out) {
        let buf = unsafe { std::slice::from_raw_parts_mut(plaintext_out, ciphertext_len) };
        aead_open_in_place(key_arr, nonce_arr, aad_slice, buf, tag_arr)
    } else {
        let ct_slice = unsafe { std::slice::from_raw_parts(ciphertext, ciphertext_len) };
        let pt_slice = unsafe { std::slice::from_raw_parts_mut(plaintext_out, ciphertext_len) };
        aead_open(key_arr, nonce_arr, aad_slice, ct_slice, tag_arr, pt_slice)
    }
}

/// Builds a 24-byte authenticated `DMBD` UDP bind packet.
///
/// # Safety
/// `udp_video_key` must point to 32 readable bytes; `out_packet` must point to 24 writable bytes.
#[no_mangle]
pub unsafe extern "C" fn dm_cabi_build_udp_bind_packet(
    udp_video_key: *const u8,
    session_nonce: u32,
    out_packet: *mut u8,
) -> bool {
    if udp_video_key.is_null() || out_packet.is_null() {
        return false;
    }
    let key_arr: &[u8; AEAD_KEY_SIZE] = unsafe { &*(udp_video_key as *const [u8; AEAD_KEY_SIZE]) };
    let pkt = build_udp_bind_packet(key_arr, session_nonce);
    unsafe { std::ptr::copy_nonoverlapping(pkt.as_ptr(), out_packet, K_LAN_UDP_BIND_PACKET_SIZE) };
    true
}

/// Verifies a 24-byte authenticated `DMBD` UDP bind packet in constant time.
///
/// # Safety
/// `udp_video_key` must point to 32 readable bytes; `datagram` must be readable for `datagram_len` bytes.
#[no_mangle]
pub unsafe extern "C" fn dm_cabi_verify_udp_bind_packet(
    udp_video_key: *const u8,
    session_nonce: u32,
    datagram: *const u8,
    datagram_len: usize,
) -> bool {
    if udp_video_key.is_null() || datagram.is_null() || datagram_len > isize::MAX as usize {
        return false;
    }
    let key_arr: &[u8; AEAD_KEY_SIZE] = unsafe { &*(udp_video_key as *const [u8; AEAD_KEY_SIZE]) };
    let bytes = unsafe { std::slice::from_raw_parts(datagram, datagram_len) };
    verify_udp_bind_packet(key_arr, session_nonce, bytes)
}

/// Selects the number of RS FEC parity shards using the adaptive DeskMate FEC policy.
#[no_mangle]
pub extern "C" fn dm_cabi_select_lan_fec_parity_shards(
    data_shards: u16,
    is_keyframe: bool,
    loss_permille: u16,
) -> u8 {
    LanFecPolicy::compute_parity_shards(
        data_shards.min(u16::from(u8::MAX)) as u8,
        is_keyframe,
        u32::from(loss_permille) * 1000,
        LanFecMode::Auto,
    )
}

/// Computes the 32-bit FNV-1a clipboard hash used for echo suppression.
///
/// # Safety
/// `data` must be readable for `len` bytes if `len > 0`.
#[no_mangle]
pub unsafe extern "C" fn dm_cabi_clipboard_hash_fnv1a(data: *const u8, len: usize) -> u32 {
    if len == 0 {
        return fnv1a_32(&[]);
    }
    if data.is_null() || len > isize::MAX as usize {
        return 0;
    }
    let bytes = unsafe { std::slice::from_raw_parts(data, len) };
    fnv1a_32(bytes)
}

/// Validates whether `data[..len]` is strictly valid UTF-8.
///
/// # Safety
/// `data` must be readable for `len` bytes if `len > 0`.
#[no_mangle]
pub unsafe extern "C" fn dm_cabi_is_valid_utf8(data: *const u8, len: usize) -> bool {
    if len == 0 {
        return true;
    }
    if data.is_null() || len > isize::MAX as usize {
        return false;
    }
    let bytes = unsafe { std::slice::from_raw_parts(data, len) };
    is_valid_utf8(bytes)
}

/// Compares two DeskMate SemVer strings.
/// Returns `-1` (lhs < rhs), `0` (lhs == rhs), `1` (lhs > rhs), or `-2` if either fails to parse.
///
/// # Safety
/// `lhs` and `rhs` must be readable for `lhs_len` and `rhs_len` bytes respectively.
#[no_mangle]
pub unsafe extern "C" fn dm_cabi_compare_semver(
    lhs: *const u8,
    lhs_len: usize,
    rhs: *const u8,
    rhs_len: usize,
) -> i32 {
    let (Some(a_str), Some(b_str)) = (unsafe { borrow_utf8(lhs, lhs_len) }, unsafe {
        borrow_utf8(rhs, rhs_len)
    }) else {
        return -2;
    };
    let (Some(a), Some(b)) = (parse_semver(a_str), parse_semver(b_str)) else {
        return -2;
    };
    match compare_semver(&a, &b) {
        Ordering::Less => -1,
        Ordering::Equal => 0,
        Ordering::Greater => 1,
    }
}

/// Forces the linker to retain every `dm_*` C-ABI symbol when `deskmate-cabi`
/// is linked as an `rlib` into the GPUI desktop binary alongside C++ shims.
pub fn anchor_all_cabi_symbols() {
    let syms: &[usize] = &[
        dm_cabi_protocol_version as *const () as usize,
        dm_wire_v1 as *const () as usize,
        dm_cabi_to_annex_b as *const () as usize,
        dm_cabi_validate_lan_address as *const () as usize,
        dm_cabi_is_cgnat_lan_ipv4 as *const () as usize,
        dm_cabi_is_usb_lan_ipv4 as *const () as usize,
        dm_cabi_compute_subnet_broadcast_ipv4 as *const () as usize,
        dm_cabi_resolve_lan_connect_params as *const () as usize,
        dm_cabi_sha256 as *const () as usize,
        dm_cabi_aead_seal as *const () as usize,
        dm_cabi_aead_open as *const () as usize,
        dm_cabi_build_udp_bind_packet as *const () as usize,
        dm_cabi_verify_udp_bind_packet as *const () as usize,
        dm_cabi_select_lan_fec_parity_shards as *const () as usize,
        dm_cabi_clipboard_hash_fnv1a as *const () as usize,
        dm_cabi_is_valid_utf8 as *const () as usize,
        dm_cabi_compare_semver as *const () as usize,
        ffi_util::dm_cabi_bytes_free as *const () as usize,
        // protocol_ffi
        protocol_ffi::dm_proto_encode_header as *const () as usize,
        protocol_ffi::dm_proto_decode_header as *const () as usize,
        protocol_ffi::dm_proto_encode_packet as *const () as usize,
        protocol_ffi::dm_proto_encode_video_fragments as *const () as usize,
        protocol_ffi::dm_proto_encode_control_payload as *const () as usize,
        protocol_ffi::dm_proto_decode_control_payload as *const () as usize,
        protocol_ffi::dm_proto_is_supported_message_type as *const () as usize,
        protocol_ffi::dm_proto_is_session_level_message as *const () as usize,
        protocol_ffi::dm_proto_validate_header_structure as *const () as usize,
        protocol_ffi::dm_proto_encode_input_payload as *const () as usize,
        protocol_ffi::dm_proto_decode_input_payload as *const () as usize,
        protocol_ffi::dm_proto_is_pen_input_payload as *const () as usize,
        protocol_ffi::dm_proto_encode_pen_input_payload as *const () as usize,
        protocol_ffi::dm_proto_decode_pen_input_payload as *const () as usize,
        protocol_ffi::dm_proto_encode_audio_payload as *const () as usize,
        protocol_ffi::dm_proto_decode_audio_payload as *const () as usize,
        protocol_ffi::dm_proto_encode_set_work_mode as *const () as usize,
        protocol_ffi::dm_proto_decode_set_work_mode as *const () as usize,
        protocol_ffi::dm_proto_encode_stream_quality as *const () as usize,
        protocol_ffi::dm_proto_decode_stream_quality as *const () as usize,
        protocol_ffi::dm_proto_encode_tablet_target_info as *const () as usize,
        protocol_ffi::dm_proto_decode_tablet_target_info as *const () as usize,
        protocol_ffi::dm_proto_encode_color_profile as *const () as usize,
        protocol_ffi::dm_proto_decode_color_profile as *const () as usize,
        protocol_ffi::dm_proto_encode_mic_control as *const () as usize,
        protocol_ffi::dm_proto_decode_mic_control as *const () as usize,
        protocol_ffi::dm_proto_encode_lan_video_config as *const () as usize,
        protocol_ffi::dm_proto_decode_lan_video_config as *const () as usize,
        protocol_ffi::dm_proto_encode_lan_transport_feedback as *const () as usize,
        protocol_ffi::dm_proto_decode_lan_transport_feedback as *const () as usize,
        protocol_ffi::dm_proto_encode_text_input as *const () as usize,
        protocol_ffi::dm_proto_decode_text_input as *const () as usize,
        protocol_ffi::dm_proto_encode_session_readiness as *const () as usize,
        protocol_ffi::dm_proto_decode_session_readiness as *const () as usize,
        protocol_ffi::dm_proto_encode_input_share_control as *const () as usize,
        protocol_ffi::dm_proto_decode_input_share_control as *const () as usize,
        protocol_ffi::dm_proto_stream_quality_preset_name as *const () as usize,
        protocol_ffi::dm_proto_color_profile_mode_name as *const () as usize,
        protocol_ffi::dm_proto_dynamic_range_mode_name as *const () as usize,
        protocol_ffi::dm_proto_mic_control_command_name as *const () as usize,
        protocol_ffi::dm_proto_lan_fec_mode_name as *const () as usize,
        protocol_ffi::dm_proto_readiness_stage_name as *const () as usize,
        protocol_ffi::dm_proto_input_share_action_name as *const () as usize,
        protocol_ffi::dm_proto_work_mode_name as *const () as usize,
        protocol_ffi::dm_proto_host_os_name as *const () as usize,
        protocol_ffi::dm_proto_trackpad_backend_name as *const () as usize,
        protocol_ffi::dm_proto_session_failure_name as *const () as usize,
        protocol_ffi::dm_proto_session_state_name as *const () as usize,
        protocol_ffi::dm_proto_should_restart_session_on_same_link as *const () as usize,
        protocol_ffi::dm_proto_decode_refresh_hz as *const () as usize,
        protocol_ffi::dm_proto_encode_refresh_hz as *const () as usize,
        protocol_ffi::dm_proto_format_refresh_hz as *const () as usize,
        protocol_ffi::dm_proto_encode_capabilities as *const () as usize,
        protocol_ffi::dm_proto_decode_capabilities as *const () as usize,
        protocol_ffi::dm_proto_encode_stream_profile as *const () as usize,
        protocol_ffi::dm_proto_decode_stream_profile as *const () as usize,
        protocol_ffi::dm_proto_encode_stream_prepare_body as *const () as usize,
        protocol_ffi::dm_proto_decode_stream_prepare_body as *const () as usize,
        protocol_ffi::dm_proto_encode_recovery_id as *const () as usize,
        protocol_ffi::dm_proto_decode_recovery_id as *const () as usize,
        protocol_ffi::dm_proto_encode_clipboard_sync_chunk as *const () as usize,
        protocol_ffi::dm_proto_decode_clipboard_sync_chunk as *const () as usize,
        protocol_ffi::dm_proto_split_clipboard_text as *const () as usize,
        protocol_ffi::dm_proto_make_clipboard_ack_chunk as *const () as usize,
        protocol_ffi::dm_clipboard_reassembler_new as *const () as usize,
        protocol_ffi::dm_clipboard_reassembler_free as *const () as usize,
        protocol_ffi::dm_clipboard_reassembler_reset as *const () as usize,
        protocol_ffi::dm_clipboard_reassembler_feed as *const () as usize,
        protocol_ffi::dm_clipboard_reassembler_feed_encoded as *const () as usize,
        protocol_ffi::dm_proto_encode_clock_message as *const () as usize,
        protocol_ffi::dm_proto_decode_clock_message as *const () as usize,
        protocol_ffi::dm_clock_sync_estimator_new as *const () as usize,
        protocol_ffi::dm_clock_sync_estimator_free as *const () as usize,
        protocol_ffi::dm_clock_sync_estimator_observe as *const () as usize,
        protocol_ffi::dm_clock_sync_estimator_estimate as *const () as usize,
        protocol_ffi::dm_proto_encode_touch_bar_subscribe as *const () as usize,
        protocol_ffi::dm_proto_decode_touch_bar_subscribe as *const () as usize,
        protocol_ffi::dm_proto_encode_touch_bar_system_state as *const () as usize,
        protocol_ffi::dm_proto_decode_touch_bar_system_state as *const () as usize,
        protocol_ffi::dm_proto_encode_touch_bar_media_state as *const () as usize,
        protocol_ffi::dm_proto_decode_touch_bar_media_state as *const () as usize,
        protocol_ffi::dm_proto_encode_touch_bar_lyric_state as *const () as usize,
        protocol_ffi::dm_proto_decode_touch_bar_lyric_state as *const () as usize,
        protocol_ffi::dm_proto_encode_touch_bar_media_art as *const () as usize,
        protocol_ffi::dm_proto_decode_touch_bar_media_art as *const () as usize,
        protocol_ffi::dm_proto_encode_touch_bar_spectrum as *const () as usize,
        protocol_ffi::dm_proto_decode_touch_bar_spectrum as *const () as usize,
        protocol_ffi::dm_proto_encode_touch_bar_action as *const () as usize,
        protocol_ffi::dm_proto_decode_touch_bar_action as *const () as usize,
        protocol_ffi::dm_proto_encode_touch_bar_app_list as *const () as usize,
        protocol_ffi::dm_proto_decode_touch_bar_app_list as *const () as usize,
        // session_ffi
        session_ffi::dm_surface_owner_new as *const () as usize,
        session_ffi::dm_surface_owner_free as *const () as usize,
        session_ffi::dm_surface_owner_attach as *const () as usize,
        session_ffi::dm_surface_owner_invalidate as *const () as usize,
        session_ffi::dm_surface_owner_available as *const () as usize,
        session_ffi::dm_surface_owner_generation as *const () as usize,
        session_ffi::dm_surface_owner_reference_count as *const () as usize,
        session_ffi::dm_surface_owner_can_render as *const () as usize,
        session_ffi::dm_surface_owner_acquire as *const () as usize,
        session_ffi::dm_surface_lease_free as *const () as usize,
        session_ffi::dm_surface_lease_release as *const () as usize,
        session_ffi::dm_surface_lease_holds_reference as *const () as usize,
        session_ffi::dm_surface_lease_can_render as *const () as usize,
        session_ffi::dm_surface_lease_generation as *const () as usize,
        session_ffi::dm_host_session_new as *const () as usize,
        session_ffi::dm_host_session_free as *const () as usize,
        session_ffi::dm_host_session_start as *const () as usize,
        session_ffi::dm_host_session_pump as *const () as usize,
        session_ffi::dm_host_session_state as *const () as usize,
        session_ffi::dm_host_session_is_terminal as *const () as usize,
        session_ffi::dm_host_session_failure as *const () as usize,
        session_ffi::dm_host_session_failure_detail as *const () as usize,
        session_ffi::dm_host_session_session_nonce as *const () as usize,
        session_ffi::dm_host_session_negotiated_stream as *const () as usize,
        session_ffi::dm_host_session_active_video_stream as *const () as usize,
        session_ffi::dm_host_session_peer_capabilities as *const () as usize,
        session_ffi::dm_host_session_peer_platform as *const () as usize,
        session_ffi::dm_host_session_pending_idr_request as *const () as usize,
        session_ffi::dm_host_session_acknowledge_external_recovery_idr as *const () as usize,
        session_ffi::dm_host_session_last_recovery_completion as *const () as usize,
        session_ffi::dm_host_session_recovery_stats as *const () as usize,
        session_ffi::dm_host_session_output_stats as *const () as usize,
        session_ffi::dm_host_session_pending_recovery_count as *const () as usize,
        session_ffi::dm_host_session_recovery_records as *const () as usize,
        session_ffi::dm_host_session_has_pending_output as *const () as usize,
        session_ffi::dm_host_session_pending_video_bytes as *const () as usize,
        session_ffi::dm_host_session_capture_encoding_intent as *const () as usize,
        session_ffi::dm_host_session_input_injection_intent as *const () as usize,
        session_ffi::dm_host_session_pause_acknowledged as *const () as usize,
        session_ffi::dm_host_session_extended_display_present as *const () as usize,
        session_ffi::dm_host_session_work_mode as *const () as usize,
        session_ffi::dm_host_session_set_mirror_available as *const () as usize,
        session_ffi::dm_host_session_mirror_available as *const () as usize,
        session_ffi::dm_host_session_set_input_share_available as *const () as usize,
        session_ffi::dm_host_session_input_share_available as *const () as usize,
        session_ffi::dm_host_session_set_work_mode as *const () as usize,
        session_ffi::dm_host_session_stream_quality as *const () as usize,
        session_ffi::dm_host_session_stream_quality_revision as *const () as usize,
        session_ffi::dm_host_session_set_host_capabilities as *const () as usize,
        session_ffi::dm_host_session_video_state as *const () as usize,
        session_ffi::dm_host_session_input_state as *const () as usize,
        session_ffi::dm_host_session_handle_host_event as *const () as usize,
        session_ffi::dm_host_session_request_disconnect as *const () as usize,
        session_ffi::dm_host_session_request_stop as *const () as usize,
        session_ffi::dm_host_session_complete_stop as *const () as usize,
        session_ffi::dm_host_session_stop as *const () as usize,
        session_ffi::dm_host_session_pause as *const () as usize,
        session_ffi::dm_host_session_resume as *const () as usize,
        session_ffi::dm_host_session_reconfigure as *const () as usize,
        session_ffi::dm_host_session_cancel_pending_reconfiguration as *const () as usize,
        session_ffi::dm_host_session_request_clock_sync as *const () as usize,
        session_ffi::dm_host_session_reconfiguration as *const () as usize,
        session_ffi::dm_host_session_clock_estimate as *const () as usize,
        session_ffi::dm_host_session_send_video_frame as *const () as usize,
        session_ffi::dm_host_session_send_audio_frame as *const () as usize,
        session_ffi::dm_host_session_take_uplink_audio_frames as *const () as usize,
        session_ffi::dm_host_session_take_input_events as *const () as usize,
        session_ffi::dm_host_session_take_pen_input_events as *const () as usize,
        session_ffi::dm_host_session_take_text_input_messages as *const () as usize,
        session_ffi::dm_host_session_take_ordered_input_and_text as *const () as usize,
        session_ffi::dm_host_session_text_input_messages_dropped as *const () as usize,
        session_ffi::dm_host_session_send_tablet_target_info as *const () as usize,
        session_ffi::dm_host_session_tablet_target_info as *const () as usize,
        session_ffi::dm_host_session_send_touch_bar_message as *const () as usize,
        session_ffi::dm_host_session_take_touch_bar_messages as *const () as usize,
        session_ffi::dm_host_session_peer_supports_clipboard_sync as *const () as usize,
        session_ffi::dm_host_session_clipboard_sync_negotiated as *const () as usize,
        session_ffi::dm_host_session_send_clipboard_text as *const () as usize,
        session_ffi::dm_host_session_take_clipboard_texts as *const () as usize,
        session_ffi::dm_host_session_send_color_profile as *const () as usize,
        session_ffi::dm_host_session_take_color_profile_messages as *const () as usize,
        session_ffi::dm_host_session_color_profile as *const () as usize,
        session_ffi::dm_host_session_color_profile_revision as *const () as usize,
        session_ffi::dm_host_session_send_mic_control as *const () as usize,
        session_ffi::dm_host_session_take_mic_control_messages as *const () as usize,
        session_ffi::dm_host_session_send_lan_video_config as *const () as usize,
        session_ffi::dm_host_session_take_lan_video_config_messages as *const () as usize,
        session_ffi::dm_host_session_lan_video_config as *const () as usize,
        session_ffi::dm_host_session_lan_video_config_revision as *const () as usize,
        session_ffi::dm_host_session_send_lan_transport_feedback as *const () as usize,
        session_ffi::dm_host_session_take_lan_transport_feedback_messages as *const () as usize,
        session_ffi::dm_host_session_last_lan_transport_feedback as *const () as usize,
        session_ffi::dm_host_session_peer_supports_readiness_feedback as *const () as usize,
        session_ffi::dm_host_session_readiness_feedback_negotiated as *const () as usize,
        session_ffi::dm_host_session_peer_supports_input_share as *const () as usize,
        session_ffi::dm_host_session_input_share_negotiated as *const () as usize,
        session_ffi::dm_host_session_send_session_readiness as *const () as usize,
        session_ffi::dm_host_session_take_session_readiness_messages as *const () as usize,
        session_ffi::dm_host_session_send_input_share_control as *const () as usize,
        session_ffi::dm_host_session_take_input_share_control_messages as *const () as usize,
        session_ffi::dm_device_session_new as *const () as usize,
        session_ffi::dm_device_session_free as *const () as usize,
        session_ffi::dm_device_session_start as *const () as usize,
        session_ffi::dm_device_session_pump as *const () as usize,
        session_ffi::dm_device_session_state as *const () as usize,
        session_ffi::dm_device_session_is_terminal as *const () as usize,
        session_ffi::dm_device_session_failure as *const () as usize,
        session_ffi::dm_device_session_failure_detail as *const () as usize,
        session_ffi::dm_device_session_session_nonce as *const () as usize,
        session_ffi::dm_device_session_video_stream_id as *const () as usize,
        session_ffi::dm_device_session_negotiated_stream as *const () as usize,
        session_ffi::dm_device_session_reconfiguration as *const () as usize,
        session_ffi::dm_device_session_attach_surface as *const () as usize,
        session_ffi::dm_device_session_invalidate_surface as *const () as usize,
        session_ffi::dm_device_session_surface_available as *const () as usize,
        session_ffi::dm_device_session_request_reconnect as *const () as usize,
        session_ffi::dm_device_session_request_stop as *const () as usize,
        session_ffi::dm_device_session_complete_stop as *const () as usize,
        session_ffi::dm_device_session_stop as *const () as usize,
        session_ffi::dm_device_session_take_video_frames as *const () as usize,
        session_ffi::dm_device_session_take_audio_frames as *const () as usize,
        session_ffi::dm_device_session_send_uplink_audio_frame as *const () as usize,
        session_ffi::dm_device_session_pending_uplink_audio_packets as *const () as usize,
        session_ffi::dm_device_session_send_input as *const () as usize,
        session_ffi::dm_device_session_send_pen_input as *const () as usize,
        session_ffi::dm_device_session_peer_supports_text_input as *const () as usize,
        session_ffi::dm_device_session_send_text_input as *const () as usize,
        session_ffi::dm_device_session_request_work_mode as *const () as usize,
        session_ffi::dm_device_session_last_work_mode_rejected as *const () as usize,
        session_ffi::dm_device_session_work_mode_rejection_count as *const () as usize,
        session_ffi::dm_device_session_work_mode_ack_revision as *const () as usize,
        session_ffi::dm_device_session_request_stream_quality as *const () as usize,
        session_ffi::dm_device_session_stream_quality as *const () as usize,
        session_ffi::dm_device_session_tablet_target_info as *const () as usize,
        session_ffi::dm_device_session_tablet_target_info_revision as *const () as usize,
        session_ffi::dm_device_session_send_touch_bar_message as *const () as usize,
        session_ffi::dm_device_session_take_touch_bar_messages as *const () as usize,
        session_ffi::dm_device_session_peer_supports_clipboard_sync as *const () as usize,
        session_ffi::dm_device_session_clipboard_sync_negotiated as *const () as usize,
        session_ffi::dm_device_session_send_clipboard_text as *const () as usize,
        session_ffi::dm_device_session_take_clipboard_texts as *const () as usize,
        session_ffi::dm_device_session_send_color_profile as *const () as usize,
        session_ffi::dm_device_session_take_color_profile_messages as *const () as usize,
        session_ffi::dm_device_session_color_profile as *const () as usize,
        session_ffi::dm_device_session_color_profile_revision as *const () as usize,
        session_ffi::dm_device_session_send_mic_control as *const () as usize,
        session_ffi::dm_device_session_take_mic_control_messages as *const () as usize,
        session_ffi::dm_device_session_send_lan_video_config as *const () as usize,
        session_ffi::dm_device_session_take_lan_video_config_messages as *const () as usize,
        session_ffi::dm_device_session_lan_video_config as *const () as usize,
        session_ffi::dm_device_session_lan_video_config_revision as *const () as usize,
        session_ffi::dm_device_session_send_lan_transport_feedback as *const () as usize,
        session_ffi::dm_device_session_take_lan_transport_feedback_messages as *const () as usize,
        session_ffi::dm_device_session_last_lan_transport_feedback as *const () as usize,
        session_ffi::dm_device_session_peer_supports_readiness_feedback as *const () as usize,
        session_ffi::dm_device_session_readiness_feedback_negotiated as *const () as usize,
        session_ffi::dm_device_session_peer_supports_input_share as *const () as usize,
        session_ffi::dm_device_session_input_share_negotiated as *const () as usize,
        session_ffi::dm_device_session_send_session_readiness as *const () as usize,
        session_ffi::dm_device_session_take_session_readiness_messages as *const () as usize,
        session_ffi::dm_device_session_send_input_share_control as *const () as usize,
        session_ffi::dm_device_session_take_input_share_control_messages as *const () as usize,
        session_ffi::dm_device_session_work_mode as *const () as usize,
        session_ffi::dm_device_session_host_capabilities as *const () as usize,
        session_ffi::dm_device_session_request_idr as *const () as usize,
        session_ffi::dm_device_session_acknowledge_external_recovery_idr as *const () as usize,
        session_ffi::dm_device_session_request_clock_sync as *const () as usize,
        session_ffi::dm_device_session_clock_estimate as *const () as usize,
        session_ffi::dm_device_session_recovery_gated as *const () as usize,
        session_ffi::dm_device_session_recovery_id as *const () as usize,
        session_ffi::dm_device_session_last_good_frame as *const () as usize,
        // lan_ffi
        lan_ffi::dm_lan_policy_error_name as *const () as usize,
        lan_ffi::dm_lan_validate_address_full as *const () as usize,
        lan_ffi::dm_lan_is_cgnat_ipv4 as *const () as usize,
        lan_ffi::dm_lan_encode_pairing_uri as *const () as usize,
        lan_ffi::dm_lan_parse_pairing_uri as *const () as usize,
        lan_ffi::dm_lan_secure_zero as *const () as usize,
        lan_ffi::dm_lan_constant_time_equal as *const () as usize,
        lan_ffi::dm_lan_sha256_new as *const () as usize,
        lan_ffi::dm_lan_sha256_free as *const () as usize,
        lan_ffi::dm_lan_sha256_update as *const () as usize,
        lan_ffi::dm_lan_sha256_finalize as *const () as usize,
        lan_ffi::dm_lan_sha512_new as *const () as usize,
        lan_ffi::dm_lan_sha512_free as *const () as usize,
        lan_ffi::dm_lan_sha512_update as *const () as usize,
        lan_ffi::dm_lan_sha512_finalize as *const () as usize,
        lan_ffi::dm_lan_sha256_oneshot as *const () as usize,
        lan_ffi::dm_lan_sha512_oneshot as *const () as usize,
        lan_ffi::dm_lan_hmac_sha256 as *const () as usize,
        lan_ffi::dm_lan_hkdf_sha256_extract as *const () as usize,
        lan_ffi::dm_lan_hkdf_sha256_expand as *const () as usize,
        lan_ffi::dm_lan_hkdf_sha256 as *const () as usize,
        lan_ffi::dm_lan_pbkdf2_hmac_sha256 as *const () as usize,
        lan_ffi::dm_lan_chacha20_xor as *const () as usize,
        lan_ffi::dm_lan_x25519 as *const () as usize,
        lan_ffi::dm_lan_x25519_public_key as *const () as usize,
        lan_ffi::dm_lan_ed25519_derive_public_key as *const () as usize,
        lan_ffi::dm_lan_ed25519_sign as *const () as usize,
        lan_ffi::dm_lan_ed25519_verify as *const () as usize,
        lan_ffi::dm_lan_compute_device_fingerprint as *const () as usize,
        lan_ffi::dm_lan_hex_encode as *const () as usize,
        lan_ffi::dm_lan_hex_decode as *const () as usize,
        lan_ffi::dm_lan_aead_seal as *const () as usize,
        lan_ffi::dm_lan_aead_open as *const () as usize,
        lan_ffi::dm_lan_gf256_mul as *const () as usize,
        lan_ffi::dm_lan_gf256_inv as *const () as usize,
        lan_ffi::dm_lan_fec_encode_parity as *const () as usize,
        lan_ffi::dm_lan_fec_decode_missing as *const () as usize,
        lan_ffi::dm_lan_fec_compute_parity_shards as *const () as usize,
        lan_ffi::dm_lan_pin_guard_new as *const () as usize,
        lan_ffi::dm_lan_pin_guard_free as *const () as usize,
        lan_ffi::dm_lan_pin_guard_can_attempt as *const () as usize,
        lan_ffi::dm_lan_pin_guard_is_locked_out as *const () as usize,
        lan_ffi::dm_lan_pin_guard_pin_invalidated as *const () as usize,
        lan_ffi::dm_lan_pin_guard_failed_attempts as *const () as usize,
        lan_ffi::dm_lan_pin_guard_cooldown_remaining_ns as *const () as usize,
        lan_ffi::dm_lan_pin_guard_record_failure as *const () as usize,
        lan_ffi::dm_lan_pin_guard_record_success as *const () as usize,
        lan_ffi::dm_lan_pin_guard_reset_for_new_pin as *const () as usize,
        lan_ffi::dm_lan_handshake_new as *const () as usize,
        lan_ffi::dm_lan_handshake_free as *const () as usize,
        lan_ffi::dm_lan_handshake_start as *const () as usize,
        lan_ffi::dm_lan_handshake_pump as *const () as usize,
        lan_ffi::dm_lan_handshake_abort as *const () as usize,
        lan_ffi::dm_lan_handshake_cancel_pin_session as *const () as usize,
        lan_ffi::dm_lan_handshake_state as *const () as usize,
        lan_ffi::dm_lan_handshake_error as *const () as usize,
        lan_ffi::dm_lan_handshake_session_keys as *const () as usize,
        lan_ffi::dm_lan_encrypted_io_new as *const () as usize,
        lan_ffi::dm_lan_encrypted_io_free as *const () as usize,
        lan_ffi::dm_lan_encrypted_io_read as *const () as usize,
        lan_ffi::dm_lan_encrypted_io_write as *const () as usize,
        lan_ffi::dm_lan_encrypted_io_write_with_completion as *const () as usize,
        lan_ffi::dm_lan_encrypted_io_cancel as *const () as usize,
        lan_ffi::dm_lan_encrypted_io_flush_tx as *const () as usize,
        lan_ffi::dm_lan_encrypted_io_has_pending_tx as *const () as usize,
        lan_ffi::dm_lan_encrypted_io_failed as *const () as usize,
        lan_ffi::dm_lan_encrypted_io_tx_record_seq as *const () as usize,
        lan_ffi::dm_lan_encrypted_io_rx_record_seq as *const () as usize,
        lan_ffi::dm_lan_arbiter_new as *const () as usize,
        lan_ffi::dm_lan_arbiter_free as *const () as usize,
        lan_ffi::dm_lan_arbiter_on_usb_connected as *const () as usize,
        lan_ffi::dm_lan_arbiter_on_usb_disconnected as *const () as usize,
        lan_ffi::dm_lan_arbiter_on_lan_connected as *const () as usize,
        lan_ffi::dm_lan_arbiter_on_lan_disconnected as *const () as usize,
        lan_ffi::dm_lan_arbiter_set_preference as *const () as usize,
        lan_ffi::dm_lan_arbiter_active_transport as *const () as usize,
        lan_ffi::dm_lan_arbiter_is_lan_silenced as *const () as usize,
        lan_ffi::dm_lan_arbiter_link_state as *const () as usize,
        lan_ffi::dm_lan_video_encode_shard_header as *const () as usize,
        lan_ffi::dm_lan_video_encode_shard_header_v2 as *const () as usize,
        lan_ffi::dm_lan_video_decode_shard_header as *const () as usize,
        lan_ffi::dm_lan_video_build_shard_nonce as *const () as usize,
        lan_ffi::dm_lan_video_build_shard_nonce_v2 as *const () as usize,
        lan_ffi::dm_lan_video_fragmenter_new as *const () as usize,
        lan_ffi::dm_lan_video_fragmenter_free as *const () as usize,
        lan_ffi::dm_lan_video_fragmenter_update_stream as *const () as usize,
        lan_ffi::dm_lan_video_fragmenter_set_max_shard_payload as *const () as usize,
        lan_ffi::dm_lan_video_fragmenter_set_multi_block_enabled as *const () as usize,
        lan_ffi::dm_lan_video_fragmenter_multi_block_enabled as *const () as usize,
        lan_ffi::dm_lan_video_fragmenter_max_udp_frame_bytes as *const () as usize,
        lan_ffi::dm_lan_video_fragmenter_fragment_and_encrypt as *const () as usize,
        lan_ffi::dm_lan_video_reassembler_new as *const () as usize,
        lan_ffi::dm_lan_video_reassembler_free as *const () as usize,
        lan_ffi::dm_lan_video_reassembler_reset_stream as *const () as usize,
        lan_ffi::dm_lan_video_reassembler_set_reorder_grace_us as *const () as usize,
        lan_ffi::dm_lan_video_reassembler_reorder_grace_us as *const () as usize,
        lan_ffi::dm_lan_video_reassembler_note_tcp_frame as *const () as usize,
        lan_ffi::dm_lan_video_reassembler_feed_datagram as *const () as usize,
        lan_ffi::dm_lan_video_reassembler_expire_stale_frames as *const () as usize,
        lan_ffi::dm_lan_video_reassembler_drain_ready_held_frames as *const () as usize,
        lan_ffi::dm_lan_video_reassembler_stats as *const () as usize,
        lan_ffi::dm_lan_video_reassembler_has_window_samples as *const () as usize,
        lan_ffi::dm_lan_video_reassembler_take_window_feedback as *const () as usize,
        lan_ffi::dm_lan_abr_new as *const () as usize,
        lan_ffi::dm_lan_abr_free as *const () as usize,
        lan_ffi::dm_lan_abr_update as *const () as usize,
        lan_ffi::dm_lan_abr_set_max_bitrate_kbps as *const () as usize,
        lan_ffi::dm_lan_abr_target_bitrate_kbps as *const () as usize,
        lan_ffi::dm_lan_abr_min_bitrate_kbps as *const () as usize,
        lan_ffi::dm_lan_abr_max_bitrate_kbps as *const () as usize,
        lan_ffi::dm_lan_audio_encode_header as *const () as usize,
        lan_ffi::dm_lan_audio_decode_header as *const () as usize,
        lan_ffi::dm_lan_audio_build_nonce as *const () as usize,
        lan_ffi::dm_lan_audio_is_datagram as *const () as usize,
        lan_ffi::dm_lan_audio_encrypt_datagram as *const () as usize,
        lan_ffi::dm_lan_audio_receiver_new as *const () as usize,
        lan_ffi::dm_lan_audio_receiver_free as *const () as usize,
        lan_ffi::dm_lan_audio_receiver_reset as *const () as usize,
        lan_ffi::dm_lan_audio_receiver_feed_datagram as *const () as usize,
        lan_ffi::dm_lan_audio_receiver_feed_decoded_frame as *const () as usize,
        lan_ffi::dm_lan_audio_receiver_poll_timeout as *const () as usize,
        lan_ffi::dm_lan_audio_receiver_stats as *const () as usize,
        lan_ffi::dm_lan_audio_receiver_key_epoch as *const () as usize,
        // platform_ffi
        platform_ffi::dm_platform_looks_like_annex_b as *const () as usize,
        platform_ffi::dm_platform_split_annex_b as *const () as usize,
        platform_ffi::dm_platform_collect_parameter_sets as *const () as usize,
        platform_ffi::dm_platform_to_annex_b as *const () as usize,
        platform_ffi::dm_platform_is_parameter_set as *const () as usize,
        platform_ffi::dm_platform_is_keyframe_nal as *const () as usize,
        platform_ffi::dm_platform_is_aoa_hid_protocol_supported as *const () as usize,
        platform_ffi::dm_platform_is_aoa_accessory as *const () as usize,
        platform_ffi::dm_platform_is_aoa_hdc_candidate as *const () as usize,
        platform_ffi::dm_platform_is_known_mobile_vendor as *const () as usize,
        platform_ffi::dm_platform_aoa_device_id as *const () as usize,
        platform_ffi::dm_platform_aoa_display_name as *const () as usize,
        platform_ffi::dm_platform_aoa_identity_key as *const () as usize,
        platform_ffi::dm_platform_select_bulk_endpoints as *const () as usize,
        platform_ffi::dm_platform_encode_aoa_string as *const () as usize,
        platform_ffi::dm_platform_format_aoa_host_serial as *const () as usize,
        platform_ffi::dm_platform_format_aoa_host_description as *const () as usize,
        platform_ffi::dm_platform_clipboard_guard_new as *const () as usize,
        platform_ffi::dm_platform_clipboard_guard_free as *const () as usize,
        platform_ffi::dm_platform_clipboard_guard_reset as *const () as usize,
        platform_ffi::dm_platform_clipboard_guard_record_remote_write as *const () as usize,
        platform_ffi::dm_platform_clipboard_guard_record_remote_write_hash as *const () as usize,
        platform_ffi::dm_platform_clipboard_guard_evaluate_local_change as *const () as usize,
        platform_ffi::dm_platform_clipboard_guard_suppression_window_ms as *const () as usize,
        platform_ffi::dm_platform_clipboard_guard_last_remote_hash32 as *const () as usize,
        platform_ffi::dm_platform_connection_fault_kind_id as *const () as usize,
        platform_ffi::dm_platform_format_connection_diagnostic_summary as *const () as usize,
        platform_ffi::dm_platform_classify_connection_fault as *const () as usize,
        platform_ffi::dm_platform_performance_stage_id as *const () as usize,
        platform_ffi::dm_platform_recovery_request_source_id as *const () as usize,
        platform_ffi::dm_platform_compute_window_fps as *const () as usize,
        platform_ffi::dm_platform_make_performance_stage_snapshot as *const () as usize,
        platform_ffi::dm_platform_format_performance_stage as *const () as usize,
        platform_ffi::dm_platform_compute_loss_pct as *const () as usize,
        platform_ffi::dm_platform_staged_presentation_label as *const () as usize,
        platform_ffi::dm_platform_counter_window_new as *const () as usize,
        platform_ffi::dm_platform_counter_window_free as *const () as usize,
        platform_ffi::dm_platform_counter_window_observe as *const () as usize,
        platform_ffi::dm_platform_counter_window_sample as *const () as usize,
        platform_ffi::dm_platform_counter_window_reset as *const () as usize,
        platform_ffi::dm_platform_counter_window_rebase as *const () as usize,
        platform_ffi::dm_platform_recovery_tracker_new as *const () as usize,
        platform_ffi::dm_platform_recovery_tracker_free as *const () as usize,
        platform_ffi::dm_platform_recovery_tracker_observe_request as *const () as usize,
        platform_ffi::dm_platform_recovery_tracker_observe_completion as *const () as usize,
        platform_ffi::dm_platform_recovery_tracker_reset as *const () as usize,
        platform_ffi::dm_platform_recovery_tracker_snapshot as *const () as usize,
        platform_ffi::dm_platform_frame_interval_window_new as *const () as usize,
        platform_ffi::dm_platform_frame_interval_window_free as *const () as usize,
        platform_ffi::dm_platform_frame_interval_window_reset as *const () as usize,
        platform_ffi::dm_platform_frame_interval_window_sync_stream as *const () as usize,
        platform_ffi::dm_platform_frame_interval_window_record_frame as *const () as usize,
        platform_ffi::dm_platform_frame_interval_window_record_interval_ms as *const () as usize,
        platform_ffi::dm_platform_frame_interval_window_percentiles as *const () as usize,
        platform_ffi::dm_platform_frame_interval_window_counts as *const () as usize,
        platform_ffi::dm_platform_make_host_capabilities as *const () as usize,
        platform_ffi::dm_platform_make_device_capabilities as *const () as usize,
        platform_ffi::dm_platform_make_host_session_config as *const () as usize,
        platform_ffi::dm_platform_make_device_session_config as *const () as usize,
        platform_ffi::dm_platform_sha256_hasher_new as *const () as usize,
        platform_ffi::dm_platform_sha256_hasher_free as *const () as usize,
        platform_ffi::dm_platform_sha256_hasher_update as *const () as usize,
        platform_ffi::dm_platform_sha256_hasher_finalize as *const () as usize,
        platform_ffi::dm_platform_sha256 as *const () as usize,
        platform_ffi::dm_platform_sha256_file as *const () as usize,
        platform_ffi::dm_platform_sha512 as *const () as usize,
        platform_ffi::dm_platform_ed25519_verify as *const () as usize,
        platform_ffi::dm_platform_hex_encode as *const () as usize,
        platform_ffi::dm_platform_hex_decode as *const () as usize,
        platform_ffi::dm_platform_parse_semver as *const () as usize,
        platform_ffi::dm_platform_compare_semver_struct as *const () as usize,
        platform_ffi::dm_platform_is_newer_version as *const () as usize,
        platform_ffi::dm_platform_canonical_update_message as *const () as usize,
        platform_ffi::dm_platform_parse_update_manifest as *const () as usize,
        platform_ffi::dm_platform_verify_artifact_signature as *const () as usize,
        platform_ffi::dm_platform_apply_mirror_prefix as *const () as usize,
        platform_ffi::dm_platform_utf8_path_normalize as *const () as usize,
        platform_ffi::dm_platform_utf8_path_append_suffix as *const () as usize,
    ];
    black_box(syms);
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn cabi_returns_protocol_version() {
        assert_eq!(
            dm_cabi_protocol_version(),
            deskmate_protocol::PROTOCOL_VERSION
        );
    }

    #[test]
    fn cabi_lan_crypto_and_semver_roundtrip() {
        let ip = b"192.168.1.42";
        let mut is_loopback = true;
        assert_eq!(
            unsafe { dm_cabi_validate_lan_address(ip.as_ptr(), ip.len(), false, &mut is_loopback) },
            0
        );
        assert!(!is_loopback);
        assert!(unsafe { dm_cabi_is_cgnat_lan_ipv4(b"100.64.1.2".as_ptr(), 10) });
        assert!(unsafe { dm_cabi_is_usb_lan_ipv4(b"172.31.198.1".as_ptr(), 12) });

        let key = [0x42u8; AEAD_KEY_SIZE];
        let nonce = [0x11u8; AEAD_NONCE_SIZE];
        let pt = b"deskmate-cabi";
        let mut ct = [0u8; 13];
        let mut tag = [0u8; AEAD_TAG_SIZE];
        let mut dec = [0u8; 13];
        assert!(unsafe {
            dm_cabi_aead_seal(
                key.as_ptr(),
                nonce.as_ptr(),
                b"aad".as_ptr(),
                3,
                pt.as_ptr(),
                pt.len(),
                ct.as_mut_ptr(),
                tag.as_mut_ptr(),
            )
        });
        assert!(unsafe {
            dm_cabi_aead_open(
                key.as_ptr(),
                nonce.as_ptr(),
                b"aad".as_ptr(),
                3,
                ct.as_ptr(),
                ct.len(),
                tag.as_ptr(),
                dec.as_mut_ptr(),
            )
        });
        assert_eq!(&dec, pt);

        assert_eq!(
            unsafe { dm_cabi_compare_semver(b"1.2.3".as_ptr(), 5, b"1.2.4".as_ptr(), 5) },
            -1
        );
    }

    #[test]
    fn cabi_and_lan_aead_in_place_and_overlap_rejection() {
        let key = [0x5au8; AEAD_KEY_SIZE];
        let nonce = [0x33u8; AEAD_NONCE_SIZE];
        let aad = b"header-aad";
        let plain = b"hello-in-place-aead-payload-0123456789";

        let mut expected_ct = vec![0u8; plain.len()];
        let mut expected_tag = [0u8; AEAD_TAG_SIZE];
        assert!(unsafe {
            dm_cabi_aead_seal(
                key.as_ptr(),
                nonce.as_ptr(),
                aad.as_ptr(),
                aad.len(),
                plain.as_ptr(),
                plain.len(),
                expected_ct.as_mut_ptr(),
                expected_tag.as_mut_ptr(),
            )
        });

        // In-place dm_cabi_aead_seal & dm_cabi_aead_open
        let mut buf = plain.to_vec();
        let mut tag = [0u8; AEAD_TAG_SIZE];
        assert!(unsafe {
            dm_cabi_aead_seal(
                key.as_ptr(),
                nonce.as_ptr(),
                aad.as_ptr(),
                aad.len(),
                buf.as_ptr(),
                buf.len(),
                buf.as_mut_ptr(),
                tag.as_mut_ptr(),
            )
        });
        assert_eq!(buf, expected_ct);
        assert_eq!(tag, expected_tag);
        assert!(unsafe {
            dm_cabi_aead_open(
                key.as_ptr(),
                nonce.as_ptr(),
                aad.as_ptr(),
                aad.len(),
                buf.as_ptr(),
                buf.len(),
                tag.as_ptr(),
                buf.as_mut_ptr(),
            )
        });
        assert_eq!(buf.as_slice(), plain);

        // Partial overlap must be rejected cleanly
        let mut overlap = vec![0u8; plain.len() + 4];
        overlap[..plain.len()].copy_from_slice(plain);
        assert!(!unsafe {
            dm_cabi_aead_seal(
                key.as_ptr(),
                nonce.as_ptr(),
                aad.as_ptr(),
                aad.len(),
                overlap.as_ptr(),
                plain.len(),
                overlap.as_mut_ptr().add(1),
                tag.as_mut_ptr(),
            )
        });
        assert!(!unsafe {
            dm_cabi_aead_open(
                key.as_ptr(),
                nonce.as_ptr(),
                aad.as_ptr(),
                aad.len(),
                overlap.as_ptr(),
                plain.len(),
                tag.as_ptr(),
                overlap.as_mut_ptr().add(1),
            )
        });

        // AAD overlapping output must be rejected
        assert!(!unsafe {
            dm_cabi_aead_seal(
                key.as_ptr(),
                nonce.as_ptr(),
                overlap.as_ptr(),
                4,
                plain.as_ptr(),
                plain.len(),
                overlap.as_mut_ptr().add(2),
                tag.as_mut_ptr(),
            )
        });

        // lan_ffi in-place ChaCha20 + AEAD and partial overlap rejection
        let mut xor_buf = plain.to_vec();
        let mut expected_xor = vec![0u8; plain.len()];
        assert!(unsafe {
            lan_ffi::dm_lan_chacha20_xor(
                key.as_ptr(),
                nonce.as_ptr(),
                7,
                ffi_util::DmSlice::from_bytes(plain),
                expected_xor.as_mut_ptr(),
                expected_xor.len(),
            )
        });
        assert!(unsafe {
            lan_ffi::dm_lan_chacha20_xor(
                key.as_ptr(),
                nonce.as_ptr(),
                7,
                ffi_util::DmSlice {
                    ptr: xor_buf.as_ptr(),
                    len: xor_buf.len(),
                },
                xor_buf.as_mut_ptr(),
                xor_buf.len(),
            )
        });
        assert_eq!(xor_buf, expected_xor);
        assert!(!unsafe {
            lan_ffi::dm_lan_chacha20_xor(
                key.as_ptr(),
                nonce.as_ptr(),
                7,
                ffi_util::DmSlice {
                    ptr: overlap.as_ptr(),
                    len: 16,
                },
                overlap.as_mut_ptr().add(4),
                16,
            )
        });

        let mut lan_buf = plain.to_vec();
        let mut lan_tag = [0u8; AEAD_TAG_SIZE];
        assert!(unsafe {
            lan_ffi::dm_lan_aead_seal(
                key.as_ptr(),
                nonce.as_ptr(),
                ffi_util::DmSlice::from_bytes(aad),
                ffi_util::DmSlice {
                    ptr: lan_buf.as_ptr(),
                    len: lan_buf.len(),
                },
                lan_buf.as_mut_ptr(),
                lan_tag.as_mut_ptr(),
            )
        });
        assert_eq!(lan_buf, expected_ct);
        assert_eq!(lan_tag, expected_tag);
        assert!(unsafe {
            lan_ffi::dm_lan_aead_open(
                key.as_ptr(),
                nonce.as_ptr(),
                ffi_util::DmSlice::from_bytes(aad),
                ffi_util::DmSlice {
                    ptr: lan_buf.as_ptr(),
                    len: lan_buf.len(),
                },
                lan_tag.as_ptr(),
                lan_buf.as_mut_ptr(),
            )
        });
        assert_eq!(lan_buf.as_slice(), plain);
        assert!(!unsafe {
            lan_ffi::dm_lan_aead_seal(
                key.as_ptr(),
                nonce.as_ptr(),
                ffi_util::DmSlice::from_bytes(aad),
                ffi_util::DmSlice {
                    ptr: overlap.as_ptr(),
                    len: 16,
                },
                overlap.as_mut_ptr().add(2),
                lan_tag.as_mut_ptr(),
            )
        });
    }

    #[test]
    fn cabi_bounds_validation_and_trusted_callback_no_deadlock() {
        // FEC k + m > MAX_FEC_TOTAL_SHARDS rejected before allocation
        let dummy = [0u8; 4];
        let data_ptrs = [dummy.as_ptr()];
        let mut out_dummy = [0u8; 4];
        let parity_ptrs = [out_dummy.as_mut_ptr()];
        assert!(!unsafe {
            lan_ffi::dm_lan_fec_encode_parity(data_ptrs.as_ptr(), 250, parity_ptrs.as_ptr(), 10, 4)
        });
        let mask = [true; 1];
        assert!(!unsafe {
            lan_ffi::dm_lan_fec_decode_missing(
                parity_ptrs.as_ptr(),
                mask.as_ptr(),
                usize::MAX,
                1,
                4,
                std::ptr::null_mut(),
                std::ptr::null_mut(),
            )
        });

        // Endpoint selector oversized len rejected
        let mut pair = platform_ffi::DmEndpointPair::default();
        let ep = platform_ffi::DmEndpointDescriptorView::default();
        assert!(!unsafe {
            platform_ffi::dm_platform_select_bulk_endpoints(&ep, usize::MAX, &mut pair)
        });

        // TouchBar lyric word_spans / app_list oversized lengths rejected cleanly
        let lyric = protocol_ffi::DmTouchBarLyricStateMessage {
            lyric_flags: 0,
            track_id: 1,
            line_index: 0,
            line_start_ms: 0,
            line_end_ms: 1000,
            text: ffi_util::DmSlice::from_str("hi"),
            sub_text: ffi_util::DmSlice::EMPTY,
            next_text: ffi_util::DmSlice::EMPTY,
            word_spans: std::ptr::dangling(),
            word_spans_len: usize::MAX,
        };
        let mut out_bytes = ffi_util::DmOwnedBytes::EMPTY;
        assert!(!unsafe {
            protocol_ffi::dm_proto_encode_touch_bar_lyric_state(&lyric, &mut out_bytes)
        }
        .is_ok());
        assert!(!unsafe {
            protocol_ffi::dm_proto_encode_touch_bar_app_list(
                std::ptr::dangling(),
                usize::MAX,
                &mut out_bytes,
            )
        }
        .is_ok());

        // CapabilitySet oversized length rejected cleanly
        let caps = protocol_ffi::DmCapabilitySetView {
            encoders: std::ptr::dangling(),
            encoders_len: 1024,
            pixel_formats: std::ptr::null(),
            pixel_formats_len: 0,
            resolutions: std::ptr::null(),
            resolutions_len: 0,
        };
        assert!(unsafe { caps.to_proto() }.is_err());

        // usb_ips oversized count is ignored without panic/OOM
        let responder = lan_service_ffi::dm_lan_discovery_responder_new();
        unsafe {
            lan_service_ffi::dm_lan_discovery_responder_set_usb_ips(
                responder,
                std::ptr::dangling(),
                usize::MAX,
            );
            lan_service_ffi::dm_lan_discovery_responder_free(responder);
        }

        // Re-entering identity store from trusted_devices callback must not deadlock
        let store = lan_service_ffi::dm_lan_identity_store_new();
        struct CallbackCtx {
            store: *const lan_service_ffi::DmLanIdentityStore,
            called: bool,
            reentered_count: usize,
        }
        unsafe extern "C" fn cb(
            ctx: *mut core::ffi::c_void,
            _devices: *const lan_service_ffi::DmTrustedLanDevice,
            _count: usize,
        ) {
            let c = unsafe { &mut *(ctx as *mut CallbackCtx) };
            c.called = true;
            c.reentered_count =
                unsafe { lan_service_ffi::dm_lan_identity_store_trusted_count(c.store) };
        }
        let mut ctx = CallbackCtx {
            store,
            called: false,
            reentered_count: usize::MAX,
        };
        unsafe {
            lan_service_ffi::dm_lan_identity_store_trusted_devices(
                store,
                (&mut ctx as *mut CallbackCtx).cast(),
                Some(cb),
            );
            lan_service_ffi::dm_lan_identity_store_free(store);
        }
        assert!(ctx.called);
        assert_eq!(ctx.reentered_count, 0);
    }
}
