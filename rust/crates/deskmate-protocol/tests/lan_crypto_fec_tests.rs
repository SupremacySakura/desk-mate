use std::time::Instant;

use deskmate_protocol::lan_crypto::*;
use deskmate_protocol::lan_fec::*;
use deskmate_protocol::protocol::LanFecMode;

fn from_hex(hex: &str) -> Vec<u8> {
    let mut out = Vec::new();
    assert!(hex_decode(hex, &mut out), "invalid hex: {hex}");
    out
}

fn from_hex_arr<const N: usize>(hex: &str) -> [u8; N] {
    let v = from_hex(hex);
    assert_eq!(v.len(), N, "hex len mismatch for {hex}");
    let mut out = [0u8; N];
    out.copy_from_slice(&v);
    out
}

// ============================================================================
// 1. Hashing, HMAC, HKDF, PBKDF2, utilities
// ============================================================================

#[test]
fn sha256_and_sha512_vectors_and_streaming() {
    assert_eq!(
        hex_encode(&sha256(b"")),
        "e3b0c44298fc1c149afbf4c8996fb92427ae41e4649b934ca495991b7852b855"
    );
    assert_eq!(
        hex_encode(&sha256(b"abc")),
        "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad"
    );
    assert_eq!(
        hex_encode(&sha512(b"")),
        "cf83e1357eefb8bdf1542850d66d8007d620e4050b5715dc83f4a921d36ce9ce\
         47d0d13c5d85f2b0ff8318d2877eec2f63b931bd47417a81a538327af927da3e"
    );
    assert_eq!(
        hex_encode(&sha512(b"abc")),
        "ddaf35a193617abacc417349ae20413112e6fa4e89a97ea20a9eeee64b55d39a\
         2192992a274fc1a836ba3c23a3feebbd454d4423643ce80e2a9ac94fa54ca49f"
    );

    // Multi-block streaming consistency across block boundary edges.
    let msg: Vec<u8> = (0..500usize).map(|i| (i * 29 + 7) as u8).collect();
    let expected256 = sha256(&msg);
    let mut h256 = Sha256::new();
    for chunk in msg.chunks(13) {
        h256.update(chunk);
    }
    assert_eq!(h256.finalize(), expected256);

    let expected512 = sha512(&msg);
    let mut h512 = Sha512::new();
    for chunk in msg.chunks(17) {
        h512.update(chunk);
    }
    assert_eq!(h512.finalize(), expected512);
}

#[test]
fn hmac_hkdf_pbkdf2_rfc_vectors() {
    // RFC 4231 Test Case 2.
    let mac = hmac_sha256(b"Jefe", b"what do ya want for nothing?");
    assert_eq!(
        hex_encode(&mac),
        "5bdcc146bf60754e6a042426089575c75a003f089d2739839dec58b964ec3843"
    );

    // Long key (> 64 bytes) gets hashed first.
    let long_key = vec![0xaau8; 131];
    let long_mac = hmac_sha256(
        &long_key,
        b"Test Using Larger Than Block-Size Key - Hash Key First",
    );
    assert_eq!(
        hex_encode(&long_mac),
        "60e431591ee0b67f0d8a26aacbf5b77f8e0bc6213728c5140546040f0ee37f54"
    );

    // RFC 5869 Appendix A.1 Test Case 1.
    let ikm = from_hex("0b0b0b0b0b0b0b0b0b0b0b0b0b0b0b0b0b0b0b0b0b0b");
    let salt = from_hex("000102030405060708090a0b0c");
    let info = from_hex("f0f1f2f3f4f5f6f7f8f9");
    let prk = hkdf_sha256_extract(&salt, &ikm);
    assert_eq!(
        hex_encode(&prk),
        "077709362c2e32df0ddc3f0dc47bba6390b6c73bb50f9c3122ec844ad7c2b3e5"
    );
    let mut okm = [0u8; 42];
    assert!(hkdf_sha256_expand(&prk, &info, &mut okm));
    assert_eq!(
        hex_encode(&okm),
        "3cb25f25faacd57a90434f64d0362f2a2d2d0a90cf1a5a4c5db02d56ecc4c5bf\
         34007208d5b887185865"
    );
    let mut okm2 = [0u8; 42];
    assert!(hkdf_sha256(&salt, &ikm, &info, &mut okm2));
    assert_eq!(okm2, okm);

    // HKDF empty okm succeeds; > 255 * 32 fails.
    assert!(hkdf_sha256_expand(&prk, &info, &mut []));
    let mut too_big = vec![0u8; 255 * SHA256_DIGEST_SIZE + 1];
    assert!(!hkdf_sha256_expand(&prk, &info, &mut too_big));

    // RFC 5869 empty salt defaults to 32 zero bytes.
    assert_eq!(
        hkdf_sha256_extract(&[], &ikm),
        hkdf_sha256_extract(&[0u8; 32], &ikm)
    );

    // RFC 8018 / PBKDF2-HMAC-SHA256 vectors.
    let mut dk = [0u8; 32];
    assert!(pbkdf2_hmac_sha256(b"password", b"salt", 1, &mut dk));
    assert_eq!(
        hex_encode(&dk),
        "120fb6cffcf8b32c43e7225256c4f837a86548c92ccc35480805987cb70be17b"
    );
    assert!(pbkdf2_hmac_sha256(b"password", b"salt", 2, &mut dk));
    assert_eq!(
        hex_encode(&dk),
        "ae4d0c95af6b46d32d0adff928f06dd02a303f8ef3c251dfd6e2d85a95474c43"
    );
    assert!(!pbkdf2_hmac_sha256(b"password", b"salt", 0, &mut dk));
    assert!(!pbkdf2_hmac_sha256(b"password", b"salt", 1, &mut []));
}

