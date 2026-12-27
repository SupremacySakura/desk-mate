use std::collections::{BTreeMap, HashSet};

use crate::capability::ResponsibilitySide;
use crate::readiness::WorkMode;

/// Default bounded auto-retry count per `(device_id, attempt_id, stage_key)` (PRD 4.4).
pub const DEFAULT_AUTO_RETRY_BUDGET: u32 = 2;

/// Three-tier recovery escalation model defined in PRD 4.4 (T04).
#[derive(Clone, Copy, Debug, PartialEq, Eq, Hash)]
pub enum RecoveryTier {
    /// Reversible, bounded automatic recovery without interrupting the user.
    Tier1AutoSelfHeal,
    /// Single highest-impact guided user action with clear responsible side and recheck.
    Tier2GuidedUserFix,
    /// Local sanitized troubleshooting report when retries/fixes are exhausted or fail.
    Tier3TroubleshootReport,
}

impl RecoveryTier {
    pub const fn label(self) -> &'static str {
        match self {
            Self::Tier1AutoSelfHeal => "自动恢复",
            Self::Tier2GuidedUserFix => "一键修复",
            Self::Tier3TroubleshootReport => "排障报告",
        }
    }
}

/// Complete blocker taxonomy covering every scenario in the PRD 4.4 table.
#[derive(Clone, Copy, Debug, PartialEq, Eq, Hash)]
pub enum BlockerKind {
    ServiceStopped,
    WirelessDisabled,
    NoPrivateIp,
    UsbAccessoryAuthPending,
    ChargeOnlyCableSuspected,
    UsbPortOccupied,
    WindowsWinUsbMissing,
    WindowsVddMissing,
    WindowsVddActivateFailed,
    WindowsFirewallBlocked,
    MacOsScreenPermissionMissing,
    MacOsInputPermissionMissing,
    MacOsLocalNetworkPermissionMissing,
    PairingExpiredOrInvalid,
    DeviceIdentityMismatch,
    HostNoFrames,
    ClientNoRenderProgress,
    TransientDisconnect,
    SleepWakeResume,
    SpecOrDriverUnavailable,
}

impl BlockerKind {
    pub const ALL: [BlockerKind; 20] = [
        Self::ServiceStopped,
        Self::WirelessDisabled,
        Self::NoPrivateIp,
        Self::UsbAccessoryAuthPending,
        Self::ChargeOnlyCableSuspected,
        Self::UsbPortOccupied,
        Self::WindowsWinUsbMissing,
        Self::WindowsVddMissing,
        Self::WindowsVddActivateFailed,
        Self::WindowsFirewallBlocked,
        Self::MacOsScreenPermissionMissing,
        Self::MacOsInputPermissionMissing,
        Self::MacOsLocalNetworkPermissionMissing,
        Self::PairingExpiredOrInvalid,
        Self::DeviceIdentityMismatch,
        Self::HostNoFrames,
        Self::ClientNoRenderProgress,
        Self::TransientDisconnect,
        Self::SleepWakeResume,
        Self::SpecOrDriverUnavailable,
    ];

    pub const fn label(self) -> &'static str {
        match self {
            Self::ServiceStopped => "本地服务未启动",
            Self::WirelessDisabled => "无线网络已关闭",
            Self::NoPrivateIp => "未取得可用局域网地址",
            Self::UsbAccessoryAuthPending => "等待 USB 配件授权",
            Self::ChargeOnlyCableSuspected => "疑似仅充电数据线",
            Self::UsbPortOccupied => "USB 端口被占用",
            Self::WindowsWinUsbMissing => "缺少 WinUSB 驱动绑定",
            Self::WindowsVddMissing => "缺少虚拟显示驱动",
            Self::WindowsVddActivateFailed => "虚拟显示驱动激活失败",
            Self::WindowsFirewallBlocked => "防火墙阻断连接",
            Self::MacOsScreenPermissionMissing => "缺少屏幕录制权限",
            Self::MacOsInputPermissionMissing => "缺少输入监控/辅助功能权限",
            Self::MacOsLocalNetworkPermissionMissing => "缺少本地网络权限",
            Self::PairingExpiredOrInvalid => "配对已过期或无效",
            Self::DeviceIdentityMismatch => "设备身份不一致",
            Self::HostNoFrames => "电脑端未输出视频帧",
            Self::ClientNoRenderProgress => "移动端无渲染进展",
            Self::TransientDisconnect => "连接瞬断",
            Self::SleepWakeResume => "休眠唤醒恢复中",
            Self::SpecOrDriverUnavailable => "目标规格或驱动不可用",
        }
    }

    /// Blockers waiting on explicit user authorization or OS permission prompts.
    /// These MUST NEVER consume auto-retry budget or loop popups.
    pub const fn is_user_auth_wait(self) -> bool {
        matches!(
            self,
            Self::UsbAccessoryAuthPending
                | Self::MacOsScreenPermissionMissing
                | Self::MacOsInputPermissionMissing
                | Self::MacOsLocalNetworkPermissionMissing
        )
    }

    /// Transient or local runtime faults eligible for bounded Tier 1 self-healing.
    pub const fn is_auto_recoverable(self) -> bool {
        matches!(
            self,
            Self::HostNoFrames
                | Self::ClientNoRenderProgress
                | Self::TransientDisconnect
                | Self::WindowsVddActivateFailed
                | Self::SleepWakeResume
        )
    }

    pub const fn responsible_side(self) -> ResponsibilitySide {
        match self {
            Self::UsbAccessoryAuthPending => ResponsibilitySide::Client,
            Self::ClientNoRenderProgress => ResponsibilitySide::Client,
            Self::ServiceStopped
            | Self::WindowsWinUsbMissing
            | Self::WindowsVddMissing
            | Self::WindowsVddActivateFailed
            | Self::WindowsFirewallBlocked
            | Self::MacOsScreenPermissionMissing
            | Self::MacOsInputPermissionMissing
            | Self::MacOsLocalNetworkPermissionMissing
            | Self::HostNoFrames
            | Self::UsbPortOccupied => ResponsibilitySide::Host,
            Self::WirelessDisabled
            | Self::NoPrivateIp
            | Self::ChargeOnlyCableSuspected
            | Self::PairingExpiredOrInvalid
            | Self::DeviceIdentityMismatch
            | Self::TransientDisconnect
            | Self::SleepWakeResume
            | Self::SpecOrDriverUnavailable => ResponsibilitySide::Both,
        }
    }
}

