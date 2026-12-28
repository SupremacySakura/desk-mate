use crate::config::{ConfigV2, HostPreferencesV2, PairedDeviceV2};
use serde::{Deserialize, Serialize};
use std::collections::HashMap;
use std::error::Error;
use std::fmt;
use std::fs;
use std::io::{self, Write};
use std::path::{Path, PathBuf};

pub const INPUT_SHARE_AUTH_FILENAME: &str = "input-share-auth.json";
pub const INPUT_SHARE_AUTH_SCHEMA_VERSION: u32 = 1;

/// Strength of a device's identity for persistence and authorization decisions.
#[derive(Debug, Clone, Copy, PartialEq, Eq, PartialOrd, Ord, Hash, Serialize, Deserialize)]
#[serde(rename_all = "snake_case")]
pub enum DeviceIdentityStrength {
    /// Only display name, IP, USB port path, or hardware model.
    /// Cannot be used as permanent identity or for persistent `"始终允许"` authorization.
    Ephemeral,
    /// USB serial without a pairing-bound cryptographic fingerprint.
    UsbSerialOnly,
    /// Cryptographic peer fingerprint / verified hardware identity bound to pairing trust.
    VerifiedStable,
}

impl DeviceIdentityStrength {
    pub fn allows_persistent_input_share_auth(self) -> bool {
        self == Self::VerifiedStable
    }

    pub fn allows_persistent_overrides(self) -> bool {
        matches!(self, Self::VerifiedStable | Self::UsbSerialOnly)
    }

    pub fn label(self) -> &'static str {
        match self {
            Self::VerifiedStable => "已验证稳定身份",
            Self::UsbSerialOnly => "仅 USB 序列号",
            Self::Ephemeral => "临时标识",
        }
    }
}

fn is_placeholder_serial(serial: &str) -> bool {
    matches!(
        serial.to_ascii_lowercase().as_str(),
        "unknown" | "none" | "n/a" | "null" | "0"
    )
}

/// Classifies a device identity strictly from verifiable fields.
/// Display names, IPs, USB port paths, and hardware models never confer stability.
pub fn classify_device_identity(
    device_id: &str,
    serial: &str,
    trusted_fingerprint: Option<&str>,
) -> DeviceIdentityStrength {
    if device_id.trim().is_empty() {
        return DeviceIdentityStrength::Ephemeral;
    }
    if let Some(fp) = trusted_fingerprint {
        let trimmed = fp.trim();
        if !trimmed.is_empty() && !trimmed.chars().any(char::is_whitespace) {
            return DeviceIdentityStrength::VerifiedStable;
        }
    }
    let trimmed_serial = serial.trim();
    if !trimmed_serial.is_empty()
        && !trimmed_serial.chars().any(char::is_whitespace)
        && !is_placeholder_serial(trimmed_serial)
    {
        return DeviceIdentityStrength::UsbSerialOnly;
    }
    DeviceIdentityStrength::Ephemeral
}

/// Returns true only when two records represent the same stable device identity.
/// Display names (`default_name` / `custom_name`) are never compared.
pub fn devices_share_stable_identity(a: &PairedDeviceV2, b: &PairedDeviceV2) -> bool {
    let fp_a = a.trusted_fingerprint.as_deref().map(str::trim).filter(|s| !s.is_empty());
    let fp_b = b.trusted_fingerprint.as_deref().map(str::trim).filter(|s| !s.is_empty());
    if let (Some(fa), Some(fb)) = (fp_a, fp_b) {
        return fa == fb;
    }
    if fp_a.is_some() || fp_b.is_some() {
        return false;
    }
    let id_a = a.id.trim();
    let id_b = b.id.trim();
    if !id_a.is_empty() && id_a == id_b {
        return true;
    }
    let sa = a.serial.trim();
    let sb = b.serial.trim();
    !sa.is_empty()
        && !sb.is_empty()
        && !is_placeholder_serial(sa)
        && !is_placeholder_serial(sb)
        && sa == sb
}

/// User-facing performance preference preset (distinct from wire `StreamQualityPreset`).
#[derive(Debug, Clone, Copy, PartialEq, Eq, Default, Serialize, Deserialize)]
#[serde(rename_all = "snake_case")]
pub enum PerformancePreferencePreset {
    #[default]
    SmartBalanced,
    TextOffice,
    LowLatency,
    HighQuality,
    PowerSaver,
    Custom,
}

impl PerformancePreferencePreset {
    pub const ALL: [Self; 6] = [
        Self::SmartBalanced,
        Self::TextOffice,
        Self::LowLatency,
        Self::HighQuality,
        Self::PowerSaver,
        Self::Custom,
    ];

    pub fn label(self) -> &'static str {
        match self {
            Self::SmartBalanced => "智能均衡",
            Self::TextOffice => "文字办公",
            Self::LowLatency => "低延迟",
            Self::HighQuality => "高画质",
            Self::PowerSaver => "节能",
            Self::Custom => "自定义",
        }
    }

    pub fn wire_id(self) -> &'static str {
        match self {
            Self::SmartBalanced => "smart_balanced",
            Self::TextOffice => "text_office",
            Self::LowLatency => "low_latency",
            Self::HighQuality => "high_quality",
            Self::PowerSaver => "power_saver",
            Self::Custom => "custom",
        }
    }

    pub fn from_wire_id(raw: &str) -> Option<Self> {
        Self::ALL
            .into_iter()
            .find(|preset| preset.wire_id() == raw.trim().to_ascii_lowercase())
    }
}

