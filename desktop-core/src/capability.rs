use std::collections::BTreeMap;

// Capability bits mirroring `core/include/deskmate/protocol.hpp`.
pub const INPUT_CAP_HID_KEYBOARD: u16 = 0x0001;
pub const INPUT_CAP_CONSUMER_KEYS: u16 = 0x0002;
pub const INPUT_CAP_TRACKPAD_SURFACE: u16 = 0x0004;
pub const INPUT_CAP_TOUCH_BAR: u16 = 0x0008;
pub const INPUT_CAP_MIRROR_DISPLAY: u16 = 0x0010;
pub const INPUT_CAP_STREAM_QUALITY: u16 = 0x0020;
pub const INPUT_CAP_STYLUS_PEN: u16 = 0x0040;
pub const INPUT_CAP_CLIPBOARD_SYNC: u16 = 0x0080;
pub const INPUT_CAP_CANVAS_NATIVE_TOUCH: u16 = 0x0100;
pub const INPUT_CAP_COLOR_PROFILE: u16 = 0x0200;
pub const INPUT_CAP_MIC_UPLINK: u16 = 0x0400;
pub const INPUT_CAP_HDR10: u16 = 0x0800;
pub const INPUT_CAP_LAN_UDP_FEC: u16 = 0x1000;
pub const INPUT_CAP_TEXT_INPUT: u16 = 0x2000;

/// Provisional v2.5.0 capability bits (remaining bits in the `u16` mask).
/// Must stay synchronized with `core/include/deskmate/protocol.hpp`.
pub const INPUT_CAP_READINESS_FEEDBACK: u16 = 0x4000;
pub const INPUT_CAP_INPUT_SHARE: u16 = 0x8000;

/// Exact 5-state capability classification defined in PRD 4.2.
#[derive(Clone, Copy, Debug, PartialEq, Eq, Hash)]
pub enum CapabilityState {
    Ready,
    NeedsPermission,
    NeedsComponentOrTransport,
    Unsupported,
    PendingCheck,
}

impl CapabilityState {
    pub const fn label(self) -> &'static str {
        match self {
            Self::Ready => "可直接使用",
            Self::NeedsPermission => "需要授权",
            Self::NeedsComponentOrTransport => "需要组件或切换链路",
            Self::Unsupported => "当前组合不支持",
            Self::PendingCheck => "尚未完成检测",
        }
    }
}

/// Which endpoint owns the required action or limitation.
#[derive(Clone, Copy, Debug, PartialEq, Eq, Hash)]
pub enum ResponsibilitySide {
    None,
    Host,
    Client,
    Both,
}

/// Features evaluated by the capability matrix (PRD 4.2).
#[derive(Clone, Copy, Debug, PartialEq, Eq, PartialOrd, Ord, Hash)]
pub enum FeatureKind {
    WorkModeExtended,
    WorkModeMirror,
    WorkModeInputShare,
    WorkModeKeyboardTrackpad,
    WorkModeDrawingTablet,
    DisplayHiDpi,
    DisplayHdr10,
    StylusPen,
    AudioOutput,
    MicUplink,
    ClipboardSync,
    NaturalEdgeCrossing,
    ReadinessFeedback,
}

impl FeatureKind {
    pub const ALL: [FeatureKind; 13] = [
        Self::WorkModeExtended,
        Self::WorkModeMirror,
        Self::WorkModeInputShare,
        Self::WorkModeKeyboardTrackpad,
        Self::WorkModeDrawingTablet,
        Self::DisplayHiDpi,
        Self::DisplayHdr10,
        Self::StylusPen,
        Self::AudioOutput,
        Self::MicUplink,
        Self::ClipboardSync,
        Self::NaturalEdgeCrossing,
        Self::ReadinessFeedback,
    ];

    pub const fn label(self) -> &'static str {
        match self {
            Self::WorkModeExtended => "扩展副屏",
            Self::WorkModeMirror => "镜像主屏",
            Self::WorkModeInputShare => "键鼠共享",
            Self::WorkModeKeyboardTrackpad => "键盘与触控板",
            Self::WorkModeDrawingTablet => "数位板",
            Self::DisplayHiDpi => "HiDPI 显示",
            Self::DisplayHdr10 => "HDR10 显示",
            Self::StylusPen => "手写笔",
            Self::AudioOutput => "音频输出",
            Self::MicUplink => "麦克风上行",
            Self::ClipboardSync => "剪贴板同步",
            Self::NaturalEdgeCrossing => "自然穿屏",
            Self::ReadinessFeedback => "画面就绪确认",
        }
    }
}

#[derive(Clone, Copy, Debug, Default, PartialEq, Eq, Hash)]
pub enum HostOs {
    #[default]
    Unknown,
    MacOs,
    Windows,
}

#[derive(Clone, Copy, Debug, Default, PartialEq, Eq, Hash)]
pub enum ClientPlatform {
    #[default]
    Unknown,
    Android,
    HarmonyOs,
}

#[derive(Clone, Copy, Debug, Default, PartialEq, Eq, PartialOrd, Ord, Hash)]
pub enum TransportKind {
    #[default]
    None,
    UsbNet,
    UsbAoa,
    LanWifi,
}

/// Real probe verification status for AOA 2.0 HID (PRD 5.1 H0–H4).
#[derive(Clone, Copy, Debug, Default, PartialEq, Eq, Hash)]
pub enum AoaHidProbeState {
    #[default]
    NotChecked,
    Probing,
    ProtocolV1Only,
    PassedH0Only,
    VerifiedH0ToH4,
    FailedUnsupported,
}

/// Where the capability assessment evidence came from.
#[derive(Clone, Copy, Debug, PartialEq, Eq, Hash)]
pub enum EvidenceSource {
    StaticConfig,
    RuntimeTransport,
    NegotiatedCaps,
    PermissionCheck,
    HardwareProbe,
    CompositeMatrix,
}

/// Single evaluated capability result.
#[derive(Clone, Debug, PartialEq, Eq)]
pub struct CapabilityAssessment {
    pub feature: FeatureKind,
    pub state: CapabilityState,
    pub reason_code: String,
    pub reason_text: String,
    pub recommended_action: String,
    pub responsible_side: ResponsibilitySide,
    pub evidence_source: EvidenceSource,
    pub checked_epoch_ms: u64,
}

impl CapabilityAssessment {
    #[allow(clippy::too_many_arguments)]
    fn new(
        feature: FeatureKind,
        state: CapabilityState,
        reason_code: impl Into<String>,
        reason_text: impl Into<String>,
        recommended_action: impl Into<String>,
        responsible_side: ResponsibilitySide,
        evidence_source: EvidenceSource,
        checked_epoch_ms: u64,
    ) -> Self {
        Self {
            feature,
            state,
            reason_code: reason_code.into(),
            reason_text: reason_text.into(),
            recommended_action: recommended_action.into(),
            responsible_side,
            evidence_source,
            checked_epoch_ms,
        }
    }
}

