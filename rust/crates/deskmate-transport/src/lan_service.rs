//! Shared LAN host/client service primitives: trusted identity store,
//! pairing session manager (PIN + one-time QR token), UDP pacing plan,
//! per-frame shard accounting, and LAN UDP lifecycle diagnostics.
//!
//! Pure-Rust port of the service state machines from
//! `apps/common/src/lan_host_service.cpp`.

use std::fs::{self, OpenOptions};
use std::io::{self, Write};
use std::path::Path;
use std::sync::atomic::{AtomicBool, AtomicU64, Ordering};
use std::sync::{Arc, Mutex};
use std::time::{SystemTime, UNIX_EPOCH};

use deskmate_protocol::io::{IoResult, IoStatus, MonotonicClock};
use deskmate_protocol::lan_crypto::{
    compute_device_fingerprint, constant_time_equal, ed25519_derive_public_key, hex_decode,
    hex_encode, secure_zero, ED25519_PUBLIC_KEY_SIZE, ED25519_SEED_SIZE,
};
use deskmate_protocol::lan_policy::{
    encode_pairing_uri, LanPairingEndpoint, K_DEFAULT_LAN_CONTROL_PORT,
};
use deskmate_protocol::lan_transport::{
    LanPeerIdentity, PinAttemptGuard, K_PIN_COOLDOWN_NS, K_PIN_MAX_CONSECUTIVE_FAILURES,
};
use deskmate_protocol::lan_video::K_LAN_VIDEO_SHARD_FLAG_FEC_PARITY;
use deskmate_protocol::protocol::ClientPlatform;

use crate::lan_socket::fill_os_random;
use crate::update_json::{parse_json, JsonVal};
use crate::utf8_path::{append_fs_suffix, utf8_to_fs_path};

pub const K_DEFAULT_PAIRING_QR_TTL_NS: u64 = 180_000_000_000;
pub const K_LAN_UDP_BIND_TIMEOUT_NS: u64 = 600_000_000;
pub const K_LAN_HANDSHAKE_TIMEOUT_NS: u64 = 10_000_000_000;
pub const K_LAN_PACING_MAX_INTERVAL_US: u32 = 250;

#[derive(Debug, Clone, PartialEq, Eq)]
pub struct TrustedLanDevice {
    pub fingerprint: String,
    pub ed25519_public: [u8; ED25519_PUBLIC_KEY_SIZE],
    pub device_name: String,
    pub platform: ClientPlatform,
    pub last_seen_epoch_s: i64,
}

/// Persists the host's long-term Ed25519 seed (32B, `chmod 0600` on POSIX) and
/// the list of paired trusted devices as JSON.
pub struct LanIdentityStore {
    path: String,
    loaded: bool,
    host_seed: [u8; ED25519_SEED_SIZE],
    host_public: [u8; ED25519_PUBLIC_KEY_SIZE],
    host_fingerprint: String,
    trusted_devices: Vec<TrustedLanDevice>,
    revocation_persist_dirty: AtomicBool,
    pending_revoked_fps: Mutex<Vec<String>>,
}

impl Drop for LanIdentityStore {
    fn drop(&mut self) {
        secure_zero(&mut self.host_seed);
    }
}

impl Default for LanIdentityStore {
    fn default() -> Self {
        Self::new()
    }
}

impl LanIdentityStore {
    #[must_use]
    pub fn new() -> Self {
        Self {
            path: String::new(),
            loaded: false,
            host_seed: [0u8; ED25519_SEED_SIZE],
            host_public: [0u8; ED25519_PUBLIC_KEY_SIZE],
            host_fingerprint: String::new(),
            trusted_devices: Vec::new(),
            revocation_persist_dirty: AtomicBool::new(false),
            pending_revoked_fps: Mutex::new(Vec::new()),
        }
    }

    fn clear_pending_persist(&self) {
        self.revocation_persist_dirty
            .store(false, Ordering::Release);
        self.pending_revoked_fps
            .lock()
            .unwrap_or_else(|e| e.into_inner())
            .clear();
    }