/// Per-device scheduling priority tier (does not affect input focus or trust).
#[derive(Debug, Clone, Copy, PartialEq, Eq, Default, Serialize, Deserialize)]
#[serde(rename_all = "snake_case")]
pub enum DevicePriorityTier {
    #[default]
    Auto,
    Prioritized,
    Background,
}

impl DevicePriorityTier {
    pub const ALL: [Self; 3] = [Self::Auto, Self::Prioritized, Self::Background];

    pub fn label(self) -> &'static str {
        match self {
            Self::Auto => "自动",
            Self::Prioritized => "优先保证此设备",
            Self::Background => "后台辅助设备",
        }
    }

    pub fn short_label(self) -> &'static str {
        match self {
            Self::Auto => "自动",
            Self::Prioritized => "优先",
            Self::Background => "后台",
        }
    }

    pub fn wire_id(self) -> &'static str {
        match self {
            Self::Auto => "auto",
            Self::Prioritized => "prioritized",
            Self::Background => "background",
        }
    }
}

/// Precedence layer that supplied a preference's `preferred_value`.
#[derive(Debug, Clone, Copy, PartialEq, Eq, Serialize, Deserialize)]
#[serde(rename_all = "snake_case")]
pub enum PreferenceSource {
    SessionOverride,
    DeviceOverride,
    GlobalDefault,
    ProductDefault,
}

impl PreferenceSource {
    pub fn label(self) -> &'static str {
        match self {
            Self::SessionOverride => "本次会话覆盖",
            Self::DeviceOverride => "单设备设置",
            Self::GlobalDefault => "跟随全局设置",
            Self::ProductDefault => "产品默认",
        }
    }
}

/// Whether changing a setting takes effect immediately or on the next connection.
#[derive(Debug, Clone, Copy, PartialEq, Eq, Serialize, Deserialize)]
#[serde(rename_all = "snake_case")]
pub enum SettingApplyTiming {
    HotApply,
    RequiresReconnect,
}

impl SettingApplyTiming {
    pub fn badge_label(self) -> Option<&'static str> {
        match self {
            Self::HotApply => None,
            Self::RequiresReconnect => Some("下次连接生效"),
        }
    }

    pub fn offers_immediate_reconnect(self) -> bool {
        self == Self::RequiresReconnect
    }
}

/// Enumerates clearable per-device override fields on `PairedDeviceV2`.
#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub enum DevicePreferenceField {
    PreferredTransport,
    PreferredAudioEnabled,
    PreferredPerformancePreset,
    PreferredPriorityTier,
    PreferredMirrorSource,
    PreferredWorkMode,
    PreferredPosition,
    PreferredScalePreset,
    CustomBitrateMbps,
}

impl DevicePreferenceField {
    pub fn apply_timing(self) -> SettingApplyTiming {
        match self {
            Self::PreferredTransport
            | Self::PreferredMirrorSource
            | Self::PreferredWorkMode
            | Self::PreferredScalePreset => SettingApplyTiming::RequiresReconnect,
            Self::PreferredAudioEnabled
            | Self::PreferredPerformancePreset
            | Self::PreferredPriorityTier
            | Self::PreferredPosition
            | Self::CustomBitrateMbps => SettingApplyTiming::HotApply,
        }
    }
}

/// Runtime constraint applied on top of a stored preference without overwriting it.
#[derive(Debug, Clone, PartialEq, Eq)]
pub struct RuntimeConstraint<T> {
    pub clamped_value: T,
    pub reason: String,
}

impl<T> RuntimeConstraint<T> {
    pub fn new(clamped_value: T, reason: impl Into<String>) -> Self {
        Self {
            clamped_value,
            reason: reason.into(),
        }
    }
}

/// Resolved preference keeping the user's `preferred_value` separate from the
/// constraint-adjusted `effective_value`.
#[derive(Debug, Clone, PartialEq, Eq)]
pub struct ResolvedPreference<T> {
    pub preferred_value: T,
    pub effective_value: T,
    pub source: PreferenceSource,
    pub constraint_reason: Option<String>,
    pub apply_timing: SettingApplyTiming,
}

impl<T> ResolvedPreference<T> {
    pub fn is_constrained(&self) -> bool {
        self.constraint_reason.is_some()
    }

    pub fn is_inheriting_global(&self) -> bool {
        matches!(
            self.source,
            PreferenceSource::GlobalDefault | PreferenceSource::ProductDefault
        )
    }
}

/// Resolves preferences following PRD 6.4 precedence:
/// 1. Explicit current-session override (`session_override`)
/// 2. Per-device override (`device_override`)
/// 3. Global default (`global_default`)
/// 4. Product default (`product_default`)
pub struct PreferenceResolver;

impl PreferenceResolver {
    pub fn resolve<T: Clone>(
        session_override: Option<T>,
        device_override: Option<T>,
        global_default: Option<T>,
        product_default: T,
        apply_timing: SettingApplyTiming,
        constraint: Option<RuntimeConstraint<T>>,
    ) -> ResolvedPreference<T> {
        let (preferred_value, source) = if let Some(val) = session_override {
            (val, PreferenceSource::SessionOverride)
        } else if let Some(val) = device_override {
            (val, PreferenceSource::DeviceOverride)
        } else if let Some(val) = global_default {
            (val, PreferenceSource::GlobalDefault)
        } else {
            (product_default, PreferenceSource::ProductDefault)
        };

        let (effective_value, constraint_reason) = match constraint {
            Some(c) => (c.clamped_value, Some(c.reason)),
            None => (preferred_value.clone(), None),
        };

        ResolvedPreference {
            preferred_value,
            effective_value,
            source,
            constraint_reason,
            apply_timing,
        }
    }