/// Raw facts collected across Host × Client × Transport × Permissions × Probes.
#[derive(Clone, Debug, Default, PartialEq, Eq)]
pub struct CapabilityProbeInput {
    // Host side
    pub host_os: HostOs,
    pub screen_permission: bool,
    pub input_permission: bool,
    pub vdd_installed: bool,
    pub winusb_ready: bool,
    pub hardware_hdr10_supported: bool,
    pub virtual_mic_installed: bool,
    pub aoa_hid_probe_state: AoaHidProbeState,
    pub input_share_hotkey_available: bool,

    // Client side
    pub client_platform: ClientPlatform,
    pub is_phone_form_factor: bool,
    pub peer_protocol_caps: u16,
    pub peer_is_legacy: bool,
    pub client_hdr10_supported: bool,
    pub client_stylus_supported: bool,
    pub client_mic_permission: bool,

    // Link & consent
    pub active_transport: TransportKind,
    pub available_transports: Vec<TransportKind>,
    pub input_share_consent_granted: bool,
    pub natural_edge_crossing_verified: bool,

    // Evaluation timestamp (excluded from `needs_recheck`)
    pub checked_epoch_ms: u64,
}

/// Deterministic capability matrix across all 13 features for a device pairing.
#[derive(Clone, Debug, PartialEq, Eq)]
pub struct CapabilityMatrix {
    assessments: BTreeMap<FeatureKind, CapabilityAssessment>,
}

impl CapabilityMatrix {
    pub fn get(&self, feature: FeatureKind) -> Option<&CapabilityAssessment> {
        self.assessments.get(&feature)
    }

    pub fn state_of(&self, feature: FeatureKind) -> CapabilityState {
        self.assessments
            .get(&feature)
            .map(|a| a.state)
            .unwrap_or(CapabilityState::PendingCheck)
    }

    pub fn is_ready(&self, feature: FeatureKind) -> bool {
        self.state_of(feature) == CapabilityState::Ready
    }

    pub fn len(&self) -> usize {
        self.assessments.len()
    }

    pub fn is_empty(&self) -> bool {
        self.assessments.is_empty()
    }

    pub fn iter(&self) -> impl Iterator<Item = (&FeatureKind, &CapabilityAssessment)> {
        self.assessments.iter()
    }

    pub fn ready_features(&self) -> Vec<FeatureKind> {
        self.assessments
            .iter()
            .filter_map(|(k, v)| (v.state == CapabilityState::Ready).then_some(*k))
            .collect()
    }
}

/// Evaluates whether substantive inputs changed since the last check,
/// requiring capability re-evaluation (ignores `checked_epoch_ms`).
pub fn needs_recheck(prev: &CapabilityProbeInput, next: &CapabilityProbeInput) -> bool {
    let mut prev_transports = prev.available_transports.clone();
    let mut next_transports = next.available_transports.clone();
    prev_transports.sort();
    prev_transports.dedup();
    next_transports.sort();
    next_transports.dedup();

    prev.host_os != next.host_os
        || prev.screen_permission != next.screen_permission
        || prev.input_permission != next.input_permission
        || prev.vdd_installed != next.vdd_installed
        || prev.winusb_ready != next.winusb_ready
        || prev.hardware_hdr10_supported != next.hardware_hdr10_supported
        || prev.virtual_mic_installed != next.virtual_mic_installed
        || prev.aoa_hid_probe_state != next.aoa_hid_probe_state
        || prev.input_share_hotkey_available != next.input_share_hotkey_available
        || prev.client_platform != next.client_platform
        || prev.is_phone_form_factor != next.is_phone_form_factor
        || prev.peer_protocol_caps != next.peer_protocol_caps
        || prev.peer_is_legacy != next.peer_is_legacy
        || prev.client_hdr10_supported != next.client_hdr10_supported
        || prev.client_stylus_supported != next.client_stylus_supported
        || prev.client_mic_permission != next.client_mic_permission
        || prev.active_transport != next.active_transport
        || prev_transports != next_transports
        || prev.input_share_consent_granted != next.input_share_consent_granted
        || prev.natural_edge_crossing_verified != next.natural_edge_crossing_verified
}

/// Pure deterministic intersection of Host × Client × Transport × Permissions × Probe Evidence.
pub fn evaluate_device_capabilities(input: &CapabilityProbeInput) -> CapabilityMatrix {
    let mut assessments = BTreeMap::new();

    let extended = eval_extended(input);
    let mirror = eval_mirror(input);
    let input_share = eval_input_share(input);
    let keyboard_trackpad = eval_keyboard_trackpad(input);
    let drawing_tablet = eval_drawing_tablet(input);
    let hidpi = eval_hidpi(input, &extended);
    let hdr10 = eval_hdr10(input);
    let stylus = eval_stylus(input);
    let audio_output = eval_audio_output(input);
    let mic_uplink = eval_mic_uplink(input);
    let clipboard = eval_clipboard(input);
    let edge_crossing = eval_natural_edge_crossing(input, &input_share);
    let readiness_feedback = eval_readiness_feedback(input);

    for item in [
        extended,
        mirror,
        input_share,
        keyboard_trackpad,
        drawing_tablet,
        hidpi,
        hdr10,
        stylus,
        audio_output,
        mic_uplink,
        clipboard,
        edge_crossing,
        readiness_feedback,
    ] {
        assessments.insert(item.feature, item);
    }

    CapabilityMatrix { assessments }
}

fn eval_extended(input: &CapabilityProbeInput) -> CapabilityAssessment {
    let ts = input.checked_epoch_ms;
    match input.host_os {
        HostOs::MacOs if !input.screen_permission => {
            return CapabilityAssessment::new(
                FeatureKind::WorkModeExtended,
                CapabilityState::NeedsPermission,
                "HOST_SCREEN_PERMISSION_MISSING",
                "需要电脑端屏幕录制权限才能创建并采集扩展副屏",
                "前往电脑授权",
                ResponsibilitySide::Host,
                EvidenceSource::PermissionCheck,
                ts,
            );
        }
        HostOs::Windows if !input.vdd_installed => {
            return CapabilityAssessment::new(
                FeatureKind::WorkModeExtended,
                CapabilityState::NeedsComponentOrTransport,
                "WINDOWS_VDD_MISSING",
                "尚未安装虚拟显示驱动，无法创建独立扩展副屏",
                "安装虚拟屏驱动",
                ResponsibilitySide::Host,
                EvidenceSource::StaticConfig,
                ts,
            );
        }
        HostOs::Unknown => {
            return CapabilityAssessment::new(
                FeatureKind::WorkModeExtended,
                CapabilityState::PendingCheck,
                "HOST_OS_UNKNOWN",
                "尚未完成电脑端系统能力检测",
                "重新检测",
                ResponsibilitySide::Host,
                EvidenceSource::StaticConfig,
                ts,
            );
        }
        _ => {}
    }

    if input.active_transport == TransportKind::None {
        return CapabilityAssessment::new(
            FeatureKind::WorkModeExtended,
            CapabilityState::PendingCheck,
            "TRANSPORT_NOT_CONNECTED",
            "尚未建立与目标设备的连接",
            "连接设备后重新检测",
            ResponsibilitySide::Both,
            EvidenceSource::RuntimeTransport,
            ts,
        );
    }

    CapabilityAssessment::new(
        FeatureKind::WorkModeExtended,
        CapabilityState::Ready,
        "OK",
        "扩展副屏条件已就绪",
        "开始使用",
        ResponsibilitySide::None,
        EvidenceSource::CompositeMatrix,
        ts,
    )
}

