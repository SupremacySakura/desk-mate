/// Exact 11 user-facing connection & readiness phases from PRD 4.3.
#[derive(Clone, Copy, Debug, Default, PartialEq, Eq, Hash)]
pub enum ConnectionPhase {
    #[default]
    Disconnected,
    Discovered,
    Connecting,
    AwaitingAuth,
    ConnectedIdle,
    PreparingMode,
    AwaitingDeviceConfirm,
    Ready,
    PausedOrRecovering,
    BlockedOrFailed,
    CancelledOrDisconnected,
}

impl ConnectionPhase {
    pub const ALL: [ConnectionPhase; 11] = [
        Self::Disconnected,
        Self::Discovered,
        Self::Connecting,
        Self::AwaitingAuth,
        Self::ConnectedIdle,
        Self::PreparingMode,
        Self::AwaitingDeviceConfirm,
        Self::Ready,
        Self::PausedOrRecovering,
        Self::BlockedOrFailed,
        Self::CancelledOrDisconnected,
    ];

    pub const fn label(self) -> &'static str {
        match self {
            Self::Disconnected => "未连接／发现中",
            Self::Discovered => "已发现／待连接",
            Self::Connecting => "建立连接",
            Self::AwaitingAuth => "等待授权／协商",
            Self::ConnectedIdle => "已连接／等待选择",
            Self::PreparingMode => "准备工作模式",
            Self::AwaitingDeviceConfirm => "等待设备确认",
            Self::Ready => "可用",
            Self::PausedOrRecovering => "暂停／恢复中",
            Self::BlockedOrFailed => "受阻／失败",
            Self::CancelledOrDisconnected => "已取消／已断开",
        }
    }
}

/// Work modes matching `core/include/deskmate/protocol.hpp` plus v2.5.0 mode 5 (`InputShare`).
#[derive(Clone, Copy, Debug, PartialEq, Eq, Hash)]
#[repr(u8)]
pub enum WorkMode {
    ExtendedDisplay = 1,
    KeyboardTrackpad = 2,
    MirrorDisplay = 3,
    DrawingTablet = 4,
    InputShare = 5,
}

impl WorkMode {
    pub const fn from_wire(value: u8) -> Option<Self> {
        match value {
            1 => Some(Self::ExtendedDisplay),
            2 => Some(Self::KeyboardTrackpad),
            3 => Some(Self::MirrorDisplay),
            4 => Some(Self::DrawingTablet),
            5 => Some(Self::InputShare),
            _ => None,
        }
    }

    pub const fn to_wire(self) -> u8 {
        self as u8
    }

    pub const fn is_video_mode(self) -> bool {
        matches!(self, Self::ExtendedDisplay | Self::MirrorDisplay)
    }

    pub const fn is_non_video_input_mode(self) -> bool {
        matches!(self, Self::KeyboardTrackpad | Self::DrawingTablet)
    }

    pub const fn label(self) -> &'static str {
        match self {
            Self::ExtendedDisplay => "扩展副屏",
            Self::KeyboardTrackpad => "键盘与触控板",
            Self::MirrorDisplay => "镜像主屏",
            Self::DrawingTablet => "数位板",
            Self::InputShare => "键鼠共享",
        }
    }
}

/// Fine-grained readiness stage mirroring `core/` receipts.
#[derive(Clone, Copy, Debug, Default, PartialEq, Eq, Hash)]
pub enum ReadinessStage {
    #[default]
    Waiting,
    PacketsReceived,
    DecodedOutput,
    RenderCommitted,
    SystemPresented,
    InputChannelReady,
    PeerUnsupported,
    Failed,
}

impl ReadinessStage {
    const fn video_rank(self) -> Option<u8> {
        match self {
            Self::Waiting => Some(0),
            Self::PacketsReceived => Some(1),
            Self::DecodedOutput => Some(2),
            Self::RenderCommitted => Some(3),
            Self::SystemPresented => Some(4),
            Self::InputChannelReady | Self::PeerUnsupported | Self::Failed => None,
        }
    }
}

/// Mode 5 (`InputShare`) separates standby readiness from active remote control.
#[derive(Clone, Copy, Debug, Default, PartialEq, Eq, Hash)]
pub enum InputShareSubState {
    #[default]
    None,
    ReadyStandby,
    ActivelyControlling,
}

impl InputShareSubState {
    pub const fn label(self) -> &'static str {
        match self {
            Self::None => "",
            Self::ReadyStandby => "已就绪，按快捷键控制此平板",
            Self::ActivelyControlling => "正在控制此平板",
        }
    }
}