    /// Loads an existing identity/trust JSON file from `path`, or generates a
    /// new Ed25519 identity using the OS CSPRNG and persists it.
    pub fn load_or_create(&mut self, path: &str) -> Result<(), String> {
        let fs_path = utf8_to_fs_path(path);
        if fs_path.exists() {
            let content = fs::read_to_string(&fs_path)
                .map_err(|e| format!("failed to read identity store: {e}"))?;
            self.parse_json(&content)?;
            self.path = path.to_string();
            self.loaded = true;
            self.clear_pending_persist();
            return Ok(());
        }
        let mut seed = [0u8; ED25519_SEED_SIZE];
        fill_os_random(&mut seed).map_err(|e| format!("OS CSPRNG failed: {e}"))?;
        let res = self.load_or_create_with_seed(path, seed);
        secure_zero(&mut seed);
        res
    }

    /// Loads an existing identity/trust JSON file without creating a new one.
    pub fn load(&mut self, path: &str) -> Result<(), String> {
        let fs_path = utf8_to_fs_path(path);
        let content = fs::read_to_string(&fs_path)
            .map_err(|e| format!("failed to read identity store: {e}"))?;
        self.parse_json(&content)?;
        self.path = path.to_string();
        self.loaded = true;
        self.clear_pending_persist();
        Ok(())
    }

    /// Initializes the store with an explicit seed (deterministic for tests) or
    /// loads an existing JSON file from `path`.
    pub fn load_or_create_with_seed(
        &mut self,
        path: &str,
        fallback_seed: [u8; ED25519_SEED_SIZE],
    ) -> Result<(), String> {
        let fs_path = utf8_to_fs_path(path);
        if fs_path.exists() {
            let content = fs::read_to_string(&fs_path)
                .map_err(|e| format!("failed to read identity store: {e}"))?;
            self.parse_json(&content)?;
            self.path = path.to_string();
            self.loaded = true;
            self.clear_pending_persist();
            return Ok(());
        }
        self.host_seed = fallback_seed;
        ed25519_derive_public_key(&self.host_seed, &mut self.host_public);
        self.host_fingerprint = compute_device_fingerprint(&self.host_public);
        self.trusted_devices.clear();
        self.path = path.to_string();
        self.loaded = true;
        self.clear_pending_persist();
        self.save()
    }

    pub fn save(&self) -> Result<(), String> {
        if !self.loaded || self.path.is_empty() {
            return Err("identity store not loaded".to_string());
        }
        let target = utf8_to_fs_path(&self.path);
        if let Some(parent) = target.parent() {
            if !parent.as_os_str().is_empty() {
                fs::create_dir_all(parent)
                    .map_err(|e| format!("failed to create identity directory: {e}"))?;
            }
        }
        static IO_LOCK: Mutex<()> = Mutex::new(());
        static NEXT_TEMP: AtomicU64 = AtomicU64::new(0);
        let _io = IO_LOCK.lock().unwrap_or_else(|e| e.into_inner());
        let tmp = append_fs_suffix(
            &target,
            &format!(
                ".tmp.{}.{}",
                std::process::id(),
                NEXT_TEMP.fetch_add(1, Ordering::Relaxed)
            ),
        );
        let mut body = self.to_json().into_bytes();
        let result = write_private_file(&tmp, &target, &body);
        secure_zero(&mut body);
        if result.is_ok() {
            self.clear_pending_persist();
        }
        result.map_err(|e| format!("failed to save identity store: {e}"))
    }

    #[must_use]
    pub fn is_loaded(&self) -> bool {
        self.loaded
    }

    #[must_use]
    pub fn storage_path(&self) -> &str {
        &self.path
    }

    #[must_use]
    pub fn host_seed(&self) -> [u8; ED25519_SEED_SIZE] {
        self.host_seed
    }

    #[must_use]
    pub fn host_public_key(&self) -> [u8; ED25519_PUBLIC_KEY_SIZE] {
        self.host_public
    }

    #[must_use]
    pub fn host_fingerprint(&self) -> &str {
        &self.host_fingerprint
    }

    #[must_use]
    pub fn is_trusted(&self, ed25519_pub: &[u8; ED25519_PUBLIC_KEY_SIZE]) -> bool {
        self.trusted_devices
            .iter()
            .any(|d| constant_time_equal(&d.ed25519_public, ed25519_pub))
    }

    #[must_use]
    pub fn trusted_devices(&self) -> &[TrustedLanDevice] {
        &self.trusted_devices
    }

    #[must_use]
    pub fn trusted_count(&self) -> usize {
        self.trusted_devices.len()
    }