fn eval_mirror(input: &CapabilityProbeInput) -> CapabilityAssessment {
    let ts = input.checked_epoch_ms;
    if input.host_os == HostOs::MacOs && !input.screen_permission {
        return CapabilityAssessment::new(
            FeatureKind::WorkModeMirror,
            CapabilityState::NeedsPermission,
            "HOST_SCREEN_PERMISSION_MISSING",
            "需要电脑端屏幕录制权限才能镜像主屏",
            "前往电脑授权",
            ResponsibilitySide::Host,
            EvidenceSource::PermissionCheck,
            ts,
        );
    }
    if input.host_os == HostOs::Unknown {
        return CapabilityAssessment::new(
            FeatureKind::WorkModeMirror,
            CapabilityState::PendingCheck,
            "HOST_OS_UNKNOWN",
            "尚未完成电脑端系统能力检测",
            "重新检测",
            ResponsibilitySide::Host,
            EvidenceSource::StaticConfig,
            ts,
        );
    }
    if !input.peer_is_legacy
        && input.peer_protocol_caps != 0
        && (input.peer_protocol_caps & INPUT_CAP_MIRROR_DISPLAY) == 0
    {
        return CapabilityAssessment::new(
            FeatureKind::WorkModeMirror,
            CapabilityState::Unsupported,
            "PEER_MIRROR_UNSUPPORTED",
            "当前客户端未声明镜像主屏能力",
            "查看支持条件",
            ResponsibilitySide::Client,
            EvidenceSource::NegotiatedCaps,
            ts,
        );
    }
    if input.active_transport == TransportKind::None {
        return CapabilityAssessment::new(
            FeatureKind::WorkModeMirror,
            CapabilityState::PendingCheck,
            "TRANSPORT_NOT_CONNECTED",
            "尚未建立与目标设备的连接",
            "连接设备后重新检测",
            ResponsibilitySide::Both,
            EvidenceSource::RuntimeTransport,
            ts,
        );
    }
    CapabilityAssessment::new(
        FeatureKind::WorkModeMirror,
        CapabilityState::Ready,
        "OK",
        "镜像主屏条件已就绪",
        "开始使用",
        ResponsibilitySide::None,
        EvidenceSource::CompositeMatrix,
        ts,
    )
}