#[test]
fn secure_zero_constant_time_and_hex_semantics() {
    let mut buf = [0xABu8; 32];
    secure_zero(&mut buf);
    assert!(buf.iter().all(|&b| b == 0));

    assert!(constant_time_equal(b"abc", b"abc"));
    assert!(!constant_time_equal(b"abc", b"abd"));
    assert!(!constant_time_equal(b"abc", b"ab"));

    let mut out = vec![0x99u8; 4];
    // Odd length returns false WITHOUT clearing `out` (matches C++).
    assert!(!hex_decode("abc", &mut out));
    assert_eq!(out, vec![0x99u8; 4]);

    // Invalid nibble clears `out` and returns false (matches C++).
    assert!(!hex_decode("00zz", &mut out));
    assert!(out.is_empty());

    // Multi-byte UTF-8 fails cleanly without panic.
    assert!(!hex_decode("桌伴", &mut out));
    assert!(out.is_empty());

    assert!(hex_decode("0A1bFf", &mut out));
    assert_eq!(out, vec![0x0A, 0x1B, 0xFF]);
    assert_eq!(hex_encode(&out), "0a1bff");
}

// ============================================================================
// 2. ChaCha20 & ChaCha20-Poly1305 AEAD (RFC 8439)
// ============================================================================

#[test]
fn chacha20_rfc8439_section_2_4_2_and_roundtrip_lengths() {
    let key =
        from_hex_arr::<32>("000102030405060708090a0b0c0d0e0f101112131415161718191a1b1c1d1e1f");
    let nonce = from_hex_arr::<12>("000000000000004a00000000");
    let plaintext = b"Ladies and Gentlemen of the class of '99: If I could offer you only one tip for the future, sunscreen would be it.";
    let expected_ct = from_hex(
        "6e2e359a2568f98041ba0728dd0d6981e97e7aec1d4360c20a27afccfd9fae0b\
         f91b65c5524733ab8f593dabcd62b3571639d624e65152ab8f530c359f0861d8\
         07ca0dbf500d6a6156a38e088a22b65e52bc514d16ccf806818ce91ab7793736\
         5af90bbf74a35be6b40b8eedf2785e42874d",
    );

    let mut ct = vec![0u8; plaintext.len()];
    chacha20_xor(&key, &nonce, 1, plaintext, &mut ct);
    assert_eq!(ct, expected_ct);

    // Roundtrip lengths 0..=515 covering both scalar and 4-block SIMD paths.
    let data: Vec<u8> = (0..515usize).map(|i| (i * 19 + 5) as u8).collect();
    for len in 0..=515 {
        let mut enc = vec![0u8; len];
        let mut dec = vec![0u8; len];
        chacha20_xor(&key, &nonce, 1, &data[..len], &mut enc);
        chacha20_xor(&key, &nonce, 1, &enc, &mut dec);
        assert_eq!(dec, &data[..len]);
    }
}