    #[allow(clippy::too_many_arguments)]
    fn resolve_with_field<T: Clone>(
        field: DevicePreferenceField,
        session_override: Option<T>,
        device_val: Option<T>,
        global_val: Option<T>,
        default_val: T,
        constraint: Option<RuntimeConstraint<T>>,
    ) -> ResolvedPreference<T> {
        Self::resolve(
            session_override,
            device_val,
            global_val,
            default_val,
            field.apply_timing(),
            constraint,
        )
    }

    pub fn resolve_transport(
        global: &HostPreferencesV2,
        device: Option<&PairedDeviceV2>,
        session_override: Option<String>,
        constraint: Option<RuntimeConstraint<String>>,
    ) -> ResolvedPreference<String> {
        Self::resolve_with_field(
            DevicePreferenceField::PreferredTransport,
            session_override,
            device.and_then(|d| d.preferred_transport.clone()),
            global.transport_order.first().cloned(),
            "usb_ip".to_string(),
            constraint,
        )
    }

    pub fn resolve_performance_preset(
        global: &HostPreferencesV2,
        device: Option<&PairedDeviceV2>,
        session_override: Option<PerformancePreferencePreset>,
        constraint: Option<RuntimeConstraint<PerformancePreferencePreset>>,
    ) -> ResolvedPreference<PerformancePreferencePreset> {
        Self::resolve_with_field(
            DevicePreferenceField::PreferredPerformancePreset,
            session_override,
            device.and_then(|d| d.preferred_performance_preset),
            Some(global.performance_preset),
            PerformancePreferencePreset::SmartBalanced,
            constraint,
        )
    }

    pub fn resolve_priority_tier(
        device: Option<&PairedDeviceV2>,
        session_override: Option<DevicePriorityTier>,
        constraint: Option<RuntimeConstraint<DevicePriorityTier>>,
    ) -> ResolvedPreference<DevicePriorityTier> {
        Self::resolve_with_field(
            DevicePreferenceField::PreferredPriorityTier,
            session_override,
            device.and_then(|d| d.preferred_priority_tier),
            None,
            DevicePriorityTier::Auto,
            constraint,
        )
    }

    pub fn resolve_audio_enabled(
        global: &HostPreferencesV2,
        device: Option<&PairedDeviceV2>,
        session_override: Option<bool>,
        constraint: Option<RuntimeConstraint<bool>>,
    ) -> ResolvedPreference<bool> {
        Self::resolve_with_field(
            DevicePreferenceField::PreferredAudioEnabled,
            session_override,
            device.and_then(|d| d.preferred_audio_enabled),
            Some(global.audio_follow_global),
            true,
            constraint,
        )
    }

    pub fn resolve_mirror_source(
        global: &HostPreferencesV2,
        device: Option<&PairedDeviceV2>,
        session_override: Option<String>,
        constraint: Option<RuntimeConstraint<String>>,
    ) -> ResolvedPreference<String> {
        let global_val = (!global.preferred_monitor_name.trim().is_empty())
            .then(|| global.preferred_monitor_name.clone());
        Self::resolve_with_field(
            DevicePreferenceField::PreferredMirrorSource,
            session_override,
            device.and_then(|d| d.preferred_mirror_source.clone()),
            global_val,
            String::new(),
            constraint,
        )
    }

    pub fn resolve_work_mode(
        device: Option<&PairedDeviceV2>,
        session_override: Option<i32>,
        constraint: Option<RuntimeConstraint<i32>>,
    ) -> ResolvedPreference<i32> {
        let fallback = device.and_then(|d| d.last_successful_work_mode).unwrap_or(1);
        Self::resolve_with_field(
            DevicePreferenceField::PreferredWorkMode,
            session_override,
            device.and_then(|d| d.preferred_work_mode),
            None,
            fallback,
            constraint,
        )
    }

    pub fn resolve_position(
        global: &HostPreferencesV2,
        device: Option<&PairedDeviceV2>,
        session_override: Option<String>,
        constraint: Option<RuntimeConstraint<String>>,
    ) -> ResolvedPreference<String> {
        let global_val =
            (!global.default_position.trim().is_empty()).then(|| global.default_position.clone());
        Self::resolve_with_field(
            DevicePreferenceField::PreferredPosition,
            session_override,
            device.and_then(|d| d.preferred_position.clone()),
            global_val,
            "right".to_string(),
            constraint,
        )
    }

    pub fn resolve_scale_preset(
        device: Option<&PairedDeviceV2>,
        session_override: Option<String>,
        constraint: Option<RuntimeConstraint<String>>,
    ) -> ResolvedPreference<String> {
        Self::resolve_with_field(
            DevicePreferenceField::PreferredScalePreset,
            session_override,
            device.and_then(|d| d.preferred_scale_preset.clone()),
            None,
            "default".to_string(),
            constraint,
        )
    }

    pub fn resolve_custom_bitrate_mbps(
        device: Option<&PairedDeviceV2>,
        session_override: Option<u16>,
        constraint: Option<RuntimeConstraint<u16>>,
    ) -> ResolvedPreference<u16> {
        Self::resolve_with_field(
            DevicePreferenceField::CustomBitrateMbps,
            session_override,
            device.and_then(|d| d.custom_bitrate_mbps),
            None,
            0, // 0 = auto bitrate in wire protocol
            constraint,
        )
    }
}