fn eval_input_share(input: &CapabilityProbeInput) -> CapabilityAssessment {
    let ts = input.checked_epoch_ms;

    // 1. Legacy or missing protocol capability cannot use input share.
    if input.peer_is_legacy {
        return CapabilityAssessment::new(
            FeatureKind::WorkModeInputShare,
            CapabilityState::Unsupported,
            "PEER_LEGACY_NO_INPUT_SHARE",
            "旧版客户端不支持键鼠共享",
            "升级客户端",
            ResponsibilitySide::Client,
            EvidenceSource::NegotiatedCaps,
            ts,
        );
    }
    if (input.peer_protocol_caps & INPUT_CAP_INPUT_SHARE) == 0 {
        return CapabilityAssessment::new(
            FeatureKind::WorkModeInputShare,
            CapabilityState::Unsupported,
            "PEER_CAP_INPUT_SHARE_MISSING",
            "当前客户端未声明键鼠共享能力",
            "查看支持条件",
            ResponsibilitySide::Client,
            EvidenceSource::NegotiatedCaps,
            ts,
        );
    }

    // 2. Confirmed hardware/protocol probe failures are Unsupported (never ask user to swap cables falsely).
    match input.aoa_hid_probe_state {
        AoaHidProbeState::ProtocolV1Only => {
            return CapabilityAssessment::new(
                FeatureKind::WorkModeInputShare,
                CapabilityState::Unsupported,
                "AOA_PROTOCOL_V1_ONLY",
                "目标设备仅支持 AOA 1.0，不支持 AOA 2.0 HID",
                "查看支持条件",
                ResponsibilitySide::Client,
                EvidenceSource::HardwareProbe,
                ts,
            );
        }
        AoaHidProbeState::FailedUnsupported => {
            return CapabilityAssessment::new(
                FeatureKind::WorkModeInputShare,
                CapabilityState::Unsupported,
                "AOA_HID_PROBE_FAILED",
                "实测该组合无法可靠完成 AOA HID 键鼠共享",
                "查看支持条件",
                ResponsibilitySide::Both,
                EvidenceSource::HardwareProbe,
                ts,
            );
        }
        _ => {}
    }

    // 3. Transport MUST strictly be USB direct AOA (USB RNDIS / Wi-Fi / None never qualify as Ready).
    match input.active_transport {
        TransportKind::UsbNet => {
            return CapabilityAssessment::new(
                FeatureKind::WorkModeInputShare,
                CapabilityState::NeedsComponentOrTransport,
                "TRANSPORT_REQUIRES_USB_AOA",
                "当前为高速有线（USB 网络共享），键鼠共享需要切换为 USB 直连（AOA HID）",
                "改用 USB 直连",
                ResponsibilitySide::Both,
                EvidenceSource::RuntimeTransport,
                ts,
            );
        }
        TransportKind::LanWifi => {
            return CapabilityAssessment::new(
                FeatureKind::WorkModeInputShare,
                CapabilityState::NeedsComponentOrTransport,
                "TRANSPORT_WIFI_UNSUPPORTED",
                "无线连接不支持键鼠共享，请改用 USB 直连（AOA）",
                "改用 USB 直连",
                ResponsibilitySide::Both,
                EvidenceSource::RuntimeTransport,
                ts,
            );
        }
        TransportKind::None => {
            return CapabilityAssessment::new(
                FeatureKind::WorkModeInputShare,
                CapabilityState::NeedsComponentOrTransport,
                "TRANSPORT_NOT_CONNECTED",
                "键鼠共享需要通过 USB 直连（AOA）连接目标设备",
                "插入数据线并选择 USB 直连",
                ResponsibilitySide::Both,
                EvidenceSource::RuntimeTransport,
                ts,
            );
        }
        TransportKind::UsbAoa => {}
    }

    // 4. Windows AOA requires WinUSB driver binding.
    if input.host_os == HostOs::Windows && !input.winusb_ready {
        return CapabilityAssessment::new(
            FeatureKind::WorkModeInputShare,
            CapabilityState::NeedsComponentOrTransport,
            "WINDOWS_WINUSB_MISSING",
            "Windows USB 直连（AOA）缺少 WinUSB 驱动绑定",
            "一键绑定 WinUSB",
            ResponsibilitySide::Host,
            EvidenceSource::StaticConfig,
            ts,
        );
    }

    // 5. Real H0–H4 verification is mandatory before returning Ready.
    match input.aoa_hid_probe_state {
        AoaHidProbeState::NotChecked => {
            return CapabilityAssessment::new(
                FeatureKind::WorkModeInputShare,
                CapabilityState::PendingCheck,
                "AOA_HID_NOT_CHECKED",
                "尚未完成当前组合的 AOA HID 能力验证",
                "重新检测",
                ResponsibilitySide::Both,
                EvidenceSource::HardwareProbe,
                ts,
            );
        }
        AoaHidProbeState::Probing => {
            return CapabilityAssessment::new(
                FeatureKind::WorkModeInputShare,
                CapabilityState::PendingCheck,
                "AOA_HID_PROBING",
                "正在检测当前组合的 AOA HID 支持情况",
                "等待检测完成",
                ResponsibilitySide::Both,
                EvidenceSource::HardwareProbe,
                ts,
            );
        }
        AoaHidProbeState::PassedH0Only => {
            return CapabilityAssessment::new(
                FeatureKind::WorkModeInputShare,
                CapabilityState::PendingCheck,
                "AOA_HID_H0_ONLY",
                "仅通过 H0 协议发现，尚未完成 H1–H4 后台与断连失效验证",
                "完成完整验证",
                ResponsibilitySide::Both,
                EvidenceSource::HardwareProbe,
                ts,
            );
        }
        AoaHidProbeState::VerifiedH0ToH4 => {}
        AoaHidProbeState::ProtocolV1Only | AoaHidProbeState::FailedUnsupported => unreachable!(),
    }

    // 6. Explicit host input permission and independent client consent.
    if !input.input_permission {
        return CapabilityAssessment::new(
            FeatureKind::WorkModeInputShare,
            CapabilityState::NeedsPermission,
            "HOST_INPUT_PERMISSION_MISSING",
            "需要电脑端输入监控/辅助功能权限以转发键鼠事件",
            "前往电脑授权",
            ResponsibilitySide::Host,
            EvidenceSource::PermissionCheck,
            ts,
        );
    }
    if !input.input_share_consent_granted {
        return CapabilityAssessment::new(
            FeatureKind::WorkModeInputShare,
            CapabilityState::NeedsPermission,
            "CLIENT_INPUT_SHARE_CONSENT_MISSING",
            "需要在移动端独立授权键鼠共享，授权前不会转发输入",
            "前往移动端授权",
            ResponsibilitySide::Client,
            EvidenceSource::PermissionCheck,
            ts,
        );
    }

    // 7. Reliable local emergency reclaim hotkey must be available.
    if !input.input_share_hotkey_available {
        return CapabilityAssessment::new(
            FeatureKind::WorkModeInputShare,
            CapabilityState::NeedsComponentOrTransport,
            "INPUT_SHARE_HOTKEY_UNAVAILABLE",
            "本机紧急取回快捷键不可用或冲突，为防止失控已禁止启用键鼠共享",
            "重新绑定快捷键",
            ResponsibilitySide::Host,
            EvidenceSource::StaticConfig,
            ts,
        );
    }

    CapabilityAssessment::new(
        FeatureKind::WorkModeInputShare,
        CapabilityState::Ready,
        "OK",
        "键鼠共享条件已就绪，可通过快捷键安全切入与取回",
        "开始使用",
        ResponsibilitySide::None,
        EvidenceSource::CompositeMatrix,
        ts,
    )
}

fn eval_keyboard_trackpad(input: &CapabilityProbeInput) -> CapabilityAssessment {
    let ts = input.checked_epoch_ms;
    // Deliberately does NOT require screen_permission or vdd_installed.
    if !input.input_permission {
        return CapabilityAssessment::new(
            FeatureKind::WorkModeKeyboardTrackpad,
            CapabilityState::NeedsPermission,
            "HOST_INPUT_PERMISSION_MISSING",
            "需要电脑端辅助功能/输入权限以接收移动端键鼠控制",
            "前往电脑授权",
            ResponsibilitySide::Host,
            EvidenceSource::PermissionCheck,
            ts,
        );
    }
    if input.active_transport == TransportKind::None {
        return CapabilityAssessment::new(
            FeatureKind::WorkModeKeyboardTrackpad,
            CapabilityState::PendingCheck,
            "TRANSPORT_NOT_CONNECTED",
            "尚未建立与目标设备的连接",
            "连接设备后重新检测",
            ResponsibilitySide::Both,
            EvidenceSource::RuntimeTransport,
            ts,
        );
    }
    CapabilityAssessment::new(
        FeatureKind::WorkModeKeyboardTrackpad,
        CapabilityState::Ready,
        "OK",
        "键盘与触控板条件已就绪",
        "开始使用",
        ResponsibilitySide::None,
        EvidenceSource::CompositeMatrix,
        ts,
    )
}

fn eval_drawing_tablet(input: &CapabilityProbeInput) -> CapabilityAssessment {
    let ts = input.checked_epoch_ms;
    // PRD 6.1: Phones keep pure drawing tablet mode hidden/unsupported.
    if input.is_phone_form_factor {
        return CapabilityAssessment::new(
            FeatureKind::WorkModeDrawingTablet,
            CapabilityState::Unsupported,
            "PHONE_FORM_FACTOR_UNSUPPORTED",
            "手机端不提供纯数位板模式",
            "改用键盘与触控板或扩展副屏",
            ResponsibilitySide::Client,
            EvidenceSource::StaticConfig,
            ts,
        );
    }
    if !input.input_permission {
        return CapabilityAssessment::new(
            FeatureKind::WorkModeDrawingTablet,
            CapabilityState::NeedsPermission,
            "HOST_INPUT_PERMISSION_MISSING",
            "需要电脑端输入权限以接收数位板笔输入",
            "前往电脑授权",
            ResponsibilitySide::Host,
            EvidenceSource::PermissionCheck,
            ts,
        );
    }
    if !input.peer_is_legacy
        && input.peer_protocol_caps != 0
        && (input.peer_protocol_caps & INPUT_CAP_STYLUS_PEN) == 0
    {
        return CapabilityAssessment::new(
            FeatureKind::WorkModeDrawingTablet,
            CapabilityState::Unsupported,
            "PEER_STYLUS_UNSUPPORTED",
            "当前客户端未声明手写笔输入能力",
            "查看支持条件",
            ResponsibilitySide::Client,
            EvidenceSource::NegotiatedCaps,
            ts,
        );
    }
    if input.active_transport == TransportKind::None {
        return CapabilityAssessment::new(
            FeatureKind::WorkModeDrawingTablet,
            CapabilityState::PendingCheck,
            "TRANSPORT_NOT_CONNECTED",
            "尚未建立与目标设备的连接",
            "连接设备后重新检测",
            ResponsibilitySide::Both,
            EvidenceSource::RuntimeTransport,
            ts,
        );
    }
    CapabilityAssessment::new(
        FeatureKind::WorkModeDrawingTablet,
        CapabilityState::Ready,
        "OK",
        "数位板模式条件已就绪",
        "开始使用",
        ResponsibilitySide::None,
        EvidenceSource::CompositeMatrix,
        ts,
    )
}

