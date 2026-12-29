use crate::perf::PerfSummary;
use crate::state::{AppState, ClientPlatform, DeviceCard, DeviceTransport};
use deskmate_desktop_core::capability::CapabilityMatrix;
use deskmate_desktop_core::readiness::{ConnectionPhase, WorkMode};
use serde::{Deserialize, Serialize};
use std::fmt::Write as _;
use std::io::{self, Write as _};
use std::path::Path;
use tempfile::NamedTempFile;

/// Schema version for structured redacted diagnostic reports (PRD 8.3 / T29).
pub const REPORT_SCHEMA_VERSION: u32 = 1;

/// Maximum length allowed for a single whitelisted token (error code, action code, etc.).
const MAX_TOKEN_LEN: usize = 64;

/// Output serialization format when exporting a previewed report bundle.
#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub enum ExportFormat {
    ReadableText,
    StructuredJson,
}

/// Errors produced when validating a redacted report against sensitive-data rules.
#[derive(Debug, Clone, PartialEq, Eq)]
pub enum ReportError {
    SensitiveContentDetected { rule: &'static str },
}

impl std::fmt::Display for ReportError {
    fn fmt(&self, f: &mut std::fmt::Formatter<'_>) -> std::fmt::Result {
        match self {
            Self::SensitiveContentDetected { rule } => {
                write!(f, "redacted report failed safety check: {rule}")
            }
        }
    }
}

impl std::error::Error for ReportError {}

#[derive(Debug, Clone, PartialEq, Eq, Serialize, Deserialize)]
pub struct RedactedCapabilityEntry {
    pub feature: String,
    pub state: String,
    pub reason_code: String,
}

#[derive(Debug, Clone, PartialEq, Eq, Serialize, Deserialize)]
pub struct RedactedRepairOutcome {
    pub action_code: String,
    pub outcome: String,
    pub reason_code: String,
}

#[derive(Debug, Clone, PartialEq, Eq, Serialize, Deserialize)]
pub struct RedactedStageTiming {
    pub stage: String,
    pub delta_ms: u64,
}

/// Explicit-option performance summary: uncollected metrics stay `None` and are listed in
/// `uncollected_fields` — never substituted with `0.0`.
#[derive(Debug, Clone, PartialEq, Default, Serialize, Deserialize)]
pub struct RedactedPerfSummary {
    pub sample_count: Option<usize>,
    pub capture_fps: Option<f32>,
    pub encode_fps: Option<f32>,
    pub send_fps: Option<f32>,
    pub receive_fps: Option<f32>,
    pub decode_fps: Option<f32>,
    pub commit_fps: Option<f32>,
    pub present_fps: Option<f32>,
    pub rtt_ms: Option<f32>,
    pub encode_ms: Option<f32>,
    pub bitrate_mbps: Option<f32>,
    pub loss_pct: Option<f32>,
    pub is_idle_paced: Option<bool>,
    pub video_active: Option<bool>,
}

fn sanitize_opt_metric_f32(val: Option<f32>) -> Option<f32> {
    val.and_then(|v| v.is_finite().then(|| (v * 100.0).round() / 100.0))
}

impl RedactedPerfSummary {
    pub fn sanitized(&self) -> Self {
        Self {
            sample_count: self.sample_count,
            capture_fps: sanitize_opt_metric_f32(self.capture_fps),
            encode_fps: sanitize_opt_metric_f32(self.encode_fps),
            send_fps: sanitize_opt_metric_f32(self.send_fps),
            receive_fps: sanitize_opt_metric_f32(self.receive_fps),
            decode_fps: sanitize_opt_metric_f32(self.decode_fps),
            commit_fps: sanitize_opt_metric_f32(self.commit_fps),
            present_fps: sanitize_opt_metric_f32(self.present_fps),
            rtt_ms: sanitize_opt_metric_f32(self.rtt_ms),
            encode_ms: sanitize_opt_metric_f32(self.encode_ms),
            bitrate_mbps: sanitize_opt_metric_f32(self.bitrate_mbps),
            loss_pct: sanitize_opt_metric_f32(self.loss_pct),
            is_idle_paced: self.is_idle_paced,
            video_active: self.video_active,
        }
    }

    pub fn from_perf_summary(summary: &PerfSummary) -> Self {
        if !summary.has_samples || summary.sample_count == 0 {
            return Self::default();
        }
        Self {
            sample_count: Some(summary.sample_count),
            capture_fps: sanitize_opt_metric_f32(summary.latest_capture_fps),
            encode_fps: sanitize_opt_metric_f32(summary.latest_encode_fps),
            send_fps: sanitize_opt_metric_f32(summary.latest_send_fps),
            receive_fps: sanitize_opt_metric_f32(summary.latest_receive_fps),
            decode_fps: sanitize_opt_metric_f32(summary.latest_decode_fps),
            commit_fps: sanitize_opt_metric_f32(summary.latest_commit_fps),
            present_fps: sanitize_opt_metric_f32(summary.latest_present_fps),
            rtt_ms: sanitize_opt_metric_f32(summary.latest_rtt_ms_opt),
            encode_ms: sanitize_opt_metric_f32(
                (summary.latest_encode_ms > 0.0).then_some(summary.latest_encode_ms),
            ),
            bitrate_mbps: sanitize_opt_metric_f32(
                (summary.latest_bitrate_mbps > 0.0).then_some(summary.latest_bitrate_mbps),
            ),
            loss_pct: sanitize_opt_metric_f32(
                (summary.latest_loss_pct >= 0.0).then_some(summary.latest_loss_pct),
            ),
            is_idle_paced: Some(summary.latest_is_idle_paced),
            video_active: Some(summary.latest_video_active),
        }
    }

