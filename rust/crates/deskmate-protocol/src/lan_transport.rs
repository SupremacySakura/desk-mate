//! Mutual-authentication LAN handshake, AEAD record stream, PIN guard, and transport arbiter.
//!
//! 1:1 port of `core/include/deskmate/lan_transport.hpp` and `core/src/lan_transport.cpp`.

use std::collections::HashMap;
use std::sync::{Arc, Mutex};

use crate::io::{ByteIo, IoResult, IoStatus, MonotonicClock, WriteCompletion};
use crate::lan_crypto::{
    aead_open, aead_seal, compute_device_fingerprint, constant_time_equal, ed25519_sign,
    ed25519_verify, hkdf_sha256, hmac_sha256, pbkdf2_hmac_sha256, secure_zero, x25519,
    x25519_public_key, Sha256, AEAD_KEY_SIZE, AEAD_NONCE_SIZE, AEAD_TAG_SIZE,
    ED25519_PUBLIC_KEY_SIZE, ED25519_SEED_SIZE, ED25519_SIGNATURE_SIZE, SHA256_DIGEST_SIZE,
    X25519_KEY_SIZE,
};
use crate::protocol::{decode_client_platform, ClientPlatform};

pub const K_LAN_HANDSHAKE_VERSION: u8 = 3;
pub const K_DEFAULT_PIN_PBKDF2_ITERATIONS: u32 = 100_000;
pub const K_PIN_MAX_CONSECUTIVE_FAILURES: u32 = 5;
pub const K_PIN_COOLDOWN_NS: u64 = 30_000_000_000;
pub const K_MAX_ENCRYPTED_RECORD_PAYLOAD: usize = 65_568;
pub const K_ENCRYPTED_RECORD_HEADER_SIZE: usize = 4;
pub const K_ENCRYPTED_RECORD_OVERHEAD: usize = K_ENCRYPTED_RECORD_HEADER_SIZE + AEAD_TAG_SIZE;

const K_MSG_TYPE_PAIR_HELLO: u8 = 0x01;
const K_MSG_TYPE_PAIR_PROOF: u8 = 0x02;
const K_MSG_TYPE_RECONNECT_HELLO: u8 = 0x03;
const K_MSG_TYPE_RECONNECT_ACK: u8 = 0x04;
const K_MSG_TYPE_RECONNECT_CONFIRM: u8 = 0x05;
const K_MAX_HANDSHAKE_BODY_BYTES: usize = 1024;
const K_MAX_DEVICE_NAME_BYTES: usize = 128;

fn proof_nonce_for_role(role: LanHandshakeRole) -> [u8; AEAD_NONCE_SIZE] {
    let mut nonce = [0u8; AEAD_NONCE_SIZE];
    nonce[0] = b'P';
    nonce[1] = b'R';
    nonce[2] = b'O';
    nonce[3] = b'F';
    nonce[11] = match role {
        LanHandshakeRole::Host => 0x01,
        LanHandshakeRole::Device => 0x02,
    };
    nonce
}

fn build_proof_sig_input(role: LanHandshakeRole, th1: &[u8; SHA256_DIGEST_SIZE]) -> Vec<u8> {
    const DOMAIN: &[u8] = b"DeskMate-LAN-v2-Proof";
    let mut out = Vec::with_capacity(DOMAIN.len() + 1 + th1.len());
    out.extend_from_slice(DOMAIN);
    out.push(role as u8);
    out.extend_from_slice(th1);
    out
}

fn compute_hello_transcript(
    mode: LanHandshakeMode,
    device_eph_pub: &[u8; X25519_KEY_SIZE],
    device_nonce: &[u8; 32],
    host_eph_pub: &[u8; X25519_KEY_SIZE],
    host_nonce: &[u8; 32],
) -> [u8; SHA256_DIGEST_SIZE] {
    let mut h = Sha256::new();
    h.update(b"DeskMate-LAN-v2-Hello");
    h.update(&[mode as u8]);
    h.update(device_eph_pub);
    h.update(device_nonce);
    h.update(host_eph_pub);
    h.update(host_nonce);
    h.finalize()
}

fn build_reconnect_client_sig_input(
    client_eph_pub: &[u8; X25519_KEY_SIZE],
    client_nonce: &[u8; 32],
    client_platform: u8,
    client_device_name: &str,
) -> Vec<u8> {
    const DOMAIN: &[u8] = b"DeskMate-LAN-v3-Reconnect-C";
    let mut out = Vec::with_capacity(DOMAIN.len() + 64 + 2 + client_device_name.len());
    out.extend_from_slice(DOMAIN);
    out.extend_from_slice(client_eph_pub);
    out.extend_from_slice(client_nonce);
    out.push(client_platform);
    out.push(client_device_name.len() as u8);
    out.extend_from_slice(client_device_name.as_bytes());
    out
}

#[allow(clippy::too_many_arguments)]
fn build_reconnect_host_sig_input(
    client_eph_pub: &[u8; X25519_KEY_SIZE],
    client_nonce: &[u8; 32],
    host_eph_pub: &[u8; X25519_KEY_SIZE],
    host_nonce: &[u8; 32],
    client_ed25519_pub: &[u8; ED25519_PUBLIC_KEY_SIZE],
    client_platform: u8,
    client_device_name: &str,
    host_platform: u8,
    host_device_name: &str,
) -> Vec<u8> {
    const DOMAIN: &[u8] = b"DeskMate-LAN-v3-Reconnect-H";
    let mut out = Vec::with_capacity(
        DOMAIN.len() + 160 + 4 + client_device_name.len() + host_device_name.len(),
    );
    out.extend_from_slice(DOMAIN);
    out.extend_from_slice(client_eph_pub);
    out.extend_from_slice(client_nonce);
    out.extend_from_slice(host_eph_pub);
    out.extend_from_slice(host_nonce);
    out.extend_from_slice(client_ed25519_pub);
    out.push(client_platform);
    out.push(client_device_name.len() as u8);
    out.extend_from_slice(client_device_name.as_bytes());
    out.push(host_platform);
    out.push(host_device_name.len() as u8);
    out.extend_from_slice(host_device_name.as_bytes());
    out
}

#[allow(clippy::too_many_arguments)]
fn compute_reconnect_transcript(
    client_eph_pub: &[u8; X25519_KEY_SIZE],
    client_nonce: &[u8; 32],
    host_eph_pub: &[u8; X25519_KEY_SIZE],
    host_nonce: &[u8; 32],
    client_ed25519_pub: &[u8; ED25519_PUBLIC_KEY_SIZE],
    host_ed25519_pub: &[u8; ED25519_PUBLIC_KEY_SIZE],
    client_platform: u8,
    client_device_name: &str,
    host_platform: u8,
    host_device_name: &str,
) -> [u8; SHA256_DIGEST_SIZE] {
    let mut h = Sha256::new();
    h.update(b"DeskMate-LAN-v3-Reconnect");
    h.update(client_eph_pub);
    h.update(client_nonce);
    h.update(host_eph_pub);
    h.update(host_nonce);
    h.update(client_ed25519_pub);
    h.update(host_ed25519_pub);
    h.update(&[client_platform, client_device_name.len() as u8]);
    h.update(client_device_name.as_bytes());
    h.update(&[host_platform, host_device_name.len() as u8]);
    h.update(host_device_name.as_bytes());
    h.finalize()
}

fn compute_reconnect_confirm_tag(
    shared: &[u8; X25519_KEY_SIZE],
    th: &[u8; SHA256_DIGEST_SIZE],
) -> [u8; SHA256_DIGEST_SIZE] {
    let mut k_confirm = [0u8; 32];
    let _ = hkdf_sha256(th, shared, b"deskmate-v3-reconnect-confirm", &mut k_confirm);
    const DOMAIN: &[u8] = b"DeskMate-LAN-v3-Reconnect-Confirm";
    let mut msg = Vec::with_capacity(DOMAIN.len() + th.len());
    msg.extend_from_slice(DOMAIN);
    msg.extend_from_slice(th);
    let tag = hmac_sha256(&k_confirm, &msg);
    secure_zero(&mut k_confirm);
    tag
}

// --- PinAttemptGuard ---

/// Type-erased hook so [`LanHandshakeConfig`] can hold a shared [`PinAttemptGuard`]
/// without threading a clock type parameter through every handshake configuration.
pub trait PinAttemptTracker: Send + Sync {
    fn can_attempt(&self) -> bool;
    fn record_failure(&self) -> bool;
    fn record_success(&self);
}