fn eval_hidpi(
    input: &CapabilityProbeInput,
    extended: &CapabilityAssessment,
) -> CapabilityAssessment {
    let ts = input.checked_epoch_ms;
    match extended.state {
        CapabilityState::NeedsPermission => {
            return CapabilityAssessment::new(
                FeatureKind::DisplayHiDpi,
                CapabilityState::NeedsPermission,
                extended.reason_code.clone(),
                "需要电脑端屏幕录制权限后才能确认 HiDPI 规格",
                "前往电脑授权",
                extended.responsible_side,
                extended.evidence_source,
                ts,
            );
        }
        CapabilityState::NeedsComponentOrTransport => {
            return CapabilityAssessment::new(
                FeatureKind::DisplayHiDpi,
                CapabilityState::NeedsComponentOrTransport,
                extended.reason_code.clone(),
                "缺少虚拟显示组件，暂无法启用 HiDPI 扩展规格",
                extended.recommended_action.clone(),
                extended.responsible_side,
                extended.evidence_source,
                ts,
            );
        }
        CapabilityState::PendingCheck => {
            return CapabilityAssessment::new(
                FeatureKind::DisplayHiDpi,
                CapabilityState::PendingCheck,
                "DISPLAY_PENDING_CHECK",
                "尚未完成显示规格检测",
                "重新检测",
                ResponsibilitySide::Both,
                EvidenceSource::RuntimeTransport,
                ts,
            );
        }
        _ => {}
    }
    if input.client_platform == ClientPlatform::Unknown {
        return CapabilityAssessment::new(
            FeatureKind::DisplayHiDpi,
            CapabilityState::PendingCheck,
            "CLIENT_PLATFORM_UNKNOWN",
            "尚未获取客户端屏幕规格信息",
            "重新检测",
            ResponsibilitySide::Client,
            EvidenceSource::NegotiatedCaps,
            ts,
        );
    }
    CapabilityAssessment::new(
        FeatureKind::DisplayHiDpi,
        CapabilityState::Ready,
        "OK",
        "支持 HiDPI 显示",
        "开始使用",
        ResponsibilitySide::None,
        EvidenceSource::CompositeMatrix,
        ts,
    )
}

fn eval_hdr10(input: &CapabilityProbeInput) -> CapabilityAssessment {
    let ts = input.checked_epoch_ms;
    if !input.hardware_hdr10_supported {
        return CapabilityAssessment::new(
            FeatureKind::DisplayHdr10,
            CapabilityState::Unsupported,
            "HOST_HDR10_UNSUPPORTED",
            "当前电脑硬件或系统不支持 HDR10 编码输出",
            "使用 SDR 模式",
            ResponsibilitySide::Host,
            EvidenceSource::StaticConfig,
            ts,
        );
    }
    if !input.client_hdr10_supported {
        return CapabilityAssessment::new(
            FeatureKind::DisplayHdr10,
            CapabilityState::Unsupported,
            "CLIENT_HDR10_UNSUPPORTED",
            "目标移动设备屏幕或解码器不支持 HDR10",
            "使用 SDR 模式",
            ResponsibilitySide::Client,
            EvidenceSource::NegotiatedCaps,
            ts,
        );
    }
    if !input.peer_is_legacy && (input.peer_protocol_caps & INPUT_CAP_HDR10) == 0 {
        return CapabilityAssessment::new(
            FeatureKind::DisplayHdr10,
            CapabilityState::Unsupported,
            "PEER_CAP_HDR10_MISSING",
            "当前客户端未声明 HDR10 协商能力",
            "使用 SDR 模式",
            ResponsibilitySide::Client,
            EvidenceSource::NegotiatedCaps,
            ts,
        );
    }
    if input.active_transport == TransportKind::None {
        return CapabilityAssessment::new(
            FeatureKind::DisplayHdr10,
            CapabilityState::PendingCheck,
            "TRANSPORT_NOT_CONNECTED",
            "尚未建立连接，无法确认实际 HDR10 协商结果",
            "连接设备后重新检测",
            ResponsibilitySide::Both,
            EvidenceSource::RuntimeTransport,
            ts,
        );
    }
    CapabilityAssessment::new(
        FeatureKind::DisplayHdr10,
        CapabilityState::Ready,
        "OK",
        "当前组合支持 HDR10 显示",
        "开始使用",
        ResponsibilitySide::None,
        EvidenceSource::CompositeMatrix,
        ts,
    )
}