/// Lifecycle state of a single guided fix action (PRD 4.4).
#[derive(Clone, Copy, Debug, Default, PartialEq, Eq, Hash)]
pub enum FixActionState {
    #[default]
    Idle,
    InProgress,
    /// Action finished executing; original blocker MUST still be rechecked before resuming.
    CompletedAwaitingRecheck,
    /// Explicit recheck confirmed the original blocker is cleared.
    VerifiedResolved,
    Cancelled,
    Failed,
}

/// Recovery side-effect guardrails enforced across all tiers (PRD 4.4).
#[derive(Clone, Copy, Debug, PartialEq, Eq, Hash)]
pub struct SafetyConstraints {
    pub forbid_silent_mirror_fallback: bool,
    pub forbid_physical_display_changes: bool,
    pub forbid_reenable_muted_mic: bool,
    pub require_confirm_before_kill_process: bool,
}

impl SafetyConstraints {
    pub const fn strict_default() -> Self {
        Self {
            forbid_silent_mirror_fallback: true,
            forbid_physical_display_changes: true,
            forbid_reenable_muted_mic: true,
            require_confirm_before_kill_process: true,
        }
    }
}

/// Concrete actions that must pass explicit recovery safety assertions.
#[derive(Clone, Copy, Debug, PartialEq, Eq, Hash)]
pub enum RecoverySideEffect {
    SilentSwitchExtendedToMirror,
    AlterPhysicalDisplaySettings,
    ReenableMutedMicrophone,
    KillConflictingProcess,
    SameModeFallback,
    ExplicitUserModeSwitch,
}

#[derive(Clone, Copy, Debug, PartialEq, Eq, Hash)]
pub enum SafetyViolation {
    SilentMirrorFallbackForbidden,
    PhysicalDisplayModificationForbidden,
    ReenableMutedMicForbidden,
    ProcessKillRequiresConfirmation,
    ModeSwitchRequiresConfirmation,
}

/// Single highest-impact recovery plan emitted for a blocker.
#[derive(Clone, Debug, PartialEq, Eq)]
pub struct GuidedFixPlan {
    pub tier: RecoveryTier,
    pub blocker: BlockerKind,
    pub responsible_side: ResponsibilitySide,
    pub headline: &'static str,
    pub detail: &'static str,
    pub primary_action_label: &'static str,
    pub alternative_action_label: Option<&'static str>,
    pub requires_user_confirmation: bool,
    pub allows_same_mode_fallback: bool,
    /// ALWAYS `true` for Extended failures (and all plans by default).
    pub forbids_silent_mirror_fallback: bool,
    pub recheck_required: bool,
    pub host_side_hint: &'static str,
    pub client_side_hint: &'static str,
    pub safety: SafetyConstraints,
}