/// Clears a single per-device override so it immediately falls back to global/product default.
/// Returns `true` if a previous override existed.
pub fn clear_device_override(device: &mut PairedDeviceV2, field: DevicePreferenceField) -> bool {
    match field {
        DevicePreferenceField::PreferredTransport => device.preferred_transport.take().is_some(),
        DevicePreferenceField::PreferredAudioEnabled => device.preferred_audio_enabled.take().is_some(),
        DevicePreferenceField::PreferredPerformancePreset => {
            device.preferred_performance_preset.take().is_some()
        }
        DevicePreferenceField::PreferredPriorityTier => {
            device.preferred_priority_tier.take().is_some()
        }
        DevicePreferenceField::PreferredMirrorSource => {
            device.preferred_mirror_source.take().is_some()
        }
        DevicePreferenceField::PreferredWorkMode => device.preferred_work_mode.take().is_some(),
        DevicePreferenceField::PreferredPosition => device.preferred_position.take().is_some(),
        DevicePreferenceField::PreferredScalePreset => device.preferred_scale_preset.take().is_some(),
        DevicePreferenceField::CustomBitrateMbps => device.custom_bitrate_mbps.take().is_some(),
    }
}

/// Records `last_successful_work_mode` ONLY on confirmed success.
/// Failed attempts never overwrite the stored value.
pub fn record_work_mode_result(device: &mut PairedDeviceV2, mode: i32, confirmed_success: bool) {
    if confirmed_success {
        device.last_successful_work_mode = Some(mode);
    }
}

/// Prevents background snapshot refreshes from clobbering an in-progress user edit draft.
#[derive(Debug, Clone, PartialEq, Eq)]
pub struct EditSessionGuard<T> {
    editing: bool,
    draft: Option<T>,
    pending_snapshot: Option<T>,
    revision: u64,
}

impl<T> Default for EditSessionGuard<T> {
    fn default() -> Self {
        Self::new()
    }
}

impl<T> EditSessionGuard<T> {
    pub fn new() -> Self {
        Self {
            editing: false,
            draft: None,
            pending_snapshot: None,
            revision: 0,
        }
    }

    pub fn is_editing(&self) -> bool {
        self.editing
    }

    pub fn revision(&self) -> u64 {
        self.revision
    }

    pub fn begin_edit(&mut self, current_value: T) {
        self.editing = true;
        self.draft = Some(current_value);
        self.revision = self.revision.saturating_add(1);
    }

    pub fn update_draft(&mut self, next_draft: T) -> bool {
        if !self.editing {
            return false;
        }
        self.draft = Some(next_draft);
        self.revision = self.revision.saturating_add(1);
        true
    }

    pub fn active_draft(&self) -> Option<&T> {
        self.draft.as_ref()
    }

    pub fn pending_snapshot(&self) -> Option<&T> {
        self.pending_snapshot.as_ref()
    }

    /// Handles a background snapshot refresh.
    /// Returns `Some(snapshot)` only when no edit session is active; while editing,
    /// the snapshot is deferred into `pending_snapshot` and `None` is returned.
    pub fn on_background_snapshot(&mut self, snapshot_value: T) -> Option<T> {
        if self.editing {
            self.pending_snapshot = Some(snapshot_value);
            None
        } else {
            Some(snapshot_value)
        }
    }

    /// Finishes editing and returns the user's draft to commit.
    /// Clears any deferred background snapshot so it cannot overwrite the commit.
    pub fn commit_edit(&mut self) -> Option<T> {
        if !self.editing {
            return None;
        }
        self.editing = false;
        self.pending_snapshot = None;
        self.draft.take()
    }

    /// Cancels editing, discards the draft, and returns the latest deferred snapshot if any.
    pub fn cancel_edit(&mut self) -> Option<T> {
        self.editing = false;
        self.draft = None;
        self.pending_snapshot.take()
    }
}

/// Returns the isolated authorization file path beside `config-v2.json`.
pub fn default_input_share_auth_path(config_v2_path: &Path) -> PathBuf {
    config_v2_path.with_file_name(INPUT_SHARE_AUTH_FILENAME)
}

#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub enum InputShareGrantScope {
    Once,
    Always,
}

#[derive(Debug, Clone, PartialEq, Eq)]
struct InputShareOnceGrant {
    session_gen: u64,
    auth_gen: u64,
}

#[derive(Debug, Clone, PartialEq, Eq, Serialize, Deserialize)]
pub struct PersistedInputShareGrant {
    pub device_id: String,
    pub trusted_fingerprint: String,
    pub auth_gen: u64,
    pub revocation_epoch: u64,
}

#[derive(Debug)]
pub enum InputShareAuthError {
    EmptyDeviceId,
    WeakIdentityForAlways { strength: DeviceIdentityStrength },
    MissingTrustedFingerprint,
    Io(io::Error),
}

impl fmt::Display for InputShareAuthError {
    fn fmt(&self, f: &mut fmt::Formatter<'_>) -> fmt::Result {
        match self {
            Self::EmptyDeviceId => write!(f, "设备标识为空，无法授权键鼠共享"),
            Self::WeakIdentityForAlways { strength } => write!(
                f,
                "当前设备身份强度为“{}”，仅支持“仅本次允许”，无法保存“始终允许”",
                strength.label()
            ),
            Self::MissingTrustedFingerprint => {
                write!(f, "缺少可信设备指纹，无法保存“始终允许”")
            }
            Self::Io(err) => write!(f, "保存键鼠共享授权失败：{err}"),
        }
    }
}