fn eval_stylus(input: &CapabilityProbeInput) -> CapabilityAssessment {
    let ts = input.checked_epoch_ms;
    if input.active_transport == TransportKind::None
        && input.client_platform == ClientPlatform::Unknown
    {
        return CapabilityAssessment::new(
            FeatureKind::StylusPen,
            CapabilityState::PendingCheck,
            "CLIENT_STYLUS_NOT_CHECKED",
            "尚未检测目标设备的手写笔能力",
            "重新检测",
            ResponsibilitySide::Client,
            EvidenceSource::NegotiatedCaps,
            ts,
        );
    }
    if !input.client_stylus_supported {
        return CapabilityAssessment::new(
            FeatureKind::StylusPen,
            CapabilityState::Unsupported,
            "CLIENT_STYLUS_UNSUPPORTED",
            "目标移动设备不支持手写笔输入",
            "查看支持条件",
            ResponsibilitySide::Client,
            EvidenceSource::StaticConfig,
            ts,
        );
    }
    if !input.peer_is_legacy
        && input.peer_protocol_caps != 0
        && (input.peer_protocol_caps & INPUT_CAP_STYLUS_PEN) == 0
    {
        return CapabilityAssessment::new(
            FeatureKind::StylusPen,
            CapabilityState::Unsupported,
            "PEER_CAP_STYLUS_MISSING",
            "当前客户端未声明手写笔协议能力",
            "查看支持条件",
            ResponsibilitySide::Client,
            EvidenceSource::NegotiatedCaps,
            ts,
        );
    }
    if !input.input_permission {
        return CapabilityAssessment::new(
            FeatureKind::StylusPen,
            CapabilityState::NeedsPermission,
            "HOST_INPUT_PERMISSION_MISSING",
            "需要电脑端输入权限以接收手写笔压力与坐标",
            "前往电脑授权",
            ResponsibilitySide::Host,
            EvidenceSource::PermissionCheck,
            ts,
        );
    }
    if input.active_transport == TransportKind::None {
        return CapabilityAssessment::new(
            FeatureKind::StylusPen,
            CapabilityState::PendingCheck,
            "TRANSPORT_NOT_CONNECTED",
            "尚未建立与目标设备的连接",
            "连接设备后重新检测",
            ResponsibilitySide::Both,
            EvidenceSource::RuntimeTransport,
            ts,
        );
    }
    CapabilityAssessment::new(
        FeatureKind::StylusPen,
        CapabilityState::Ready,
        "OK",
        "手写笔能力已就绪",
        "开始使用",
        ResponsibilitySide::None,
        EvidenceSource::CompositeMatrix,
        ts,
    )
}

fn eval_audio_output(input: &CapabilityProbeInput) -> CapabilityAssessment {
    let ts = input.checked_epoch_ms;
    if input.host_os == HostOs::MacOs && !input.screen_permission {
        return CapabilityAssessment::new(
            FeatureKind::AudioOutput,
            CapabilityState::NeedsPermission,
            "HOST_AUDIO_CAPTURE_PERMISSION_MISSING",
            "macOS 音频输出需要屏幕与系统音频录制权限",
            "前往电脑授权",
            ResponsibilitySide::Host,
            EvidenceSource::PermissionCheck,
            ts,
        );
    }
    if input.active_transport == TransportKind::None {
        return CapabilityAssessment::new(
            FeatureKind::AudioOutput,
            CapabilityState::PendingCheck,
            "TRANSPORT_NOT_CONNECTED",
            "尚未建立与目标设备的连接",
            "连接设备后重新检测",
            ResponsibilitySide::Both,
            EvidenceSource::RuntimeTransport,
            ts,
        );
    }
    CapabilityAssessment::new(
        FeatureKind::AudioOutput,
        CapabilityState::Ready,
        "OK",
        "音频输出已就绪",
        "开始使用",
        ResponsibilitySide::None,
        EvidenceSource::CompositeMatrix,
        ts,
    )
}

fn eval_mic_uplink(input: &CapabilityProbeInput) -> CapabilityAssessment {
    let ts = input.checked_epoch_ms;
    if !input.virtual_mic_installed {
        return CapabilityAssessment::new(
            FeatureKind::MicUplink,
            CapabilityState::NeedsComponentOrTransport,
            "HOST_VIRTUAL_MIC_MISSING",
            "电脑端未安装虚拟麦克风组件，无法将移动端麦克风作为电脑输入",
            "安装虚拟麦克风组件",
            ResponsibilitySide::Host,
            EvidenceSource::StaticConfig,
            ts,
        );
    }
    if !input.client_mic_permission {
        return CapabilityAssessment::new(
            FeatureKind::MicUplink,
            CapabilityState::NeedsPermission,
            "CLIENT_MIC_PERMISSION_MISSING",
            "需要移动端麦克风权限以启用语音上行",
            "前往移动端授权",
            ResponsibilitySide::Client,
            EvidenceSource::PermissionCheck,
            ts,
        );
    }
    if !input.peer_is_legacy
        && input.peer_protocol_caps != 0
        && (input.peer_protocol_caps & INPUT_CAP_MIC_UPLINK) == 0
    {
        return CapabilityAssessment::new(
            FeatureKind::MicUplink,
            CapabilityState::Unsupported,
            "PEER_CAP_MIC_MISSING",
            "当前客户端未声明麦克风上行能力",
            "查看支持条件",
            ResponsibilitySide::Client,
            EvidenceSource::NegotiatedCaps,
            ts,
        );
    }
    if input.active_transport == TransportKind::None {
        return CapabilityAssessment::new(
            FeatureKind::MicUplink,
            CapabilityState::PendingCheck,
            "TRANSPORT_NOT_CONNECTED",
            "尚未建立与目标设备的连接",
            "连接设备后重新检测",
            ResponsibilitySide::Both,
            EvidenceSource::RuntimeTransport,
            ts,
        );
    }
    CapabilityAssessment::new(
        FeatureKind::MicUplink,
        CapabilityState::Ready,
        "OK",
        "麦克风上行已就绪",
        "开始使用",
        ResponsibilitySide::None,
        EvidenceSource::CompositeMatrix,
        ts,
    )
}

fn eval_clipboard(input: &CapabilityProbeInput) -> CapabilityAssessment {
    let ts = input.checked_epoch_ms;
    if !input.peer_is_legacy
        && input.peer_protocol_caps != 0
        && (input.peer_protocol_caps & INPUT_CAP_CLIPBOARD_SYNC) == 0
    {
        return CapabilityAssessment::new(
            FeatureKind::ClipboardSync,
            CapabilityState::Unsupported,
            "PEER_CAP_CLIPBOARD_MISSING",
            "当前客户端未声明剪贴板同步能力",
            "查看支持条件",
            ResponsibilitySide::Client,
            EvidenceSource::NegotiatedCaps,
            ts,
        );
    }
    if input.active_transport == TransportKind::None {
        return CapabilityAssessment::new(
            FeatureKind::ClipboardSync,
            CapabilityState::PendingCheck,
            "TRANSPORT_NOT_CONNECTED",
            "尚未建立与目标设备的连接",
            "连接设备后重新检测",
            ResponsibilitySide::Both,
            EvidenceSource::RuntimeTransport,
            ts,
        );
    }
    CapabilityAssessment::new(
        FeatureKind::ClipboardSync,
        CapabilityState::Ready,
        "OK",
        "文本剪贴板同步已就绪",
        "开始使用",
        ResponsibilitySide::None,
        EvidenceSource::CompositeMatrix,
        ts,
    )
}