/// Incoming readiness receipt tagged with full session/stream/surface generation identity.
#[derive(Clone, Debug, PartialEq, Eq)]
pub struct ReadinessReceipt {
    pub attempt_id: u64,
    pub session_gen: u64,
    pub work_mode: WorkMode,
    pub video_stream_id: u64,
    pub surface_gen: u64,
    pub stage: ReadinessStage,
    pub detail: Option<String>,
}

/// Outcome of processing a readiness receipt or mode acknowledgment.
#[derive(Clone, Copy, Debug, PartialEq, Eq, Hash)]
pub enum ReceiptOutcome {
    Applied,
    IgnoredStale,
    DuplicateIdempotent,
}

/// Per-device 11-stage connection & readiness state machine (T02 / PRD 3.2, 4.3).
#[derive(Clone, Debug, PartialEq, Eq)]
pub struct DeviceReadinessTracker {
    attempt_id: u64,
    session_gen: u64,
    work_mode: Option<WorkMode>,
    video_stream_id: u64,
    surface_gen: u64,
    peer_supports_readiness: bool,
    highest_stage: ReadinessStage,
    phase: ConnectionPhase,
    last_confirmed_phase: Option<ConnectionPhase>,
    status_detail: String,
    input_share_state: InputShareSubState,
    connected_unverified: bool,
}

impl Default for DeviceReadinessTracker {
    fn default() -> Self {
        Self::new()
    }
}

impl DeviceReadinessTracker {
    pub fn new() -> Self {
        Self {
            attempt_id: 0,
            session_gen: 0,
            work_mode: None,
            video_stream_id: 0,
            surface_gen: 0,
            peer_supports_readiness: false,
            highest_stage: ReadinessStage::Waiting,
            phase: ConnectionPhase::Disconnected,
            last_confirmed_phase: None,
            status_detail: ConnectionPhase::Disconnected.label().to_string(),
            input_share_state: InputShareSubState::None,
            connected_unverified: false,
        }
    }

    pub fn attempt_id(&self) -> u64 {
        self.attempt_id
    }

    pub fn session_gen(&self) -> u64 {
        self.session_gen
    }

    pub fn work_mode(&self) -> Option<WorkMode> {
        self.work_mode
    }

    pub fn video_stream_id(&self) -> u64 {
        self.video_stream_id
    }

    pub fn surface_gen(&self) -> u64 {
        self.surface_gen
    }

    pub fn peer_supports_readiness(&self) -> bool {
        self.peer_supports_readiness
    }

    pub fn highest_stage(&self) -> ReadinessStage {
        self.highest_stage
    }

    pub fn phase(&self) -> ConnectionPhase {
        self.phase
    }

    pub fn last_confirmed_phase(&self) -> Option<ConnectionPhase> {
        self.last_confirmed_phase
    }

    pub fn status_detail(&self) -> &str {
        &self.status_detail
    }

    pub fn input_share_state(&self) -> InputShareSubState {
        self.input_share_state
    }

    pub fn is_connected_unverified(&self) -> bool {
        self.connected_unverified
    }

    /// Staying on home (`ConnectedIdle`), non-video modes, `InputShare`, or legacy peers
    /// must NEVER trigger a video first-frame timeout.
    pub fn allows_first_frame_timeout(&self) -> bool {
        self.phase == ConnectionPhase::AwaitingDeviceConfirm
            && self.work_mode.is_some_and(WorkMode::is_video_mode)
            && self.peer_supports_readiness
            && !self.connected_unverified
    }

    pub fn on_discovered(&mut self, detail: impl Into<String>) {
        if matches!(
            self.phase,
            ConnectionPhase::Disconnected
                | ConnectionPhase::CancelledOrDisconnected
                | ConnectionPhase::BlockedOrFailed
        ) {
            self.phase = ConnectionPhase::Discovered;
            self.status_detail = detail.into();
        }
    }

    /// Starts a new connection attempt. Rejects stale or duplicate attempt IDs.
    pub fn begin_attempt(&mut self, attempt_id: u64) -> bool {
        if attempt_id == 0 || attempt_id <= self.attempt_id {
            return false;
        }
        self.attempt_id = attempt_id;
        self.session_gen = 0;
        self.work_mode = None;
        self.video_stream_id = 0;
        self.surface_gen = 0;
        self.highest_stage = ReadinessStage::Waiting;
        self.phase = ConnectionPhase::Connecting;
        self.input_share_state = InputShareSubState::None;
        self.connected_unverified = false;
        self.status_detail = "正在连接".to_string();
        true
    }