/// Builds the canonical guided fix plan for any blocker and tier.
pub fn build_guided_fix_plan(
    blocker: BlockerKind,
    tier: RecoveryTier,
    target_mode: WorkMode,
) -> GuidedFixPlan {
    let safety = SafetyConstraints::strict_default();
    let forbids_silent_mirror_fallback =
        target_mode == WorkMode::ExtendedDisplay || safety.forbid_silent_mirror_fallback;

    let (
        headline,
        detail,
        primary_action_label,
        alternative_action_label,
        requires_user_confirmation,
        allows_same_mode_fallback,
        host_side_hint,
        client_side_hint,
    ) = match blocker {
        BlockerKind::ServiceStopped => (
            "本地连接服务未启动",
            "无法接受新的发现或连接请求，已保留 USB 连接入口。",
            "启动服务",
            Some("导出排障报告"),
            false,
            false,
            "请启动桌伴本地连接服务后重试",
            "请在电脑上启动服务",
        ),
        BlockerKind::WirelessDisabled => (
            "无线网络已关闭",
            "未自动修改系统无线开关，你仍可通过数据线连接。",
            "前往开启无线",
            Some("改用 USB 连接"),
            false,
            false,
            "请确认电脑已开启 Wi-Fi 并与移动端处于同一局域网",
            "请开启无线或检查是否与电脑处于同一局域网",
        ),
        BlockerKind::NoPrivateIp => (
            "未取得可用局域网地址",
            "当前网络接口无有效私网 IP，无法生成无线配对地址。",
            "重新检测网络",
            Some("改用 USB 连接"),
            false,
            false,
            "请检查电脑网卡是否已分配私有局域网地址",
            "请检查与电脑是否在同一私有局域网",
        ),
        BlockerKind::UsbAccessoryAuthPending => (
            "等待移动端允许配件连接",
            "正在等待用户确认，不会耗尽自动重试次数或重复弹窗。",
            "查看授权步骤",
            Some("取消本次连接"),
            true,
            false,
            "请在平板或手机上允许 USB 配件连接",
            "请在平板上允许配件连接",
        ),
        BlockerKind::ChargeOnlyCableSuspected => (
            "疑似使用仅充电数据线",
            "未枚举到可用的数据通道，请更换支持数据传输的线材。",
            "重新检测 USB",
            Some("改用无线连接"),
            false,
            false,
            "请更换支持数据传输的 USB 线缆并直连主板接口",
            "请确认使用支持数据传输的 USB 线缆",
        ),
        BlockerKind::UsbPortOccupied => (
            "USB 端口可能被其他程序占用",
            "不会擅自关闭正常应用；需你确认影响范围后再释放端口。",
            "查看占用并确认释放",
            Some("导出排障报告"),
            true,
            false,
            "请确认受影响程序后，再选择是否关闭以释放 USB 端口",
            "请在电脑上处理 USB 端口占用",
        ),
        BlockerKind::WindowsWinUsbMissing => (
            "缺少 WinUSB 驱动绑定",
            "仅针对传统 AOA 目标接口绑定，不会改动其他 USB 设备。",
            "一键绑定 WinUSB",
            Some("改用兼容链路"),
            true,
            false,
            "请在电脑上确认管理员授权以绑定 WinUSB 驱动",
            "请在电脑上完成 WinUSB 驱动绑定",
        ),
        BlockerKind::WindowsVddMissing => (
            "尚未安装虚拟显示驱动",
            "扩展副屏需要独立虚拟显示目标；不会静默切换为镜像主屏。",
            "安装虚拟屏驱动",
            Some("导出排障报告"),
            true,
            false,
            "请在电脑上安装虚拟显示驱动后重新检测",
            "请在电脑上安装虚拟显示驱动",
        ),
        BlockerKind::WindowsVddActivateFailed => (
            "虚拟显示驱动激活失败",
            "已确认不会修改你的物理显示器参数，可重试或查看显卡建议。",
            "重试激活虚拟屏",
            Some("导出排障报告"),
            false,
            true,
            "请在电脑上重试激活虚拟屏，必要时检查显卡驱动状态",
            "正在等待电脑端恢复虚拟显示目标",
        ),
        BlockerKind::WindowsFirewallBlocked => (
            "Windows 防火墙可能阻断连接",
            "修复仅针对当前链路规则，不会默默扩大防火墙放行范围。",
            "修复防火墙规则",
            Some("导出排障报告"),
            true,
            false,
            "请在电脑上发起并确认防火墙规则修复",
            "请在电脑上完成防火墙规则确认",
        ),
        BlockerKind::MacOsScreenPermissionMissing => (
            "需要电脑端屏幕录制权限",
            "仅在扩展副屏或镜像主屏时需要；服务运行不代表已获系统权限。",
            "前往电脑授权",
            Some("取消本次操作"),
            true,
            false,
            "请在电脑上完成屏幕录制授权，授权后返回复查",
            "请在电脑上完成授权",
        ),
        BlockerKind::MacOsInputPermissionMissing => (
            "需要电脑端输入监控/辅助功能权限",
            "未获得系统权限前不会转发输入或模拟按键。",
            "前往电脑授权",
            Some("取消本次操作"),
            true,
            false,
            "请在电脑上完成辅助功能/输入监控授权",
            "请在电脑上完成授权",
        ),
        BlockerKind::MacOsLocalNetworkPermissionMissing => (
            "需要电脑端本地网络权限",
            "无线发现与连接需要系统本地网络访问许可。",
            "前往电脑授权",
            Some("改用 USB 连接"),
            true,
            false,
            "请在电脑上允许桌伴访问本地网络",
            "请在电脑上完成本地网络授权",
        ),
        BlockerKind::PairingExpiredOrInvalid => (
            "配对凭据已过期或无效",
            "已拒绝继续使用过期凭据，不会继承旧的键鼠控制授权。",
            "刷新配对码并重新配对",
            Some("导出排障报告"),
            true,
            false,
            "请刷新配对码并重新完成配对",
            "请重新扫描或输入最新配对码",
        ),
        BlockerKind::DeviceIdentityMismatch => (
            "设备身份与历史记录不一致",
            "为防止误控或串用授权，已停止沿用原有信任关系。",
            "重新核对并配对",
            Some("导出排障报告"),
            true,
            false,
            "请核对设备身份并重新配对，旧授权不会自动继承",
            "请在电脑与设备上重新核对身份并配对",
        ),
        BlockerKind::HostNoFrames => (
            "电脑端暂未输出画面帧",
            "将按阶段尝试采集回退与关键帧请求，不静默改用镜像主屏。",
            "重试出帧",
            Some("导出排障报告"),
            false,
            true,
            "请检查采集源与编码器状态，或尝试兼容规格",
            "正在等待电脑端发送画面",
        ),
        BlockerKind::ClientNoRenderProgress => (
            "移动端暂未确认画面渲染进展",
            "将按当前流代际请求关键帧与解码恢复，不以旧缓存帧冒充就绪。",
            "重试渲染恢复",
            Some("导出排障报告"),
            false,
            true,
            "正在等待移动端完成当前流的解码与渲染确认",
            "请保持桌伴在前台或重试恢复当前画面",
        ),
        BlockerKind::TransientDisconnect => (
            "连接出现瞬断",
            "将清理旧句柄并尝试有限次数恢复，其他设备会话不受影响。",
            "重新连接",
            Some("导出排障报告"),
            false,
            true,
            "正在清理旧会话并尝试恢复连接",
            "正在等待连接恢复",
        ),
        BlockerKind::SleepWakeResume => (
            "系统已从休眠唤醒",
            "休眠本身不计为故障；敏感输入（键鼠共享）保持停止直至主动重入。",
            "按偏好恢复连接",
            Some("保持断开"),
            false,
            true,
            "可按用户偏好恢复显示连接；键鼠共享需手动重新进入",
            "可按用户偏好恢复连接；键鼠共享需手动重新进入",
        ),
        BlockerKind::SpecOrDriverUnavailable => (
            "当前目标规格或驱动不可用",
            "允许 HDR→SDR 等同模式兼容回退；跨模式切换须你明确选择。",
            "使用同模式兼容规格",
            Some("导出排障报告"),
            false,
            true,
            "请选择同模式兼容规格或检查相关驱动",
            "请在电脑端确认目标规格或选择兼容规格",
        ),
    };

    let primary_action_label = if tier == RecoveryTier::Tier3TroubleshootReport {
        "生成并预览脱敏报告"
    } else {
        primary_action_label
    };
    let alternative_action_label = if tier == RecoveryTier::Tier3TroubleshootReport {
        Some("重试检测")
    } else {
        alternative_action_label
    };

    GuidedFixPlan {
        tier,
        blocker,
        responsible_side: blocker.responsible_side(),
        headline,
        detail,
        primary_action_label,
        alternative_action_label,
        requires_user_confirmation,
        allows_same_mode_fallback,
        forbids_silent_mirror_fallback,
        recheck_required: true,
        host_side_hint,
        client_side_hint,
        safety,
    }
}

/// Composite key isolating retry budgets and prompt suppression (PRD 4.4).
#[derive(Clone, Debug, PartialEq, Eq, PartialOrd, Ord, Hash)]
pub struct RecoveryKey {
    pub device_id: String,
    pub attempt_id: u64,
    pub stage_key: String,
}

impl RecoveryKey {
    pub fn new(
        device_id: impl Into<String>,
        attempt_id: u64,
        stage_key: impl Into<String>,
    ) -> Self {
        Self {
            device_id: device_id.into(),
            attempt_id,
            stage_key: stage_key.into(),
        }
    }
}

/// Decision returned by `RecoverySessionCoordinator::record_fault`.
#[derive(Clone, Debug, PartialEq, Eq)]
pub struct RecoveryDecision {
    pub tier: RecoveryTier,
    pub plan: GuidedFixPlan,
    /// 1-based auto-retry count when consuming budget; 0 when not auto-retrying.
    pub retry_attempt: u32,
    pub retries_remaining: u32,
    pub prompt_suppressed: bool,
    pub should_show_popup: bool,
    pub can_resume_original_task: bool,
    pub report_available: bool,
}

#[derive(Clone, Copy, Debug, PartialEq, Eq, Hash)]
pub enum RecoveryTransitionError {
    UnknownKey,
    ActionAlreadyInProgress,
    ActionNotInProgress,
    RecheckRequiresCompletedFix,
}