fn eval_natural_edge_crossing(
    input: &CapabilityProbeInput,
    input_share: &CapabilityAssessment,
) -> CapabilityAssessment {
    let ts = input.checked_epoch_ms;
    // Strict rule: NEVER guess NaturalEdgeCrossing.
    // Requires WorkModeInputShare == Ready && natural_edge_crossing_verified.
    if input_share.state != CapabilityState::Ready {
        let state = if input_share.state == CapabilityState::PendingCheck {
            CapabilityState::PendingCheck
        } else {
            CapabilityState::Unsupported
        };
        return CapabilityAssessment::new(
            FeatureKind::NaturalEdgeCrossing,
            state,
            format!("INPUT_SHARE_NOT_READY:{}", input_share.reason_code),
            "键鼠共享尚未就绪，暂不启用自然穿屏（请使用快捷键切换）",
            "先完成键鼠共享条件检查",
            input_share.responsible_side,
            EvidenceSource::CompositeMatrix,
            ts,
        );
    }
    if !input.natural_edge_crossing_verified {
        return CapabilityAssessment::new(
            FeatureKind::NaturalEdgeCrossing,
            CapabilityState::PendingCheck,
            "EDGE_CROSSING_UNVERIFIED",
            "当前组合尚未完成边缘穿屏与可靠返回验证，请使用快捷键切换",
            "使用快捷键切换或完成验证",
            ResponsibilitySide::Both,
            EvidenceSource::HardwareProbe,
            ts,
        );
    }
    CapabilityAssessment::new(
        FeatureKind::NaturalEdgeCrossing,
        CapabilityState::Ready,
        "OK",
        "自然穿屏已通过验证并可安全返回",
        "开始使用",
        ResponsibilitySide::None,
        EvidenceSource::HardwareProbe,
        ts,
    )
}

fn eval_readiness_feedback(input: &CapabilityProbeInput) -> CapabilityAssessment {
    let ts = input.checked_epoch_ms;
    if input.peer_is_legacy || (input.peer_protocol_caps & INPUT_CAP_READINESS_FEEDBACK) == 0 {
        return CapabilityAssessment::new(
            FeatureKind::ReadinessFeedback,
            CapabilityState::Unsupported,
            "PEER_NO_READINESS_FEEDBACK",
            "旧版客户端未提供画面确认",
            "升级客户端以获取首帧确认",
            ResponsibilitySide::Client,
            EvidenceSource::NegotiatedCaps,
            ts,
        );
    }
    if input.active_transport == TransportKind::None {
        return CapabilityAssessment::new(
            FeatureKind::ReadinessFeedback,
            CapabilityState::PendingCheck,
            "TRANSPORT_NOT_CONNECTED",
            "尚未建立与目标设备的连接",
            "连接设备后重新检测",
            ResponsibilitySide::Both,
            EvidenceSource::RuntimeTransport,
            ts,
        );
    }
    CapabilityAssessment::new(
        FeatureKind::ReadinessFeedback,
        CapabilityState::Ready,
        "OK",
        "支持画面就绪确认回执",
        "无需操作",
        ResponsibilitySide::None,
        EvidenceSource::NegotiatedCaps,
        ts,
    )
}

#[cfg(test)]
mod tests {
    use super::*;

    fn fully_ready_input_share() -> CapabilityProbeInput {
        CapabilityProbeInput {
            host_os: HostOs::MacOs,
            screen_permission: true,
            input_permission: true,
            vdd_installed: true,
            winusb_ready: true,
            hardware_hdr10_supported: true,
            virtual_mic_installed: true,
            aoa_hid_probe_state: AoaHidProbeState::VerifiedH0ToH4,
            input_share_hotkey_available: true,
            client_platform: ClientPlatform::Android,
            is_phone_form_factor: false,
            peer_protocol_caps: INPUT_CAP_MIRROR_DISPLAY
                | INPUT_CAP_STYLUS_PEN
                | INPUT_CAP_CLIPBOARD_SYNC
                | INPUT_CAP_MIC_UPLINK
                | INPUT_CAP_HDR10
                | INPUT_CAP_READINESS_FEEDBACK
                | INPUT_CAP_INPUT_SHARE,
            peer_is_legacy: false,
            client_hdr10_supported: true,
            client_stylus_supported: true,
            client_mic_permission: true,
            active_transport: TransportKind::UsbAoa,
            available_transports: vec![TransportKind::UsbAoa, TransportKind::UsbNet],
            input_share_consent_granted: true,
            natural_edge_crossing_verified: true,
            checked_epoch_ms: 1000,
        }
    }

    #[test]
    fn all_five_states_have_prd_labels() {
        assert_eq!(CapabilityState::Ready.label(), "可直接使用");
        assert_eq!(CapabilityState::NeedsPermission.label(), "需要授权");
        assert_eq!(
            CapabilityState::NeedsComponentOrTransport.label(),
            "需要组件或切换链路"
        );
        assert_eq!(CapabilityState::Unsupported.label(), "当前组合不支持");
        assert_eq!(CapabilityState::PendingCheck.label(), "尚未完成检测");
    }

    #[test]
    fn fully_ready_matrix_evaluates_all_13_features_ready() {
        let matrix = evaluate_device_capabilities(&fully_ready_input_share());
        assert_eq!(matrix.len(), 13);
        for feature in FeatureKind::ALL {
            assert_eq!(
                matrix.state_of(feature),
                CapabilityState::Ready,
                "expected {feature:?} to be Ready"
            );
        }
    }

    #[test]
    fn input_share_never_ready_on_usb_net_or_wifi() {
        for transport in [
            TransportKind::UsbNet,
            TransportKind::LanWifi,
            TransportKind::None,
        ] {
            let mut input = fully_ready_input_share();
            input.active_transport = transport;
            let matrix = evaluate_device_capabilities(&input);
            let share = matrix.get(FeatureKind::WorkModeInputShare).unwrap();
            assert_eq!(
                share.state,
                CapabilityState::NeedsComponentOrTransport,
                "transport {transport:?} must not allow input share"
            );
            assert!(share.reason_text.contains("AOA"));
            assert_ne!(
                matrix.state_of(FeatureKind::NaturalEdgeCrossing),
                CapabilityState::Ready
            );
        }
    }

    #[test]
    fn input_share_respects_aoa_probe_states() {
        for pending in [
            AoaHidProbeState::NotChecked,
            AoaHidProbeState::Probing,
            AoaHidProbeState::PassedH0Only,
        ] {
            let mut input = fully_ready_input_share();
            input.aoa_hid_probe_state = pending;
            let matrix = evaluate_device_capabilities(&input);
            assert_eq!(
                matrix.state_of(FeatureKind::WorkModeInputShare),
                CapabilityState::PendingCheck
            );
            assert_eq!(
                matrix.state_of(FeatureKind::NaturalEdgeCrossing),
                CapabilityState::PendingCheck
            );
        }

        for unsupported in [
            AoaHidProbeState::ProtocolV1Only,
            AoaHidProbeState::FailedUnsupported,
        ] {
            let mut input = fully_ready_input_share();
            input.aoa_hid_probe_state = unsupported;
            let matrix = evaluate_device_capabilities(&input);
            assert_eq!(
                matrix.state_of(FeatureKind::WorkModeInputShare),
                CapabilityState::Unsupported
            );
            assert_eq!(
                matrix.state_of(FeatureKind::NaturalEdgeCrossing),
                CapabilityState::Unsupported
            );
        }
    }