struct PinAttemptGuardState {
    failed_attempts: u32,
    pin_invalidated: bool,
    lockout_until_ns: Option<u64>,
}

/// Tracks consecutive PIN verification failures and enforces a cooldown
/// after `max_failures` failures (invalidating the current PIN).
pub struct PinAttemptGuard<C: MonotonicClock> {
    clock: C,
    max_failures: u32,
    cooldown_ns: u64,
    state: Mutex<PinAttemptGuardState>,
}

impl<C: MonotonicClock> PinAttemptGuard<C> {
    #[must_use]
    pub fn new(clock: C, max_failures: u32, cooldown_ns: u64) -> Self {
        Self {
            clock,
            max_failures: max_failures.max(1),
            cooldown_ns,
            state: Mutex::new(PinAttemptGuardState {
                failed_attempts: 0,
                pin_invalidated: false,
                lockout_until_ns: None,
            }),
        }
    }

    #[must_use]
    pub fn with_defaults(clock: C) -> Self {
        Self::new(clock, K_PIN_MAX_CONSECUTIVE_FAILURES, K_PIN_COOLDOWN_NS)
    }

    #[must_use]
    pub fn is_locked_out(&self) -> bool {
        let state = self.state.lock().unwrap();
        state
            .lockout_until_ns
            .is_some_and(|until| self.clock.now_ns() < until)
    }

    #[must_use]
    pub fn can_attempt(&self) -> bool {
        let state = self.state.lock().unwrap();
        let locked = state
            .lockout_until_ns
            .is_some_and(|until| self.clock.now_ns() < until);
        !locked && !state.pin_invalidated
    }

    #[must_use]
    pub fn pin_invalidated(&self) -> bool {
        self.state.lock().unwrap().pin_invalidated
    }

    #[must_use]
    pub fn failed_attempts(&self) -> u32 {
        self.state.lock().unwrap().failed_attempts
    }

    #[must_use]
    pub fn cooldown_remaining_ns(&self) -> u64 {
        let state = self.state.lock().unwrap();
        let Some(until) = state.lockout_until_ns else {
            return 0;
        };
        until.saturating_sub(self.clock.now_ns())
    }

    /// Returns `true` if this failure triggered lockout / PIN invalidation.
    pub fn record_failure(&self) -> bool {
        let mut state = self.state.lock().unwrap();
        state.failed_attempts = state.failed_attempts.saturating_add(1);
        if state.failed_attempts >= self.max_failures {
            state.pin_invalidated = true;
            state.lockout_until_ns = Some(self.clock.now_ns().saturating_add(self.cooldown_ns));
            return true;
        }
        false
    }

    pub fn record_success(&self) {
        let mut state = self.state.lock().unwrap();
        state.failed_attempts = 0;
        state.pin_invalidated = false;
        state.lockout_until_ns = None;
    }

    pub fn reset_for_new_pin(&self) {
        let mut state = self.state.lock().unwrap();
        state.failed_attempts = 0;
        state.pin_invalidated = false;
        if let Some(until) = state.lockout_until_ns {
            if self.clock.now_ns() >= until {
                state.lockout_until_ns = None;
            }
        }
    }
}

impl<C: MonotonicClock + Send + Sync> PinAttemptTracker for PinAttemptGuard<C> {
    fn can_attempt(&self) -> bool {
        Self::can_attempt(self)
    }

    fn record_failure(&self) -> bool {
        Self::record_failure(self)
    }

    fn record_success(&self) {
        Self::record_success(self)
    }
}

#[derive(Debug, Clone, Copy, PartialEq, Eq, Hash)]
#[repr(u8)]
pub enum LanHandshakeRole {
    Host = 1,
    Device = 2,
}

#[derive(Debug, Clone, Copy, PartialEq, Eq, Hash)]
#[repr(u8)]
pub enum LanHandshakeMode {
    FirstPairPin = 1,
    FirstPairQr = 2,
    TrustedReconnect = 3,
}

#[derive(Debug, Clone, Copy, PartialEq, Eq, Hash)]
#[repr(u8)]
pub enum LanHandshakeState {
    Idle = 0,
    InProgress = 1,
    Completed = 2,
    Failed = 3,
}

#[derive(Debug, Clone, Copy, PartialEq, Eq, Hash)]
#[repr(u8)]
pub enum LanHandshakeError {
    None = 0,
    InvalidConfiguration = 1,
    IoError = 2,
    MalformedMessage = 3,
    ModeMismatch = 4,
    KeyExchangeFailed = 5,
    AuthenticationFailed = 6,
    UntrustedPeer = 7,
    PinLockedOut = 8,
    Timeout = 9,
}

#[derive(Debug, Clone, PartialEq, Eq)]
pub struct LanPeerIdentity {
    pub ed25519_public: [u8; ED25519_PUBLIC_KEY_SIZE],
    pub fingerprint: String,
    pub device_name: String,
    pub platform: ClientPlatform,
}

impl Default for LanPeerIdentity {
    fn default() -> Self {
        Self {
            ed25519_public: [0u8; ED25519_PUBLIC_KEY_SIZE],
            fingerprint: String::new(),
            device_name: String::new(),
            platform: ClientPlatform::Unknown,
        }
    }
}

#[derive(Debug, Clone, PartialEq, Eq, Default)]
pub struct LanSessionKeys {
    pub k_tcp_h2c: [u8; AEAD_KEY_SIZE],
    pub k_tcp_c2h: [u8; AEAD_KEY_SIZE],
    pub k_udp_video: [u8; AEAD_KEY_SIZE],
    pub session_nonce: u32,
    pub peer: LanPeerIdentity,
}

impl Drop for LanSessionKeys {
    fn drop(&mut self) {
        secure_zero(&mut self.k_tcp_h2c);
        secure_zero(&mut self.k_tcp_c2h);
        secure_zero(&mut self.k_udp_video);
    }
}

pub type TrustVerifier = Box<dyn Fn(&[u8; ED25519_PUBLIC_KEY_SIZE]) -> bool + Send>;

pub struct LanHandshakeConfig {
    pub role: LanHandshakeRole,
    pub mode: LanHandshakeMode,
    pub ed25519_seed: [u8; ED25519_SEED_SIZE],
    pub ed25519_public: [u8; ED25519_PUBLIC_KEY_SIZE],
    pub ephemeral_x25519_private: [u8; X25519_KEY_SIZE],
    pub random_nonce: [u8; 32],
    pub device_name: String,
    pub platform: ClientPlatform,
    pub pin: String,
    pub pbkdf2_iterations: u32,
    pub pin_guard: Option<Arc<dyn PinAttemptTracker>>,
    pub qr_token: [u8; 16],
    pub trust_verifier: Option<TrustVerifier>,
}

impl Default for LanHandshakeConfig {
    fn default() -> Self {
        Self {
            role: LanHandshakeRole::Host,
            mode: LanHandshakeMode::FirstPairPin,
            ed25519_seed: [0u8; ED25519_SEED_SIZE],
            ed25519_public: [0u8; ED25519_PUBLIC_KEY_SIZE],
            ephemeral_x25519_private: [0u8; X25519_KEY_SIZE],
            random_nonce: [0u8; 32],
            device_name: String::new(),
            platform: ClientPlatform::Unknown,
            pin: String::new(),
            pbkdf2_iterations: K_DEFAULT_PIN_PBKDF2_ITERATIONS,
            pin_guard: None,
            qr_token: [0u8; 16],
            trust_verifier: None,
        }
    }
}

impl Drop for LanHandshakeConfig {
    fn drop(&mut self) {
        secure_zero(&mut self.ed25519_seed);
        secure_zero(&mut self.ephemeral_x25519_private);
        secure_zero(&mut self.qr_token);
        if !self.pin.is_empty() {
            // SAFETY: overwriting UTF-8 bytes with ASCII '\0' preserves valid UTF-8.
            unsafe { secure_zero(self.pin.as_bytes_mut()) };
        }
    }
}

#[derive(Debug, Clone, Copy, PartialEq, Eq)]
enum HandshakeStep {
    Idle,
    WaitPeerHello,
    WaitPeerProof,
    WaitReconnectHello,
    WaitReconnectAck,
    WaitReconnectConfirm,
    FlushFinalTx,
    Done,
}