    pub fn trust_device(
        &mut self,
        peer: &LanPeerIdentity,
        last_seen_epoch_s: i64,
    ) -> Result<(), String> {
        let effective_epoch = if last_seen_epoch_s > 0 {
            last_seen_epoch_s
        } else {
            SystemTime::now()
                .duration_since(UNIX_EPOCH)
                .map_or(0, |d| d.as_secs() as i64)
        };
        let fp = compute_device_fingerprint(&peer.ed25519_public);
        if let Some(existing) = self
            .trusted_devices
            .iter_mut()
            .find(|d| d.ed25519_public == peer.ed25519_public)
        {
            existing.device_name = peer.device_name.clone();
            existing.platform = peer.platform;
            existing.last_seen_epoch_s = effective_epoch;
        } else {
            self.trusted_devices.push(TrustedLanDevice {
                fingerprint: fp,
                ed25519_public: peer.ed25519_public,
                device_name: peer.device_name.clone(),
                platform: peer.platform,
                last_seen_epoch_s: effective_epoch,
            });
        }
        self.save()
    }

    pub fn revoke_device(&mut self, fingerprint: &str) -> Result<bool, String> {
        let before = self.trusted_devices.len();
        self.trusted_devices
            .retain(|d| d.fingerprint != fingerprint);
        let removed = self.trusted_devices.len() != before;
        let matched_pending = {
            let mut pending = self
                .pending_revoked_fps
                .lock()
                .unwrap_or_else(|e| e.into_inner());
            let already_pending = pending.iter().any(|fp| fp == fingerprint);
            if removed && !already_pending {
                pending.push(fingerprint.to_string());
            }
            already_pending
        };
        if removed {
            self.revocation_persist_dirty.store(true, Ordering::Release);
        }
        let dirty = self.revocation_persist_dirty.load(Ordering::Acquire);
        if !removed && !matched_pending && !dirty {
            return Ok(false);
        }
        self.save()?;
        Ok(removed || matched_pending)
    }

    pub fn clear_trusted_devices(&mut self) -> Result<(), String> {
        {
            let mut pending = self
                .pending_revoked_fps
                .lock()
                .unwrap_or_else(|e| e.into_inner());
            for dev in &self.trusted_devices {
                if !pending.iter().any(|fp| fp == &dev.fingerprint) {
                    pending.push(dev.fingerprint.clone());
                }
            }
        }
        self.trusted_devices.clear();
        self.revocation_persist_dirty.store(true, Ordering::Release);
        self.save()
    }

    fn to_json(&self) -> String {
        let mut out = format!(
            "{{\n  \"version\": 2,\n  \"host_ed25519_seed\": \"{}\",\n  \"host_fingerprint\": \"{}\",\n  \"trusted_devices\": [",
            hex_encode(&self.host_seed),
            self.host_fingerprint
        );
        for (idx, dev) in self.trusted_devices.iter().enumerate() {
            if idx > 0 {
                out.push(',');
            }
            out.push_str(&format!(
                "\n    {{\n      \"fingerprint\": \"{}\",\n      \"ed25519_public\": \"{}\",\n      \"device_name\": \"{}\",\n      \"platform\": {},\n      \"last_seen_epoch_s\": {}\n    }}",
                json_escape_str(&dev.fingerprint),
                hex_encode(&dev.ed25519_public),
                json_escape_str(&dev.device_name),
                dev.platform as u8,
                dev.last_seen_epoch_s
            ));
        }
        if !self.trusted_devices.is_empty() {
            out.push_str("\n  ");
        }
        out.push_str("]\n}\n");
        out
    }