#[derive(Clone, Debug)]
struct RecoveryEntry {
    blocker: BlockerKind,
    target_mode: WorkMode,
    auto_retries_used: u32,
    auto_retry_budget: u32,
    fix_state: FixActionState,
    prompt_suppressed: bool,
    auth_prompt_shown: bool,
    last_tier: RecoveryTier,
}

/// Per-`(device_id, attempt_id, stage_key)` recovery coordinator enforcing
/// bounded auto-retry, auth-wait budget preservation, popup suppression, and
/// mandatory post-fix recheck before resuming the original task.
#[derive(Clone, Debug)]
pub struct RecoverySessionCoordinator {
    default_retry_budget: u32,
    entries: BTreeMap<RecoveryKey, RecoveryEntry>,
}

impl Default for RecoverySessionCoordinator {
    fn default() -> Self {
        Self::new(DEFAULT_AUTO_RETRY_BUDGET)
    }
}

impl RecoverySessionCoordinator {
    pub fn new(default_retry_budget: u32) -> Self {
        Self {
            default_retry_budget,
            entries: BTreeMap::new(),
        }
    }

    pub fn default_retry_budget(&self) -> u32 {
        self.default_retry_budget
    }

    /// Asserts recovery safety invariants before any side effect is executed.
    pub fn assert_action_allowed(
        action: RecoverySideEffect,
        user_confirmed: bool,
    ) -> Result<(), SafetyViolation> {
        match action {
            RecoverySideEffect::SilentSwitchExtendedToMirror => {
                Err(SafetyViolation::SilentMirrorFallbackForbidden)
            }
            RecoverySideEffect::AlterPhysicalDisplaySettings => {
                Err(SafetyViolation::PhysicalDisplayModificationForbidden)
            }
            RecoverySideEffect::ReenableMutedMicrophone => {
                Err(SafetyViolation::ReenableMutedMicForbidden)
            }
            RecoverySideEffect::KillConflictingProcess if !user_confirmed => {
                Err(SafetyViolation::ProcessKillRequiresConfirmation)
            }
            RecoverySideEffect::ExplicitUserModeSwitch if !user_confirmed => {
                Err(SafetyViolation::ModeSwitchRequiresConfirmation)
            }
            RecoverySideEffect::KillConflictingProcess
            | RecoverySideEffect::SameModeFallback
            | RecoverySideEffect::ExplicitUserModeSwitch => Ok(()),
        }
    }

    /// Records a fault for `(device_id, attempt_id, stage_key)` and returns the
    /// next recovery decision according to the 3-tier policy.
    pub fn record_fault(
        &mut self,
        key: RecoveryKey,
        blocker: BlockerKind,
        target_mode: WorkMode,
    ) -> RecoveryDecision {
        let budget = self.default_retry_budget;
        let entry = self.entries.entry(key).or_insert_with(|| RecoveryEntry {
            blocker,
            target_mode,
            auto_retries_used: 0,
            auto_retry_budget: budget,
            fix_state: FixActionState::Idle,
            prompt_suppressed: false,
            auth_prompt_shown: false,
            last_tier: RecoveryTier::Tier2GuidedUserFix,
        });

        entry.blocker = blocker;
        entry.target_mode = target_mode;

        if entry.fix_state == FixActionState::VerifiedResolved {
            // A fresh fault after a verified resolution must clear the old resolved state.
            entry.fix_state = FixActionState::Idle;
        }

        // User previously cancelled/denied a prompt or fix: never loop popups.
        if entry.prompt_suppressed {
            let tier = if entry.fix_state == FixActionState::Failed {
                RecoveryTier::Tier3TroubleshootReport
            } else {
                RecoveryTier::Tier2GuidedUserFix
            };
            entry.last_tier = tier;
            let plan = build_guided_fix_plan(blocker, tier, target_mode);
            let retries_remaining = entry
                .auto_retry_budget
                .saturating_sub(entry.auto_retries_used);
            return RecoveryDecision {
                tier,
                plan,
                retry_attempt: 0,
                retries_remaining,
                prompt_suppressed: true,
                should_show_popup: false,
                can_resume_original_task: false,
                report_available: true,
            };
        }

        // Waiting on user auth/permission MUST NEVER consume retry budget or loop popups.
        if blocker.is_user_auth_wait() {
            let should_show_popup = !entry.auth_prompt_shown;
            entry.auth_prompt_shown = true;
            entry.last_tier = RecoveryTier::Tier2GuidedUserFix;
            let plan =
                build_guided_fix_plan(blocker, RecoveryTier::Tier2GuidedUserFix, target_mode);
            let retries_remaining = entry
                .auto_retry_budget
                .saturating_sub(entry.auto_retries_used);
            return RecoveryDecision {
                tier: RecoveryTier::Tier2GuidedUserFix,
                plan,
                retry_attempt: 0,
                retries_remaining,
                prompt_suppressed: false,
                should_show_popup,
                can_resume_original_task: false,
                report_available: true,
            };
        }

        // Auto-recoverable transient faults retry strictly within the bounded budget.
        if blocker.is_auto_recoverable()
            && entry.fix_state != FixActionState::Failed
            && entry.auto_retries_used < entry.auto_retry_budget
        {
            entry.auto_retries_used += 1;
            entry.last_tier = RecoveryTier::Tier1AutoSelfHeal;
            let plan = build_guided_fix_plan(blocker, RecoveryTier::Tier1AutoSelfHeal, target_mode);
            let retries_remaining = entry
                .auto_retry_budget
                .saturating_sub(entry.auto_retries_used);
            return RecoveryDecision {
                tier: RecoveryTier::Tier1AutoSelfHeal,
                plan,
                retry_attempt: entry.auto_retries_used,
                retries_remaining,
                prompt_suppressed: false,
                should_show_popup: false,
                can_resume_original_task: false,
                report_available: false,
            };
        }

        // Budget exhausted, guided fix failed, or user-action blocker.
        let tier = if entry.fix_state == FixActionState::Failed {
            RecoveryTier::Tier3TroubleshootReport
        } else {
            RecoveryTier::Tier2GuidedUserFix
        };
        entry.last_tier = tier;
        let plan = build_guided_fix_plan(blocker, tier, target_mode);
        let retries_remaining = entry
            .auto_retry_budget
            .saturating_sub(entry.auto_retries_used);
        RecoveryDecision {
            tier,
            plan,
            retry_attempt: 0,
            retries_remaining,
            prompt_suppressed: false,
            should_show_popup: tier == RecoveryTier::Tier2GuidedUserFix,
            can_resume_original_task: false,
            report_available: true,
        }
    }