/// Pure [`ByteIo`]-driven, non-blocking mutual-authentication handshake state machine.
pub struct LanHandshake {
    config: LanHandshakeConfig,
    state: LanHandshakeState,
    error: LanHandshakeError,
    step: HandshakeStep,
    host_pair_hello_sent: bool,
    pin_attempt_settled: bool,

    local_eph_pub: [u8; X25519_KEY_SIZE],
    peer_eph_pub: [u8; X25519_KEY_SIZE],
    peer_nonce: [u8; 32],
    shared_secret: [u8; X25519_KEY_SIZE],
    th1: [u8; SHA256_DIGEST_SIZE],
    k_auth: [u8; AEAD_KEY_SIZE],
    pending_reconnect_th: [u8; SHA256_DIGEST_SIZE],
    expected_confirm_tag: [u8; SHA256_DIGEST_SIZE],
    pending_reconnect_peer: Option<LanPeerIdentity>,

    tx_buf: Vec<u8>,
    tx_offset: usize,
    rx_buf: Vec<u8>,

    pending_result: Option<LanSessionKeys>,
    result: Option<LanSessionKeys>,
}

impl LanHandshake {
    #[must_use]
    pub fn new(config: LanHandshakeConfig) -> Self {
        Self {
            config,
            state: LanHandshakeState::Idle,
            error: LanHandshakeError::None,
            step: HandshakeStep::Idle,
            host_pair_hello_sent: false,
            pin_attempt_settled: false,
            local_eph_pub: [0u8; X25519_KEY_SIZE],
            peer_eph_pub: [0u8; X25519_KEY_SIZE],
            peer_nonce: [0u8; 32],
            shared_secret: [0u8; X25519_KEY_SIZE],
            th1: [0u8; SHA256_DIGEST_SIZE],
            k_auth: [0u8; AEAD_KEY_SIZE],
            pending_reconnect_th: [0u8; SHA256_DIGEST_SIZE],
            expected_confirm_tag: [0u8; SHA256_DIGEST_SIZE],
            pending_reconnect_peer: None,
            tx_buf: Vec::new(),
            tx_offset: 0,
            rx_buf: Vec::new(),
            pending_result: None,
            result: None,
        }
    }

    pub fn start(&mut self) {
        if self.state != LanHandshakeState::Idle {
            return;
        }
        if self.config.device_name.len() > K_MAX_DEVICE_NAME_BYTES {
            self.fail(LanHandshakeError::InvalidConfiguration);
            return;
        }
        if self.config.mode == LanHandshakeMode::FirstPairPin {
            if self.config.pin.is_empty() || self.config.pbkdf2_iterations == 0 {
                self.fail(LanHandshakeError::InvalidConfiguration);
                return;
            }
            if let Some(ref guard) = self.config.pin_guard {
                if !guard.can_attempt() {
                    self.fail(LanHandshakeError::PinLockedOut);
                    return;
                }
            }
        } else if self.config.mode == LanHandshakeMode::TrustedReconnect
            && self.config.trust_verifier.is_none()
        {
            self.fail(LanHandshakeError::InvalidConfiguration);
            return;
        }

        x25519_public_key(
            &self.config.ephemeral_x25519_private,
            &mut self.local_eph_pub,
        );
        self.state = LanHandshakeState::InProgress;

        if self.config.mode == LanHandshakeMode::TrustedReconnect {
            if self.config.role == LanHandshakeRole::Device {
                self.begin_reconnect_device();
            } else {
                self.step = HandshakeStep::WaitReconnectHello;
            }
        } else if self.config.role == LanHandshakeRole::Device {
            self.begin_first_pair_device();
        } else {
            self.step = HandshakeStep::WaitPeerHello;
        }
    }

    pub fn pump(&mut self, io: &mut dyn ByteIo) {
        if matches!(
            self.state,
            LanHandshakeState::Idle | LanHandshakeState::Failed | LanHandshakeState::Completed
        ) {
            return;
        }
        if !self.flush_tx(io) {
            return;
        }
        if self.step == HandshakeStep::FlushFinalTx {
            if self.tx_offset == self.tx_buf.len() {
                self.result = self.pending_result.take();
                self.state = LanHandshakeState::Completed;
                self.step = HandshakeStep::Done;
            }
            return;
        }

        while self.state == LanHandshakeState::InProgress
            && self.step != HandshakeStep::FlushFinalTx
        {
            let Some((msg_type, body)) = self.read_next_frame(io) else {
                return;
            };
            match self.step {
                HandshakeStep::WaitPeerHello => {
                    if msg_type != K_MSG_TYPE_PAIR_HELLO {
                        self.fail(LanHandshakeError::MalformedMessage);
                        return;
                    }
                    self.handle_first_pair_hello(&body);
                }
                HandshakeStep::WaitPeerProof => {
                    if msg_type != K_MSG_TYPE_PAIR_PROOF {
                        self.fail(LanHandshakeError::MalformedMessage);
                        return;
                    }
                    self.handle_first_pair_proof(io, &body);
                }
                HandshakeStep::WaitReconnectHello => {
                    if msg_type != K_MSG_TYPE_RECONNECT_HELLO {
                        self.fail(LanHandshakeError::MalformedMessage);
                        return;
                    }
                    self.handle_reconnect_hello(&body);
                }
                HandshakeStep::WaitReconnectAck => {
                    if msg_type != K_MSG_TYPE_RECONNECT_ACK {
                        self.fail(LanHandshakeError::MalformedMessage);
                        return;
                    }
                    self.handle_reconnect_ack(io, &body);
                }
                HandshakeStep::WaitReconnectConfirm => {
                    if msg_type != K_MSG_TYPE_RECONNECT_CONFIRM {
                        self.fail(LanHandshakeError::MalformedMessage);
                        return;
                    }
                    self.handle_reconnect_confirm(io, &body);
                }
                HandshakeStep::FlushFinalTx | HandshakeStep::Idle | HandshakeStep::Done => {
                    return;
                }
            }
            if matches!(
                self.state,
                LanHandshakeState::Failed | LanHandshakeState::Completed
            ) || self.step == HandshakeStep::FlushFinalTx
            {
                return;
            }
            if !self.flush_tx(io) {
                return;
            }
        }
    }

    pub fn abort(&mut self, err: LanHandshakeError) {
        if self.state == LanHandshakeState::InProgress {
            self.fail(err);
        }
    }

    pub fn cancel_pin_session(&mut self) {
        self.pin_attempt_settled = true;
        if self.state == LanHandshakeState::InProgress {
            self.fail(LanHandshakeError::AuthenticationFailed);
        }
    }

    #[must_use]
    pub const fn state(&self) -> LanHandshakeState {
        self.state
    }

    #[must_use]
    pub const fn error(&self) -> LanHandshakeError {
        self.error
    }

    #[must_use]
    pub const fn session_keys(&self) -> Option<&LanSessionKeys> {
        self.result.as_ref()
    }

    fn fail(&mut self, err: LanHandshakeError) {
        if self.config.role == LanHandshakeRole::Host
            && self.config.mode == LanHandshakeMode::FirstPairPin
            && self.host_pair_hello_sent
            && !self.pin_attempt_settled
        {
            if let Some(ref guard) = self.config.pin_guard {
                self.pin_attempt_settled = true;
                if err != LanHandshakeError::PinLockedOut {
                    let _ = guard.record_failure();
                }
            }
        }
        self.state = LanHandshakeState::Failed;
        self.error = err;
        self.step = HandshakeStep::Done;
        self.tx_buf.clear();
        self.tx_offset = 0;
        self.rx_buf.clear();
        secure_zero(&mut self.expected_confirm_tag);
        self.pending_reconnect_peer = None;
        self.pending_result = None;
    }

    fn queue_frame(&mut self, msg_type: u8, body: &[u8]) -> bool {
        if body.len() > K_MAX_HANDSHAKE_BODY_BYTES {
            self.fail(LanHandshakeError::InvalidConfiguration);
            return false;
        }
        let payload_len = (1 + body.len()) as u16;
        self.tx_buf.extend_from_slice(&payload_len.to_le_bytes());
        self.tx_buf.push(msg_type);
        self.tx_buf.extend_from_slice(body);
        true
    }