    fn parse_json(&mut self, content: &str) -> Result<(), String> {
        let mut json = parse_json(content).ok_or("invalid identity store JSON")?;
        let JsonVal::Object(ref mut fields) = json else {
            return Err("invalid identity store object".into());
        };
        let seed_pos = ["host_ed25519_seed", "host_seed_hex"]
            .iter()
            .find_map(|name| fields.iter().position(|(key, _)| key == name))
            .ok_or("missing host_ed25519_seed in identity store")?;
        let (_, seed_value) = fields.swap_remove(seed_pos);
        let JsonVal::String(seed_hex) = seed_value else {
            return Err("invalid host_ed25519_seed in identity store".into());
        };
        let mut seed_hex = seed_hex.into_bytes();
        let mut seed = Vec::new();
        let decoded = std::str::from_utf8(&seed_hex)
            .is_ok_and(|text| hex_decode(text, &mut seed) && seed.len() == ED25519_SEED_SIZE);
        secure_zero(&mut seed_hex);
        if !decoded {
            secure_zero(&mut seed);
            return Err("invalid host_ed25519_seed in identity store".into());
        }

        let trusted_devices = match json.find("trusted_devices") {
            None => Ok(Vec::new()),
            Some(JsonVal::Array(records)) => records.iter().map(parse_trusted_device).collect(),
            Some(_) => Err("invalid trusted_devices in identity store"),
        };
        if trusted_devices.is_ok() {
            self.host_seed.copy_from_slice(&seed);
            ed25519_derive_public_key(&self.host_seed, &mut self.host_public);
            self.host_fingerprint = compute_device_fingerprint(&self.host_public);
        }
        secure_zero(&mut seed);
        self.trusted_devices = trusted_devices?;
        Ok(())
    }
}

pub(crate) fn json_escape_str(input: &str) -> String {
    let mut out = String::with_capacity(input.len());
    for ch in input.chars() {
        match ch {
            '"' => out.push_str("\\\""),
            '\\' => out.push_str("\\\\"),
            '\n' => out.push_str("\\n"),
            '\r' => out.push_str("\\r"),
            '\t' => out.push_str("\\t"),
            c if (c as u32) < 0x20 => {}
            c => out.push(c),
        }
    }
    out
}

fn parse_trusted_device(record: &JsonVal) -> Result<TrustedLanDevice, &'static str> {
    let pub_hex = record
        .find("ed25519_public")
        .or_else(|| record.find("pub_hex"))
        .and_then(JsonVal::as_str)
        .ok_or("missing Ed25519 public key in trusted device")?;
    let mut bytes = Vec::new();
    if !hex_decode(pub_hex, &mut bytes) {
        return Err("invalid Ed25519 public key in trusted device");
    }
    let ed25519_public: [u8; ED25519_PUBLIC_KEY_SIZE] = bytes
        .try_into()
        .map_err(|_| "invalid Ed25519 public key length in trusted device")?;
    let device_name = record
        .find("device_name")
        .or_else(|| record.find("name"))
        .and_then(JsonVal::as_str)
        .unwrap_or_default()
        .to_owned();
    let platform = record
        .find("platform")
        .and_then(JsonVal::as_u64)
        .unwrap_or(0);
    let platform = u32::try_from(platform).map_or(
        ClientPlatform::Unknown,
        deskmate_protocol::protocol::decode_client_platform,
    );
    let last_seen_epoch_s = record
        .find("last_seen_epoch_s")
        .or_else(|| record.find("last_seen"))
        .and_then(JsonVal::as_u64)
        .and_then(|value| i64::try_from(value).ok())
        .unwrap_or(0);
    Ok(TrustedLanDevice {
        fingerprint: compute_device_fingerprint(&ed25519_public),
        ed25519_public,
        device_name,
        platform,
        last_seen_epoch_s,
    })
}

fn write_private_file(temp: &Path, target: &Path, bytes: &[u8]) -> io::Result<()> {
    let mut options = OpenOptions::new();
    options.write(true).create_new(true);
    #[cfg(unix)]
    {
        use std::os::unix::fs::OpenOptionsExt;
        options.mode(0o600);
    }
    #[cfg(windows)]
    {
        use std::os::windows::fs::OpenOptionsExt;
        // GENERIC_WRITE | WRITE_DAC, and no sharing while the permissions are set.
        options.access_mode(0x4004_0000).share_mode(0);
    }
    // create_new rejects pre-existing paths, including symlinks and reparse points.
    let mut file = options.open(temp)?;
    #[cfg(windows)]
    identity_file_windows::restrict_to_current_user(&file);
    let result = file.write_all(bytes).and_then(|()| file.sync_all());
    drop(file);
    let result = result.and_then(|()| fs::rename(temp, target));
    if result.is_err() {
        let _ = fs::remove_file(temp);
    }
    result
}

#[cfg(windows)]
#[path = "lan_identity_file_windows.rs"]
mod identity_file_windows;

/// Manages a 6-digit one-time PIN (with 5-attempt lockout) and 128-bit one-time
/// QR token (180s TTL, immediately invalidated after successful pairing).
pub struct LanPairingSessionManager<C: MonotonicClock> {
    qr_ttl_ns: u64,
    pin_guard: Arc<PinAttemptGuard<C>>,
    pin: String,
    qr_token: [u8; 16],
    qr_created_ns: u64,
    pairing_generation: u64,
    qr_valid: bool,
    qr_in_flight: bool,
}