    /// Cancels the active attempt if `attempt_id` matches.
    pub fn cancel_attempt(&mut self, attempt_id: u64) -> bool {
        if attempt_id != self.attempt_id || attempt_id == 0 {
            return false;
        }
        self.work_mode = None;
        self.video_stream_id = 0;
        self.surface_gen = 0;
        self.highest_stage = ReadinessStage::Waiting;
        self.phase = ConnectionPhase::CancelledOrDisconnected;
        self.input_share_state = InputShareSubState::None;
        self.connected_unverified = false;
        self.status_detail = ConnectionPhase::CancelledOrDisconnected.label().to_string();
        true
    }

    pub fn on_awaiting_auth(&mut self, attempt_id: u64, detail: impl Into<String>) -> bool {
        if attempt_id != self.attempt_id || attempt_id == 0 {
            return false;
        }
        self.phase = ConnectionPhase::AwaitingAuth;
        self.status_detail = detail.into();
        true
    }

    /// Session established; user remains on home waiting to choose a work mode.
    /// Does NOT count as video ready and does NOT arm first-frame timeout.
    pub fn on_connected_idle(
        &mut self,
        attempt_id: u64,
        session_gen: u64,
        peer_supports_readiness: bool,
    ) -> bool {
        if attempt_id != self.attempt_id || attempt_id == 0 || session_gen == 0 {
            return false;
        }
        self.session_gen = session_gen;
        self.peer_supports_readiness = peer_supports_readiness;
        self.work_mode = None;
        self.video_stream_id = 0;
        self.surface_gen = 0;
        self.highest_stage = ReadinessStage::Waiting;
        self.phase = ConnectionPhase::ConnectedIdle;
        self.last_confirmed_phase = Some(ConnectionPhase::ConnectedIdle);
        self.input_share_state = InputShareSubState::None;
        self.connected_unverified = false;
        self.status_detail = ConnectionPhase::ConnectedIdle.label().to_string();
        true
    }

    pub fn request_work_mode(&mut self, attempt_id: u64, session_gen: u64, mode: WorkMode) -> bool {
        if attempt_id != self.attempt_id || session_gen != self.session_gen || session_gen == 0 {
            return false;
        }
        self.work_mode = Some(mode);
        self.video_stream_id = 0;
        self.surface_gen = 0;
        self.highest_stage = ReadinessStage::Waiting;
        self.input_share_state = InputShareSubState::None;
        self.connected_unverified = false;
        self.phase = ConnectionPhase::PreparingMode;
        self.status_detail = format!("正在准备{}", mode.label());
        true
    }

    /// Handles `SetWorkMode` Ack.
    /// Video modes move to `AwaitingDeviceConfirm` ("正在发送画面", NEVER `Ready`!).
    /// Legacy peers move to `AwaitingDeviceConfirm` with `connected_unverified = true`.
    pub fn on_work_mode_ack(
        &mut self,
        attempt_id: u64,
        session_gen: u64,
        mode: WorkMode,
        video_stream_id: u64,
        surface_gen: u64,
    ) -> ReceiptOutcome {
        if attempt_id != self.attempt_id
            || session_gen != self.session_gen
            || self.work_mode != Some(mode)
        {
            return ReceiptOutcome::IgnoredStale;
        }
        if matches!(
            self.phase,
            ConnectionPhase::AwaitingDeviceConfirm | ConnectionPhase::Ready
        ) && self.video_stream_id == video_stream_id
            && self.surface_gen == surface_gen
        {
            return ReceiptOutcome::DuplicateIdempotent;
        }

        self.video_stream_id = video_stream_id;
        self.surface_gen = surface_gen;
        self.phase = ConnectionPhase::AwaitingDeviceConfirm;

        if mode.is_video_mode() {
            if !self.peer_supports_readiness {
                self.connected_unverified = true;
                self.highest_stage = ReadinessStage::PeerUnsupported;
                self.status_detail = "已连接，设备未提供画面确认".to_string();
            } else {
                self.connected_unverified = false;
                self.highest_stage = ReadinessStage::Waiting;
                self.status_detail = "正在发送画面".to_string();
            }
        } else if mode == WorkMode::InputShare {
            self.connected_unverified = false;
            self.highest_stage = ReadinessStage::Waiting;
            self.input_share_state = InputShareSubState::None;
            self.status_detail = "正在准备键鼠共享通道".to_string();
        } else {
            self.connected_unverified = false;
            self.highest_stage = ReadinessStage::Waiting;
            self.status_detail = "正在准备输入通道".to_string();
        }

        ReceiptOutcome::Applied
    }