    fn flush_tx(&mut self, io: &mut dyn ByteIo) -> bool {
        while self.tx_offset < self.tx_buf.len() {
            let rem = &self.tx_buf[self.tx_offset..];
            let res = io.write(rem);
            if res.status == IoStatus::WouldBlock {
                return true;
            }
            if res.status != IoStatus::Ok || res.bytes == 0 || res.bytes > rem.len() {
                self.fail(LanHandshakeError::IoError);
                return false;
            }
            self.tx_offset += res.bytes;
        }
        self.tx_buf.clear();
        self.tx_offset = 0;
        true
    }

    fn read_next_frame(&mut self, io: &mut dyn ByteIo) -> Option<(u8, Vec<u8>)> {
        loop {
            if self.rx_buf.len() >= 2 {
                let len = u16::from_le_bytes([self.rx_buf[0], self.rx_buf[1]]) as usize;
                if len == 0 || len > K_MAX_HANDSHAKE_BODY_BYTES + 1 {
                    self.fail(LanHandshakeError::MalformedMessage);
                    return None;
                }
                if self.rx_buf.len() >= 2 + len {
                    let msg_type = self.rx_buf[2];
                    let body = self.rx_buf[3..2 + len].to_vec();
                    self.rx_buf.drain(0..2 + len);
                    return Some((msg_type, body));
                }
            }
            let want = if self.rx_buf.len() >= 2 {
                let len = u16::from_le_bytes([self.rx_buf[0], self.rx_buf[1]]) as usize;
                2 + len - self.rx_buf.len()
            } else {
                2 - self.rx_buf.len()
            };
            let mut tmp = [0u8; 512];
            let to_read = want.min(tmp.len());
            let res = io.read(&mut tmp[..to_read]);
            if res.status == IoStatus::WouldBlock {
                return None;
            }
            if res.status != IoStatus::Ok || res.bytes == 0 || res.bytes > to_read {
                self.fail(LanHandshakeError::IoError);
                return None;
            }
            self.rx_buf.extend_from_slice(&tmp[..res.bytes]);
        }
    }

    fn begin_first_pair_device(&mut self) {
        let mut body = Vec::with_capacity(66);
        body.push(K_LAN_HANDSHAKE_VERSION);
        body.push(self.config.mode as u8);
        body.extend_from_slice(&self.local_eph_pub);
        body.extend_from_slice(&self.config.random_nonce);
        if !self.queue_frame(K_MSG_TYPE_PAIR_HELLO, &body) {
            return;
        }
        self.step = HandshakeStep::WaitPeerHello;
    }

    fn begin_reconnect_device(&mut self) {
        let local_platform_byte = self.config.platform as u8;
        let sig_input = build_reconnect_client_sig_input(
            &self.local_eph_pub,
            &self.config.random_nonce,
            local_platform_byte,
            &self.config.device_name,
        );
        let mut sig = [0u8; ED25519_SIGNATURE_SIZE];
        ed25519_sign(
            &self.config.ed25519_seed,
            &self.config.ed25519_public,
            &sig_input,
            &mut sig,
        );
        let mut body =
            Vec::with_capacity(1 + 32 + 32 + 32 + 64 + 2 + self.config.device_name.len());
        body.push(K_LAN_HANDSHAKE_VERSION);
        body.extend_from_slice(&self.local_eph_pub);
        body.extend_from_slice(&self.config.random_nonce);
        body.extend_from_slice(&self.config.ed25519_public);
        body.extend_from_slice(&sig);
        body.push(local_platform_byte);
        body.push(self.config.device_name.len() as u8);
        body.extend_from_slice(self.config.device_name.as_bytes());
        if !self.queue_frame(K_MSG_TYPE_RECONNECT_HELLO, &body) {
            return;
        }
        self.step = HandshakeStep::WaitReconnectAck;
    }

    fn compute_first_pair_k_auth(
        &self,
        shared: &[u8; X25519_KEY_SIZE],
        th1: &[u8; SHA256_DIGEST_SIZE],
        out_k_auth: &mut [u8; AEAD_KEY_SIZE],
    ) -> bool {
        if self.config.mode == LanHandshakeMode::FirstPairPin {
            let mut pin_key = [0u8; 32];
            if !pbkdf2_hmac_sha256(
                self.config.pin.as_bytes(),
                th1,
                self.config.pbkdf2_iterations,
                &mut pin_key,
            ) {
                return false;
            }
            let mut ikm = [0u8; 64];
            ikm[..32].copy_from_slice(shared);
            ikm[32..64].copy_from_slice(&pin_key);
            let ok = hkdf_sha256(th1, &ikm, b"deskmate-v2-pair-auth", out_k_auth);
            secure_zero(&mut pin_key);
            secure_zero(&mut ikm);
            return ok;
        }
        let mut ikm = [0u8; 48];
        ikm[..32].copy_from_slice(shared);
        ikm[32..48].copy_from_slice(&self.config.qr_token);
        let ok = hkdf_sha256(th1, &ikm, b"deskmate-v2-pair-auth", out_k_auth);
        secure_zero(&mut ikm);
        ok
    }

    fn derive_session_keys(
        &mut self,
        io: &mut dyn ByteIo,
        shared: &[u8; X25519_KEY_SIZE],
        transcript_hash: &[u8; SHA256_DIGEST_SIZE],
        peer: LanPeerIdentity,
    ) {
        let mut keys = LanSessionKeys {
            peer,
            ..Default::default()
        };
        let _ = hkdf_sha256(
            transcript_hash,
            shared,
            b"deskmate-v2-tcp-h2c",
            &mut keys.k_tcp_h2c,
        );
        let _ = hkdf_sha256(
            transcript_hash,
            shared,
            b"deskmate-v2-tcp-c2h",
            &mut keys.k_tcp_c2h,
        );
        let _ = hkdf_sha256(
            transcript_hash,
            shared,
            b"deskmate-v2-udp-video",
            &mut keys.k_udp_video,
        );
        let mut nonce_bytes = [0u8; 4];
        let _ = hkdf_sha256(
            transcript_hash,
            shared,
            b"deskmate-v2-session-nonce",
            &mut nonce_bytes,
        );
        keys.session_nonce = u32::from_le_bytes(nonce_bytes);
        if keys.session_nonce == 0 {
            keys.session_nonce = 1;
        }
        self.pending_result = Some(keys);
        if !self.flush_tx(io) {
            return;
        }
        if self.tx_offset < self.tx_buf.len() {
            self.state = LanHandshakeState::InProgress;
            self.step = HandshakeStep::FlushFinalTx;
            return;
        }
        self.result = self.pending_result.take();
        self.state = LanHandshakeState::Completed;
        self.step = HandshakeStep::Done;
    }

    fn queue_local_pair_proof(&mut self) -> bool {
        let sig_input = build_proof_sig_input(self.config.role, &self.th1);
        let mut sig = [0u8; ED25519_SIGNATURE_SIZE];
        ed25519_sign(
            &self.config.ed25519_seed,
            &self.config.ed25519_public,
            &sig_input,
            &mut sig,
        );

        let mut plain = Vec::with_capacity(32 + 64 + 2 + self.config.device_name.len());
        plain.extend_from_slice(&self.config.ed25519_public);
        plain.extend_from_slice(&sig);
        plain.push(self.config.platform as u8);
        plain.push(self.config.device_name.len() as u8);
        plain.extend_from_slice(self.config.device_name.as_bytes());

        let mut wire_proof = vec![0u8; AEAD_TAG_SIZE + plain.len()];
        let nonce = proof_nonce_for_role(self.config.role);
        let (tag_slice, ct_slice) = wire_proof.split_at_mut(AEAD_TAG_SIZE);
        let tag_arr: &mut [u8; AEAD_TAG_SIZE] = tag_slice.try_into().unwrap();
        aead_seal(&self.k_auth, &nonce, &self.th1, &plain, ct_slice, tag_arr);
        secure_zero(&mut plain);

        self.queue_frame(K_MSG_TYPE_PAIR_PROOF, &wire_proof)
    }