impl Error for InputShareAuthError {
    fn source(&self) -> Option<&(dyn Error + 'static)> {
        match self {
            Self::Io(err) => Some(err),
            _ => None,
        }
    }
}

impl From<io::Error> for InputShareAuthError {
    fn from(err: io::Error) -> Self {
        Self::Io(err)
    }
}

#[derive(Debug, Clone, PartialEq, Eq, Serialize, Deserialize)]
struct InputShareAuthFile {
    schema_version: u32,
    revocation_epoch: u64,
    always_grants: Vec<PersistedInputShareGrant>,
}

/// Strictly isolated authorization store for Keyboard & Mouse Sharing.
/// Stored separately from `config-v2.json` in `input-share-auth.json`, never derived
/// from pairing records, ordinary backups, or device display names.
#[derive(Debug, Clone, Default)]
pub struct InputShareAuthorizationStore {
    revocation_epoch: u64,
    always_grants: HashMap<String, PersistedInputShareGrant>,
    /// Strictly in-memory; never persisted to disk and cleared on session end.
    once_grants: HashMap<String, InputShareOnceGrant>,
}

impl InputShareAuthorizationStore {
    pub fn new() -> Self {
        Self::default()
    }

    pub fn load_from_path(path: &Path) -> io::Result<Self> {
        if !path.exists() {
            return Ok(Self::new());
        }
        let bytes = fs::read(path)?;
        let parsed: InputShareAuthFile = serde_json::from_slice(&bytes)
            .map_err(|e| io::Error::new(io::ErrorKind::InvalidData, e))?;
        let mut always_grants = HashMap::new();
        for grant in parsed.always_grants {
            if !grant.device_id.trim().is_empty() && !grant.trusted_fingerprint.trim().is_empty() {
                always_grants.insert(grant.device_id.clone(), grant);
            }
        }
        Ok(Self {
            revocation_epoch: parsed.revocation_epoch,
            always_grants,
            once_grants: HashMap::new(),
        })
    }

    /// Atomically persists ONLY `always_grants` and `revocation_epoch`.
    /// In-memory `once_grants` are never written to disk.
    pub fn save_to_path(&self, path: &Path) -> io::Result<()> {
        let parent = path
            .parent()
            .filter(|parent| !parent.as_os_str().is_empty())
            .unwrap_or_else(|| Path::new("."));
        fs::create_dir_all(parent)?;
        let mut grants: Vec<PersistedInputShareGrant> =
            self.always_grants.values().cloned().collect();
        grants.sort_by(|a, b| a.device_id.cmp(&b.device_id));
        let payload = InputShareAuthFile {
            schema_version: INPUT_SHARE_AUTH_SCHEMA_VERSION,
            revocation_epoch: self.revocation_epoch,
            always_grants: grants,
        };
        let json = serde_json::to_vec_pretty(&payload)
            .map_err(|e| io::Error::new(io::ErrorKind::InvalidData, e))?;
        let mut temp = tempfile::NamedTempFile::new_in(parent)?;
        temp.write_all(&json)?;
        temp.persist(path).map_err(|err| err.error)?;
        Ok(())
    }

    pub fn revocation_epoch(&self) -> u64 {
        self.revocation_epoch
    }

    pub fn once_grants_count(&self) -> usize {
        self.once_grants.len()
    }

    pub fn always_grants_count(&self) -> usize {
        self.always_grants.len()
    }

    pub fn has_persisted_grant(&self, device_id: &str) -> bool {
        self.always_grants.contains_key(device_id)
    }

    /// Grants strictly in-memory authorization for the given `session_gen`.
    pub fn grant_once(
        &mut self,
        device_id: &str,
        session_gen: u64,
        auth_gen: u64,
    ) -> Result<(), InputShareAuthError> {
        let id = device_id.trim();
        if id.is_empty() {
            return Err(InputShareAuthError::EmptyDeviceId);
        }
        self.once_grants.insert(
            id.to_string(),
            InputShareOnceGrant {
                session_gen,
                auth_gen,
            },
        );
        Ok(())
    }

    /// Expires any in-memory `"仅本次允许"` grant belonging to `session_gen`.
    pub fn end_session(&mut self, device_id: &str, session_gen: u64) {
        if let Some(grant) = self.once_grants.get(device_id) {
            if grant.session_gen == session_gen {
                self.once_grants.remove(device_id);
            }
        }
    }

    /// Grants persistent `"始终允许"` authorization ONLY when the peer has a
    /// `VerifiedStable` identity and a valid non-empty cryptographic fingerprint.
    pub fn grant_always(
        &mut self,
        device_id: &str,
        identity_strength: DeviceIdentityStrength,
        trusted_fingerprint: Option<&str>,
        auth_gen: u64,
    ) -> Result<(), InputShareAuthError> {
        let id = device_id.trim();
        if id.is_empty() {
            return Err(InputShareAuthError::EmptyDeviceId);
        }
        if !identity_strength.allows_persistent_input_share_auth() {
            return Err(InputShareAuthError::WeakIdentityForAlways {
                strength: identity_strength,
            });
        }
        let fp = trusted_fingerprint
            .map(str::trim)
            .filter(|s| !s.is_empty() && !s.chars().any(char::is_whitespace))
            .ok_or(InputShareAuthError::MissingTrustedFingerprint)?;

        self.always_grants.insert(
            id.to_string(),
            PersistedInputShareGrant {
                device_id: id.to_string(),
                trusted_fingerprint: fp.to_string(),
                auth_gen,
                revocation_epoch: self.revocation_epoch,
            },
        );
        Ok(())
    }