    pub fn on_work_mode_rejected(
        &mut self,
        attempt_id: u64,
        session_gen: u64,
        mode: WorkMode,
        reason: impl Into<String>,
    ) -> ReceiptOutcome {
        if attempt_id != self.attempt_id
            || session_gen != self.session_gen
            || self.work_mode != Some(mode)
        {
            return ReceiptOutcome::IgnoredStale;
        }
        self.work_mode = None;
        self.video_stream_id = 0;
        self.surface_gen = 0;
        self.highest_stage = ReadinessStage::Failed;
        self.input_share_state = InputShareSubState::None;
        self.connected_unverified = false;
        self.phase = self
            .last_confirmed_phase
            .unwrap_or(ConnectionPhase::BlockedOrFailed);
        self.status_detail = reason.into();
        ReceiptOutcome::Applied
    }

    /// Invalidates old render confirmation when mobile surface rebuilds (PRD 3.2 step 5).
    pub fn on_surface_rebuilt(
        &mut self,
        attempt_id: u64,
        session_gen: u64,
        video_stream_id: u64,
        new_surface_gen: u64,
    ) -> bool {
        if attempt_id != self.attempt_id
            || session_gen != self.session_gen
            || video_stream_id != self.video_stream_id
            || new_surface_gen <= self.surface_gen
        {
            return false;
        }
        self.surface_gen = new_surface_gen;
        self.highest_stage = ReadinessStage::Waiting;
        if self.work_mode.is_some_and(WorkMode::is_video_mode) {
            if !self.peer_supports_readiness {
                self.connected_unverified = true;
                self.highest_stage = ReadinessStage::PeerUnsupported;
                self.phase = ConnectionPhase::AwaitingDeviceConfirm;
                self.status_detail = "已连接，设备未提供画面确认".to_string();
            } else {
                self.connected_unverified = false;
                self.phase = ConnectionPhase::AwaitingDeviceConfirm;
                self.status_detail = "渲染表面已重建，等待新画面确认".to_string();
            }
        }
        true
    }

    /// Invalidates old video stream evidence on stream switch or rotation reconfigure.
    pub fn on_stream_switched(
        &mut self,
        attempt_id: u64,
        session_gen: u64,
        new_video_stream_id: u64,
        surface_gen: u64,
    ) -> bool {
        if attempt_id != self.attempt_id
            || session_gen != self.session_gen
            || new_video_stream_id <= self.video_stream_id
        {
            return false;
        }
        self.video_stream_id = new_video_stream_id;
        self.surface_gen = surface_gen;
        self.highest_stage = ReadinessStage::Waiting;
        if self.work_mode.is_some_and(WorkMode::is_video_mode) {
            self.phase = ConnectionPhase::AwaitingDeviceConfirm;
            if self.peer_supports_readiness {
                self.connected_unverified = false;
                self.status_detail = "正在发送画面".to_string();
            } else {
                self.connected_unverified = true;
                self.highest_stage = ReadinessStage::PeerUnsupported;
                self.status_detail = "已连接，设备未提供画面确认".to_string();
            }
        }
        true
    }