    fn handle_first_pair_hello(&mut self, body: &[u8]) {
        if body.len() != 66 || body[0] != K_LAN_HANDSHAKE_VERSION {
            self.fail(LanHandshakeError::MalformedMessage);
            return;
        }
        if body[1] != self.config.mode as u8 {
            self.fail(LanHandshakeError::ModeMismatch);
            return;
        }
        self.peer_eph_pub.copy_from_slice(&body[2..34]);
        self.peer_nonce.copy_from_slice(&body[34..66]);

        let mut shared = [0u8; X25519_KEY_SIZE];
        if !x25519(
            &self.config.ephemeral_x25519_private,
            &self.peer_eph_pub,
            &mut shared,
        ) {
            self.fail(LanHandshakeError::KeyExchangeFailed);
            return;
        }
        self.shared_secret = shared;

        if self.config.role == LanHandshakeRole::Host {
            // Reply with Host Hello ONLY. Defer PBKDF2, k_auth, and Host PairProof
            // until the Client proves knowledge of the PIN/QR token first.
            let mut hello = Vec::with_capacity(66);
            hello.push(K_LAN_HANDSHAKE_VERSION);
            hello.push(self.config.mode as u8);
            hello.extend_from_slice(&self.local_eph_pub);
            hello.extend_from_slice(&self.config.random_nonce);
            if !self.queue_frame(K_MSG_TYPE_PAIR_HELLO, &hello) {
                return;
            }
            self.th1 = compute_hello_transcript(
                self.config.mode,
                &self.peer_eph_pub,
                &self.peer_nonce,
                &self.local_eph_pub,
                &self.config.random_nonce,
            );
            self.host_pair_hello_sent = true;
            self.step = HandshakeStep::WaitPeerProof;
            return;
        }

        self.th1 = compute_hello_transcript(
            self.config.mode,
            &self.local_eph_pub,
            &self.config.random_nonce,
            &self.peer_eph_pub,
            &self.peer_nonce,
        );
        let mut k_auth = [0u8; AEAD_KEY_SIZE];
        if !self.compute_first_pair_k_auth(&self.shared_secret, &self.th1, &mut k_auth) {
            self.fail(LanHandshakeError::AuthenticationFailed);
            return;
        }
        self.k_auth = k_auth;
        if !self.queue_local_pair_proof() {
            return;
        }
        self.step = HandshakeStep::WaitPeerProof;
    }

    fn handle_first_pair_proof(&mut self, io: &mut dyn ByteIo, body: &[u8]) {
        if self.config.role == LanHandshakeRole::Host
            && self.config.mode == LanHandshakeMode::FirstPairPin
        {
            if let Some(ref guard) = self.config.pin_guard {
                if !guard.can_attempt() {
                    self.fail(LanHandshakeError::PinLockedOut);
                    return;
                }
            }
        }
        if body.len() < AEAD_TAG_SIZE + 98
            || body.len() > AEAD_TAG_SIZE + 98 + K_MAX_DEVICE_NAME_BYTES
        {
            self.fail(LanHandshakeError::MalformedMessage);
            return;
        }
        if self.config.role == LanHandshakeRole::Host {
            let mut k_auth = [0u8; AEAD_KEY_SIZE];
            if !self.compute_first_pair_k_auth(&self.shared_secret, &self.th1, &mut k_auth) {
                self.fail(LanHandshakeError::AuthenticationFailed);
                return;
            }
            self.k_auth = k_auth;
        }

        let plain_len = body.len() - AEAD_TAG_SIZE;
        let mut plain = vec![0u8; plain_len];
        let peer_role = if self.config.role == LanHandshakeRole::Host {
            LanHandshakeRole::Device
        } else {
            LanHandshakeRole::Host
        };
        let nonce = proof_nonce_for_role(peer_role);
        let tag: &[u8; AEAD_TAG_SIZE] = body[..AEAD_TAG_SIZE].try_into().unwrap();
        if !aead_open(
            &self.k_auth,
            &nonce,
            &self.th1,
            &body[AEAD_TAG_SIZE..],
            tag,
            &mut plain,
        ) {
            self.fail(LanHandshakeError::AuthenticationFailed);
            return;
        }

        let mut peer_ed_pub = [0u8; ED25519_PUBLIC_KEY_SIZE];
        let mut peer_sig = [0u8; ED25519_SIGNATURE_SIZE];
        peer_ed_pub.copy_from_slice(&plain[0..32]);
        peer_sig.copy_from_slice(&plain[32..96]);
        let peer_platform = decode_client_platform(plain[96] as u32);
        let name_len = plain[97] as usize;
        if name_len > K_MAX_DEVICE_NAME_BYTES || 98 + name_len != plain.len() {
            secure_zero(&mut plain);
            self.fail(LanHandshakeError::MalformedMessage);
            return;
        }
        let peer_name = String::from_utf8_lossy(&plain[98..98 + name_len]).into_owned();
        secure_zero(&mut plain);

        let sig_input = build_proof_sig_input(peer_role, &self.th1);
        if !ed25519_verify(&peer_ed_pub, &sig_input, &peer_sig) {
            self.fail(LanHandshakeError::AuthenticationFailed);
            return;
        }

        if self.config.role == LanHandshakeRole::Host {
            if self.config.mode == LanHandshakeMode::FirstPairPin {
                if let Some(ref guard) = self.config.pin_guard {
                    guard.record_success();
                    self.pin_attempt_settled = true;
                }
            }
            if !self.queue_local_pair_proof() {
                return;
            }
        }

        let mut th2_hash = Sha256::new();
        th2_hash.update(&self.th1);
        if self.config.role == LanHandshakeRole::Host {
            th2_hash.update(&peer_ed_pub);
            th2_hash.update(&self.config.ed25519_public);
        } else {
            th2_hash.update(&self.config.ed25519_public);
            th2_hash.update(&peer_ed_pub);
        }
        let th2 = th2_hash.finalize();

        let peer = LanPeerIdentity {
            fingerprint: compute_device_fingerprint(&peer_ed_pub),
            ed25519_public: peer_ed_pub,
            device_name: peer_name,
            platform: peer_platform,
        };
        let shared = self.shared_secret;
        self.derive_session_keys(io, &shared, &th2, peer);
    }

    fn handle_reconnect_hello(&mut self, body: &[u8]) {
        if body.len() < 163 || body[0] != K_LAN_HANDSHAKE_VERSION {
            self.fail(LanHandshakeError::MalformedMessage);
            return;
        }
        self.peer_eph_pub.copy_from_slice(&body[1..33]);
        self.peer_nonce.copy_from_slice(&body[33..65]);
        let mut client_ed_pub = [0u8; ED25519_PUBLIC_KEY_SIZE];
        let mut client_sig = [0u8; ED25519_SIGNATURE_SIZE];
        client_ed_pub.copy_from_slice(&body[65..97]);
        client_sig.copy_from_slice(&body[97..161]);
        let client_platform_byte = body[161];
        let peer_platform = decode_client_platform(client_platform_byte as u32);
        let name_len = body[162] as usize;
        if name_len > K_MAX_DEVICE_NAME_BYTES || 163 + name_len != body.len() {
            self.fail(LanHandshakeError::MalformedMessage);
            return;
        }
        let peer_name = String::from_utf8_lossy(&body[163..163 + name_len]).into_owned();

        let trusted = self
            .config
            .trust_verifier
            .as_ref()
            .is_some_and(|v| v(&client_ed_pub));
        if !trusted {
            self.fail(LanHandshakeError::UntrustedPeer);
            return;
        }
        let client_sig_input = build_reconnect_client_sig_input(
            &self.peer_eph_pub,
            &self.peer_nonce,
            client_platform_byte,
            &peer_name,
        );
        if !ed25519_verify(&client_ed_pub, &client_sig_input, &client_sig) {
            self.fail(LanHandshakeError::AuthenticationFailed);
            return;
        }
        let mut shared = [0u8; X25519_KEY_SIZE];
        if !x25519(
            &self.config.ephemeral_x25519_private,
            &self.peer_eph_pub,
            &mut shared,
        ) {
            self.fail(LanHandshakeError::KeyExchangeFailed);
            return;
        }
        self.shared_secret = shared;

        let host_platform_byte = self.config.platform as u8;
        let host_sig_input = build_reconnect_host_sig_input(
            &self.peer_eph_pub,
            &self.peer_nonce,
            &self.local_eph_pub,
            &self.config.random_nonce,
            &client_ed_pub,
            client_platform_byte,
            &peer_name,
            host_platform_byte,
            &self.config.device_name,
        );
        let mut host_sig = [0u8; ED25519_SIGNATURE_SIZE];
        ed25519_sign(
            &self.config.ed25519_seed,
            &self.config.ed25519_public,
            &host_sig_input,
            &mut host_sig,
        );

        let mut ack = Vec::with_capacity(163 + self.config.device_name.len());
        ack.push(K_LAN_HANDSHAKE_VERSION);
        ack.extend_from_slice(&self.local_eph_pub);
        ack.extend_from_slice(&self.config.random_nonce);
        ack.extend_from_slice(&self.config.ed25519_public);
        ack.extend_from_slice(&host_sig);
        ack.push(host_platform_byte);
        ack.push(self.config.device_name.len() as u8);
        ack.extend_from_slice(self.config.device_name.as_bytes());

        if !self.queue_frame(K_MSG_TYPE_RECONNECT_ACK, &ack) {
            return;
        }

        self.pending_reconnect_th = compute_reconnect_transcript(
            &self.peer_eph_pub,
            &self.peer_nonce,
            &self.local_eph_pub,
            &self.config.random_nonce,
            &client_ed_pub,
            &self.config.ed25519_public,
            client_platform_byte,
            &peer_name,
            host_platform_byte,
            &self.config.device_name,
        );
        self.expected_confirm_tag =
            compute_reconnect_confirm_tag(&self.shared_secret, &self.pending_reconnect_th);

        self.pending_reconnect_peer = Some(LanPeerIdentity {
            fingerprint: compute_device_fingerprint(&client_ed_pub),
            ed25519_public: client_ed_pub,
            device_name: peer_name,
            platform: peer_platform,
        });
        self.step = HandshakeStep::WaitReconnectConfirm;
    }