    pub fn collect_uncollected_fields(&self) -> Vec<String> {
        [
            ("perf.sample_count", self.sample_count.is_none()),
            ("perf.capture_fps", self.capture_fps.is_none()),
            ("perf.encode_fps", self.encode_fps.is_none()),
            ("perf.send_fps", self.send_fps.is_none()),
            ("perf.receive_fps", self.receive_fps.is_none()),
            ("perf.decode_fps", self.decode_fps.is_none()),
            ("perf.commit_fps", self.commit_fps.is_none()),
            ("perf.present_fps", self.present_fps.is_none()),
            ("perf.rtt_ms", self.rtt_ms.is_none()),
            ("perf.encode_ms", self.encode_ms.is_none()),
            ("perf.bitrate_mbps", self.bitrate_mbps.is_none()),
            ("perf.loss_pct", self.loss_pct.is_none()),
        ]
        .into_iter()
        .filter(|(_, missing)| *missing)
        .map(|(name, _)| name.to_string())
        .collect()
    }
}

/// Strictly redacted device entry included in both JSON and readable text output.
#[derive(Debug, Clone, PartialEq, Serialize, Deserialize)]
pub struct RedactedDeviceSummary {
    pub alias: String,
    pub platform_category: String,
    pub transport_kind: String,
    pub work_mode: String,
    pub connection_phase: String,
    pub capability_states: Vec<RedactedCapabilityEntry>,
    pub error_codes: Vec<String>,
    pub repair_outcomes: Vec<RedactedRepairOutcome>,
    pub stage_timing_deltas_ms: Vec<RedactedStageTiming>,
    pub perf_summary: RedactedPerfSummary,
    pub uncollected_fields: Vec<String>,
}

/// Raw per-device input passed to `build_redacted_report`.
///
/// Only whitelisted categories, enum labels, numeric timings/stats, and validated error/action
/// codes enter the output model. Any raw strings (e.g. arbitrary error lines, IP/MAC, paths,
/// pairing URIs, real names, clipboard/keystrokes) are dropped or replaced with `"REDACTED"`.
#[derive(Debug, Clone, Default)]
pub struct RedactedReportDeviceInput {
    pub platform_category: String,
    pub transport_kind: String,
    pub work_mode: String,
    pub connection_phase: String,
    pub capability_states: Vec<RedactedCapabilityEntry>,
    pub error_codes: Vec<String>,
    pub repair_outcomes: Vec<RedactedRepairOutcome>,
    pub stage_timing_deltas_ms: Vec<RedactedStageTiming>,
    pub perf_summary: RedactedPerfSummary,
    pub extra_uncollected_fields: Vec<String>,
}

/// Input bundle for generating a privacy-safe local diagnostic report.
#[derive(Debug, Clone, Default)]
pub struct RedactedReportInput {
    pub time_range_local: String,
    pub timezone_offset: String,
    pub app_version: String,
    pub os_major: String,
    pub selected_device: RedactedReportDeviceInput,
    pub peer_contention_summaries: Vec<RedactedReportDeviceInput>,
}

/// Canonical redacted report model shared verbatim between preview and export.
#[derive(Debug, Clone, PartialEq, Serialize, Deserialize)]
pub struct RedactedReportModel {
    pub schema_version: u32,
    pub time_range_local: String,
    pub timezone_offset: String,
    pub app_version: String,
    pub os_major: String,
    pub selected_device: RedactedDeviceSummary,
    pub peer_contention_summaries: Vec<RedactedDeviceSummary>,
}

/// Redacted report output bundle: `readable_text` and `structured_json` are both rendered from
/// the exact same `model` so preview and exported files are guaranteed identical.
#[derive(Debug, Clone, PartialEq)]
pub struct RedactedReportBundle {
    pub model: RedactedReportModel,
    pub structured_json: String,
    pub readable_text: String,
}

impl RedactedReportBundle {
    pub fn preview_text(&self) -> &str {
        &self.readable_text
    }

    pub fn preview_json(&self) -> &str {
        &self.structured_json
    }