    /// Applies a readiness receipt strictly guarded by attempt, session, mode, stream & surface generations.
    pub fn apply_receipt(&mut self, receipt: ReadinessReceipt) -> ReceiptOutcome {
        if receipt.attempt_id != self.attempt_id
            || receipt.session_gen != self.session_gen
            || self.work_mode != Some(receipt.work_mode)
        {
            return ReceiptOutcome::IgnoredStale;
        }

        if receipt.work_mode.is_video_mode()
            && (receipt.video_stream_id != self.video_stream_id
                || receipt.surface_gen != self.surface_gen)
        {
            return ReceiptOutcome::IgnoredStale;
        }

        match receipt.stage {
            ReadinessStage::Failed => {
                if self.phase == ConnectionPhase::BlockedOrFailed
                    && self.highest_stage == ReadinessStage::Failed
                {
                    return ReceiptOutcome::DuplicateIdempotent;
                }
                self.highest_stage = ReadinessStage::Failed;
                self.phase = ConnectionPhase::BlockedOrFailed;
                self.input_share_state = InputShareSubState::None;
                self.status_detail = receipt
                    .detail
                    .unwrap_or_else(|| ConnectionPhase::BlockedOrFailed.label().to_string());
                ReceiptOutcome::Applied
            }
            ReadinessStage::PeerUnsupported => {
                if self.connected_unverified
                    && self.highest_stage == ReadinessStage::PeerUnsupported
                {
                    return ReceiptOutcome::DuplicateIdempotent;
                }
                self.peer_supports_readiness = false;
                self.connected_unverified = true;
                self.highest_stage = ReadinessStage::PeerUnsupported;
                self.phase = ConnectionPhase::AwaitingDeviceConfirm;
                self.status_detail = "已连接，设备未提供画面确认".to_string();
                ReceiptOutcome::Applied
            }
            stage if receipt.work_mode.is_video_mode() => {
                let Some(new_rank) = stage.video_rank() else {
                    return ReceiptOutcome::IgnoredStale;
                };
                if let Some(current_rank) = self.highest_stage.video_rank() {
                    if new_rank <= current_rank && self.highest_stage != ReadinessStage::Waiting {
                        return ReceiptOutcome::DuplicateIdempotent;
                    }
                }
                self.highest_stage = stage;
                self.connected_unverified = false;
                match stage {
                    ReadinessStage::Waiting => {
                        self.phase = ConnectionPhase::AwaitingDeviceConfirm;
                        self.status_detail = "正在发送画面".to_string();
                    }
                    ReadinessStage::PacketsReceived => {
                        self.phase = ConnectionPhase::AwaitingDeviceConfirm;
                        self.status_detail = "设备已收到画面数据，等待解码".to_string();
                    }
                    ReadinessStage::DecodedOutput => {
                        self.phase = ConnectionPhase::AwaitingDeviceConfirm;
                        self.status_detail = "已解码，等待画面提交".to_string();
                    }
                    ReadinessStage::RenderCommitted => {
                        self.phase = ConnectionPhase::Ready;
                        self.last_confirmed_phase = Some(ConnectionPhase::Ready);
                        self.status_detail = "画面已提交，等待显示确认".to_string();
                    }
                    ReadinessStage::SystemPresented => {
                        self.phase = ConnectionPhase::Ready;
                        self.last_confirmed_phase = Some(ConnectionPhase::Ready);
                        self.status_detail = "画面已就绪".to_string();
                    }
                    ReadinessStage::InputChannelReady
                    | ReadinessStage::PeerUnsupported
                    | ReadinessStage::Failed => unreachable!(),
                }
                ReceiptOutcome::Applied
            }
            ReadinessStage::InputChannelReady if receipt.work_mode == WorkMode::InputShare => {
                if self.phase == ConnectionPhase::Ready
                    && self.highest_stage == ReadinessStage::InputChannelReady
                {
                    return ReceiptOutcome::DuplicateIdempotent;
                }
                self.highest_stage = ReadinessStage::InputChannelReady;
                self.phase = ConnectionPhase::Ready;
                self.last_confirmed_phase = Some(ConnectionPhase::Ready);
                self.input_share_state = InputShareSubState::ReadyStandby;
                self.status_detail = InputShareSubState::ReadyStandby.label().to_string();
                ReceiptOutcome::Applied
            }
            ReadinessStage::InputChannelReady if receipt.work_mode.is_non_video_input_mode() => {
                if self.phase == ConnectionPhase::Ready
                    && self.highest_stage == ReadinessStage::InputChannelReady
                {
                    return ReceiptOutcome::DuplicateIdempotent;
                }
                self.highest_stage = ReadinessStage::InputChannelReady;
                self.phase = ConnectionPhase::Ready;
                self.last_confirmed_phase = Some(ConnectionPhase::Ready);
                self.status_detail = "输入通道已就绪".to_string();
                ReceiptOutcome::Applied
            }
            _ => ReceiptOutcome::IgnoredStale,
        }
    }

    /// Toggles mode 5 (`InputShare`) between standby readiness and active control.
    pub fn set_input_share_active(&mut self, active: bool) -> bool {
        if self.work_mode != Some(WorkMode::InputShare) || self.phase != ConnectionPhase::Ready {
            return false;
        }
        let target = if active {
            InputShareSubState::ActivelyControlling
        } else {
            InputShareSubState::ReadyStandby
        };
        if self.input_share_state == target {
            return false;
        }
        self.input_share_state = target;
        self.status_detail = target.label().to_string();
        true
    }