    fn handle_reconnect_ack(&mut self, io: &mut dyn ByteIo, body: &[u8]) {
        if body.len() < 163 || body[0] != K_LAN_HANDSHAKE_VERSION {
            self.fail(LanHandshakeError::MalformedMessage);
            return;
        }
        self.peer_eph_pub.copy_from_slice(&body[1..33]);
        self.peer_nonce.copy_from_slice(&body[33..65]);
        let mut host_ed_pub = [0u8; ED25519_PUBLIC_KEY_SIZE];
        let mut host_sig = [0u8; ED25519_SIGNATURE_SIZE];
        host_ed_pub.copy_from_slice(&body[65..97]);
        host_sig.copy_from_slice(&body[97..161]);
        let host_platform_byte = body[161];
        let peer_platform = decode_client_platform(host_platform_byte as u32);
        let name_len = body[162] as usize;
        if name_len > K_MAX_DEVICE_NAME_BYTES || 163 + name_len != body.len() {
            self.fail(LanHandshakeError::MalformedMessage);
            return;
        }
        let peer_name = String::from_utf8_lossy(&body[163..163 + name_len]).into_owned();

        let trusted = self
            .config
            .trust_verifier
            .as_ref()
            .is_some_and(|v| v(&host_ed_pub));
        if !trusted {
            self.fail(LanHandshakeError::UntrustedPeer);
            return;
        }
        let client_platform_byte = self.config.platform as u8;
        let host_sig_input = build_reconnect_host_sig_input(
            &self.local_eph_pub,
            &self.config.random_nonce,
            &self.peer_eph_pub,
            &self.peer_nonce,
            &self.config.ed25519_public,
            client_platform_byte,
            &self.config.device_name,
            host_platform_byte,
            &peer_name,
        );
        if !ed25519_verify(&host_ed_pub, &host_sig_input, &host_sig) {
            self.fail(LanHandshakeError::AuthenticationFailed);
            return;
        }
        let mut shared = [0u8; X25519_KEY_SIZE];
        if !x25519(
            &self.config.ephemeral_x25519_private,
            &self.peer_eph_pub,
            &mut shared,
        ) {
            self.fail(LanHandshakeError::KeyExchangeFailed);
            return;
        }
        self.shared_secret = shared;

        let th = compute_reconnect_transcript(
            &self.local_eph_pub,
            &self.config.random_nonce,
            &self.peer_eph_pub,
            &self.peer_nonce,
            &self.config.ed25519_public,
            &host_ed_pub,
            client_platform_byte,
            &self.config.device_name,
            host_platform_byte,
            &peer_name,
        );
        let confirm_tag = compute_reconnect_confirm_tag(&self.shared_secret, &th);
        let mut confirm = [0u8; 1 + SHA256_DIGEST_SIZE];
        confirm[0] = K_LAN_HANDSHAKE_VERSION;
        confirm[1..].copy_from_slice(&confirm_tag);
        if !self.queue_frame(K_MSG_TYPE_RECONNECT_CONFIRM, &confirm) {
            return;
        }

        let peer = LanPeerIdentity {
            fingerprint: compute_device_fingerprint(&host_ed_pub),
            ed25519_public: host_ed_pub,
            device_name: peer_name,
            platform: peer_platform,
        };
        let shared = self.shared_secret;
        self.derive_session_keys(io, &shared, &th, peer);
    }

    fn handle_reconnect_confirm(&mut self, io: &mut dyn ByteIo, body: &[u8]) {
        if body.len() != 1 + SHA256_DIGEST_SIZE
            || body[0] != K_LAN_HANDSHAKE_VERSION
            || self.pending_reconnect_peer.is_none()
        {
            self.fail(LanHandshakeError::MalformedMessage);
            return;
        }
        let ok = constant_time_equal(&body[1..], &self.expected_confirm_tag);
        secure_zero(&mut self.expected_confirm_tag);
        if !ok {
            self.fail(LanHandshakeError::AuthenticationFailed);
            return;
        }
        let peer = self.pending_reconnect_peer.take().unwrap();
        let shared = self.shared_secret;
        let th = self.pending_reconnect_th;
        self.derive_session_keys(io, &shared, &th, peer);
    }
}

impl Drop for LanHandshake {
    fn drop(&mut self) {
        secure_zero(&mut self.shared_secret);
        secure_zero(&mut self.k_auth);
        secure_zero(&mut self.expected_confirm_tag);
        self.pending_reconnect_peer = None;
    }
}

// --- EncryptedByteIo ---

/// AEAD-encrypted [`ByteIo`] wrapper for LAN TCP control/session streams.
///
/// Wire format: `[u32_le ct_len (<= 65568)] [16B Poly1305 tag] [ct]`
/// Nonce (12B): `[u32_le session_nonce] [u64_le record_seq]`
pub struct EncryptedByteIo<I: ByteIo> {
    inner: I,
    tx_key: [u8; AEAD_KEY_SIZE],
    rx_key: [u8; AEAD_KEY_SIZE],
    session_nonce: u32,
    tx_seq: u64,
    rx_seq: u64,
    failed: bool,

    tx_buf: Vec<u8>,
    tx_offset: usize,
    tx_completion: Option<Box<dyn FnMut(WriteCompletion)>>,
    tx_completion_requested_bytes: usize,

    rx_wire_buf: Vec<u8>,
    rx_plain_buf: Vec<u8>,
    rx_plain_offset: usize,
}

impl<I: ByteIo> EncryptedByteIo<I> {
    #[must_use]
    pub fn new(
        inner: I,
        tx_key: [u8; AEAD_KEY_SIZE],
        rx_key: [u8; AEAD_KEY_SIZE],
        session_nonce: u32,
    ) -> Self {
        Self {
            inner,
            tx_key,
            rx_key,
            session_nonce,
            tx_seq: 0,
            rx_seq: 0,
            failed: false,
            tx_buf: Vec::new(),
            tx_offset: 0,
            tx_completion: None,
            tx_completion_requested_bytes: 0,
            rx_wire_buf: Vec::new(),
            rx_plain_buf: Vec::new(),
            rx_plain_offset: 0,
        }
    }

    pub fn inner(&self) -> &I {
        &self.inner
    }

    pub fn inner_mut(&mut self) -> &mut I {
        &mut self.inner
    }