    #[test]
    fn input_share_requires_host_perm_client_consent_hotkey_and_windows_winusb() {
        let mut no_host_perm = fully_ready_input_share();
        no_host_perm.input_permission = false;
        let a = evaluate_device_capabilities(&no_host_perm)
            .get(FeatureKind::WorkModeInputShare)
            .unwrap()
            .clone();
        assert_eq!(a.state, CapabilityState::NeedsPermission);
        assert_eq!(a.responsible_side, ResponsibilitySide::Host);

        let mut no_consent = fully_ready_input_share();
        no_consent.input_share_consent_granted = false;
        let b = evaluate_device_capabilities(&no_consent)
            .get(FeatureKind::WorkModeInputShare)
            .unwrap()
            .clone();
        assert_eq!(b.state, CapabilityState::NeedsPermission);
        assert_eq!(b.responsible_side, ResponsibilitySide::Client);

        let mut no_hotkey = fully_ready_input_share();
        no_hotkey.input_share_hotkey_available = false;
        let c = evaluate_device_capabilities(&no_hotkey)
            .get(FeatureKind::WorkModeInputShare)
            .unwrap()
            .clone();
        assert_eq!(c.state, CapabilityState::NeedsComponentOrTransport);
        assert_eq!(c.responsible_side, ResponsibilitySide::Host);

        let mut no_winusb = fully_ready_input_share();
        no_winusb.host_os = HostOs::Windows;
        no_winusb.winusb_ready = false;
        let d = evaluate_device_capabilities(&no_winusb)
            .get(FeatureKind::WorkModeInputShare)
            .unwrap()
            .clone();
        assert_eq!(d.state, CapabilityState::NeedsComponentOrTransport);
        assert_eq!(d.responsible_side, ResponsibilitySide::Host);
    }

    #[test]
    fn extended_mode_checks_macos_screen_perm_and_windows_vdd() {
        let mut mac = fully_ready_input_share();
        mac.host_os = HostOs::MacOs;
        mac.screen_permission = false;
        let mac_ext = evaluate_device_capabilities(&mac)
            .get(FeatureKind::WorkModeExtended)
            .unwrap()
            .clone();
        assert_eq!(mac_ext.state, CapabilityState::NeedsPermission);
        assert_eq!(mac_ext.responsible_side, ResponsibilitySide::Host);

        let mut win = fully_ready_input_share();
        win.host_os = HostOs::Windows;
        win.vdd_installed = false;
        let win_ext = evaluate_device_capabilities(&win)
            .get(FeatureKind::WorkModeExtended)
            .unwrap()
            .clone();
        assert_eq!(win_ext.state, CapabilityState::NeedsComponentOrTransport);
        assert_eq!(win_ext.responsible_side, ResponsibilitySide::Host);
    }

    #[test]
    fn keyboard_trackpad_does_not_require_screen_perm_or_vdd() {
        let mut input = fully_ready_input_share();
        input.screen_permission = false;
        input.vdd_installed = false;
        assert_eq!(
            evaluate_device_capabilities(&input).state_of(FeatureKind::WorkModeKeyboardTrackpad),
            CapabilityState::Ready
        );

        input.input_permission = false;
        let assess = evaluate_device_capabilities(&input)
            .get(FeatureKind::WorkModeKeyboardTrackpad)
            .unwrap()
            .clone();
        assert_eq!(assess.state, CapabilityState::NeedsPermission);
        assert_eq!(assess.responsible_side, ResponsibilitySide::Host);
    }

    #[test]
    fn phone_form_factor_marks_drawing_tablet_unsupported() {
        let mut input = fully_ready_input_share();
        input.is_phone_form_factor = true;
        assert_eq!(
            evaluate_device_capabilities(&input).state_of(FeatureKind::WorkModeDrawingTablet),
            CapabilityState::Unsupported
        );
    }

    #[test]
    fn legacy_peer_disables_readiness_feedback_and_input_share() {
        let mut input = fully_ready_input_share();
        input.peer_is_legacy = true;
        let matrix = evaluate_device_capabilities(&input);

        let rf = matrix.get(FeatureKind::ReadinessFeedback).unwrap();
        assert_eq!(rf.state, CapabilityState::Unsupported);
        assert_eq!(rf.reason_text, "旧版客户端未提供画面确认");

        let share = matrix.get(FeatureKind::WorkModeInputShare).unwrap();
        assert_eq!(share.state, CapabilityState::Unsupported);

        // Original 4 modes remain available for legacy peers.
        assert_eq!(
            matrix.state_of(FeatureKind::WorkModeExtended),
            CapabilityState::Ready
        );
        assert_eq!(
            matrix.state_of(FeatureKind::WorkModeMirror),
            CapabilityState::Ready
        );
        assert_eq!(
            matrix.state_of(FeatureKind::WorkModeKeyboardTrackpad),
            CapabilityState::Ready
        );
        assert_eq!(
            matrix.state_of(FeatureKind::WorkModeDrawingTablet),
            CapabilityState::Ready
        );
    }

    #[test]
    fn natural_edge_crossing_requires_explicit_verification() {
        let mut input = fully_ready_input_share();
        input.natural_edge_crossing_verified = false;
        let matrix = evaluate_device_capabilities(&input);
        assert_eq!(
            matrix.state_of(FeatureKind::WorkModeInputShare),
            CapabilityState::Ready
        );
        assert_eq!(
            matrix.state_of(FeatureKind::NaturalEdgeCrossing),
            CapabilityState::PendingCheck
        );
    }

    #[test]
    fn needs_recheck_triggers_on_substantive_changes_only() {
        let base = fully_ready_input_share();
        let mut ts_only = base.clone();
        ts_only.checked_epoch_ms = 9999;
        assert!(!needs_recheck(&base, &ts_only));

        let mut transport_order = base.clone();
        transport_order.available_transports = vec![TransportKind::UsbNet, TransportKind::UsbAoa];
        assert!(!needs_recheck(&base, &transport_order));

        let mut changed_transport = base.clone();
        changed_transport.active_transport = TransportKind::LanWifi;
        assert!(needs_recheck(&base, &changed_transport));

        let mut changed_perm = base.clone();
        changed_perm.input_permission = false;
        assert!(needs_recheck(&base, &changed_perm));

        let mut changed_caps = base.clone();
        changed_caps.peer_protocol_caps &= !INPUT_CAP_READINESS_FEEDBACK;
        assert!(needs_recheck(&base, &changed_caps));

        let mut changed_consent = base.clone();
        changed_consent.input_share_consent_granted = false;
        assert!(needs_recheck(&base, &changed_consent));
    }
}