impl<C: MonotonicClock> Drop for LanPairingSessionManager<C> {
    fn drop(&mut self) {
        secure_zero(&mut self.qr_token);
    }
}

impl<C: MonotonicClock> LanPairingSessionManager<C> {
    #[must_use]
    pub fn new(clock: C, qr_ttl_ns: u64) -> Self {
        Self::with_pin_policy(
            clock,
            qr_ttl_ns,
            K_PIN_MAX_CONSECUTIVE_FAILURES,
            K_PIN_COOLDOWN_NS,
        )
    }

    #[must_use]
    pub fn with_pin_policy(
        clock: C,
        qr_ttl_ns: u64,
        max_pin_failures: u32,
        pin_cooldown_ns: u64,
    ) -> Self {
        Self {
            qr_ttl_ns: if qr_ttl_ns == 0 {
                K_DEFAULT_PAIRING_QR_TTL_NS
            } else {
                qr_ttl_ns
            },
            pin_guard: Arc::new(PinAttemptGuard::new(
                clock,
                max_pin_failures,
                pin_cooldown_ns,
            )),
            pin: String::new(),
            qr_token: [0u8; 16],
            qr_created_ns: 0,
            pairing_generation: 0,
            qr_valid: false,
            qr_in_flight: false,
        }
    }

    /// Generates a fresh 6-digit PIN and 128-bit one-time QR token from the OS CSPRNG.
    pub fn refresh_pairing_random(&mut self, now_ns: u64) -> Result<(), String> {
        let mut pin_rnd = [0u8; 4];
        fill_os_random(&mut pin_rnd).map_err(|e| format!("OS CSPRNG failed: {e}"))?;
        let pin_num = u32::from_le_bytes(pin_rnd) % 1_000_000;
        let pin = format!("{pin_num:06}");
        let mut qr_token = [0u8; 16];
        fill_os_random(&mut qr_token).map_err(|e| format!("OS CSPRNG failed: {e}"))?;
        self.refresh_pairing(now_ns, pin, qr_token);
        Ok(())
    }

    pub fn refresh_pairing(&mut self, now_ns: u64, pin: String, qr_token: [u8; 16]) -> bool {
        if pin.len() != 6 || !pin.bytes().all(|b| b.is_ascii_digit()) {
            return false;
        }
        self.pin = pin;
        self.qr_token = qr_token;
        self.qr_created_ns = now_ns;
        self.pairing_generation = self.pairing_generation.wrapping_add(1);
        self.qr_valid = true;
        self.qr_in_flight = false;
        self.pin_guard.reset_for_new_pin();
        true
    }

    #[must_use]
    pub fn pairing_generation(&self) -> u64 {
        self.pairing_generation
    }

    #[must_use]
    pub fn current_pin(&self) -> &str {
        &self.pin
    }

    #[must_use]
    pub fn current_pin_if_valid(&self) -> Option<(String, u64)> {
        if !self.is_pin_valid() {
            return None;
        }
        Some((self.pin.clone(), self.pairing_generation))
    }

    #[must_use]
    pub fn current_qr_token(&self) -> [u8; 16] {
        self.qr_token
    }

    #[must_use]
    pub fn current_qr_token_hex(&self) -> String {
        hex_encode(&self.qr_token)
    }

    #[must_use]
    pub fn is_pin_valid(&self) -> bool {
        self.pin.len() == 6 && self.pin_guard.can_attempt()
    }

    #[must_use]
    pub fn is_pin_locked_out(&self) -> bool {
        self.pin_guard.is_locked_out()
    }

    #[must_use]
    pub fn pin_cooldown_remaining_ns(&self) -> u64 {
        self.pin_guard.cooldown_remaining_ns()
    }

    #[must_use]
    pub fn qr_remaining_seconds(&self, now_ns: u64) -> u64 {
        if !self.qr_valid {
            return 0;
        }
        let elapsed = now_ns.saturating_sub(self.qr_created_ns);
        if elapsed >= self.qr_ttl_ns {
            0
        } else {
            (self.qr_ttl_ns - elapsed) / 1_000_000_000
        }
    }