    pub fn flush_tx(&mut self) -> IoStatus {
        if self.failed {
            return IoStatus::Error;
        }
        while self.tx_offset < self.tx_buf.len() {
            let rem = &self.tx_buf[self.tx_offset..];
            let res = self.inner.write(rem);
            if res.status == IoStatus::WouldBlock {
                return IoStatus::WouldBlock;
            }
            if res.status == IoStatus::Closed {
                self.lock_error(IoStatus::Closed);
                return IoStatus::Closed;
            }
            if res.status != IoStatus::Ok || res.bytes == 0 || res.bytes > rem.len() {
                self.lock_error(IoStatus::Error);
                return IoStatus::Error;
            }
            self.tx_offset += res.bytes;
        }
        self.tx_buf.clear();
        self.tx_offset = 0;
        let requested = self.tx_completion_requested_bytes;
        self.notify_tx_completion(IoStatus::Ok, requested);
        IoStatus::Ok
    }

    pub fn flush_pending_tx(&mut self) -> IoStatus {
        self.flush_tx()
    }

    #[must_use]
    pub fn has_pending_tx(&self) -> bool {
        self.tx_offset < self.tx_buf.len()
    }

    #[must_use]
    pub const fn failed(&self) -> bool {
        self.failed
    }

    #[must_use]
    pub const fn tx_record_seq(&self) -> u64 {
        self.tx_seq
    }

    #[must_use]
    pub const fn rx_record_seq(&self) -> u64 {
        self.rx_seq
    }

    fn make_record_nonce(session_nonce: u32, record_seq: u64) -> [u8; AEAD_NONCE_SIZE] {
        let mut nonce = [0u8; AEAD_NONCE_SIZE];
        nonce[0..4].copy_from_slice(&session_nonce.to_le_bytes());
        nonce[4..12].copy_from_slice(&record_seq.to_le_bytes());
        nonce
    }

    fn notify_tx_completion(&mut self, status: IoStatus, completed_bytes: usize) {
        let Some(mut cb) = self.tx_completion.take() else {
            return;
        };
        let requested = self.tx_completion_requested_bytes;
        self.tx_completion_requested_bytes = 0;
        cb(WriteCompletion {
            status,
            requested_bytes: requested,
            completed_bytes,
        });
    }

    fn lock_error(&mut self, tx_status: IoStatus) {
        self.notify_tx_completion(tx_status, 0);
        self.failed = true;
        self.tx_buf.clear();
        self.tx_offset = 0;
        self.rx_wire_buf.clear();
        if !self.rx_plain_buf.is_empty() {
            secure_zero(&mut self.rx_plain_buf);
            self.rx_plain_buf.clear();
        }
        self.rx_plain_offset = 0;
    }

    /// Variant that retains an owned completion callback until any buffered
    /// ciphertext drains to the underlying transport.
    pub fn write_with_owned_completion(
        &mut self,
        source: &[u8],
        on_complete: Option<Box<dyn FnMut(WriteCompletion)>>,
    ) -> IoResult {
        if self.failed {
            if let Some(mut cb) = on_complete {
                cb(WriteCompletion {
                    status: IoStatus::Error,
                    requested_bytes: source.len(),
                    completed_bytes: 0,
                });
            }
            return IoResult::error();
        }
        if source.is_empty() {
            if let Some(mut cb) = on_complete {
                cb(WriteCompletion {
                    status: IoStatus::Ok,
                    requested_bytes: 0,
                    completed_bytes: 0,
                });
            }
            return IoResult::ok(0);
        }
        if self.tx_offset < self.tx_buf.len() {
            let st = self.flush_tx();
            if st != IoStatus::Ok {
                if st == IoStatus::WouldBlock {
                    return IoResult::would_block();
                }
                if let Some(mut cb) = on_complete {
                    cb(WriteCompletion {
                        status: st,
                        requested_bytes: source.len(),
                        completed_bytes: 0,
                    });
                }
                return IoResult {
                    status: st,
                    bytes: 0,
                };
            }
        }
        if self.tx_seq == u64::MAX {
            self.lock_error(IoStatus::Error);
            if let Some(mut cb) = on_complete {
                cb(WriteCompletion {
                    status: IoStatus::Error,
                    requested_bytes: source.len(),
                    completed_bytes: 0,
                });
            }
            return IoResult::error();
        }

        let chunk_len = source.len().min(K_MAX_ENCRYPTED_RECORD_PAYLOAD);
        self.tx_buf
            .resize(K_ENCRYPTED_RECORD_OVERHEAD + chunk_len, 0);
        self.tx_offset = 0;
        self.tx_buf[0..4].copy_from_slice(&(chunk_len as u32).to_le_bytes());

        let seq = self.tx_seq;
        self.tx_seq += 1;
        let nonce = Self::make_record_nonce(self.session_nonce, seq);
        let (hdr_and_tag, ct_slice) = self.tx_buf.split_at_mut(K_ENCRYPTED_RECORD_OVERHEAD);
        let (aad, tag_slice) = hdr_and_tag.split_at_mut(K_ENCRYPTED_RECORD_HEADER_SIZE);
        let tag_arr: &mut [u8; AEAD_TAG_SIZE] = tag_slice.try_into().unwrap();
        aead_seal(
            &self.tx_key,
            &nonce,
            aad,
            &source[..chunk_len],
            ct_slice,
            tag_arr,
        );

        let st = self.flush_tx();
        if st == IoStatus::Error || st == IoStatus::Closed {
            if let Some(mut cb) = on_complete {
                cb(WriteCompletion {
                    status: st,
                    requested_bytes: source.len(),
                    completed_bytes: 0,
                });
            }
            return IoResult {
                status: st,
                bytes: 0,
            };
        }
        if st == IoStatus::WouldBlock {
            self.tx_completion = on_complete;
            self.tx_completion_requested_bytes = chunk_len;
        } else if let Some(mut cb) = on_complete {
            cb(WriteCompletion {
                status: IoStatus::Ok,
                requested_bytes: chunk_len,
                completed_bytes: chunk_len,
            });
        }
        IoResult::ok(chunk_len)
    }
}

impl<I: ByteIo> ByteIo for EncryptedByteIo<I> {
    fn read(&mut self, destination: &mut [u8]) -> IoResult {
        if self.failed {
            return IoResult::error();
        }
        if self.tx_offset < self.tx_buf.len() {
            let st = self.flush_tx();
            if st == IoStatus::Error || st == IoStatus::Closed {
                return IoResult {
                    status: st,
                    bytes: 0,
                };
            }
        }
        if destination.is_empty() {
            return IoResult::ok(0);
        }

        if self.rx_plain_offset < self.rx_plain_buf.len() {
            let avail = self.rx_plain_buf.len() - self.rx_plain_offset;
            let take = avail.min(destination.len());
            destination[..take].copy_from_slice(
                &self.rx_plain_buf[self.rx_plain_offset..self.rx_plain_offset + take],
            );
            self.rx_plain_offset += take;
            if self.rx_plain_offset == self.rx_plain_buf.len() {
                secure_zero(&mut self.rx_plain_buf);
                self.rx_plain_buf.clear();
                self.rx_plain_offset = 0;
            }
            return IoResult::ok(take);
        }

        loop {
            if self.rx_wire_buf.len() >= K_ENCRYPTED_RECORD_HEADER_SIZE {
                let ct_len = u32::from_le_bytes([
                    self.rx_wire_buf[0],
                    self.rx_wire_buf[1],
                    self.rx_wire_buf[2],
                    self.rx_wire_buf[3],
                ]) as usize;
                if ct_len == 0 || ct_len > K_MAX_ENCRYPTED_RECORD_PAYLOAD {
                    self.lock_error(IoStatus::Error);
                    return IoResult::error();
                }
                let record_size = K_ENCRYPTED_RECORD_OVERHEAD + ct_len;
                if self.rx_wire_buf.len() >= record_size {
                    if self.rx_seq == u64::MAX {
                        self.lock_error(IoStatus::Error);
                        return IoResult::error();
                    }
                    let seq = self.rx_seq;
                    self.rx_seq += 1;
                    let nonce = Self::make_record_nonce(self.session_nonce, seq);
                    self.rx_plain_buf.resize(ct_len, 0);
                    self.rx_plain_offset = 0;
                    let aad = &self.rx_wire_buf[..K_ENCRYPTED_RECORD_HEADER_SIZE];
                    let tag: &[u8; AEAD_TAG_SIZE] = self.rx_wire_buf
                        [K_ENCRYPTED_RECORD_HEADER_SIZE..K_ENCRYPTED_RECORD_OVERHEAD]
                        .try_into()
                        .unwrap();
                    let ct = &self.rx_wire_buf[K_ENCRYPTED_RECORD_OVERHEAD..record_size];
                    let ok = aead_open(&self.rx_key, &nonce, aad, ct, tag, &mut self.rx_plain_buf);
                    self.rx_wire_buf.drain(0..record_size);
                    if !ok {
                        self.lock_error(IoStatus::Error);
                        return IoResult::error();
                    }
                    let take = self.rx_plain_buf.len().min(destination.len());
                    destination[..take].copy_from_slice(&self.rx_plain_buf[..take]);
                    self.rx_plain_offset = take;
                    if self.rx_plain_offset == self.rx_plain_buf.len() {
                        secure_zero(&mut self.rx_plain_buf);
                        self.rx_plain_buf.clear();
                        self.rx_plain_offset = 0;
                    }
                    return IoResult::ok(take);
                }
            }

            let want = if self.rx_wire_buf.len() >= K_ENCRYPTED_RECORD_HEADER_SIZE {
                let ct_len = u32::from_le_bytes([
                    self.rx_wire_buf[0],
                    self.rx_wire_buf[1],
                    self.rx_wire_buf[2],
                    self.rx_wire_buf[3],
                ]) as usize;
                if ct_len == 0 || ct_len > K_MAX_ENCRYPTED_RECORD_PAYLOAD {
                    self.lock_error(IoStatus::Error);
                    return IoResult::error();
                }
                K_ENCRYPTED_RECORD_OVERHEAD + ct_len - self.rx_wire_buf.len()
            } else {
                K_ENCRYPTED_RECORD_HEADER_SIZE - self.rx_wire_buf.len()
            };

            let mut tmp = [0u8; 4096];
            let to_read = want.min(tmp.len());
            let res = self.inner.read(&mut tmp[..to_read]);
            if res.status == IoStatus::WouldBlock {
                return IoResult::would_block();
            }
            if res.status == IoStatus::Closed {
                return IoResult::closed();
            }
            if res.status != IoStatus::Ok || res.bytes == 0 || res.bytes > to_read {
                self.lock_error(IoStatus::Error);
                return IoResult::error();
            }
            self.rx_wire_buf.extend_from_slice(&tmp[..res.bytes]);
        }
    }