    /// Checks whether `device_id` is currently authorized for input sharing.
    /// Same-name devices cannot inherit another device's grant.
    pub fn is_authorized(
        &self,
        device_id: &str,
        session_gen: u64,
        identity_strength: DeviceIdentityStrength,
        trusted_fingerprint: Option<&str>,
    ) -> Option<InputShareGrantScope> {
        self.matching_grant(
            device_id,
            session_gen,
            identity_strength,
            trusted_fingerprint,
        )
        .map(|(scope, _)| scope)
    }

    /// Returns the active `auth_gen` for `device_id` if authorized.
    pub fn active_auth_gen(
        &self,
        device_id: &str,
        session_gen: u64,
        identity_strength: DeviceIdentityStrength,
        trusted_fingerprint: Option<&str>,
    ) -> Option<u64> {
        self.matching_grant(
            device_id,
            session_gen,
            identity_strength,
            trusted_fingerprint,
        )
        .map(|(_, auth_gen)| auth_gen)
    }

    fn matching_grant(
        &self,
        device_id: &str,
        session_gen: u64,
        identity_strength: DeviceIdentityStrength,
        trusted_fingerprint: Option<&str>,
    ) -> Option<(InputShareGrantScope, u64)> {
        if let Some(once) = self.once_grants.get(device_id) {
            if once.session_gen == session_gen {
                return Some((InputShareGrantScope::Once, once.auth_gen));
            }
        }
        if identity_strength != DeviceIdentityStrength::VerifiedStable {
            return None;
        }
        let fp = trusted_fingerprint.map(str::trim).filter(|s| !s.is_empty())?;
        let grant = self.always_grants.get(device_id)?;
        (grant.trusted_fingerprint == fp)
            .then_some((InputShareGrantScope::Always, grant.auth_gen))
    }

    /// Immediately removes both in-memory and persisted grants for `device_id`
    /// and bumps `revocation_epoch`.
    pub fn revoke_device(&mut self, device_id: &str) -> bool {
        let removed_once = self.once_grants.remove(device_id).is_some();
        let removed_always = self.always_grants.remove(device_id).is_some();
        let removed = removed_once || removed_always;
        if removed {
            self.revocation_epoch = self.revocation_epoch.saturating_add(1);
        }
        removed
    }
}

#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub struct DeviceCleanupReport {
    pub removed_devices: usize,
    pub revoked_auth: bool,
}

/// Removes ONLY the device matching exact `device_id` from `config.paired_devices`
/// and revokes its input-share authorization, without affecting other devices
/// even if they share the same display name.
pub fn remove_device_and_cleanup(
    config: &mut ConfigV2,
    auth_store: &mut InputShareAuthorizationStore,
    device_id: &str,
) -> DeviceCleanupReport {
    let before = config.paired_devices.len();
    config.paired_devices.retain(|d| d.id != device_id);
    let removed_devices = before.saturating_sub(config.paired_devices.len());
    let revoked_auth = auth_store.revoke_device(device_id);
    DeviceCleanupReport {
        removed_devices,
        revoked_auth,
    }
}

#[cfg(test)]
mod tests {
    use super::*;
    use tempfile::tempdir;

    fn sample_device(id: &str, name: &str, serial: &str, fp: Option<&str>) -> PairedDeviceV2 {
        PairedDeviceV2 {
            id: id.to_string(),
            default_name: name.to_string(),
            custom_name: None,
            serial: serial.to_string(),
            manufacturer: "Xiaomi".to_string(),
            allowed: true,
            platform: Some("android".to_string()),
            last_resolution: None,
            preferred_position: None,
            preferred_scale_preset: None,
            manual_connect_only: false,
            source: "test".to_string(),
            trusted_fingerprint: fp.map(str::to_string),
            preferred_transport: None,
            preferred_audio_enabled: None,
            preferred_performance_preset: None,
            preferred_priority_tier: None,
            preferred_mirror_source: None,
            preferred_work_mode: None,
            last_successful_work_mode: None,
            custom_bitrate_mbps: None,
        }
    }

    #[test]
    fn classifies_identity_strength_strictly() {
        assert_eq!(
            classify_device_identity("dev-1", "SN-1", Some("fp-sha256-aaa")),
            DeviceIdentityStrength::VerifiedStable
        );
        assert_eq!(
            classify_device_identity("dev-1", "SN-1", Some("   ")),
            DeviceIdentityStrength::UsbSerialOnly
        );
        assert_eq!(
            classify_device_identity("dev-1", "unknown", None),
            DeviceIdentityStrength::Ephemeral
        );
        assert_eq!(
            classify_device_identity("dev-1", "", None),
            DeviceIdentityStrength::Ephemeral
        );
        assert_eq!(
            classify_device_identity("", "SN-1", Some("fp-sha256-aaa")),
            DeviceIdentityStrength::Ephemeral
        );
        assert!(DeviceIdentityStrength::VerifiedStable.allows_persistent_input_share_auth());
        assert!(!DeviceIdentityStrength::UsbSerialOnly.allows_persistent_input_share_auth());
        assert!(!DeviceIdentityStrength::Ephemeral.allows_persistent_input_share_auth());
    }