#[test]
fn chacha20_poly1305_rfc8439_section_2_8_2() {
    let key =
        from_hex_arr::<32>("808182838485868788898a8b8c8d8e8f909192939495969798999a9b9c9d9e9f");
    let nonce = from_hex_arr::<12>("070000004041424344454647");
    let aad = from_hex("50515253c0c1c2c3c4c5c6c7");
    let pt = b"Ladies and Gentlemen of the class of '99: If I could offer you only one tip for the future, sunscreen would be it.";

    let mut ct = vec![0u8; pt.len()];
    let mut tag = [0u8; AEAD_TAG_SIZE];
    aead_seal(&key, &nonce, &aad, pt, &mut ct, &mut tag);

    assert_eq!(
        hex_encode(&ct),
        "d31a8d34648e60db7b86afbc53ef7ec2a4aded51296e08fea9e2b5a736ee62d6\
         3dbea45e8ca9671282fafb69da92728b1a71de0a9e060b2905d6a5b67ecd3b36\
         92ddbd7f2d778b8c9803aee328091b58fab324e4fad675945585808b4831d7bc\
         3ff4def08e4b7a9de576d26586cec64b6116"
    );
    assert_eq!(hex_encode(&tag), "1ae10b594f09e26a7e902ecbd0600691");

    // Happy path.
    let mut dec = vec![0xAAu8; ct.len()];
    assert!(aead_open(&key, &nonce, &aad, &ct, &tag, &mut dec));
    assert_eq!(dec, pt);

    // Tamper ciphertext -> must fail and zero plaintext buffer.
    let mut bad_ct = ct.clone();
    bad_ct[10] ^= 0x01;
    dec.fill(0xCC);
    assert!(!aead_open(&key, &nonce, &aad, &bad_ct, &tag, &mut dec));
    assert!(dec.iter().all(|&b| b == 0));

    // Tamper tag -> must fail and zero plaintext buffer.
    let mut bad_tag = tag;
    bad_tag[15] ^= 0x80;
    dec.fill(0xDD);
    assert!(!aead_open(&key, &nonce, &aad, &ct, &bad_tag, &mut dec));
    assert!(dec.iter().all(|&b| b == 0));

    // Tamper AAD -> must fail and zero plaintext buffer.
    let mut bad_aad = aad.clone();
    bad_aad[0] ^= 0x01;
    dec.fill(0xEE);
    assert!(!aead_open(&key, &nonce, &bad_aad, &ct, &tag, &mut dec));
    assert!(dec.iter().all(|&b| b == 0));

    // Short plaintext buffer -> must fail and zero buffer.
    let mut short_pt = vec![0xFFu8; ct.len() - 1];
    assert!(!aead_open(&key, &nonce, &aad, &ct, &tag, &mut short_pt));
    assert!(short_pt.iter().all(|&b| b == 0));

    // Large payload (> 256B, hits SIMD path).
    let large_pt: Vec<u8> = (0..1500usize).map(|i| (i * 13 + 3) as u8).collect();
    let mut large_ct = vec![0u8; large_pt.len()];
    let mut large_tag = [0u8; AEAD_TAG_SIZE];
    aead_seal(&key, &nonce, &aad, &large_pt, &mut large_ct, &mut large_tag);
    let mut large_dec = vec![0u8; large_pt.len()];
    assert!(aead_open(
        &key,
        &nonce,
        &aad,
        &large_ct,
        &large_tag,
        &mut large_dec
    ));
    assert_eq!(large_dec, large_pt);
}

// ============================================================================
// 3. X25519 (RFC 7748) & Ed25519 (RFC 8032)
// ============================================================================