    pub fn content_for(&self, format: ExportFormat) -> &str {
        match format {
            ExportFormat::ReadableText => &self.readable_text,
            ExportFormat::StructuredJson => &self.structured_json,
        }
    }
}

/// Strict whitelist of known machine-readable error / capability reason codes (PRD 8.3).
/// Unknown or freeform strings (device names, clipboard, keystrokes, etc.) are NEVER copied verbatim.
const ALLOWED_ERROR_AND_REASON_CODES: &[&str] = &[
    "OK",
    "NONE",
    "HOST_SCREEN_PERMISSION_MISSING",
    "HOST_INPUT_PERMISSION_MISSING",
    "HOST_OS_UNKNOWN",
    "HOST_HDR10_UNSUPPORTED",
    "HOST_VIRTUAL_MIC_MISSING",
    "WINDOWS_VDD_MISSING",
    "WINDOWS_WINUSB_MISSING",
    "TRANSPORT_NOT_CONNECTED",
    "TRANSPORT_REQUIRES_USB_AOA",
    "TRANSPORT_WIFI_UNSUPPORTED",
    "PEER_MIRROR_UNSUPPORTED",
    "PEER_LEGACY_NO_INPUT_SHARE",
    "PEER_CAP_INPUT_SHARE_MISSING",
    "PEER_STYLUS_UNSUPPORTED",
    "PEER_READINESS_UNSUPPORTED",
    "PEER_HDR10_UNSUPPORTED",
    "PEER_CLIPBOARD_UNSUPPORTED",
    "PEER_MIC_UNSUPPORTED",
    "AOA_PROTOCOL_V1_ONLY",
    "AOA_HID_PROBE_FAILED",
    "AOA_HID_NOT_CHECKED",
    "AOA_HID_PROBING",
    "AOA_HID_H0_ONLY",
    "CLIENT_INPUT_SHARE_CONSENT_MISSING",
    "CLIENT_HDR10_UNSUPPORTED",
    "CLIENT_MIC_PERMISSION_MISSING",
    "INPUT_SHARE_HOTKEY_UNAVAILABLE",
    "PHONE_FORM_FACTOR_UNSUPPORTED",
    "NATURAL_EDGE_CROSSING_UNVERIFIED",
    "FIREWALL_BLOCKED",
    "PORT_OCCUPIED",
    "USB_AUTH_PENDING",
    "PAIRING_EXPIRED",
    "FIRST_FRAME_TIMEOUT",
    "ENCODE_STALL",
    "NETWORK_DEGRADED",
];

/// Strict whitelist of known repair action codes.
const ALLOWED_ACTION_CODES: &[&str] = &[
    "NONE",
    "OPEN_SYSTEM_SETTINGS",
    "INSTALL_VDD",
    "BIND_WINUSB",
    "FIX_FIREWALL",
    "SWITCH_TO_USB_AOA",
    "REFRESH_PIN",
    "RETRY_CONNECT",
    "REBIND_HOTKEY",
    "RECHECK_CAPABILITY",
    "REQUEST_CLIENT_CONSENT",
];

/// Strict whitelist of known stage timing keys.
const ALLOWED_STAGE_KEYS: &[&str] = &[
    "discover_to_connect",
    "connect_to_auth",
    "connect_to_ack",
    "ack_to_packets",
    "packets_to_decode",
    "decode_to_commit",
    "commit_to_present",
    "total_to_ready",
];

/// Validates a whitelist token (error code, reason code, action code, stage key, etc.).
///
/// Rejects empty strings, overly long strings, paths, URIs, IPv4/IPv6, MAC addresses, 6-digit
/// PINs, sensitive keywords, and long hex/serial identifiers. Only `[A-Za-z0-9._-]` characters are permitted.
pub fn sanitize_whitelist_token(raw: &str, max_len: usize) -> Option<String> {
    let trimmed = raw.trim();
    if trimmed.is_empty() || trimmed.len() > max_len {
        return None;
    }
    if !trimmed
        .bytes()
        .all(|b| b.is_ascii_alphanumeric() || b == b'_' || b == b'.' || b == b'-')
    {
        return None;
    }
    let lower = trimmed.to_ascii_lowercase();
    if lower.contains("clipboard")
        || lower.contains("keystroke")
        || lower.contains("macro_content")
        || lower.contains("password")
        || lower.contains("secret")
    {
        return None;
    }
    if contains_ipv4(trimmed)
        || contains_mac(trimmed)
        || contains_six_digit_pin(trimmed)
        || looks_like_serial_or_hex_id(trimmed)
    {
        return None;
    }
    Some(trimmed.to_string())
}

fn sanitize_code_or_redacted(raw: &str) -> String {
    let Some(token) = sanitize_whitelist_token(raw, MAX_TOKEN_LEN) else {
        return "REDACTED".to_string();
    };
    if ALLOWED_ERROR_AND_REASON_CODES.contains(&token.as_str()) {
        token
    } else {
        "REDACTED".to_string()
    }
}

fn sanitize_action_code_or_redacted(raw: &str) -> String {
    let Some(token) = sanitize_whitelist_token(raw, MAX_TOKEN_LEN) else {
        return "REDACTED".to_string();
    };
    if ALLOWED_ACTION_CODES.contains(&token.as_str()) {
        token
    } else {
        "REDACTED".to_string()
    }
}

fn sanitize_stage_key(raw: &str) -> Option<String> {
    let token = sanitize_whitelist_token(raw, 48)?;
    ALLOWED_STAGE_KEYS
        .contains(&token.as_str())
        .then_some(token)
}

fn sanitize_platform_category(raw: &str) -> String {
    match raw.trim().to_ascii_lowercase().as_str() {
        "android" => "Android",
        "harmonyos" | "harmonyos next" | "harmony" | "ohos" => "HarmonyOS NEXT",
        "macos" | "mac" | "darwin" => "macOS",
        "windows" | "win" | "win32" => "Windows",
        _ => "Unknown",
    }
    .to_string()
}

fn sanitize_transport_kind(raw: &str) -> String {
    match raw.trim().to_ascii_lowercase().as_str() {
        "usb_aoa" | "aoa" | "usb" => "usb_aoa",
        "usb_ip" | "usb_net" | "rndis" | "ncm" => "usb_ip",
        "lan" | "wifi" | "lan_wifi" => "lan",
        "none" | "disconnected" => "none",
        _ => "unknown",
    }
    .to_string()
}

fn sanitize_work_mode_label(raw: &str) -> String {
    match raw.trim() {
        "1" | "ExtendedDisplay" | "extended" | "扩展副屏" => "扩展副屏",
        "2" | "KeyboardTrackpad" | "keyboard_trackpad" | "键盘与触控板" => "键盘与触控板",
        "3" | "MirrorDisplay" | "mirror" | "镜像主屏" => "镜像主屏",
        "4" | "DrawingTablet" | "drawing_tablet" | "数位板" => "数位板",
        "5" | "InputShare" | "input_share" | "键鼠共享" => "键鼠共享",
        _ => "未知",
    }
    .to_string()
}

fn sanitize_connection_phase_label(raw: &str) -> String {
    let trimmed = raw.trim();
    for phase in ConnectionPhase::ALL {
        if trimmed == phase.label() {
            return phase.label().to_string();
        }
    }
    match trimmed.to_ascii_lowercase().as_str() {
        "disconnected" => ConnectionPhase::Disconnected.label(),
        "discovered" => ConnectionPhase::Discovered.label(),
        "connecting" => ConnectionPhase::Connecting.label(),
        "awaitingauth" | "awaiting_auth" => ConnectionPhase::AwaitingAuth.label(),
        "connectedidle" | "connected_idle" => ConnectionPhase::ConnectedIdle.label(),
        "preparingmode" | "preparing_mode" => ConnectionPhase::PreparingMode.label(),
        "awaitingdeviceconfirm" | "awaiting_device_confirm" => {
            ConnectionPhase::AwaitingDeviceConfirm.label()
        }
        "ready" => ConnectionPhase::Ready.label(),
        "pausedorrecovering" | "paused_or_recovering" => ConnectionPhase::PausedOrRecovering.label(),
        "blockedorfailed" | "blocked_or_failed" => ConnectionPhase::BlockedOrFailed.label(),
        "cancelledordisconnected" | "cancelled_or_disconnected" => {
            ConnectionPhase::CancelledOrDisconnected.label()
        }
        _ => "未知",
    }
    .to_string()
}

fn sanitize_capability_state_label(raw: &str) -> String {
    match raw.trim() {
        "Ready" | "可直接使用" => "可直接使用",
        "NeedsPermission" | "需要授权" => "需要授权",
        "NeedsComponentOrTransport" | "需要组件或切换链路" => "需要组件或切换链路",
        "Unsupported" | "当前组合不支持" => "当前组合不支持",
        "PendingCheck" | "尚未完成检测" => "尚未完成检测",
        _ => "尚未完成检测",
    }
    .to_string()
}

fn sanitize_repair_outcome_label(raw: &str) -> String {
    match raw.trim().to_ascii_lowercase().as_str() {
        "in_progress" | "running" | "进行中" => "进行中",
        "succeeded" | "success" | "ok" | "完成" | "成功" => "完成",
        "cancelled" | "canceled" | "已取消" | "取消" => "取消",
        "failed" | "error" | "失败" => "失败",
        _ => "未知",
    }
    .to_string()
}

fn sanitize_version(raw: &str) -> String {
    let trimmed = raw.trim().trim_start_matches(['v', 'V']);
    if !trimmed.is_empty()
        && trimmed.len() <= 24
        && trimmed
            .bytes()
            .all(|b| b.is_ascii_alphanumeric() || b == b'.' || b == b'-')
        && !contains_ipv4(trimmed)
        && !contains_six_digit_pin(trimmed)
    {
        trimmed.to_string()
    } else {
        "unknown".to_string()
    }
}

fn sanitize_os_major(raw: &str) -> String {
    let trimmed = raw.trim();
    if trimmed.is_empty() || trimmed.len() > 32 || has_any_sensitive_pattern(trimmed) {
        return "unknown".to_string();
    }
    let lower = trimmed.to_ascii_lowercase();
    let allowed_os = lower.starts_with("macos")
        || lower.starts_with("windows")
        || lower.starts_with("linux")
        || lower.starts_with("android")
        || lower.starts_with("harmonyos");
    if allowed_os
        && trimmed
            .bytes()
            .all(|b| b.is_ascii_alphanumeric() || matches!(b, b' ' | b'.' | b'-'))
    {
        trimmed.to_string()
    } else {
        "unknown".to_string()
    }
}

fn sanitize_timezone_offset(raw: &str) -> String {
    let trimmed = raw.trim();
    if trimmed.eq_ignore_ascii_case("utc") || trimmed == "Z" {
        return "UTC".to_string();
    }
    let bytes = trimmed.as_bytes();
    if bytes.len() == 6
        && (bytes[0] == b'+' || bytes[0] == b'-')
        && bytes[1].is_ascii_digit()
        && bytes[2].is_ascii_digit()
        && bytes[3] == b':'
        && bytes[4].is_ascii_digit()
        && bytes[5].is_ascii_digit()
    {
        return trimmed.to_string();
    }
    "unknown".to_string()
}

fn sanitize_time_range(raw: &str) -> String {
    let trimmed = raw.trim();
    if !trimmed.is_empty()
        && trimmed.len() <= 64
        && !has_any_sensitive_pattern(trimmed)
        && trimmed
            .bytes()
            .all(|b| b.is_ascii_digit() || matches!(b, b'-' | b':' | b' ' | b'T' | b'~'))
    {
        trimmed.to_string()
    } else {
        "unknown".to_string()
    }
}

fn sanitize_feature_label(raw: &str) -> String {
    match raw.trim() {
        "WorkModeExtended" | "扩展副屏" => "扩展副屏",
        "WorkModeMirror" | "镜像主屏" => "镜像主屏",
        "WorkModeInputShare" | "键鼠共享" => "键鼠共享",
        "WorkModeKeyboardTrackpad" | "键盘与触控板" => "键盘与触控板",
        "WorkModeDrawingTablet" | "数位板" => "数位板",
        "DisplayHiDpi" | "HiDPI 显示" => "HiDPI 显示",
        "DisplayHdr10" | "HDR10 显示" => "HDR10 显示",
        "StylusPen" | "手写笔" => "手写笔",
        "AudioOutput" | "音频输出" => "音频输出",
        "MicUplink" | "麦克风上行" => "麦克风上行",
        "ClipboardSync" | "剪贴板同步" => "剪贴板同步",
        "NaturalEdgeCrossing" | "自然穿屏" => "自然穿屏",
        "ReadinessFeedback" | "画面就绪确认" => "画面就绪确认",
        _ => "unknown_feature",
    }
    .to_string()
}

fn sanitize_device_input(alias_index: usize, input: &RedactedReportDeviceInput) -> RedactedDeviceSummary {
    let alias = format!("Device-{alias_index}");
    let capability_states = input
        .capability_states
        .iter()
        .map(|entry| RedactedCapabilityEntry {
            feature: sanitize_feature_label(&entry.feature),
            state: sanitize_capability_state_label(&entry.state),
            reason_code: sanitize_code_or_redacted(&entry.reason_code),
        })
        .collect();

    let mut error_codes = Vec::new();
    for raw_code in &input.error_codes {
        error_codes.push(sanitize_code_or_redacted(raw_code));
    }

    let repair_outcomes = input
        .repair_outcomes
        .iter()
        .map(|r| RedactedRepairOutcome {
            action_code: sanitize_action_code_or_redacted(&r.action_code),
            outcome: sanitize_repair_outcome_label(&r.outcome),
            reason_code: sanitize_code_or_redacted(&r.reason_code),
        })
        .collect();

    let stage_timing_deltas_ms = input
        .stage_timing_deltas_ms
        .iter()
        .filter_map(|t| {
            sanitize_stage_key(&t.stage).map(|stage| RedactedStageTiming {
                stage,
                delta_ms: t.delta_ms,
            })
        })
        .collect();

    let perf_summary = input.perf_summary.sanitized();
    let mut uncollected_fields = perf_summary.collect_uncollected_fields();
    for extra in &input.extra_uncollected_fields {
        if let Some(tok) = sanitize_whitelist_token(extra, 48) {
            if !uncollected_fields.contains(&tok) {
                uncollected_fields.push(tok);
            }
        }
    }

    RedactedDeviceSummary {
        alias,
        platform_category: sanitize_platform_category(&input.platform_category),
        transport_kind: sanitize_transport_kind(&input.transport_kind),
        work_mode: sanitize_work_mode_label(&input.work_mode),
        connection_phase: sanitize_connection_phase_label(&input.connection_phase),
        capability_states,
        error_codes,
        repair_outcomes,
        stage_timing_deltas_ms,
        perf_summary,
        uncollected_fields,
    }
}

/// Builds a redacted report bundle where both `structured_json` and `readable_text` are generated
/// from the exact same `RedactedReportModel` (guaranteeing preview == export).
pub fn build_redacted_report(input: &RedactedReportInput) -> RedactedReportBundle {
    let selected_device = sanitize_device_input(1, &input.selected_device);
    let peer_contention_summaries = input
        .peer_contention_summaries
        .iter()
        .enumerate()
        .map(|(i, peer)| sanitize_device_input(i + 2, peer))
        .collect();

    let model = RedactedReportModel {
        schema_version: REPORT_SCHEMA_VERSION,
        time_range_local: sanitize_time_range(&input.time_range_local),
        timezone_offset: sanitize_timezone_offset(&input.timezone_offset),
        app_version: sanitize_version(&input.app_version),
        os_major: sanitize_os_major(&input.os_major),
        selected_device,
        peer_contention_summaries,
    };

    let structured_json =
        serde_json::to_string_pretty(&model).unwrap_or_else(|_| "{}".to_string());
    let readable_text = format_readable_text(&model);

    RedactedReportBundle {
        model,
        structured_json,
        readable_text,
    }
}

fn fmt_opt_f32(val: Option<f32>, unit: &str) -> String {
    match val {
        Some(v) => format!("{v:.2}{unit}"),
        None => "未采集".to_string(),
    }
}

fn write_labeled_triples<'a>(
    out: &mut String,
    header: &str,
    rows: impl Iterator<Item = (&'a str, &'a str, &'a str)>,
) {
    let mut rows = rows.peekable();
    if rows.peek().is_none() {
        return;
    }
    let _ = writeln!(out, "{header}");
    for (a, b, c) in rows {
        let _ = writeln!(out, "  - {a}: {b} ({c})");
    }
}

fn format_device_section(out: &mut String, heading: &str, dev: &RedactedDeviceSummary) {
    let _ = writeln!(out, "## {heading} ({})", dev.alias);
    for (label, val) in [
        ("平台类别", &dev.platform_category),
        ("连接链路", &dev.transport_kind),
        ("工作模式", &dev.work_mode),
        ("连接阶段", &dev.connection_phase),
    ] {
        let _ = writeln!(out, "- {label}: {val}");
    }
    write_labeled_triples(
        out,
        "- 能力状态:",
        dev.capability_states
            .iter()
            .map(|c| (c.feature.as_str(), c.state.as_str(), c.reason_code.as_str())),
    );
    if !dev.error_codes.is_empty() {
        let _ = writeln!(out, "- 错误码: {}", dev.error_codes.join(", "));
    }
    write_labeled_triples(
        out,
        "- 修复结果:",
        dev.repair_outcomes
            .iter()
            .map(|r| (r.action_code.as_str(), r.outcome.as_str(), r.reason_code.as_str())),
    );
    if !dev.stage_timing_deltas_ms.is_empty() {
        let _ = writeln!(out, "- 阶段耗时:");
        for timing in &dev.stage_timing_deltas_ms {
            let _ = writeln!(out, "  - {}: {} ms", timing.stage, timing.delta_ms);
        }
    }

    let perf = &dev.perf_summary;
    let sample_str = perf
        .sample_count
        .map(|n| n.to_string())
        .unwrap_or_else(|| "未采集".to_string());
    let _ = writeln!(out, "- 性能统计 (脱敏):");
    let _ = writeln!(out, "  - 样本数: {sample_str}");
    for (label, val, unit) in [
        ("采集 FPS", perf.capture_fps, ""),
        ("编码 FPS", perf.encode_fps, ""),
        ("发送 FPS", perf.send_fps, ""),
        ("接收 FPS", perf.receive_fps, ""),
        ("解码 FPS", perf.decode_fps, ""),
        ("提交 FPS", perf.commit_fps, ""),
        ("呈现 FPS", perf.present_fps, ""),
        ("链路 RTT", perf.rtt_ms, " ms"),
        ("编码耗时", perf.encode_ms, " ms"),
        ("码率", perf.bitrate_mbps, " Mbps"),
        ("丢包率", perf.loss_pct, "%"),
    ] {
        let _ = writeln!(out, "  - {label}: {}", fmt_opt_f32(val, unit));
    }
    if !dev.uncollected_fields.is_empty() {
        let _ = writeln!(out, "- 未采集项: {}", dev.uncollected_fields.join(", "));
    }
}

fn format_readable_text(model: &RedactedReportModel) -> String {
    let mut out = String::new();
    let _ = writeln!(out, "桌伴副屏 DeskMate 脱敏诊断报告");
    let _ = writeln!(out, "报告格式版本: {}", model.schema_version);
    let _ = writeln!(
        out,
        "本地时间范围: {} ({})",
        model.time_range_local, model.timezone_offset
    );
    let _ = writeln!(out, "应用版本: {}", model.app_version);
    let _ = writeln!(out, "系统大版本: {}", model.os_major);
    let _ = writeln!(out);

    format_device_section(&mut out, "所选设备", &model.selected_device);

    for peer in &model.peer_contention_summaries {
        let _ = writeln!(out);
        format_device_section(&mut out, "并发争用摘要", peer);
    }

    out
}

/// Checks `content` against strict privacy leak patterns and optional test canaries.
pub fn assert_no_sensitive_leaks(content: &str, extra_canaries: &[&str]) -> Result<(), ReportError> {
    let lower = content.to_ascii_lowercase();
    let checks: [(bool, &'static str); 7] = [
        (lower.contains("deskmate://"), "pairing_uri"),
        (
            ["/users/", "/home/", "c:\\users\\", "c:/users/", "file://"]
                .iter()
                .any(|needle| lower.contains(needle)),
            "user_home_path",
        ),
        (contains_ipv4(content), "ipv4"),
        (contains_ipv6(content), "ipv6"),
        (contains_mac(content), "mac_address"),
        (contains_six_digit_pin(content), "pairing_pin"),
        (
            ["clipboard", "keystroke", "macro_content", "serial=", "pin="]
                .iter()
                .any(|needle| lower.contains(needle)),
            "sensitive_marker",
        ),
    ];
    for (hit, rule) in checks {
        if hit {
            return Err(ReportError::SensitiveContentDetected { rule });
        }
    }
    if extra_canaries
        .iter()
        .any(|canary| !canary.is_empty() && content.contains(canary))
    {
        return Err(ReportError::SensitiveContentDetected { rule: "canary_leak" });
    }
    Ok(())
}

/// Atomically writes the exact previewed report content to `destination_path` using a temporary
/// file in the destination directory and atomic rename/persist.
///
/// Guarantees:
/// - Re-verifies `assert_no_sensitive_leaks` before creating any temp file.
/// - On write/sync/persist failure (or missing parent dir), leaves zero leftover temp files.
/// - Never uploads or constructs any URL containing report contents.
pub fn export_report_atomic(
    bundle: &RedactedReportBundle,
    destination_path: &Path,
    format: ExportFormat,
) -> io::Result<()> {
    let content = bundle.content_for(format);
    assert_no_sensitive_leaks(content, &[])
        .map_err(|err| io::Error::new(io::ErrorKind::InvalidData, err.to_string()))?;

    let parent = destination_path
        .parent()
        .filter(|p| !p.as_os_str().is_empty())
        .ok_or_else(|| io::Error::new(io::ErrorKind::InvalidInput, "destination has no parent"))?;

    let mut temp = NamedTempFile::new_in(parent)?;
    temp.write_all(content.as_bytes())?;
    temp.flush()?;
    temp.as_file().sync_all()?;
    temp.persist(destination_path).map_err(|e| e.error)?;
    Ok(())
}

/// Convenience builder converting live `AppState` into a strictly redacted report input.
/// Never copies device names, device IDs, serial numbers, IPs, PINs, or `recent_logs`.
pub fn build_report_input_from_app_state(
    state: &AppState,
    device_id: &str,
    include_peers: bool,
    time_range_local: impl Into<String>,
    timezone_offset: impl Into<String>,
) -> Option<RedactedReportInput> {
    let target = state.devices.iter().find(|d| d.id == device_id)?;
    let selected_device = device_card_to_report_input(
        target,
        state.device_capabilities.get(&target.id),
        state.device_readiness.get(&target.id).map(|t| t.phase()),
        if state.perf_device_id.as_deref() == Some(target.id.as_str()) {
            RedactedPerfSummary::from_perf_summary(&state.perf_buffer.summary())
        } else {
            RedactedPerfSummary::default()
        },
    );

    let peer_contention_summaries = if include_peers {
        state
            .devices
            .iter()
            .filter(|d| d.id != device_id && d.is_online())
            .map(|d| {
                device_card_to_report_input(
                    d,
                    state.device_capabilities.get(&d.id),
                    state.device_readiness.get(&d.id).map(|t| t.phase()),
                    RedactedPerfSummary::default(),
                )
            })
            .collect()
    } else {
        Vec::new()
    };

    Some(RedactedReportInput {
        time_range_local: time_range_local.into(),
        timezone_offset: timezone_offset.into(),
        app_version: state.app_version.clone(),
        os_major: state.host_platform.clone(),
        selected_device,
        peer_contention_summaries,
    })
}

fn device_card_to_report_input(
    dev: &DeviceCard,
    matrix: Option<&CapabilityMatrix>,
    phase: Option<ConnectionPhase>,
    perf_summary: RedactedPerfSummary,
) -> RedactedReportDeviceInput {
    let platform_category = match dev.platform {
        ClientPlatform::Android => "android",
        ClientPlatform::HarmonyOS => "harmonyos",
        ClientPlatform::MacOS => "macos",
        ClientPlatform::Windows => "windows",
        ClientPlatform::Unknown => "unknown",
    }
    .to_string();

    let transport_kind = match dev.transport {
        DeviceTransport::UsbAoa => "usb_aoa",
        DeviceTransport::UsbNet => "usb_ip",
        DeviceTransport::LanWifi => "lan",
    }
    .to_string();

    let work_mode = WorkMode::from_wire(dev.work_mode.max(0) as u8)
        .map(WorkMode::label)
        .unwrap_or("未知")
        .to_string();

    let connection_phase = phase
        .map(|p| p.label().to_string())
        .unwrap_or_else(|| {
            if dev.ready {
                ConnectionPhase::Ready.label().to_string()
            } else if dev.is_online() {
                ConnectionPhase::AwaitingDeviceConfirm.label().to_string()
            } else {
                ConnectionPhase::Disconnected.label().to_string()
            }
        });

    let capability_states = matrix
        .map(|m| {
            m.iter()
                .map(|(feature, a)| RedactedCapabilityEntry {
                    feature: feature.label().to_string(),
                    state: a.state.label().to_string(),
                    reason_code: a.reason_code.clone(),
                })
                .collect()
        })
        .unwrap_or_default();

    RedactedReportDeviceInput {
        platform_category,
        transport_kind,
        work_mode,
        connection_phase,
        capability_states,
        error_codes: Vec::new(),
        repair_outcomes: Vec::new(),
        stage_timing_deltas_ms: Vec::new(),
        perf_summary,
        extra_uncollected_fields: Vec::new(),
    }
}

fn has_any_sensitive_pattern(s: &str) -> bool {
    let lower = s.to_ascii_lowercase();
    lower.contains("deskmate://")
        || lower.contains("/users/")
        || lower.contains("/home/")
        || lower.contains("c:\\users\\")
        || lower.contains("c:/users/")
        || contains_ipv4(s)
        || contains_ipv6(s)
        || contains_mac(s)
        || contains_six_digit_pin(s)
}

fn contains_ipv4(s: &str) -> bool {
    let bytes = s.as_bytes();
    let mut i = 0;
    while i < bytes.len() {
        if bytes[i].is_ascii_digit() {
            let start = i;
            while i < bytes.len() && (bytes[i].is_ascii_digit() || bytes[i] == b'.') {
                i += 1;
            }
            let token = &s[start..i];
            let parts: Vec<&str> = token.split('.').collect();
            if parts.len() == 4
                && parts
                    .iter()
                    .all(|p| !p.is_empty() && p.len() <= 3 && p.parse::<u8>().is_ok())
            {
                return true;
            }
        } else {
            i += 1;
        }
    }
    false
}

fn contains_ipv6(s: &str) -> bool {
    for token in s.split(|c: char| !c.is_ascii_hexdigit() && c != ':') {
        if token.contains("::") {
            let rest = token.trim_matches(':');
            if token == "::1"
                || rest
                    .split(':')
                    .filter(|g| !g.is_empty())
                    .all(|g| g.len() <= 4 && g.bytes().all(|b| b.is_ascii_hexdigit()))
                && (!rest.is_empty() || token == "::")
            {
                return true;
            }
        }
        let groups: Vec<&str> = token.split(':').collect();
        if groups.len() >= 4
            && groups
                .iter()
                .all(|g| !g.is_empty() && g.len() <= 4 && g.bytes().all(|b| b.is_ascii_hexdigit()))
        {
            return true;
        }
    }
    false
}

fn contains_mac(s: &str) -> bool {
    let bytes = s.as_bytes();
    if bytes.len() < 17 {
        return false;
    }
    for i in 0..=bytes.len() - 17 {
        let sep = bytes[i + 2];
        if sep != b':' && sep != b'-' {
            continue;
        }
        let mut ok = true;
        for group in 0..6 {
            let base = i + group * 3;
            if !bytes[base].is_ascii_hexdigit() || !bytes[base + 1].is_ascii_hexdigit() {
                ok = false;
                break;
            }
            if group < 5 && bytes[base + 2] != sep {
                ok = false;
                break;
            }
        }
        if ok {
            return true;
        }
    }
    false
}

fn contains_six_digit_pin(s: &str) -> bool {
    let bytes = s.as_bytes();
    let mut i = 0;
    while i < bytes.len() {
        if bytes[i].is_ascii_digit() {
            let prev_is_word = i > 0 && (bytes[i - 1].is_ascii_alphanumeric() || bytes[i - 1] == b'_');
            // Do not treat the 6-digit fractional part of a decimal number (e.g. `26.600001` or `0.499999`)
            // as a 6-digit pairing PIN.
            let prev_is_decimal_fraction =
                i >= 2 && bytes[i - 1] == b'.' && bytes[i - 2].is_ascii_digit();
            let start = i;
            while i < bytes.len() && bytes[i].is_ascii_digit() {
                i += 1;
            }
            let len = i - start;
            let next_is_word = i < bytes.len() && (bytes[i].is_ascii_alphanumeric() || bytes[i] == b'_');
            if !prev_is_word && !prev_is_decimal_fraction && !next_is_word && len == 6 {
                return true;
            }
            // Also detect spaced 6-digit PIN form like "482 910".
            if !prev_is_word
                && !prev_is_decimal_fraction
                && len == 3
                && i + 4 <= bytes.len()
                && bytes[i] == b' '
            {
                let tail_digits = bytes[i + 1..i + 4].iter().all(|b| b.is_ascii_digit());
                let after_ok = i + 4 == bytes.len()
                    || (!bytes[i + 4].is_ascii_alphanumeric() && bytes[i + 4] != b'_');
                if tail_digits && after_ok {
                    return true;
                }
            }
        } else {
            i += 1;
        }
    }
    false
}

fn looks_like_serial_or_hex_id(token: &str) -> bool {
    if token.len() >= 12 && token.bytes().all(|b| b.is_ascii_hexdigit()) {
        return true;
    }
    let hex_groups: Vec<&str> = token.split('-').collect();
    hex_groups.len() >= 4
        && hex_groups
            .iter()
            .all(|g| !g.is_empty() && g.bytes().all(|b| b.is_ascii_hexdigit()))
}

#[cfg(test)]
mod tests {
    use super::*;
    use std::fs;
    use tempfile::tempdir;

    #[test]
    fn d03_zero_canary_leaks_and_preview_matches_export() {
        let canary_name = "AliceSecretMatePad";
        let canary_uri = "deskmate://pair?ip=192.168.42.99&port=19820&pin=482910";
        let canary_pin = "482910";
        let canary_ipv4 = "192.168.42.99";
        let canary_ipv6 = "fe80::1a2b:3c4d:5e6f";
        let canary_mac = "AA:BB:CC:DD:EE:FF";
        let canary_path_mac = "/Users/alice/Documents/secret.txt";
        let canary_path_win = "C:\\Users\\Alice\\secret.docx";
        let canary_serial = "A1B2C3D4E5F60718";
        let canary_clipboard = "SECRET_CLIPBOARD_PASSWORD_TOKEN";
        let canary_keystroke = "typed_secret_keystrokes";

        let input = RedactedReportInput {
            time_range_local: "2026-12-27 10:00 - 10:15".to_string(),
            timezone_offset: "+08:00".to_string(),
            app_version: "2.5.0".to_string(),
            os_major: "macOS 15".to_string(),
            selected_device: RedactedReportDeviceInput {
                platform_category: "harmonyos".to_string(),
                transport_kind: "usb_aoa".to_string(),
                work_mode: "扩展副屏".to_string(),
                connection_phase: "受阻／失败".to_string(),
                capability_states: vec![RedactedCapabilityEntry {
                    feature: "扩展副屏".to_string(),
                    state: "需要授权".to_string(),
                    reason_code: "HOST_SCREEN_PERMISSION_MISSING".to_string(),
                }],
                error_codes: vec![
                    "HOST_SCREEN_PERMISSION_MISSING".to_string(),
                    canary_name.to_string(),
                    canary_uri.to_string(),
                    canary_pin.to_string(),
                    canary_ipv4.to_string(),
                    canary_ipv6.to_string(),
                    canary_mac.to_string(),
                    canary_path_mac.to_string(),
                    canary_path_win.to_string(),
                    canary_serial.to_string(),
                    canary_clipboard.to_string(),
                    canary_keystroke.to_string(),
                ],
                repair_outcomes: vec![RedactedRepairOutcome {
                    action_code: "OPEN_SYSTEM_SETTINGS".to_string(),
                    outcome: "failed".to_string(),
                    reason_code: canary_uri.to_string(),
                }],
                stage_timing_deltas_ms: vec![
                    RedactedStageTiming {
                        stage: "connect_to_ack".to_string(),
                        delta_ms: 420,
                    },
                    RedactedStageTiming {
                        stage: canary_path_mac.to_string(),
                        delta_ms: 999,
                    },
                ],
                perf_summary: RedactedPerfSummary {
                    sample_count: Some(12),
                    capture_fps: Some(59.5),
                    encode_fps: None,
                    send_fps: None,
                    receive_fps: None,
                    decode_fps: None,
                    commit_fps: None,
                    present_fps: None,
                    rtt_ms: Some(2.4),
                    encode_ms: None,
                    bitrate_mbps: None,
                    loss_pct: None,
                    is_idle_paced: Some(false),
                    video_active: Some(true),
                },
                extra_uncollected_fields: vec!["present_timestamp".to_string()],
            },
            peer_contention_summaries: vec![RedactedReportDeviceInput {
                platform_category: "android".to_string(),
                transport_kind: "lan".to_string(),
                work_mode: "镜像主屏".to_string(),
                connection_phase: "可用".to_string(),
                error_codes: vec![canary_ipv4.to_string()],
                ..Default::default()
            }],
        };

        let bundle = build_redacted_report(&input);
        assert_eq!(bundle.model.schema_version, REPORT_SCHEMA_VERSION);
        assert_eq!(bundle.model.selected_device.alias, "Device-1");
        assert_eq!(bundle.model.peer_contention_summaries[0].alias, "Device-2");
        assert_eq!(bundle.model.selected_device.perf_summary.encode_fps, None);
        assert!(bundle
            .model
            .selected_device
            .uncollected_fields
            .contains(&"perf.encode_fps".to_string()));
        assert!(bundle
            .model
            .selected_device
            .uncollected_fields
            .contains(&"present_timestamp".to_string()));

        let all_canaries = [
            canary_name,
            canary_uri,
            canary_pin,
            canary_ipv4,
            canary_ipv6,
            canary_mac,
            canary_path_mac,
            canary_path_win,
            canary_serial,
            canary_clipboard,
            canary_keystroke,
        ];
        assert_eq!(assert_no_sensitive_leaks(bundle.preview_text(), &all_canaries), Ok(()));
        assert_eq!(assert_no_sensitive_leaks(bundle.preview_json(), &all_canaries), Ok(()));

        // Verify JSON parses cleanly and matches schema_version = 1.
        let parsed: RedactedReportModel = serde_json::from_str(bundle.preview_json()).unwrap();
        assert_eq!(parsed, bundle.model);
        assert_eq!(parsed.schema_version, 1);

        // Preview == exported file byte-for-byte.
        let dir = tempdir().unwrap();
        let txt_path = dir.path().join("report.txt");
        let json_path = dir.path().join("report.json");
        export_report_atomic(&bundle, &txt_path, ExportFormat::ReadableText).unwrap();
        export_report_atomic(&bundle, &json_path, ExportFormat::StructuredJson).unwrap();
        assert_eq!(fs::read_to_string(&txt_path).unwrap(), bundle.preview_text());
        assert_eq!(
            fs::read_to_string(&json_path).unwrap(),
            bundle.preview_json()
        );
    }

    #[test]
    fn sanitize_rejects_sensitive_tokens_and_keeps_valid_error_codes() {
        assert_eq!(
            sanitize_whitelist_token("WINDOWS_VDD_MISSING", 64).as_deref(),
            Some("WINDOWS_VDD_MISSING")
        );
        assert_eq!(
            sanitize_whitelist_token("connect_to_ack", 64).as_deref(),
            Some("connect_to_ack")
        );
        assert!(sanitize_whitelist_token("192.168.1.10", 64).is_none());
        assert!(sanitize_whitelist_token("482910", 64).is_none());
        assert!(sanitize_whitelist_token("deskmate://pair?ip=1.2.3.4", 64).is_none());
        assert!(sanitize_whitelist_token("/Users/alice/file", 64).is_none());
        assert!(sanitize_whitelist_token("A1B2C3D4E5F60718", 64).is_none());
        assert!(sanitize_whitelist_token("aa-bb-cc-dd-ee-ff", 64).is_none());
        assert!(sanitize_whitelist_token("free form error message", 64).is_none());
    }

    #[test]
    fn failed_export_leaves_no_temp_files() {
        let dir = tempdir().unwrap();
        let missing_dir = dir.path().join("does-not-exist");
        let dest = missing_dir.join("report.txt");
        let bundle = build_redacted_report(&RedactedReportInput {
            time_range_local: "2026-12-27 10:00 - 10:05".to_string(),
            timezone_offset: "+08:00".to_string(),
            app_version: "2.5.0".to_string(),
            os_major: "Windows 11".to_string(),
            ..Default::default()
        });
        assert!(export_report_atomic(&bundle, &dest, ExportFormat::ReadableText).is_err());
        let entries: Vec<_> = fs::read_dir(dir.path()).unwrap().collect();
        assert!(entries.is_empty());

        // Tampered payload containing a canary must be rejected without writing any file.
        let mut bad_bundle = bundle.clone();
        bad_bundle.readable_text = "leaked deskmate://pair?ip=10.0.0.1&pin=123456".to_string();
        let good_dest = dir.path().join("should-not-exist.txt");
        assert!(export_report_atomic(&bad_bundle, &good_dest, ExportFormat::ReadableText).is_err());
        assert!(!good_dest.exists());
        let entries_after: Vec<_> = fs::read_dir(dir.path()).unwrap().collect();
        assert!(entries_after.is_empty());
    }

    #[test]
    fn json_export_does_not_false_positive_on_float_metrics_as_pairing_pin() {
        assert!(!contains_six_digit_pin(r#"{"encode_ms": 26.600001, "bitrate_mbps": 0.499999}"#));
        assert!(contains_six_digit_pin(r#"{"pin": "482910"}"#));
        assert!(contains_six_digit_pin("pin=482910"));
        assert!(contains_six_digit_pin("pin.482910"));
        assert!(contains_six_digit_pin("code 482 910"));

        let bundle = build_redacted_report(&RedactedReportInput {
            time_range_local: "2026-12-29 13:10 - 13:16".to_string(),
            timezone_offset: "+08:00".to_string(),
            app_version: "2.5.2".to_string(),
            os_major: "macOS 15".to_string(),
            selected_device: RedactedReportDeviceInput {
                platform_category: "harmonyos".to_string(),
                transport_kind: "usb_aoa".to_string(),
                work_mode: "扩展副屏".to_string(),
                connection_phase: "可用".to_string(),
                perf_summary: RedactedPerfSummary {
                    sample_count: Some(200),
                    capture_fps: Some(5.012345),
                    encode_fps: Some(56.812347),
                    send_fps: Some(56.79999),
                    encode_ms: Some(26.600002),
                    bitrate_mbps: Some(0.499999),
                    loss_pct: Some(0.0),
                    is_idle_paced: Some(true),
                    video_active: Some(true),
                    ..Default::default()
                },
                ..Default::default()
            },
            peer_contention_summaries: Vec::new(),
        });

        assert_eq!(assert_no_sensitive_leaks(bundle.preview_json(), &[]), Ok(()));
        assert_eq!(assert_no_sensitive_leaks(bundle.preview_text(), &[]), Ok(()));
        assert_eq!(bundle.model.selected_device.perf_summary.encode_ms, Some(26.6));
        assert_eq!(bundle.model.selected_device.perf_summary.bitrate_mbps, Some(0.5));

        let dir = tempdir().unwrap();
        let json_path = dir.path().join("report.json");
        export_report_atomic(&bundle, &json_path, ExportFormat::StructuredJson).unwrap();
        assert_eq!(fs::read_to_string(&json_path).unwrap(), bundle.preview_json());
    }
}