    #[test]
    fn same_name_devices_remain_strictly_distinct_and_never_bleed_preferences() {
        let mut dev_a = sample_device(
            "dev-pad-a",
            "Xiaomi Pad 6S Pro",
            "SN-AAA",
            Some("fp-pad-aaa"),
        );
        let dev_b = sample_device(
            "dev-pad-b",
            "Xiaomi Pad 6S Pro",
            "SN-BBB",
            Some("fp-pad-bbb"),
        );
        assert!(!devices_share_stable_identity(&dev_a, &dev_b));

        let global = HostPreferencesV2 {
            performance_preset: PerformancePreferencePreset::SmartBalanced,
            transport_order: vec!["usb_ip".to_string(), "usb_aoa".to_string()],
            ..HostPreferencesV2::default()
        };

        dev_a.preferred_performance_preset = Some(PerformancePreferencePreset::HighQuality);
        dev_a.preferred_transport = Some("lan".to_string());

        let res_a =
            PreferenceResolver::resolve_performance_preset(&global, Some(&dev_a), None, None);
        let res_b =
            PreferenceResolver::resolve_performance_preset(&global, Some(&dev_b), None, None);
        assert_eq!(res_a.preferred_value, PerformancePreferencePreset::HighQuality);
        assert_eq!(res_a.source, PreferenceSource::DeviceOverride);
        assert_eq!(res_b.preferred_value, PerformancePreferencePreset::SmartBalanced);
        assert_eq!(res_b.source, PreferenceSource::GlobalDefault);

        // Clearing dev_a override returns it to global default immediately.
        assert!(clear_device_override(
            &mut dev_a,
            DevicePreferenceField::PreferredPerformancePreset
        ));
        let res_a_after =
            PreferenceResolver::resolve_performance_preset(&global, Some(&dev_a), None, None);
        assert_eq!(
            res_a_after.preferred_value,
            PerformancePreferencePreset::SmartBalanced
        );
        assert_eq!(res_a_after.source, PreferenceSource::GlobalDefault);
        assert!(res_a_after.is_inheriting_global());
    }

    #[test]
    fn resolver_enforces_precedence_and_preserves_preferred_value_under_constraints() {
        let mut dev = sample_device("dev-1", "Pad", "SN-1", Some("fp-1"));
        dev.preferred_performance_preset = Some(PerformancePreferencePreset::HighQuality);
        let global = HostPreferencesV2 {
            performance_preset: PerformancePreferencePreset::TextOffice,
            ..HostPreferencesV2::default()
        };

        // Product default
        let prod = PreferenceResolver::resolve(
            None,
            None,
            None,
            PerformancePreferencePreset::SmartBalanced,
            SettingApplyTiming::HotApply,
            None,
        );
        assert_eq!(prod.source, PreferenceSource::ProductDefault);
        assert_eq!(prod.preferred_value, PerformancePreferencePreset::SmartBalanced);

        // Global default
        let glob = PreferenceResolver::resolve(
            None,
            None,
            Some(global.performance_preset),
            PerformancePreferencePreset::SmartBalanced,
            SettingApplyTiming::HotApply,
            None,
        );
        assert_eq!(glob.source, PreferenceSource::GlobalDefault);
        assert_eq!(glob.preferred_value, PerformancePreferencePreset::TextOffice);

        // Device override beats global
        let dev_res =
            PreferenceResolver::resolve_performance_preset(&global, Some(&dev), None, None);
        assert_eq!(dev_res.source, PreferenceSource::DeviceOverride);
        assert_eq!(dev_res.preferred_value, PerformancePreferencePreset::HighQuality);

        // Session override beats device + thermal constraint clamps effective_value only
        let clamped = PreferenceResolver::resolve_performance_preset(
            &global,
            Some(&dev),
            Some(PerformancePreferencePreset::LowLatency),
            Some(RuntimeConstraint::new(
                PerformancePreferencePreset::PowerSaver,
                "热压力临时降档",
            )),
        );
        assert_eq!(clamped.source, PreferenceSource::SessionOverride);
        assert_eq!(clamped.preferred_value, PerformancePreferencePreset::LowLatency);
        assert_eq!(clamped.effective_value, PerformancePreferencePreset::PowerSaver);
        assert_eq!(clamped.constraint_reason.as_deref(), Some("热压力临时降档"));
        assert!(clamped.is_constrained());
        // Stored per-device override is untouched.
        assert_eq!(
            dev.preferred_performance_preset,
            Some(PerformancePreferencePreset::HighQuality)
        );

        // Failed work mode never overwrites last_successful_work_mode.
        record_work_mode_result(&mut dev, 1, true);
        record_work_mode_result(&mut dev, 3, false);
        assert_eq!(dev.last_successful_work_mode, Some(1));

        // Apply timing metadata.
        assert_eq!(
            DevicePreferenceField::PreferredTransport.apply_timing(),
            SettingApplyTiming::RequiresReconnect
        );
        assert_eq!(
            DevicePreferenceField::PreferredTransport
                .apply_timing()
                .badge_label(),
            Some("下次连接生效")
        );
        assert_eq!(
            DevicePreferenceField::PreferredAudioEnabled.apply_timing(),
            SettingApplyTiming::HotApply
        );
        assert_eq!(
            DevicePreferenceField::PreferredAudioEnabled
                .apply_timing()
                .badge_label(),
            None
        );
    }