#[test]
fn x25519_rfc7748_vectors_and_zero_rejection() {
    let alice_priv =
        from_hex_arr::<32>("77076d0a7318a57d3c16c17251b26645df4c2f87ebc0992ab177fba51db92c2a");
    let bob_priv =
        from_hex_arr::<32>("5dab087e624a8a4b79e17f8b83800ee66f3bb1292618b6fd1c2f8b27ff88e0eb");

    let mut alice_pub = [0u8; 32];
    let mut bob_pub = [0u8; 32];
    x25519_public_key(&alice_priv, &mut alice_pub);
    x25519_public_key(&bob_priv, &mut bob_pub);
    assert_eq!(
        hex_encode(&alice_pub),
        "8520f0098930a754748b7ddcb43ef75a0dbf3a0d26381af4eba4a98eaa9b4e6a"
    );
    assert_eq!(
        hex_encode(&bob_pub),
        "de9edb7d7b7dc1b4d35b61c2ece435373f8343c85b78674dadfc7e146f882b4f"
    );

    let mut s1 = [0u8; 32];
    let mut s2 = [0u8; 32];
    assert!(x25519(&alice_priv, &bob_pub, &mut s1));
    assert!(x25519(&bob_priv, &alice_pub, &mut s2));
    assert_eq!(
        hex_encode(&s1),
        "4a5d9d5ba4ce2de1728e3bf480350f25e07e21c947d19e3376f09b3c1e161742"
    );
    assert_eq!(s1, s2);

    // Low-order all-zero peer key must be rejected and secret cleared.
    let zero_pub = [0u8; 32];
    let mut s_zero = [0xAAu8; 32];
    assert!(!x25519(&alice_priv, &zero_pub, &mut s_zero));
    assert!(s_zero.iter().all(|&b| b == 0));
}

#[test]
fn ed25519_rfc8032_vectors_and_non_canonical_rejections() {
    // RFC 8032 Section 7.1 TEST 1 (empty message).
    let seed1 =
        from_hex_arr::<32>("9d61b19deffd5a60ba844af492ec2cc44449c5697b326919703bac031cae7f60");
    let mut pub1 = [0u8; 32];
    ed25519_derive_public_key(&seed1, &mut pub1);
    assert_eq!(
        hex_encode(&pub1),
        "d75a980182b10ab7d54bfed3c964073a0ee172f3daa62325af021a68f707511a"
    );
    let mut sig1 = [0u8; 64];
    ed25519_sign(&seed1, &pub1, &[], &mut sig1);
    assert_eq!(
        hex_encode(&sig1),
        "e5564300c360ac729086e2cc806e828a84877f1eb8e5d974d873e06522490155\
         5fb8821590a33bacc61e39701cf9b46bd25bf5f0595bbe24655141438e7a100b"
    );
    assert!(ed25519_verify(&pub1, &[], &sig1));

    // RFC 8032 Section 7.1 TEST 2 (1-byte message 0x72).
    let seed2 =
        from_hex_arr::<32>("4ccd089b28ff96da9db6c346ec114e0f5b8a319f35aba624da8cf6ed4fb8a6fb");
    let mut pub2 = [0u8; 32];
    ed25519_derive_public_key(&seed2, &mut pub2);
    assert_eq!(
        hex_encode(&pub2),
        "3d4017c3e843895a92b70aa74d1b7ebc9c982ccf2ec4968cc0cd55f12af4660c"
    );
    let msg2 = [0x72u8];
    let mut sig2 = [0u8; 64];
    ed25519_sign(&seed2, &pub2, &msg2, &mut sig2);
    assert_eq!(
        hex_encode(&sig2),
        "92a009a9f0d4cab8720e820b5f642540a2b27b5416503f8fb3762223ebdb69da\
         085ac1e43e15996e458f3613d0f11d8c387b2eaeb4302aeeb00d291612bb0c00"
    );
    assert!(ed25519_verify(&pub2, &msg2, &sig2));

    // Tampered signature / message rejected.
    let mut bad_sig = sig2;
    bad_sig[0] ^= 0x01;
    assert!(!ed25519_verify(&pub2, &msg2, &bad_sig));
    assert!(!ed25519_verify(&pub2, &[0x73u8], &sig2));

    // Non-canonical S >= L rejected.
    let mut non_canon_s = sig2;
    non_canon_s[63] |= 0x80;
    assert!(!ed25519_verify(&pub2, &msg2, &non_canon_s));

    // Exact S == L rejected.
    let mut exact_l_s = sig2;
    exact_l_s[32..64].copy_from_slice(&[
        0xed, 0xd3, 0xf5, 0x5c, 0x1a, 0x63, 0x12, 0x58, 0xd6, 0x9c, 0xf7, 0xa2, 0xde, 0xf9, 0xde,
        0x14, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
        0x00, 0x10,
    ]);
    assert!(!ed25519_verify(&pub2, &msg2, &exact_l_s));

    // Non-canonical R.y >= p (y == p = 2^255 - 19) rejected.
    let mut non_canon_ry = sig2;
    non_canon_ry[..32].copy_from_slice(&[
        0xed, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff,
        0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff,
        0xff, 0x7f,
    ]);
    assert!(!ed25519_verify(&pub2, &msg2, &non_canon_ry));

    // Public key with x == 0 && sign == 1 (y == 1, sign bit set) rejected.
    let mut neg_zero_pub = [0u8; 32];
    neg_zero_pub[0] = 1;
    neg_zero_pub[31] = 0x80;
    assert!(!ed25519_verify(&neg_zero_pub, &[], &sig1));

    // Device fingerprint is 16 lowercase hex chars.
    let fp = compute_device_fingerprint(&pub1);
    assert_eq!(fp.len(), DEVICE_FINGERPRINT_HEX_LEN);
    assert!(fp
        .chars()
        .all(|c| c.is_ascii_hexdigit() && !c.is_ascii_uppercase()));
}