    pub fn begin_fix_action(
        &mut self,
        key: &RecoveryKey,
    ) -> Result<FixActionState, RecoveryTransitionError> {
        let entry = self
            .entries
            .get_mut(key)
            .ok_or(RecoveryTransitionError::UnknownKey)?;
        if entry.fix_state == FixActionState::InProgress {
            return Err(RecoveryTransitionError::ActionAlreadyInProgress);
        }
        entry.fix_state = FixActionState::InProgress;
        Ok(entry.fix_state)
    }

    /// Completes an in-progress fix action.
    /// Success ALWAYS transitions to `CompletedAwaitingRecheck`; it NEVER skips recheck.
    pub fn finish_fix_action(
        &mut self,
        key: &RecoveryKey,
        success: bool,
    ) -> Result<FixActionState, RecoveryTransitionError> {
        let entry = self
            .entries
            .get_mut(key)
            .ok_or(RecoveryTransitionError::UnknownKey)?;
        if entry.fix_state != FixActionState::InProgress {
            return Err(RecoveryTransitionError::ActionNotInProgress);
        }
        if success {
            entry.fix_state = FixActionState::CompletedAwaitingRecheck;
        } else {
            entry.fix_state = FixActionState::Failed;
            entry.last_tier = RecoveryTier::Tier3TroubleshootReport;
        }
        Ok(entry.fix_state)
    }

    /// Cancels a fix action or records permission denial, suppressing future popups for this attempt.
    pub fn cancel_fix_action(
        &mut self,
        key: &RecoveryKey,
    ) -> Result<FixActionState, RecoveryTransitionError> {
        let entry = self
            .entries
            .get_mut(key)
            .ok_or(RecoveryTransitionError::UnknownKey)?;
        entry.fix_state = FixActionState::Cancelled;
        entry.prompt_suppressed = true;
        Ok(entry.fix_state)
    }

    /// Explicitly marks a permission request denied for this attempt (suppresses popup loops).
    pub fn mark_permission_denied(
        &mut self,
        key: &RecoveryKey,
    ) -> Result<FixActionState, RecoveryTransitionError> {
        self.cancel_fix_action(key)
    }

    /// Applies the recheck result after a fix completed.
    /// Only `blocker_cleared == true` transitions to `VerifiedResolved`.
    pub fn apply_recheck_result(
        &mut self,
        key: &RecoveryKey,
        blocker_cleared: bool,
    ) -> Result<FixActionState, RecoveryTransitionError> {
        let entry = self
            .entries
            .get_mut(key)
            .ok_or(RecoveryTransitionError::UnknownKey)?;
        if entry.fix_state != FixActionState::CompletedAwaitingRecheck {
            return Err(RecoveryTransitionError::RecheckRequiresCompletedFix);
        }
        if blocker_cleared {
            entry.fix_state = FixActionState::VerifiedResolved;
            entry.auth_prompt_shown = false;
        } else {
            entry.fix_state = FixActionState::Failed;
            entry.last_tier = RecoveryTier::Tier3TroubleshootReport;
        }
        Ok(entry.fix_state)
    }

    /// Escalates a tracked recovery entry directly to Tier 3 troubleshoot report.
    pub fn escalate_to_troubleshoot(&mut self, key: &RecoveryKey) -> Option<RecoveryDecision> {
        let entry = self.entries.get_mut(key)?;
        entry.last_tier = RecoveryTier::Tier3TroubleshootReport;
        let plan = build_guided_fix_plan(
            entry.blocker,
            RecoveryTier::Tier3TroubleshootReport,
            entry.target_mode,
        );
        let retries_remaining = entry
            .auto_retry_budget
            .saturating_sub(entry.auto_retries_used);
        Some(RecoveryDecision {
            tier: RecoveryTier::Tier3TroubleshootReport,
            plan,
            retry_attempt: 0,
            retries_remaining,
            prompt_suppressed: entry.prompt_suppressed,
            should_show_popup: false,
            can_resume_original_task: false,
            report_available: true,
        })
    }

    pub fn fix_state(&self, key: &RecoveryKey) -> Option<FixActionState> {
        self.entries.get(key).map(|e| e.fix_state)
    }

    pub fn retries_used(&self, key: &RecoveryKey) -> u32 {
        self.entries
            .get(key)
            .map(|e| e.auto_retries_used)
            .unwrap_or(0)
    }

    pub fn is_prompt_suppressed(&self, key: &RecoveryKey) -> bool {
        self.entries
            .get(key)
            .map(|e| e.prompt_suppressed)
            .unwrap_or(false)
    }

    pub fn can_resume_original_task(&self, key: &RecoveryKey) -> bool {
        self.entries
            .get(key)
            .map(|e| e.fix_state == FixActionState::VerifiedResolved)
            .unwrap_or(false)
    }

    /// Removes all entries belonging to a completed/cancelled attempt to prevent unbounded growth.
    pub fn clear_attempt(&mut self, device_id: &str, attempt_id: u64) -> usize {
        let before = self.entries.len();
        self.entries
            .retain(|k, _| !(k.device_id == device_id && k.attempt_id == attempt_id));
        before - self.entries.len()
    }
}

// ---------------------------------------------------------------------------
// T05 — Disconnect / Wake / Switch Lifecycle & Late-Callback Stability Guard
// ---------------------------------------------------------------------------

/// Resource lifecycle state for a session or device handle owner (PRD 4.4 / R01–R04).
#[derive(Clone, Copy, Debug, Default, PartialEq, Eq, Hash)]
pub enum LifecycleState {
    #[default]
    Active,
    Stopping,
    Stopped,
    SleepSuspended,
}

/// Policy emitted when waking from system sleep (PRD 4.4 / R03).
#[derive(Clone, Copy, Debug, PartialEq, Eq, Hash)]
pub struct WakeResumePolicy {
    /// Normal sleep/wake MUST NOT emit faults or errors.
    pub emit_fault: bool,
    /// Only reconnect automatically when user opted in and is not in manual-only mode.
    pub should_auto_reconnect: bool,
    /// Sensitive input (`WorkMode::InputShare`) MUST remain stopped until explicit re-entry.
    pub keep_input_share_stopped: bool,
    pub require_explicit_reentry_for_sensitive_input: bool,
    pub reason: &'static str,
}

/// Monotonic generation guard protecting against late callbacks, work accepted
/// after stop, duplicate handle releases (double-free), and unsafe sleep/wake resumes.
#[derive(Clone, Debug)]
pub struct ResourceLifecycleGuard {
    state: LifecycleState,
    generation: u64,
    active_handles: HashSet<u64>,
    in_flight_callbacks: usize,
}

impl Default for ResourceLifecycleGuard {
    fn default() -> Self {
        Self::new()
    }
}