    #[test]
    fn edit_session_guard_prevents_background_snapshot_clobber() {
        let mut guard = EditSessionGuard::new();
        assert_eq!(guard.on_background_snapshot("from-bg-1"), Some("from-bg-1"));

        guard.begin_edit("initial");
        assert!(guard.is_editing());
        assert!(guard.update_draft("user-typing"));
        assert_eq!(guard.on_background_snapshot("from-bg-2"), None);
        assert_eq!(guard.active_draft(), Some(&"user-typing"));
        assert_eq!(guard.pending_snapshot(), Some(&"from-bg-2"));

        assert_eq!(guard.commit_edit(), Some("user-typing"));
        assert!(!guard.is_editing());
        assert_eq!(guard.pending_snapshot(), None);

        // Cancel returns latest deferred snapshot.
        guard.begin_edit("draft-2");
        assert_eq!(guard.on_background_snapshot("from-bg-3"), None);
        assert_eq!(guard.cancel_edit(), Some("from-bg-3"));
        assert!(!guard.is_editing());
    }

    #[test]
    fn input_share_auth_store_is_isolated_and_enforces_stable_identity() {
        let dir = tempdir().unwrap();
        let auth_path = dir.path().join(INPUT_SHARE_AUTH_FILENAME);

        let mut store = InputShareAuthorizationStore::new();
        // Reject ephemeral and serial-only identities for grant_always.
        assert!(matches!(
            store.grant_always("dev-eph", DeviceIdentityStrength::Ephemeral, None, 1),
            Err(InputShareAuthError::WeakIdentityForAlways {
                strength: DeviceIdentityStrength::Ephemeral
            })
        ));
        assert!(matches!(
            store.grant_always(
                "dev-sn",
                DeviceIdentityStrength::UsbSerialOnly,
                Some("fp-ignored"),
                1
            ),
            Err(InputShareAuthError::WeakIdentityForAlways {
                strength: DeviceIdentityStrength::UsbSerialOnly
            })
        ));
        assert!(matches!(
            store.grant_always(
                "dev-nofp",
                DeviceIdentityStrength::VerifiedStable,
                None,
                1
            ),
            Err(InputShareAuthError::MissingTrustedFingerprint)
        ));

        // grant_once works for ephemeral identity, stays in memory, and expires on session end.
        store.grant_once("dev-eph", 10, 2).unwrap();
        assert_eq!(
            store.is_authorized("dev-eph", 10, DeviceIdentityStrength::Ephemeral, None),
            Some(InputShareGrantScope::Once)
        );
        assert_eq!(
            store.is_authorized("dev-eph", 11, DeviceIdentityStrength::Ephemeral, None),
            None
        );

        // grant_always succeeds for VerifiedStable with fingerprint.
        store
            .grant_always(
                "dev-pad-a",
                DeviceIdentityStrength::VerifiedStable,
                Some("fp-pad-aaa"),
                5,
            )
            .unwrap();
        assert_eq!(
            store.is_authorized(
                "dev-pad-a",
                99,
                DeviceIdentityStrength::VerifiedStable,
                Some("fp-pad-aaa")
            ),
            Some(InputShareGrantScope::Always)
        );
        // Same-name device with different id/fp cannot inherit grant.
        assert_eq!(
            store.is_authorized(
                "dev-pad-b",
                99,
                DeviceIdentityStrength::VerifiedStable,
                Some("fp-pad-bbb")
            ),
            None
        );
        // Same device_id with mismatched fingerprint is rejected.
        assert_eq!(
            store.is_authorized(
                "dev-pad-a",
                99,
                DeviceIdentityStrength::VerifiedStable,
                Some("fp-spoofed")
            ),
            None
        );

        // Persisting writes ONLY always_grants, never once_grants.
        store.save_to_path(&auth_path).unwrap();
        let reloaded = InputShareAuthorizationStore::load_from_path(&auth_path).unwrap();
        assert_eq!(reloaded.once_grants_count(), 0);
        assert_eq!(reloaded.always_grants_count(), 1);
        assert!(!reloaded.has_persisted_grant("dev-eph"));
        assert!(reloaded.has_persisted_grant("dev-pad-a"));

        // Ending session clears in-memory once grant.
        store.end_session("dev-eph", 10);
        assert_eq!(
            store.is_authorized("dev-eph", 10, DeviceIdentityStrength::Ephemeral, None),
            None
        );

        // remove_device_and_cleanup removes only target device without touching same-name peer.
        let mut cfg = ConfigV2::default();
        cfg.paired_devices.push(sample_device(
            "dev-pad-a",
            "Xiaomi Pad 6S Pro",
            "SN-AAA",
            Some("fp-pad-aaa"),
        ));
        cfg.paired_devices.push(sample_device(
            "dev-pad-b",
            "Xiaomi Pad 6S Pro",
            "SN-BBB",
            Some("fp-pad-bbb"),
        ));
        store
            .grant_always(
                "dev-pad-b",
                DeviceIdentityStrength::VerifiedStable,
                Some("fp-pad-bbb"),
                6,
            )
            .unwrap();

        let prev_epoch = store.revocation_epoch();
        let report = remove_device_and_cleanup(&mut cfg, &mut store, "dev-pad-a");
        assert_eq!(report.removed_devices, 1);
        assert!(report.revoked_auth);
        assert!(store.revocation_epoch() > prev_epoch);
        assert_eq!(cfg.paired_devices.len(), 1);
        assert_eq!(cfg.paired_devices[0].id, "dev-pad-b");
        assert!(!store.has_persisted_grant("dev-pad-a"));
        assert!(store.has_persisted_grant("dev-pad-b"));
    }
}