    #[must_use]
    pub fn is_qr_token_valid(&self, now_ns: u64) -> bool {
        self.qr_valid
            && !self.qr_in_flight
            && now_ns.saturating_sub(self.qr_created_ns) < self.qr_ttl_ns
    }

    pub fn try_acquire_qr_token(&mut self, now_ns: u64) -> Option<([u8; 16], u64)> {
        if !self.is_qr_token_valid(now_ns) {
            return None;
        }
        self.qr_in_flight = true;
        Some((self.qr_token, self.pairing_generation))
    }

    pub fn release_qr_token(&mut self, generation: u64) {
        if self.pairing_generation == generation {
            self.qr_in_flight = false;
        }
    }

    pub fn consume_qr_token(&mut self, generation: u64) {
        if self.pairing_generation == generation {
            self.qr_valid = false;
            self.qr_in_flight = false;
            secure_zero(&mut self.qr_token);
        }
    }

    #[must_use]
    pub fn pin_guard(&self) -> &PinAttemptGuard<C> {
        &self.pin_guard
    }

    #[must_use]
    pub fn pin_guard_arc(&self) -> Arc<PinAttemptGuard<C>> {
        Arc::clone(&self.pin_guard)
    }

    pub fn pin_guard_mut(&mut self) -> Option<&mut PinAttemptGuard<C>> {
        Arc::get_mut(&mut self.pin_guard)
    }

    #[must_use]
    pub fn build_pairing_qr_uri(
        &self,
        local_ip: &str,
        tcp_port: u16,
        host_name: &str,
        host_fingerprint: &str,
        allow_loopback: bool,
    ) -> String {
        if !self.qr_valid {
            return String::new();
        }
        let endpoint = LanPairingEndpoint {
            ip: local_ip.to_string(),
            port: if tcp_port == 0 {
                K_DEFAULT_LAN_CONTROL_PORT
            } else {
                tcp_port
            },
            name: host_name.to_string(),
            fingerprint_hex: host_fingerprint.to_string(),
            token: self.qr_token,
        };
        encode_pairing_uri(&endpoint, allow_loopback)
    }
}

#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub enum LanVideoSendOutcome {
    UdpSent = 0,
    FallbackToTcp = 1,
    Error = 2,
}

#[derive(Debug, Clone, Copy, PartialEq, Eq, Default)]
pub struct LanUdpPacingPlan {
    pub enabled: bool,
    pub interval_us: u32,
}

#[must_use]
pub const fn compute_lan_udp_pacing_plan(
    total_shards: usize,
    pacing_interval_us: u32,
) -> LanUdpPacingPlan {
    if total_shards <= 1 || pacing_interval_us == 0 {
        return LanUdpPacingPlan {
            enabled: false,
            interval_us: 0,
        };
    }
    let clamped = if pacing_interval_us > K_LAN_PACING_MAX_INTERVAL_US {
        K_LAN_PACING_MAX_INTERVAL_US
    } else {
        pacing_interval_us
    };
    LanUdpPacingPlan {
        enabled: true,
        interval_us: clamped,
    }
}

#[derive(Debug, Clone, Copy, PartialEq, Eq, Default)]
pub struct LanUdpFrameSendAccounting {
    pub sent_bytes: u64,
    pub sent_data_bytes: u64,
    pub sent_fec_bytes: u64,
    pub sent_datagrams: u64,
    pub partial_bytes: u64,
    pub failed_shard_index: usize,
    pub failed: bool,
}

#[must_use]
pub fn lan_udp_datagram_is_parity(datagram: &[u8]) -> Option<bool> {
    if datagram.len() > 3 && datagram[0] == b'D' && datagram[1] == b'V' {
        Some((datagram[3] & K_LAN_VIDEO_SHARD_FLAG_FEC_PARITY) != 0)
    } else {
        None
    }
}

pub fn record_lan_udp_shard_result(
    acc: &mut LanUdpFrameSendAccounting,
    shard_index: usize,
    data_shards: usize,
    datagram: &[u8],
    result: IoResult,
) -> bool {
    let is_parity = lan_udp_datagram_is_parity(datagram).unwrap_or(shard_index >= data_shards);
    if result.status == IoStatus::Ok && result.bytes == datagram.len() {
        let n = result.bytes as u64;
        acc.sent_bytes += n;
        if is_parity {
            acc.sent_fec_bytes += n;
        } else {
            acc.sent_data_bytes += n;
        }
        acc.sent_datagrams += 1;
        return true;
    }
    if result.status == IoStatus::Ok && result.bytes > 0 {
        let n = result.bytes as u64;
        acc.sent_bytes += n;
        if is_parity {
            acc.sent_fec_bytes += n;
        } else {
            acc.sent_data_bytes += n;
        }
        acc.partial_bytes += n;
    }
    acc.failed = true;
    acc.failed_shard_index = shard_index;
    false
}