// ============================================================================
// 4. GF(2^8) Cauchy RS-FEC & LanFecPolicy
// ============================================================================

#[test]
fn gf256_identities() {
    assert_eq!(gf256_inv(0), 0);
    for a in 1u8..=255 {
        let inv = gf256_inv(a);
        assert_eq!(gf256_mul(a, inv), 1, "inv failed for {a}");
        assert_eq!(gf256_mul(a, 0), 0);
        assert_eq!(gf256_mul(a, 1), a);
    }
}

#[test]
fn rs_fec_policy_all_modes_and_invariants() {
    assert_eq!(
        LanFecPolicy::compute_parity_shards(0, false, 0, LanFecMode::Auto),
        0
    );
    assert_eq!(
        LanFecPolicy::compute_parity_shards(20, false, 0, LanFecMode::Off),
        0
    );
    // Wi-Fi 2-parity floor for P-frames with k >= 2 (k == 1 keeps 1 parity).
    assert_eq!(
        LanFecPolicy::compute_parity_shards(1, false, 0, LanFecMode::Auto),
        1
    );
    assert_eq!(
        LanFecPolicy::compute_parity_shards(2, false, 0, LanFecMode::Auto),
        2
    );
    assert_eq!(
        LanFecPolicy::compute_parity_shards(10, false, 0, LanFecMode::Auto),
        2
    );
    assert_eq!(
        LanFecPolicy::compute_parity_shards(10, false, 10_000, LanFecMode::Auto),
        2
    );
    assert_eq!(
        LanFecPolicy::compute_parity_shards(10, false, 35_000, LanFecMode::Auto),
        3
    );
    // Keyframe Auto: >= 25% (30% when loss >= 5000 ppm), floor 3 for k >= 4 (2 for k < 4).
    assert_eq!(
        LanFecPolicy::compute_parity_shards(2, true, 0, LanFecMode::Auto),
        2
    );
    assert_eq!(
        LanFecPolicy::compute_parity_shards(4, true, 0, LanFecMode::Auto),
        3
    );
    assert_eq!(
        LanFecPolicy::compute_parity_shards(20, true, 0, LanFecMode::Auto),
        5
    );
    assert_eq!(
        LanFecPolicy::compute_parity_shards(20, true, 5_000, LanFecMode::Auto),
        6
    );
    // High mode: P=30% (>=2), I=40% (>=3).
    assert_eq!(
        LanFecPolicy::compute_parity_shards(1, false, 0, LanFecMode::High),
        2
    );
    assert_eq!(
        LanFecPolicy::compute_parity_shards(1, true, 0, LanFecMode::High),
        3
    );
    assert_eq!(
        LanFecPolicy::compute_parity_shards(10, false, 0, LanFecMode::High),
        3
    );
    assert_eq!(
        LanFecPolicy::compute_parity_shards(10, true, 0, LanFecMode::High),
        4
    );
    assert_eq!(
        LanFecPolicy::compute_parity_shards(20, false, 0, LanFecMode::High),
        6
    );
    assert_eq!(
        LanFecPolicy::compute_parity_shards(20, true, 0, LanFecMode::High),
        8
    );
    // Truncation to min(55, 255 - k).
    assert_eq!(
        LanFecPolicy::compute_parity_shards(200, false, 0, LanFecMode::High),
        55
    );
    assert_eq!(
        LanFecPolicy::compute_parity_shards(200, true, 50_000, LanFecMode::High),
        55
    );
    assert_eq!(
        LanFecPolicy::compute_parity_shards(250, true, 50_000, LanFecMode::High),
        5
    );

    for k in [1u8, 10, 20, 200] {
        for loss in [0u32, 5_000, 10_000, 30_000, 50_000, 100_000] {
            for is_kf in [false, true] {
                let high_m = LanFecPolicy::compute_parity_shards(k, is_kf, loss, LanFecMode::High);
                let auto_m = LanFecPolicy::compute_parity_shards(k, is_kf, loss, LanFecMode::Auto);
                assert!(high_m >= auto_m);
                assert!(k as usize + high_m as usize <= MAX_FEC_TOTAL_SHARDS);
                assert!(high_m <= MAX_LAN_FEC_PARITY_SHARDS);
            }
        }
    }
}