    pub fn on_paused_or_recovering(&mut self, detail: impl Into<String>) {
        self.phase = ConnectionPhase::PausedOrRecovering;
        self.input_share_state = InputShareSubState::None;
        self.status_detail = detail.into();
    }

    pub fn on_blocked_or_failed(&mut self, detail: impl Into<String>) {
        self.phase = ConnectionPhase::BlockedOrFailed;
        self.highest_stage = ReadinessStage::Failed;
        self.input_share_state = InputShareSubState::None;
        self.status_detail = detail.into();
    }

    pub fn on_disconnected(&mut self, detail: impl Into<String>) {
        self.work_mode = None;
        self.video_stream_id = 0;
        self.surface_gen = 0;
        self.highest_stage = ReadinessStage::Waiting;
        self.phase = ConnectionPhase::CancelledOrDisconnected;
        self.input_share_state = InputShareSubState::None;
        self.connected_unverified = false;
        self.status_detail = detail.into();
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn all_eleven_connection_phases_have_prd_labels() {
        assert_eq!(ConnectionPhase::ALL.len(), 11);
        assert_eq!(ConnectionPhase::Disconnected.label(), "未连接／发现中");
        assert_eq!(ConnectionPhase::Discovered.label(), "已发现／待连接");
        assert_eq!(ConnectionPhase::Connecting.label(), "建立连接");
        assert_eq!(ConnectionPhase::AwaitingAuth.label(), "等待授权／协商");
        assert_eq!(ConnectionPhase::ConnectedIdle.label(), "已连接／等待选择");
        assert_eq!(ConnectionPhase::PreparingMode.label(), "准备工作模式");
        assert_eq!(
            ConnectionPhase::AwaitingDeviceConfirm.label(),
            "等待设备确认"
        );
        assert_eq!(ConnectionPhase::Ready.label(), "可用");
        assert_eq!(
            ConnectionPhase::PausedOrRecovering.label(),
            "暂停／恢复中"
        );
        assert_eq!(ConnectionPhase::BlockedOrFailed.label(), "受阻／失败");
        assert_eq!(
            ConnectionPhase::CancelledOrDisconnected.label(),
            "已取消／已断开"
        );
    }

    #[test]
    fn prd_3_2_six_step_sequence_isolates_a_and_b_and_drops_stale_receipts() {
        let mut device_a = DeviceReadinessTracker::new();
        let mut device_b = DeviceReadinessTracker::new();

        // Step 1: A is Extended Ready, B is Discovered.
        assert!(device_a.begin_attempt(1));
        assert!(device_a.on_connected_idle(1, 100, true));
        assert!(device_a.request_work_mode(1, 100, WorkMode::ExtendedDisplay));
        assert_eq!(
            device_a.on_work_mode_ack(1, 100, WorkMode::ExtendedDisplay, 10, 1),
            ReceiptOutcome::Applied
        );
        assert_eq!(
            device_a.apply_receipt(ReadinessReceipt {
                attempt_id: 1,
                session_gen: 100,
                work_mode: WorkMode::ExtendedDisplay,
                video_stream_id: 10,
                surface_gen: 1,
                stage: ReadinessStage::SystemPresented,
                detail: None,
            }),
            ReceiptOutcome::Applied
        );
        assert_eq!(device_a.phase(), ConnectionPhase::Ready);

        device_b.on_discovered("已发现 USB 设备 B");
        assert_eq!(device_b.phase(), ConnectionPhase::Discovered);

        // Step 2: Connect B with attempt 17.
        assert!(device_b.begin_attempt(17));
        assert_eq!(device_b.phase(), ConnectionPhase::Connecting);

        // Step 3: Cancel B attempt 17, start attempt 18.
        assert!(device_b.cancel_attempt(17));
        assert_eq!(device_b.phase(), ConnectionPhase::CancelledOrDisconnected);
        assert!(device_b.begin_attempt(18));
        assert_eq!(device_b.phase(), ConnectionPhase::Connecting);

        // Step 4: Late success receipt from attempt 17 is dropped; A and B unchanged.
        assert_eq!(
            device_b.on_work_mode_ack(17, 200, WorkMode::MirrorDisplay, 1, 4),
            ReceiptOutcome::IgnoredStale
        );
        assert_eq!(
            device_b.apply_receipt(ReadinessReceipt {
                attempt_id: 17,
                session_gen: 200,
                work_mode: WorkMode::MirrorDisplay,
                video_stream_id: 1,
                surface_gen: 4,
                stage: ReadinessStage::SystemPresented,
                detail: None,
            }),
            ReceiptOutcome::IgnoredStale
        );
        assert_eq!(device_b.phase(), ConnectionPhase::Connecting);
        assert_eq!(device_a.phase(), ConnectionPhase::Ready);

        // Step 5: Attempt 18 negotiates Mirror, surface rebuilds from gen 4 -> 5.
        assert!(device_b.on_connected_idle(18, 201, true));
        assert!(!device_b.allows_first_frame_timeout());
        assert!(device_b.request_work_mode(18, 201, WorkMode::MirrorDisplay));
        assert_eq!(
            device_b.on_work_mode_ack(18, 201, WorkMode::MirrorDisplay, 20, 4),
            ReceiptOutcome::Applied
        );
        assert_eq!(device_b.phase(), ConnectionPhase::AwaitingDeviceConfirm);
        assert_eq!(device_b.status_detail(), "正在发送画面");
        assert!(device_b.allows_first_frame_timeout());
        assert!(device_b.on_surface_rebuilt(18, 201, 20, 5));

        // Old surface gen 4 receipt MUST be ignored!
        assert_eq!(
            device_b.apply_receipt(ReadinessReceipt {
                attempt_id: 18,
                session_gen: 201,
                work_mode: WorkMode::MirrorDisplay,
                video_stream_id: 20,
                surface_gen: 4,
                stage: ReadinessStage::SystemPresented,
                detail: None,
            }),
            ReceiptOutcome::IgnoredStale
        );
        assert_eq!(device_b.phase(), ConnectionPhase::AwaitingDeviceConfirm);

        // Step 6: Matching receipt moves B to Ready; duplicate is idempotent; A untouched.
        assert_eq!(
            device_b.apply_receipt(ReadinessReceipt {
                attempt_id: 18,
                session_gen: 201,
                work_mode: WorkMode::MirrorDisplay,
                video_stream_id: 20,
                surface_gen: 5,
                stage: ReadinessStage::RenderCommitted,
                detail: None,
            }),
            ReceiptOutcome::Applied
        );
        assert_eq!(device_b.phase(), ConnectionPhase::Ready);
        assert_eq!(device_b.status_detail(), "画面已提交，等待显示确认");

        assert_eq!(
            device_b.apply_receipt(ReadinessReceipt {
                attempt_id: 18,
                session_gen: 201,
                work_mode: WorkMode::MirrorDisplay,
                video_stream_id: 20,
                surface_gen: 5,
                stage: ReadinessStage::RenderCommitted,
                detail: None,
            }),
            ReceiptOutcome::DuplicateIdempotent
        );

        assert_eq!(
            device_b.apply_receipt(ReadinessReceipt {
                attempt_id: 18,
                session_gen: 201,
                work_mode: WorkMode::MirrorDisplay,
                video_stream_id: 20,
                surface_gen: 5,
                stage: ReadinessStage::SystemPresented,
                detail: None,
            }),
            ReceiptOutcome::Applied
        );
        assert_eq!(device_b.status_detail(), "画面已就绪");
        // Duplicate late SetWorkMode Ack after Ready must not regress phase.
        assert_eq!(
            device_b.on_work_mode_ack(18, 201, WorkMode::MirrorDisplay, 20, 5),
            ReceiptOutcome::DuplicateIdempotent
        );
        assert_eq!(device_b.phase(), ConnectionPhase::Ready);
        assert_eq!(device_a.phase(), ConnectionPhase::Ready);
    }

    #[test]
    fn legacy_peer_never_fakes_ready_or_arms_first_frame_timeout() {
        let mut tracker = DeviceReadinessTracker::new();
        assert!(tracker.begin_attempt(1));
        assert!(tracker.on_connected_idle(1, 10, false));
        assert!(tracker.request_work_mode(1, 10, WorkMode::ExtendedDisplay));
        assert_eq!(
            tracker.on_work_mode_ack(1, 10, WorkMode::ExtendedDisplay, 7, 1),
            ReceiptOutcome::Applied
        );
        assert_eq!(tracker.phase(), ConnectionPhase::AwaitingDeviceConfirm);
        assert!(tracker.is_connected_unverified());
        assert_eq!(tracker.status_detail(), "已连接，设备未提供画面确认");
        assert!(!tracker.allows_first_frame_timeout());
    }

    #[test]
    fn non_video_modes_become_ready_on_input_channel_ready() {
        for mode in [WorkMode::KeyboardTrackpad, WorkMode::DrawingTablet] {
            let mut tracker = DeviceReadinessTracker::new();
            assert!(tracker.begin_attempt(1));
            assert!(tracker.on_connected_idle(1, 10, true));
            assert!(tracker.request_work_mode(1, 10, mode));
            assert_eq!(
                tracker.on_work_mode_ack(1, 10, mode, 0, 0),
                ReceiptOutcome::Applied
            );
            assert!(!tracker.allows_first_frame_timeout());
            assert_eq!(
                tracker.apply_receipt(ReadinessReceipt {
                    attempt_id: 1,
                    session_gen: 10,
                    work_mode: mode,
                    video_stream_id: 0,
                    surface_gen: 0,
                    stage: ReadinessStage::InputChannelReady,
                    detail: None,
                }),
                ReceiptOutcome::Applied
            );
            assert_eq!(tracker.phase(), ConnectionPhase::Ready);
            assert_eq!(
                tracker.apply_receipt(ReadinessReceipt {
                    attempt_id: 1,
                    session_gen: 10,
                    work_mode: mode,
                    video_stream_id: 0,
                    surface_gen: 0,
                    stage: ReadinessStage::InputChannelReady,
                    detail: None,
                }),
                ReceiptOutcome::DuplicateIdempotent
            );
        }
    }

    #[test]
    fn input_share_distinguishes_standby_and_actively_controlling() {
        let mut tracker = DeviceReadinessTracker::new();
        assert!(tracker.begin_attempt(1));
        assert!(tracker.on_connected_idle(1, 10, true));
        assert!(tracker.request_work_mode(1, 10, WorkMode::InputShare));
        assert_eq!(
            tracker.on_work_mode_ack(1, 10, WorkMode::InputShare, 0, 0),
            ReceiptOutcome::Applied
        );
        assert!(!tracker.set_input_share_active(true));

        assert_eq!(
            tracker.apply_receipt(ReadinessReceipt {
                attempt_id: 1,
                session_gen: 10,
                work_mode: WorkMode::InputShare,
                video_stream_id: 0,
                surface_gen: 0,
                stage: ReadinessStage::InputChannelReady,
                detail: None,
            }),
            ReceiptOutcome::Applied
        );
        assert_eq!(tracker.phase(), ConnectionPhase::Ready);
        assert_eq!(
            tracker.input_share_state(),
            InputShareSubState::ReadyStandby
        );
        assert_eq!(tracker.status_detail(), "已就绪，按快捷键控制此平板");

        assert!(tracker.set_input_share_active(true));
        assert_eq!(
            tracker.input_share_state(),
            InputShareSubState::ActivelyControlling
        );
        assert_eq!(tracker.status_detail(), "正在控制此平板");

        assert!(tracker.set_input_share_active(false));
        assert_eq!(
            tracker.input_share_state(),
            InputShareSubState::ReadyStandby
        );
        assert_eq!(tracker.status_detail(), "已就绪，按快捷键控制此平板");
    }

    #[test]
    fn rejected_mode_and_pause_recover_paths_preserve_last_confirmed_phase() {
        let mut tracker = DeviceReadinessTracker::new();
        assert!(tracker.begin_attempt(1));
        assert!(tracker.on_connected_idle(1, 10, true));
        assert!(tracker.on_awaiting_auth(1, "等待用户确认授权"));
        assert_eq!(tracker.phase(), ConnectionPhase::AwaitingAuth);
        assert!(tracker.on_connected_idle(1, 10, true));
        assert!(tracker.request_work_mode(1, 10, WorkMode::ExtendedDisplay));
        assert_eq!(
            tracker.on_work_mode_rejected(1, 10, WorkMode::ExtendedDisplay, "虚拟屏创建失败"),
            ReceiptOutcome::Applied
        );
        assert_eq!(tracker.phase(), ConnectionPhase::ConnectedIdle);
        assert_eq!(tracker.status_detail(), "虚拟屏创建失败");

        tracker.on_paused_or_recovering("电脑休眠，暂停传输");
        assert_eq!(tracker.phase(), ConnectionPhase::PausedOrRecovering);
        tracker.on_blocked_or_failed("重试次数已耗尽");
        assert_eq!(tracker.phase(), ConnectionPhase::BlockedOrFailed);
        tracker.on_disconnected("设备已断开");
        assert_eq!(tracker.phase(), ConnectionPhase::CancelledOrDisconnected);
    }
}