impl ResourceLifecycleGuard {
    pub fn new() -> Self {
        Self {
            state: LifecycleState::Active,
            generation: 1,
            active_handles: HashSet::new(),
            in_flight_callbacks: 0,
        }
    }

    pub fn state(&self) -> LifecycleState {
        self.state
    }

    pub fn generation(&self) -> u64 {
        self.generation
    }

    pub fn active_handle_count(&self) -> usize {
        self.active_handles.len()
    }

    pub fn in_flight_callbacks(&self) -> usize {
        self.in_flight_callbacks
    }

    /// Returns `true` only while actively running (rejects work during stop/stopped/sleep).
    pub fn accept_new_work(&self) -> bool {
        self.state == LifecycleState::Active
    }

    /// Registers a live resource handle token if accepting new work and not already registered.
    pub fn register_handle(&mut self, token: u64) -> bool {
        if !self.accept_new_work() {
            return false;
        }
        self.active_handles.insert(token)
    }

    /// Releases a handle token AT MOST ONCE. Duplicate, re-entrant, or unknown releases return `false`.
    pub fn release_handle_once(&mut self, token: u64) -> bool {
        self.active_handles.remove(&token)
    }

    /// Drains all currently tracked handle tokens once; subsequent calls return an empty vec.
    pub fn drain_all_handles(&mut self) -> Vec<u64> {
        let mut drained: Vec<u64> = self.active_handles.drain().collect();
        drained.sort_unstable();
        drained
    }

    /// Returns `true` only when the guard is `Active` and `generation` matches the current generation.
    pub fn is_callback_valid(&self, generation: u64) -> bool {
        self.state == LifecycleState::Active && generation == self.generation
    }

    /// Validates and tracks entry into an in-flight callback for the given generation.
    pub fn try_begin_callback(&mut self, generation: u64) -> bool {
        if !self.is_callback_valid(generation) {
            return false;
        }
        self.in_flight_callbacks += 1;
        true
    }

    /// Marks an in-flight callback completed.
    pub fn finish_callback(&mut self) {
        self.in_flight_callbacks = self.in_flight_callbacks.saturating_sub(1);
    }

    /// Immediately transitions to `Stopping`, rejects all new work, and advances the
    /// generation counter so every late callback from prior generations is rejected.
    /// Returns the new (post-stop) generation counter.
    pub fn begin_stop(&mut self) -> u64 {
        if self.state != LifecycleState::Stopping && self.state != LifecycleState::Stopped {
            self.state = LifecycleState::Stopping;
            self.generation = self.generation.saturating_add(1);
        }
        self.generation
    }

    /// Finalizes `Stopping -> Stopped` once all in-flight callbacks have drained.
    pub fn try_finalize_stop(&mut self) -> bool {
        if self.state == LifecycleState::Stopped {
            return true;
        }
        if self.state == LifecycleState::Stopping && self.in_flight_callbacks == 0 {
            self.state = LifecycleState::Stopped;
            return true;
        }
        false
    }

    /// Transitions a fully `Stopped` guard back to `Active` with a fresh generation.
    /// Returns `Some(new_generation)` on success, or `None` if not stopped.
    pub fn restart_new_generation(&mut self) -> Option<u64> {
        if self.state != LifecycleState::Stopped {
            return None;
        }
        self.generation = self.generation.saturating_add(1);
        self.state = LifecycleState::Active;
        Some(self.generation)
    }

    /// Enters system sleep cleanly without emitting faults/errors.
    /// Advances generation so pre-sleep late callbacks cannot corrupt post-wake state.
    pub fn enter_sleep(&mut self) -> u64 {
        if self.state == LifecycleState::Active {
            self.state = LifecycleState::SleepSuspended;
            self.generation = self.generation.saturating_add(1);
        }
        self.generation
    }