fn roundtrip_fec_case(k: usize, m: usize, sz: usize, drop_indices: &[usize]) {
    let orig: Vec<Vec<u8>> = (0..k)
        .map(|i| {
            (0..sz)
                .map(|j| ((i * 37 + j * 13 + 7) & 0xFF) as u8)
                .collect()
        })
        .collect();
    let mut shards: Vec<Vec<u8>> = vec![vec![0u8; sz]; k + m];
    for i in 0..k {
        shards[i].copy_from_slice(&orig[i]);
    }

    let (data_part, parity_part) = shards.split_at_mut(k);
    let data_refs: Vec<&[u8]> = data_part.iter().map(|v| v.as_slice()).collect();
    let mut parity_refs: Vec<&mut [u8]> =
        parity_part.iter_mut().map(|v| v.as_mut_slice()).collect();
    assert!(encode_parity(&data_refs, &mut parity_refs, sz));

    // Zero-loss fast path.
    {
        let mut all_refs: Vec<&mut [u8]> = shards.iter_mut().map(|v| v.as_mut_slice()).collect();
        let present = vec![true; k + m];
        let mut stats = FecDecodeStats::default();
        assert!(decode_missing(
            &mut all_refs,
            &present,
            k,
            m,
            sz,
            Some(&mut stats)
        ));
        assert!(stats.used_fast_path);
        assert_eq!(stats.recovered_shards, 0);
    }

    // Drop requested shards and recover.
    let mut work = shards;
    let mut present = vec![true; k + m];
    let mut dropped_data = 0usize;
    for &idx in drop_indices {
        work[idx].fill(0xFE);
        present[idx] = false;
        if idx < k {
            dropped_data += 1;
        }
    }
    let mut all_refs: Vec<&mut [u8]> = work.iter_mut().map(|v| v.as_mut_slice()).collect();
    let mut stats = FecDecodeStats::default();
    assert!(decode_missing(
        &mut all_refs,
        &present,
        k,
        m,
        sz,
        Some(&mut stats)
    ));
    if dropped_data == 0 {
        assert!(stats.used_fast_path);
    } else {
        assert!(!stats.used_fast_path);
        assert_eq!(stats.recovered_shards, dropped_data);
    }
    for i in 0..k {
        assert_eq!(
            work[i], orig[i],
            "mismatch at shard {i} (k={k}, m={m}, sz={sz})"
        );
    }
}