#[cfg(test)]
mod tests {
    use super::*;
    use deskmate_protocol::io::SteadyClock;

    #[test]
    fn identity_store_persists_and_reloads_trusted_devices() {
        let dir = std::env::temp_dir().join(format!("deskmate_lan_id_test_{}", std::process::id()));
        let _ = fs::remove_dir_all(&dir);
        let path = dir.join("identity.json");
        let path_str = path.to_string_lossy().into_owned();

        let mut store = LanIdentityStore::new();
        store
            .load_or_create_with_seed(&path_str, [0x21u8; 32])
            .unwrap();
        assert!(store.is_loaded());

        let mut peer_pub = [0u8; 32];
        ed25519_derive_public_key(&[0x33u8; 32], &mut peer_pub);
        let peer = LanPeerIdentity {
            ed25519_public: peer_pub,
            fingerprint: compute_device_fingerprint(&peer_pub),
            device_name: "MatePad Pro {测试}".to_string(),
            platform: ClientPlatform::HarmonyOS,
        };
        store.trust_device(&peer, 1_700_000_000).unwrap();
        assert!(store.is_trusted(&peer_pub));

        #[cfg(unix)]
        {
            use std::os::unix::fs::PermissionsExt;
            assert_eq!(
                fs::metadata(&path).unwrap().permissions().mode() & 0o777,
                0o600
            );
        }
        let stored = fs::read_to_string(&path)
            .unwrap()
            .replace(&peer.fingerprint, "outdated");
        fs::write(&path, stored).unwrap();

        let mut reloaded = LanIdentityStore::new();
        reloaded
            .load_or_create_with_seed(&path_str, [0x99u8; 32])
            .unwrap();
        assert_eq!(reloaded.host_seed(), [0x21u8; 32]);
        assert!(reloaded.is_trusted(&peer_pub));
        assert_eq!(reloaded.trusted_devices().len(), 1);
        assert_eq!(
            reloaded.trusted_devices()[0].device_name,
            "MatePad Pro {测试}"
        );
        assert_eq!(reloaded.trusted_devices()[0].fingerprint, peer.fingerprint);

        let fp = reloaded.trusted_devices()[0].fingerprint.clone();
        assert!(reloaded.revoke_device(&fp).unwrap());
        assert!(!reloaded.is_trusted(&peer_pub));

        let _ = fs::remove_dir_all(&dir);
    }