    /// Wakes from system sleep with safe resume policy:
    /// - NEVER emits a fault/error for sleep.
    /// - Respects `auto_reconnect_enabled` and `manual_only`.
    /// - ALWAYS keeps sensitive input (`WorkMode::InputShare`) stopped until explicit re-entry.
    pub fn wake_from_sleep(
        &mut self,
        auto_reconnect_enabled: bool,
        manual_only: bool,
    ) -> WakeResumePolicy {
        if self.state == LifecycleState::SleepSuspended {
            self.state = LifecycleState::Active;
            self.generation = self.generation.saturating_add(1);
        }
        let should_auto_reconnect = auto_reconnect_enabled && !manual_only;
        let reason = if manual_only {
            "已启用仅手动连接，唤醒后等待用户主动连接"
        } else if auto_reconnect_enabled {
            "唤醒后按自动重连偏好恢复非敏感会话；键鼠共享需主动重新进入"
        } else {
            "已关闭自动重连，唤醒后保持待连接状态"
        };
        WakeResumePolicy {
            emit_fault: false,
            should_auto_reconnect,
            keep_input_share_stopped: true,
            require_explicit_reentry_for_sensitive_input: true,
            reason,
        }
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn all_20_blockers_have_plans_and_forbid_silent_mirror_fallback() {
        assert_eq!(BlockerKind::ALL.len(), 20);
        for blocker in BlockerKind::ALL {
            let plan = build_guided_fix_plan(
                blocker,
                RecoveryTier::Tier2GuidedUserFix,
                WorkMode::ExtendedDisplay,
            );
            assert!(plan.forbids_silent_mirror_fallback);
            assert!(plan.recheck_required);
            assert!(!plan.headline.is_empty());
            assert!(!plan.primary_action_label.is_empty());
            assert!(!plan.host_side_hint.is_empty());
            assert!(!plan.client_side_hint.is_empty());
            assert!(plan.safety.forbid_silent_mirror_fallback);
            assert!(plan.safety.forbid_physical_display_changes);
            assert!(plan.safety.forbid_reenable_muted_mic);
            assert!(plan.safety.require_confirm_before_kill_process);
        }
    }

    #[test]
    fn c08_bounded_auto_retry_budget_is_two_then_escalates() {
        let mut coord = RecoverySessionCoordinator::default();
        assert_eq!(coord.default_retry_budget(), 2);
        let key = RecoveryKey::new("tablet-a", 10, "video_first_frame");

        // Retry 1
        let d1 = coord.record_fault(
            key.clone(),
            BlockerKind::HostNoFrames,
            WorkMode::ExtendedDisplay,
        );
        assert_eq!(d1.tier, RecoveryTier::Tier1AutoSelfHeal);
        assert_eq!(d1.retry_attempt, 1);
        assert_eq!(d1.retries_remaining, 1);
        assert!(!d1.should_show_popup);
        assert!(d1.plan.forbids_silent_mirror_fallback);

        // Retry 2
        let d2 = coord.record_fault(
            key.clone(),
            BlockerKind::HostNoFrames,
            WorkMode::ExtendedDisplay,
        );
        assert_eq!(d2.tier, RecoveryTier::Tier1AutoSelfHeal);
        assert_eq!(d2.retry_attempt, 2);
        assert_eq!(d2.retries_remaining, 0);
        assert!(!d2.should_show_popup);

        // Exhausted -> Tier 2 guided fix with Tier 3 report entry
        let d3 = coord.record_fault(
            key.clone(),
            BlockerKind::HostNoFrames,
            WorkMode::ExtendedDisplay,
        );
        assert_eq!(d3.tier, RecoveryTier::Tier2GuidedUserFix);
        assert_eq!(d3.retry_attempt, 0);
        assert_eq!(d3.retries_remaining, 0);
        assert!(d3.should_show_popup);
        assert!(d3.report_available);
        assert!(d3.plan.forbids_silent_mirror_fallback);
        assert_eq!(coord.retries_used(&key), 2);
    }

    #[test]
    fn c08_retry_budget_is_isolated_per_device_attempt_and_stage() {
        let mut coord = RecoverySessionCoordinator::default();
        let k_a1 = RecoveryKey::new("tablet-a", 1, "capture");
        let k_a2 = RecoveryKey::new("tablet-a", 2, "capture");
        let k_a1_stage2 = RecoveryKey::new("tablet-a", 1, "decode");
        let k_b1 = RecoveryKey::new("tablet-b", 1, "capture");

        let _ = coord.record_fault(
            k_a1.clone(),
            BlockerKind::HostNoFrames,
            WorkMode::ExtendedDisplay,
        );
        let _ = coord.record_fault(
            k_a1.clone(),
            BlockerKind::HostNoFrames,
            WorkMode::ExtendedDisplay,
        );
        assert_eq!(coord.retries_used(&k_a1), 2);

        // Different attempt, stage, or device each have fresh budget = 2.
        for fresh in [k_a2, k_a1_stage2, k_b1] {
            let d = coord.record_fault(
                fresh,
                BlockerKind::ClientNoRenderProgress,
                WorkMode::ExtendedDisplay,
            );
            assert_eq!(d.tier, RecoveryTier::Tier1AutoSelfHeal);
            assert_eq!(d.retries_remaining, 1);
        }
    }

    #[test]
    fn c06_waiting_for_auth_never_burns_budget_or_loops_popups() {
        let mut coord = RecoverySessionCoordinator::default();
        let key = RecoveryKey::new("tablet-a", 5, "usb_auth");

        let d1 = coord.record_fault(
            key.clone(),
            BlockerKind::UsbAccessoryAuthPending,
            WorkMode::ExtendedDisplay,
        );
        assert_eq!(d1.tier, RecoveryTier::Tier2GuidedUserFix);
        assert_eq!(d1.retries_remaining, 2);
        assert_eq!(coord.retries_used(&key), 0);
        assert!(d1.should_show_popup);
        assert_eq!(responsible_side_hint(&d1), "请在平板上允许配件连接");

        // Repeated checks while waiting do not burn budget or re-popup.
        for _ in 0..5 {
            let dn = coord.record_fault(
                key.clone(),
                BlockerKind::UsbAccessoryAuthPending,
                WorkMode::ExtendedDisplay,
            );
            assert_eq!(dn.retries_remaining, 2);
            assert_eq!(coord.retries_used(&key), 0);
            assert!(!dn.should_show_popup);
        }
    }

    #[test]
    fn c06_cancelled_or_denied_permission_suppresses_future_popups() {
        let mut coord = RecoverySessionCoordinator::default();
        let key = RecoveryKey::new("mac-host", 9, "screen_perm");

        let d1 = coord.record_fault(
            key.clone(),
            BlockerKind::MacOsScreenPermissionMissing,
            WorkMode::ExtendedDisplay,
        );
        assert!(d1.should_show_popup);
        assert_eq!(d1.plan.responsible_side, ResponsibilitySide::Host);

        let state = coord.mark_permission_denied(&key).unwrap();
        assert_eq!(state, FixActionState::Cancelled);
        assert!(coord.is_prompt_suppressed(&key));

        let d2 = coord.record_fault(
            key.clone(),
            BlockerKind::MacOsScreenPermissionMissing,
            WorkMode::ExtendedDisplay,
        );
        assert!(d2.prompt_suppressed);
        assert!(!d2.should_show_popup);
        assert!(!d2.can_resume_original_task);
    }

    #[test]
    fn c06_fix_completion_requires_recheck_before_verified_resolved() {
        let mut coord = RecoverySessionCoordinator::default();
        let key = RecoveryKey::new("win-host", 3, "vdd");

        coord.record_fault(
            key.clone(),
            BlockerKind::WindowsVddMissing,
            WorkMode::ExtendedDisplay,
        );
        // Recheck before fix completed is rejected.
        assert_eq!(
            coord.apply_recheck_result(&key, true),
            Err(RecoveryTransitionError::RecheckRequiresCompletedFix)
        );

        assert_eq!(
            coord.begin_fix_action(&key).unwrap(),
            FixActionState::InProgress
        );
        assert_eq!(
            coord.begin_fix_action(&key),
            Err(RecoveryTransitionError::ActionAlreadyInProgress)
        );
        assert_eq!(
            coord.finish_fix_action(&key, true).unwrap(),
            FixActionState::CompletedAwaitingRecheck
        );
        assert!(!coord.can_resume_original_task(&key));

        // Failed recheck transitions to Failed and Tier 3 report, cannot resume.
        assert_eq!(
            coord.apply_recheck_result(&key, false).unwrap(),
            FixActionState::Failed
        );
        assert!(!coord.can_resume_original_task(&key));
        let escalated = coord.escalate_to_troubleshoot(&key).unwrap();
        assert_eq!(escalated.tier, RecoveryTier::Tier3TroubleshootReport);

        // Retry fix and pass recheck -> VerifiedResolved authorizes resuming.
        coord.begin_fix_action(&key).unwrap();
        coord.finish_fix_action(&key, true).unwrap();
        assert_eq!(
            coord.apply_recheck_result(&key, true).unwrap(),
            FixActionState::VerifiedResolved
        );
        assert!(coord.can_resume_original_task(&key));
    }

    #[test]
    fn safety_assertions_block_forbidden_actions() {
        assert_eq!(
            RecoverySessionCoordinator::assert_action_allowed(
                RecoverySideEffect::SilentSwitchExtendedToMirror,
                true
            ),
            Err(SafetyViolation::SilentMirrorFallbackForbidden)
        );
        assert_eq!(
            RecoverySessionCoordinator::assert_action_allowed(
                RecoverySideEffect::AlterPhysicalDisplaySettings,
                true
            ),
            Err(SafetyViolation::PhysicalDisplayModificationForbidden)
        );
        assert_eq!(
            RecoverySessionCoordinator::assert_action_allowed(
                RecoverySideEffect::ReenableMutedMicrophone,
                true
            ),
            Err(SafetyViolation::ReenableMutedMicForbidden)
        );
        assert_eq!(
            RecoverySessionCoordinator::assert_action_allowed(
                RecoverySideEffect::KillConflictingProcess,
                false
            ),
            Err(SafetyViolation::ProcessKillRequiresConfirmation)
        );
        assert_eq!(
            RecoverySessionCoordinator::assert_action_allowed(
                RecoverySideEffect::KillConflictingProcess,
                true
            ),
            Ok(())
        );
        assert_eq!(
            RecoverySessionCoordinator::assert_action_allowed(
                RecoverySideEffect::SameModeFallback,
                false
            ),
            Ok(())
        );
    }

    #[test]
    fn r02_lifecycle_rejects_late_callbacks_and_new_work_on_stop() {
        let mut guard = ResourceLifecycleGuard::new();
        let gen1 = guard.generation();
        assert!(guard.accept_new_work());
        assert!(guard.is_callback_valid(gen1));
        assert!(guard.try_begin_callback(gen1));
        assert_eq!(guard.in_flight_callbacks(), 1);

        let gen2 = guard.begin_stop();
        assert!(gen2 > gen1);
        assert_eq!(guard.state(), LifecycleState::Stopping);
        assert!(!guard.accept_new_work());
        assert!(!guard.register_handle(99));
        // Late callbacks from prior generation and even post-stop generation are rejected.
        assert!(!guard.is_callback_valid(gen1));
        assert!(!guard.is_callback_valid(gen2));
        assert!(!guard.try_begin_callback(gen1));

        // Cannot finalize stop until in-flight callback drains.
        assert!(!guard.try_finalize_stop());
        guard.finish_callback();
        assert!(guard.try_finalize_stop());
        assert_eq!(guard.state(), LifecycleState::Stopped);

        // Restarting bumps to a brand new generation; old gen1 still invalid.
        let gen3 = guard.restart_new_generation().unwrap();
        assert!(gen3 > gen2);
        assert!(!guard.is_callback_valid(gen1));
        assert!(guard.is_callback_valid(gen3));
        assert!(guard.accept_new_work());
    }

    #[test]
    fn r02_handle_release_is_strictly_idempotent_no_double_free() {
        let mut guard = ResourceLifecycleGuard::new();
        assert!(guard.register_handle(42));
        assert!(!guard.register_handle(42)); // duplicate registration rejected
        assert_eq!(guard.active_handle_count(), 1);

        assert!(guard.release_handle_once(42));
        assert!(!guard.release_handle_once(42)); // second release is a no-op
        assert!(!guard.release_handle_once(999)); // unknown handle returns false
        assert_eq!(guard.active_handle_count(), 0);

        assert!(guard.register_handle(1));
        assert!(guard.register_handle(2));
        let drained = guard.drain_all_handles();
        assert_eq!(drained, vec![1, 2]);
        assert!(guard.drain_all_handles().is_empty());
    }

    #[test]
    fn r03_sleep_emits_no_fault_and_wake_keeps_input_share_stopped() {
        let mut guard = ResourceLifecycleGuard::new();
        let pre_sleep_gen = guard.generation();

        let sleep_gen = guard.enter_sleep();
        assert_eq!(guard.state(), LifecycleState::SleepSuspended);
        assert!(!guard.accept_new_work());
        assert!(!guard.is_callback_valid(pre_sleep_gen));
        assert!(sleep_gen > pre_sleep_gen);

        // Case 1: auto_reconnect enabled, not manual_only
        let policy = guard.wake_from_sleep(true, false);
        assert!(!policy.emit_fault);
        assert!(policy.should_auto_reconnect);
        assert!(policy.keep_input_share_stopped);
        assert!(policy.require_explicit_reentry_for_sensitive_input);
        assert!(!guard.is_callback_valid(pre_sleep_gen));
        assert!(guard.accept_new_work());

        // Case 2: auto_reconnect enabled, manual_only true -> respects manual_only
        guard.enter_sleep();
        let policy_manual = guard.wake_from_sleep(true, true);
        assert!(!policy_manual.emit_fault);
        assert!(!policy_manual.should_auto_reconnect);
        assert!(policy_manual.keep_input_share_stopped);
        assert!(policy_manual.require_explicit_reentry_for_sensitive_input);

        // Case 3: auto_reconnect disabled
        guard.enter_sleep();
        let policy_off = guard.wake_from_sleep(false, false);
        assert!(!policy_off.emit_fault);
        assert!(!policy_off.should_auto_reconnect);
        assert!(policy_off.keep_input_share_stopped);
        assert!(policy_off.require_explicit_reentry_for_sensitive_input);
    }

    #[test]
    fn clear_attempt_removes_only_matching_entries() {
        let mut coord = RecoverySessionCoordinator::default();
        let a1 = RecoveryKey::new("tablet-a", 1, "capture");
        let a2 = RecoveryKey::new("tablet-a", 2, "capture");
        let b1 = RecoveryKey::new("tablet-b", 1, "capture");
        coord.record_fault(
            a1.clone(),
            BlockerKind::HostNoFrames,
            WorkMode::ExtendedDisplay,
        );
        coord.record_fault(
            a2.clone(),
            BlockerKind::HostNoFrames,
            WorkMode::ExtendedDisplay,
        );
        coord.record_fault(
            b1.clone(),
            BlockerKind::HostNoFrames,
            WorkMode::ExtendedDisplay,
        );

        assert_eq!(coord.clear_attempt("tablet-a", 1), 1);
        assert!(coord.fix_state(&a1).is_none());
        assert!(coord.fix_state(&a2).is_some());
        assert!(coord.fix_state(&b1).is_some());
    }

    fn responsible_side_hint(decision: &RecoveryDecision) -> &'static str {
        match decision.plan.responsible_side {
            ResponsibilitySide::Client => decision.plan.client_side_hint,
            ResponsibilitySide::Host | ResponsibilitySide::Both | ResponsibilitySide::None => {
                decision.plan.host_side_hint
            }
        }
    }
}