#[test]
fn rs_fec_single_multi_stack_and_extreme_200_55() {
    // Single-shard loss.
    roundtrip_fec_case(12, 4, 257, &[5]);
    // Multi-shard loss == m.
    roundtrip_fec_case(12, 4, 257, &[0, 3, 7, 11]);
    // Stack fast path boundary (k == 32).
    roundtrip_fec_case(32, 8, 1400, &[0, 1, 7, 15, 19, 25, 30, 31]);
    // Extreme limit (k == 200, m == 55, TLS matrix path).
    let drops_55: Vec<usize> = (0..55).map(|i| i * 3).collect();
    roundtrip_fec_case(200, 55, 1200, &drops_55);
    // Parity-only loss still hits fast path.
    roundtrip_fec_case(10, 4, 128, &[10, 11, 12, 13]);

    // Drop m + 1 shards -> must fail.
    let k = 12usize;
    let m = 4usize;
    let sz = 64usize;
    let mut shards = vec![vec![1u8; sz]; k + m];
    let mut present = vec![true; k + m];
    present[..5].fill(false);
    let mut refs: Vec<&mut [u8]> = shards.iter_mut().map(|v| v.as_mut_slice()).collect();
    assert!(!decode_missing(&mut refs, &present, k, m, sz, None));

    // Invalid parameter checks.
    assert!(!encode_parity(&[], &mut [], sz));
    let mut bad_shards = vec![vec![0u8; 8]; 1];
    let mut bad_refs: Vec<&mut [u8]> = bad_shards.iter_mut().map(|v| v.as_mut_slice()).collect();
    assert!(!decode_missing(&mut bad_refs, &[true], 0, 1, 8, None));
    assert!(!decode_missing(&mut bad_refs, &[true, true], 1, 0, 8, None));

    // Exhaustive lengths 0..=515 on small block (tests SIMD tail boundaries).
    for sz in [
        0usize, 1, 7, 15, 16, 17, 31, 32, 33, 63, 64, 65, 255, 256, 257, 515,
    ] {
        roundtrip_fec_case(6, 3, sz, &[0, 2, 5]);
    }
}

// ============================================================================
// 5. Throughput check (run with `--release -- --nocapture`)
// ============================================================================

#[test]
fn throughput_smoke_report() {
    if cfg!(debug_assertions) {
        return;
    }

    // ChaCha20 throughput: 64 MiB.
    let key = [0x42u8; AEAD_KEY_SIZE];
    let nonce = [0x24u8; AEAD_NONCE_SIZE];
    let chunk_size = 1400 * 64; // ~89.6 KiB
    let input = vec![0x5Au8; chunk_size];
    let mut output = vec![0u8; chunk_size];
    let iters = 750usize; // ~64 MiB total
    let t0 = Instant::now();
    for i in 0..iters {
        chacha20_xor(&key, &nonce, i as u32, &input, &mut output);
    }
    let chacha_dt = t0.elapsed().as_secs_f64();
    let chacha_mib = (chunk_size * iters) as f64 / (1024.0 * 1024.0);
    std::hint::black_box(&output);

    // RS-FEC encode throughput: k=20, m=6, shard_size=1400, 10000 blocks.
    let k = 20usize;
    let m = 6usize;
    let sz = 1400usize;
    let data: Vec<Vec<u8>> = (0..k).map(|i| vec![(i + 1) as u8; sz]).collect();
    let data_refs: Vec<&[u8]> = data.iter().map(|v| v.as_slice()).collect();
    let mut parity: Vec<Vec<u8>> = vec![vec![0u8; sz]; m];
    let fec_iters = 10_000usize;
    let t1 = Instant::now();
    for _ in 0..fec_iters {
        let mut p_refs: Vec<&mut [u8]> = parity.iter_mut().map(|v| v.as_mut_slice()).collect();
        assert!(encode_parity(&data_refs, &mut p_refs, sz));
    }
    let fec_dt = t1.elapsed().as_secs_f64();
    let fec_mib = (k * sz * fec_iters) as f64 / (1024.0 * 1024.0);
    std::hint::black_box(&parity);

    println!(
        "[bench] ChaCha20: {:.1} MiB/s ({:.2} MiB in {:.3}s) | RS-FEC (k={k}, m={m}, sz={sz}): {:.1} MiB/s ({:.2} MiB in {:.3}s)",
        chacha_mib / chacha_dt,
        chacha_mib,
        chacha_dt,
        fec_mib / fec_dt,
        fec_mib,
        fec_dt,
    );
}