    #[test]
    fn revoke_and_clear_persist_failure_keeps_dirty_and_retries() {
        let dir = std::env::temp_dir().join(format!(
            "deskmate_lan_revoke_fail_test_{}",
            std::process::id()
        ));
        let _ = fs::remove_dir_all(&dir);
        let path = dir.join("identity.json");
        let backup = dir.join("identity.json.bak");
        let path_str = path.to_string_lossy().into_owned();

        let mut store = LanIdentityStore::new();
        store
            .load_or_create_with_seed(&path_str, [0x41u8; 32])
            .unwrap();

        let mut peer_a_pub = [0u8; 32];
        ed25519_derive_public_key(&[0x51u8; 32], &mut peer_a_pub);
        let peer_a = LanPeerIdentity {
            ed25519_public: peer_a_pub,
            fingerprint: compute_device_fingerprint(&peer_a_pub),
            device_name: "Tablet A".to_string(),
            platform: ClientPlatform::Android,
        };
        let mut peer_b_pub = [0u8; 32];
        ed25519_derive_public_key(&[0x61u8; 32], &mut peer_b_pub);
        let peer_b = LanPeerIdentity {
            ed25519_public: peer_b_pub,
            fingerprint: compute_device_fingerprint(&peer_b_pub),
            device_name: "Tablet B".to_string(),
            platform: ClientPlatform::HarmonyOS,
        };
        store.trust_device(&peer_a, 1_700_000_001).unwrap();
        store.trust_device(&peer_b, 1_700_000_002).unwrap();

        // Replace target file with a directory so atomic rename reliably fails (even as root).
        fs::rename(&path, &backup).unwrap();
        fs::create_dir(&path).unwrap();

        // 1. revoke_device removes from memory immediately but reports error on save failure.
        assert!(store.revoke_device(&peer_a.fingerprint).is_err());
        assert!(!store.is_trusted(&peer_a_pub));
        assert!(store.is_trusted(&peer_b_pub));

        // 2. Retrying revoke_device for the already-removed fp must retry save and still error.
        assert!(store.revoke_device(&peer_a.fingerprint).is_err());
        // 3. Even revoking an unrelated unknown fp must not return Ok(false) while dirty.
        assert!(store.revoke_device("unknown-fp").is_err());

        // Restore writable target file (still containing A and B from before failure).
        fs::remove_dir(&path).unwrap();
        fs::rename(&backup, &path).unwrap();

        // 4. Retrying revoke_device now persists the pending deletion and returns Ok(true).
        assert!(store.revoke_device(&peer_a.fingerprint).unwrap());
        let mut reloaded = LanIdentityStore::new();
        reloaded
            .load_or_create_with_seed(&path_str, [0x99u8; 32])
            .unwrap();
        assert!(!reloaded.is_trusted(&peer_a_pub));
        assert!(reloaded.is_trusted(&peer_b_pub));

        // 5. clear_trusted_devices failure keeps dirty state and succeeds on retry.
        fs::rename(&path, &backup).unwrap();
        fs::create_dir(&path).unwrap();
        assert!(store.clear_trusted_devices().is_err());
        assert_eq!(store.trusted_count(), 0);
        // Retrying revoke_device for B while clear is unsaved must also fail.
        assert!(store.revoke_device(&peer_b.fingerprint).is_err());

        fs::remove_dir(&path).unwrap();
        fs::rename(&backup, &path).unwrap();
        assert!(store.clear_trusted_devices().is_ok());

        let mut reloaded_after_clear = LanIdentityStore::new();
        reloaded_after_clear
            .load_or_create_with_seed(&path_str, [0x99u8; 32])
            .unwrap();
        assert_eq!(reloaded_after_clear.trusted_count(), 0);

        let _ = fs::remove_dir_all(&dir);
    }

    #[test]
    fn pairing_manager_one_time_qr_lifecycle() {
        let mut mgr =
            LanPairingSessionManager::new(SteadyClock::new(), K_DEFAULT_PAIRING_QR_TTL_NS);
        assert!(mgr.refresh_pairing(1_000, "135790".to_string(), [0xAB; 16]));
        let uri =
            mgr.build_pairing_qr_uri("192.168.1.20", 19820, "Host", "0123456789abcdef", false);
        assert!(uri.starts_with("deskmate://pair?"));
        let (tok, gen_id) = mgr.try_acquire_qr_token(2_000).unwrap();
        assert_eq!(tok, [0xAB; 16]);
        // Second acquire while in-flight must fail.
        assert!(mgr.try_acquire_qr_token(2_500).is_none());
        mgr.release_qr_token(gen_id);
        assert!(mgr.is_qr_token_valid(3_000));
        mgr.consume_qr_token(gen_id);
        assert!(!mgr.is_qr_token_valid(3_000));
    }

    #[test]
    fn pacing_and_shard_accounting() {
        let plan = compute_lan_udp_pacing_plan(10, 500);
        assert!(plan.enabled);
        assert_eq!(plan.interval_us, K_LAN_PACING_MAX_INTERVAL_US);

        let mut acc = LanUdpFrameSendAccounting::default();
        let data_pkt = [b'D', b'V', 2, 0, 1, 2];
        let fec_pkt = [b'D', b'V', 2, K_LAN_VIDEO_SHARD_FLAG_FEC_PARITY, 3, 4];
        assert!(record_lan_udp_shard_result(
            &mut acc,
            0,
            1,
            &data_pkt,
            IoResult::ok(data_pkt.len())
        ));
        assert!(record_lan_udp_shard_result(
            &mut acc,
            1,
            1,
            &fec_pkt,
            IoResult::ok(fec_pkt.len())
        ));
        assert_eq!(acc.sent_data_bytes, 6);
        assert_eq!(acc.sent_fec_bytes, 6);
        assert_eq!(acc.sent_datagrams, 2);
        assert!(!acc.failed);
    }
}