    fn write(&mut self, source: &[u8]) -> IoResult {
        self.write_with_owned_completion(source, None)
    }

    fn write_with_completion(
        &mut self,
        source: &[u8],
        on_complete: &mut dyn FnMut(WriteCompletion),
    ) -> IoResult {
        let result = self.write(source);
        if result.status != IoStatus::WouldBlock {
            let completed = result.bytes;
            let requested = if result.status == IoStatus::Ok {
                result.bytes
            } else {
                source.len()
            };
            on_complete(WriteCompletion {
                status: result.status,
                requested_bytes: requested,
                completed_bytes: completed,
            });
        }
        result
    }

    fn cancel(&mut self) {
        self.notify_tx_completion(IoStatus::Closed, 0);
        self.inner.cancel();
    }
}

impl<I: ByteIo> Drop for EncryptedByteIo<I> {
    fn drop(&mut self) {
        self.tx_completion = None;
        secure_zero(&mut self.tx_key);
        secure_zero(&mut self.rx_key);
        if !self.rx_plain_buf.is_empty() {
            secure_zero(&mut self.rx_plain_buf);
        }
    }
}

// --- DeviceTransportArbiter ---

#[derive(Debug, Clone, Copy, PartialEq, Eq, Hash, Default)]
#[repr(u8)]
pub enum TransportKind {
    #[default]
    None = 0,
    Usb = 1,
    Lan = 2,
}

#[derive(Debug, Clone, Copy, PartialEq, Eq, Hash, Default)]
#[repr(u8)]
pub enum TransportPreference {
    #[default]
    UsbFirst = 0,
    LanPreferred = 1,
    UsbOnly = 2,
    LanOnly = 3,
}

#[derive(Debug, Clone, Copy, PartialEq, Eq, Hash)]
#[repr(u8)]
pub enum ArbiterAction {
    NoChange = 0,
    ActivateUsb = 1,
    ActivateLan = 2,
    SwitchLanToUsb = 3,
    SwitchUsbToLan = 4,
    Disconnect = 5,
}

#[derive(Debug, Clone, Copy, PartialEq, Eq, Default)]
pub struct DeviceLinkState {
    pub usb_connected: bool,
    pub lan_connected: bool,
    pub lan_silenced: bool,
    pub active: TransportKind,
    pub preference: TransportPreference,
}

/// Arbitrates USB vs LAN transport for the same logical `device_id`.
#[derive(Debug, Default)]
pub struct DeviceTransportArbiter {
    devices: HashMap<String, DeviceLinkState>,
}

impl DeviceTransportArbiter {
    #[must_use]
    pub fn new() -> Self {
        Self::default()
    }

    fn reconcile(entry: &mut DeviceLinkState, allow_lan_fallback: bool) -> ArbiterAction {
        let prev = entry.active;
        let desired = match entry.preference {
            TransportPreference::UsbFirst => {
                if entry.usb_connected {
                    TransportKind::Usb
                } else if entry.lan_connected {
                    if prev == TransportKind::Usb && !allow_lan_fallback {
                        TransportKind::None
                    } else {
                        TransportKind::Lan
                    }
                } else {
                    TransportKind::None
                }
            }
            TransportPreference::LanPreferred => {
                if entry.lan_connected {
                    TransportKind::Lan
                } else if entry.usb_connected {
                    TransportKind::Usb
                } else {
                    TransportKind::None
                }
            }
            TransportPreference::UsbOnly => {
                if entry.usb_connected {
                    TransportKind::Usb
                } else {
                    TransportKind::None
                }
            }
            TransportPreference::LanOnly => {
                if entry.lan_connected {
                    TransportKind::Lan
                } else {
                    TransportKind::None
                }
            }
        };

        entry.active = desired;
        entry.lan_silenced = entry.lan_connected && desired != TransportKind::Lan;

        if desired == prev {
            return ArbiterAction::NoChange;
        }
        if desired == TransportKind::None {
            return ArbiterAction::Disconnect;
        }
        if prev == TransportKind::Lan && desired == TransportKind::Usb {
            return ArbiterAction::SwitchLanToUsb;
        }
        if prev == TransportKind::Usb && desired == TransportKind::Lan {
            return ArbiterAction::SwitchUsbToLan;
        }
        if desired == TransportKind::Usb {
            ArbiterAction::ActivateUsb
        } else {
            ArbiterAction::ActivateLan
        }
    }

    pub fn on_usb_connected(&mut self, device_id: &str) -> ArbiterAction {
        let entry = self.devices.entry(device_id.to_string()).or_default();
        entry.usb_connected = true;
        Self::reconcile(entry, true)
    }

    pub fn on_usb_disconnected(
        &mut self,
        device_id: &str,
        auto_fallback_lan: bool,
    ) -> ArbiterAction {
        let Some(entry) = self.devices.get_mut(device_id) else {
            return ArbiterAction::NoChange;
        };
        entry.usb_connected = false;
        Self::reconcile(entry, auto_fallback_lan)
    }

    pub fn on_lan_connected(&mut self, device_id: &str) -> ArbiterAction {
        let entry = self.devices.entry(device_id.to_string()).or_default();
        entry.lan_connected = true;
        Self::reconcile(entry, true)
    }

    pub fn on_lan_disconnected(&mut self, device_id: &str) -> ArbiterAction {
        let Some(entry) = self.devices.get_mut(device_id) else {
            return ArbiterAction::NoChange;
        };
        entry.lan_connected = false;
        Self::reconcile(entry, false)
    }

    pub fn set_preference(
        &mut self,
        device_id: &str,
        preference: TransportPreference,
    ) -> ArbiterAction {
        let entry = self.devices.entry(device_id.to_string()).or_default();
        entry.preference = preference;
        Self::reconcile(entry, true)
    }

    #[must_use]
    pub fn active_transport(&self, device_id: &str) -> TransportKind {
        self.devices
            .get(device_id)
            .map_or(TransportKind::None, |e| e.active)
    }

    #[must_use]
    pub fn is_lan_silenced(&self, device_id: &str) -> bool {
        self.devices.get(device_id).is_some_and(|e| e.lan_silenced)
    }

    #[must_use]
    pub fn link_state(&self, device_id: &str) -> Option<DeviceLinkState> {
        self.devices.get(device_id).copied()
    }
}