#[test]
fn lan_video_reassembler_second_reference_loss_defers_idr_without_hiding_loss() {
    use deskmate_protocol::lan_video::{
        LanReassembleStatus, LanVideoFragmenter, LanVideoReassembler, K_DEFAULT_LAN_SHARD_PAYLOAD,
        K_LAN_IDR_THROTTLE_US,
    };

    let key = [0x5Au8; AEAD_KEY_SIZE];
    let nonce = 0x1234_5678;
    let stream_id = 7;
    let mut frag = LanVideoFragmenter::new(key, nonce, stream_id, 0, K_DEFAULT_LAN_SHARD_PAYLOAD);
    let mut reasm = LanVideoReassembler::new(key, nonce, stream_id, 0);

    let key_payload = vec![0x00, 0x00, 0x00, 0x01, 0x65, 0xAA, 0xBB];
    let p_payload = vec![0x00, 0x00, 0x00, 0x01, 0x41, 0x11, 0x22];

    // Establish initial sequence (seq 1).
    let f1 = frag.fragment_and_encrypt(&key_payload, 1, 1_000, true, false, 0, LanFecMode::Off);
    let r1 = reasm.feed_datagram(&f1.datagrams[0], 0);
    assert_eq!(r1.status, LanReassembleStatus::Completed);
    assert!(!r1.should_request_idr);
    assert!(!r1.reference_loss_detected);

    // t = 0ms: seq 2 is lost, seq 3 (P-frame) arrives -> first loss requests IDR immediately.
    let f3 = frag.fragment_and_encrypt(&p_payload, 3, 17_000, false, false, 0, LanFecMode::Off);
    let r3 = reasm.feed_datagram(&f3.datagrams[0], 1_000);
    assert!(r3.should_request_idr);
    assert!(r3.reference_loss_detected);
    assert!(reasm.take_reference_loss_detected());
    assert!(!reasm.has_pending_deferred_idr());

    // t = 40ms: recovery IDR (seq 4) clears recovery state.
    let f4 = frag.fragment_and_encrypt(&key_payload, 4, 41_000, true, true, 0, LanFecMode::Off);
    let r4 = reasm.feed_datagram(&f4.datagrams[0], 41_000);
    assert_eq!(r4.status, LanReassembleStatus::Completed);
    assert!(!r4.should_request_idr);
    assert!(!r4.reference_loss_detected);
    assert!(!reasm.has_pending_deferred_idr());

    // t = 100ms (inside 250ms cooldown): seq 5 is lost, seq 6 (P-frame) arrives.
    // IDR request is throttled, but reference_loss_detected MUST still be true and deferred IDR armed.
    let f6 = frag.fragment_and_encrypt(&p_payload, 6, 101_000, false, false, 0, LanFecMode::Off);
    let r6 = reasm.feed_datagram(&f6.datagrams[0], 101_000);
    assert!(!r6.should_request_idr);
    assert!(r6.reference_loss_detected);
    assert!(reasm.take_reference_loss_detected());
    assert!(reasm.has_pending_deferred_idr());

    // Before cooldown elapses, poll_deferred_idr must stay false.
    assert!(!reasm.poll_deferred_idr(1_000 + K_LAN_IDR_THROTTLE_US - 1));
    assert!(reasm.has_pending_deferred_idr());

    // Once cooldown elapses, poll_deferred_idr fires once and clears the pending flag.
    assert!(reasm.poll_deferred_idr(1_000 + K_LAN_IDR_THROTTLE_US));
    assert!(!reasm.has_pending_deferred_idr());
    assert!(!reasm.poll_deferred_idr(1_000 + K_LAN_IDR_THROTTLE_US + 10_000));

    // Verify a keyframe arriving during cooldown clears pending_deferred_idr without firing.
    let f8 = frag.fragment_and_encrypt(&p_payload, 8, 260_000, false, false, 0, LanFecMode::Off);
    let r8 = reasm.feed_datagram(&f8.datagrams[0], 260_000);
    assert!(!r8.should_request_idr);
    assert!(r8.reference_loss_detected);
    assert!(reasm.has_pending_deferred_idr());
    let f9 = frag.fragment_and_encrypt(&key_payload, 9, 280_000, true, true, 0, LanFecMode::Off);
    let r9 = reasm.feed_datagram(&f9.datagrams[0], 280_000);
    assert_eq!(r9.status, LanReassembleStatus::Completed);
    assert!(!reasm.has_pending_deferred_idr());
    assert!(!reasm.poll_deferred_idr(1_000 + 2 * K_LAN_IDR_THROTTLE_US + 10_000));
}
