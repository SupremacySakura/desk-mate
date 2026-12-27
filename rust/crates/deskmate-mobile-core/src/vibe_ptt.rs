//! Sans-IO Push-To-Talk state machine for Vibe Coding mode.
//!
//! Zero callbacks or closures: every transition returns `Vec<PttAction>` with
//! unified `(mod_mask, hid_usage)` key ordering. Fuses:
//! - Android fast re-press queueing and synchronous `abort_safety`
//! - HarmonyOS explicit `Stopping` state, configurable `tail_hold_ms` (80..=500, default 200),
//!   and `resolve_hold_zone(dx, dy)`
//! - Configurable `double_tap_gap_ms` (default 70 ms; callers may pass 55 or 90)
//! - 40 ms pre-key delay enabled ONLY when `using_phone_mic == true`.

pub const PRE_KEY_DELAY_MS: i64 = 40;
pub const DEFAULT_TAIL_HOLD_MS: i64 = 200;
pub const MIN_TAIL_HOLD_MS: i64 = 80;
pub const MAX_TAIL_HOLD_MS: i64 = 500;
pub const DEFAULT_AUTO_SEND_DELAY_MS: i64 = 350;
pub const MIN_AUTO_SEND_DELAY_MS: i64 = 150;
pub const MAX_AUTO_SEND_DELAY_MS: i64 = 1000;
pub const DEFAULT_DOUBLE_TAP_GAP_MS: i64 = 70;
pub const HOLD_ZONE_THRESHOLD_VP: f32 = 56.0;

pub const HID_ENTER: i32 = 0x28;
pub const HID_ESC: i32 = 0x29;

#[derive(Debug, Clone, Copy, PartialEq, Eq, Default)]
pub enum PttState {
    #[default]
    Idle,
    Holding,
    Locked,
    TailHold,
    Stopping,
    AutoSending,
}

#[derive(Debug, Clone, Copy, PartialEq, Eq, Default)]
pub enum PttZone {
    #[default]
    Normal,
    Cancel,
    Lock,
    Send,
}

#[derive(Debug, Clone, Copy, PartialEq, Eq, Default)]
pub enum TriggerMode {
    #[default]
    Hold,
    TapToggle,
    DoubleTapToggle,
}

#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub enum PttTimerKind {
    PreKeyStart,
    StartDoubleTap,
    TailHold,
    StopDoubleTap,
    AutoSend,
}

/// Action emitted by [`VibePttController`] in Sans-IO order.
/// Key events always use `(mod_mask, hid_usage)`.
#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub enum PttAction {
    KeyDown {
        mod_mask: i32,
        hid_usage: i32,
    },
    KeyUp {
        mod_mask: i32,
        hid_usage: i32,
    },
    ReleaseAll,
    SetMicMuted {
        muted: bool,
    },
    ScheduleTimer {
        id: u64,
        kind: PttTimerKind,
        delay_ms: i64,
    },
    CancelTimer {
        id: u64,
    },
    StateChanged {
        state: PttState,
        zone: PttZone,
    },
}

#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub struct HotkeyConfig {
    pub mod_mask: i32,
    pub hid_usage: i32,
    pub trigger_mode: TriggerMode,
}

#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub struct PttStartOptions {
    pub hotkey: HotkeyConfig,
    pub using_phone_mic: bool,
    pub tail_hold_ms: i64,
    pub auto_send_delay_ms: i64,
    pub cancel_sends_esc: bool,
}

impl PttStartOptions {
    pub fn with_defaults(hotkey: HotkeyConfig, using_phone_mic: bool) -> Self {
        Self {
            hotkey,
            using_phone_mic,
            tail_hold_ms: DEFAULT_TAIL_HOLD_MS,
            auto_send_delay_ms: DEFAULT_AUTO_SEND_DELAY_MS,
            cancel_sends_esc: true,
        }
    }
}

#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub struct PttDragUpdate {
    pub zone: PttZone,
    pub changed: bool,
}

#[inline]
pub fn clamp_tail_hold_ms(ms: i64) -> i64 {
    ms.clamp(MIN_TAIL_HOLD_MS, MAX_TAIL_HOLD_MS)
}

#[inline]
pub fn clamp_auto_send_delay_ms(ms: i64) -> i64 {
    ms.clamp(MIN_AUTO_SEND_DELAY_MS, MAX_AUTO_SEND_DELAY_MS)
}

pub fn resolve_hold_zone(dx: f32, dy: f32) -> PttZone {
    let dx = if dx.is_finite() { dx } else { 0.0 };
    let dy = if dy.is_finite() { dy } else { 0.0 };
    let abs_x = dx.abs();
    let abs_y = dy.abs();
    if dy <= -HOLD_ZONE_THRESHOLD_VP && abs_y >= abs_x {
        return PttZone::Lock;
    }
    if dx <= -HOLD_ZONE_THRESHOLD_VP {
        return PttZone::Cancel;
    }
    if dx >= HOLD_ZONE_THRESHOLD_VP {
        return PttZone::Send;
    }
    PttZone::Normal
}

#[derive(Debug, Clone)]
pub struct VibePttController {
    state: PttState,
    zone: PttZone,
    double_tap_gap_ms: i64,
    session_gen: u64,
    next_timer_id: u64,

    active_hotkey: Option<HotkeyConfig>,
    active_using_phone_mic: bool,
    mic_unmuted: bool,
    active_tail_hold_ms: i64,
    active_auto_send_delay_ms: i64,
    active_cancel_sends_esc: bool,

    dictation_started: bool,
    hold_key_down_sent: bool,
    pending_auto_send: bool,
    start_double_tap_pending: bool,
    stop_requested_after_start_tap: bool,
    pending_cancel_after_start_tap: bool,
    stop_double_tap_pending: bool,
    pending_start: Option<PttStartOptions>,

    pre_key_timer: Option<(u64, u64)>,
    start_double_tap_timer: Option<(u64, u64)>,
    tail_timer: Option<(u64, u64)>,
    stop_double_tap_timer: Option<(u64, u64)>,
    auto_send_timer: Option<(u64, u64)>,
}

impl Default for VibePttController {
    fn default() -> Self {
        Self::new()
    }
}

impl VibePttController {
    pub fn new() -> Self {
        Self::with_double_tap_gap_ms(DEFAULT_DOUBLE_TAP_GAP_MS)
    }

    pub fn with_double_tap_gap_ms(double_tap_gap_ms: i64) -> Self {
        Self {
            state: PttState::Idle,
            zone: PttZone::Normal,
            double_tap_gap_ms: double_tap_gap_ms.max(1),
            session_gen: 0,
            next_timer_id: 1,
            active_hotkey: None,
            active_using_phone_mic: false,
            mic_unmuted: false,
            active_tail_hold_ms: DEFAULT_TAIL_HOLD_MS,
            active_auto_send_delay_ms: DEFAULT_AUTO_SEND_DELAY_MS,
            active_cancel_sends_esc: true,
            dictation_started: false,
            hold_key_down_sent: false,
            pending_auto_send: false,
            start_double_tap_pending: false,
            stop_requested_after_start_tap: false,
            pending_cancel_after_start_tap: false,
            stop_double_tap_pending: false,
            pending_start: None,
            pre_key_timer: None,
            start_double_tap_timer: None,
            tail_timer: None,
            stop_double_tap_timer: None,
            auto_send_timer: None,
        }
    }

    #[inline]
    pub fn double_tap_gap_ms(&self) -> i64 {
        self.double_tap_gap_ms
    }

    pub fn set_double_tap_gap_ms(&mut self, gap_ms: i64) {
        self.double_tap_gap_ms = gap_ms.max(1);
    }

    #[inline]
    pub fn state(&self) -> PttState {
        self.state
    }

    #[inline]
    pub fn zone(&self) -> PttZone {
        self.zone
    }

    #[inline]
    pub fn is_active(&self) -> bool {
        self.state != PttState::Idle
    }

    #[inline]
    pub fn is_dictation_started(&self) -> bool {
        self.dictation_started
    }

    pub fn start_press(&mut self, options: PttStartOptions) -> Vec<PttAction> {
        let mut actions = Vec::new();
        // Never cut off an in-flight stop double-tap: queue the new press until it finishes.
        if self.stop_double_tap_pending {
            self.pending_start = Some(options);
            return actions;
        }
        // If user re-presses while the start double-tap is still pending, keep it intact.
        if self.start_double_tap_pending && self.state == PttState::TailHold {
            self.cancel_slot(&mut actions, TimerSlot::Tail);
            self.stop_requested_after_start_tap = false;
            self.pending_cancel_after_start_tap = false;
            self.pending_auto_send = false;
            self.zone = PttZone::Normal;
            self.set_state(&mut actions, PttState::Holding);
            return actions;
        }
        // Cleanly abort any lingering tail/auto-send timer if user starts a fresh utterance quickly.
        if matches!(self.state, PttState::TailHold | PttState::AutoSending) {
            self.cancel_all_timers(&mut actions);
            self.session_gen += 1;
            if self.dictation_started {
                self.stop_dictation_key(&mut actions, false);
            }
            if self.mic_unmuted {
                self.mic_unmuted = false;
                actions.push(PttAction::SetMicMuted { muted: true });
            }
        } else if self.state != PttState::Idle {
            return actions;
        }

        self.begin_new_session(&mut actions, options);
        actions
    }

    pub fn update_swipe_zone(&mut self, next_zone: PttZone) -> Vec<PttAction> {
        let mut actions = Vec::new();
        if self.state != PttState::Holding || next_zone == self.zone {
            return actions;
        }
        self.zone = next_zone;
        actions.push(PttAction::StateChanged {
            state: self.state,
            zone: self.zone,
        });
        actions
    }

    pub fn update_drag(&mut self, dx: f32, dy: f32) -> (PttDragUpdate, Vec<PttAction>) {
        if self.state != PttState::Holding {
            return (
                PttDragUpdate {
                    zone: self.zone,
                    changed: false,
                },
                Vec::new(),
            );
        }
        let next_zone = resolve_hold_zone(dx, dy);
        let changed = next_zone != self.zone;
        let actions = self.update_swipe_zone(next_zone);
        (
            PttDragUpdate {
                zone: next_zone,
                changed,
            },
            actions,
        )
    }

    pub fn release_press(&mut self) -> Vec<PttAction> {
        let mut actions = Vec::new();
        if self.pending_start.is_some() {
            self.pending_start = None;
            return actions;
        }
        if self.state != PttState::Holding {
            return actions;
        }
        match self.zone {
            PttZone::Cancel => self.cancel_active_utterance(&mut actions),
            PttZone::Lock => {
                self.zone = PttZone::Normal;
                self.set_state(&mut actions, PttState::Locked);
            }
            PttZone::Send => self.begin_tail_hold(&mut actions, true),
            PttZone::Normal => self.begin_tail_hold(&mut actions, false),
        }
        actions
    }

    pub fn cancel_locked(&mut self) -> Vec<PttAction> {
        let mut actions = Vec::new();
        if self.state == PttState::Locked {
            self.cancel_active_utterance(&mut actions);
        }
        actions
    }

    pub fn finish_locked(&mut self, auto_send_enter: bool) -> Vec<PttAction> {
        let mut actions = Vec::new();
        if self.state == PttState::Locked {
            self.begin_tail_hold(&mut actions, auto_send_enter);
        }
        actions
    }

    pub fn abort_safety(&mut self, emit_toggle_stop: bool) -> Vec<PttAction> {
        let mut actions = Vec::new();
        let was_using_mic = self.active_using_phone_mic || self.mic_unmuted;
        let was_holding_key = self.hold_key_down_sent;
        let was_dictating = self.dictation_started;
        let was_start_double_tap_pending = self.start_double_tap_pending;
        let was_stop_double_tap_pending = self.stop_double_tap_pending;
        let hk = self.active_hotkey;

        self.session_gen += 1;
        self.cancel_all_timers(&mut actions);
        self.dictation_started = false;
        self.hold_key_down_sent = false;
        self.pending_auto_send = false;
        self.start_double_tap_pending = false;
        self.stop_requested_after_start_tap = false;
        self.pending_cancel_after_start_tap = false;
        self.stop_double_tap_pending = false;
        self.pending_start = None;
        self.zone = PttZone::Normal;
        self.active_hotkey = None;
        self.active_using_phone_mic = false;
        self.mic_unmuted = false;
        self.set_state(&mut actions, PttState::Idle);

        if emit_toggle_stop {
            if let Some(hk) = hk {
                if was_holding_key {
                    actions.push(PttAction::KeyUp {
                        mod_mask: hk.mod_mask,
                        hid_usage: hk.hid_usage,
                    });
                } else if was_stop_double_tap_pending {
                    // First stop tap already went out; finish the 2nd synchronously.
                    emit_single_tap(&mut actions, hk);
                } else if was_dictating && hk.trigger_mode != TriggerMode::Hold {
                    if hk.trigger_mode == TriggerMode::DoubleTapToggle {
                        if !was_start_double_tap_pending {
                            emit_single_tap(&mut actions, hk);
                            emit_single_tap(&mut actions, hk);
                        }
                    } else {
                        emit_single_tap(&mut actions, hk);
                    }
                }
            }
            actions.push(PttAction::ReleaseAll);
        }
        if was_using_mic {
            actions.push(PttAction::SetMicMuted { muted: true });
        }
        actions
    }

    pub fn on_timer_fired(&mut self, timer_id: u64) -> Vec<PttAction> {
        let mut actions = Vec::new();
        let gen = self.session_gen;

        if self.pre_key_timer == Some((timer_id, gen)) {
            self.pre_key_timer = None;
            if matches!(self.state, PttState::Holding | PttState::Locked) {
                self.fire_dictation_start(&mut actions);
            }
            return actions;
        }

        if self.start_double_tap_timer == Some((timer_id, gen)) {
            self.start_double_tap_timer = None;
            self.start_double_tap_pending = false;
            if let Some(hk) = self.active_hotkey {
                emit_single_tap(&mut actions, hk);
            }
            if !self.stop_requested_after_start_tap {
                return actions;
            }
            self.stop_requested_after_start_tap = false;
            if self.pending_cancel_after_start_tap {
                let send_esc = self.active_cancel_sends_esc;
                self.pending_cancel_after_start_tap = false;
                let async_stop = self.stop_dictation_key(&mut actions, true);
                if async_stop {
                    self.pending_cancel_after_start_tap = send_esc;
                } else {
                    self.finish_after_stop(&mut actions, send_esc);
                }
            } else if self.state == PttState::TailHold {
                self.schedule_tail_hold(&mut actions);
            }
            return actions;
        }

        if self.tail_timer == Some((timer_id, gen)) {
            self.tail_timer = None;
            if self.state != PttState::TailHold {
                return actions;
            }
            let async_stop = self.stop_dictation_key(&mut actions, true);
            if !async_stop {
                self.finish_after_stop(&mut actions, false);
            }
            return actions;
        }

        if self.stop_double_tap_timer == Some((timer_id, gen)) {
            self.stop_double_tap_timer = None;
            self.stop_double_tap_pending = false;
            if let Some(hk) = self.active_hotkey {
                emit_single_tap(&mut actions, hk);
            }
            let send_esc = self.pending_cancel_after_start_tap;
            self.pending_cancel_after_start_tap = false;
            self.finish_after_stop(&mut actions, send_esc);
            return actions;
        }

        if self.auto_send_timer == Some((timer_id, gen)) {
            self.auto_send_timer = None;
            if self.state != PttState::AutoSending {
                return actions;
            }
            actions.push(PttAction::KeyDown {
                mod_mask: 0,
                hid_usage: HID_ENTER,
            });
            actions.push(PttAction::KeyUp {
                mod_mask: 0,
                hid_usage: HID_ENTER,
            });
            self.zone = PttZone::Normal;
            self.active_hotkey = None;
            self.active_using_phone_mic = false;
            self.mic_unmuted = false;
            self.set_state(&mut actions, PttState::Idle);
        }

        actions
    }

    fn begin_new_session(&mut self, actions: &mut Vec<PttAction>, options: PttStartOptions) {
        self.session_gen += 1;
        self.active_hotkey = Some(options.hotkey);
        self.active_using_phone_mic = options.using_phone_mic;
        self.mic_unmuted = false;
        self.active_tail_hold_ms = clamp_tail_hold_ms(options.tail_hold_ms);
        self.active_auto_send_delay_ms = clamp_auto_send_delay_ms(options.auto_send_delay_ms);
        self.active_cancel_sends_esc = options.cancel_sends_esc;
        self.dictation_started = false;
        self.hold_key_down_sent = false;
        self.pending_auto_send = false;
        self.start_double_tap_pending = false;
        self.stop_requested_after_start_tap = false;
        self.pending_cancel_after_start_tap = false;
        self.stop_double_tap_pending = false;
        self.pending_start = None;
        self.zone = PttZone::Normal;
        self.set_state(actions, PttState::Holding);

        if self.active_using_phone_mic {
            self.mic_unmuted = true;
            actions.push(PttAction::SetMicMuted { muted: false });
            self.schedule_slot(actions, TimerSlot::PreKeyStart, PRE_KEY_DELAY_MS);
        } else {
            self.fire_dictation_start(actions);
        }
    }

    fn cancel_active_utterance(&mut self, actions: &mut Vec<PttAction>) {
        if self.start_double_tap_pending {
            // Mute immediately while keeping start double-tap completion balanced.
            if self.mic_unmuted {
                self.mic_unmuted = false;
                actions.push(PttAction::SetMicMuted { muted: true });
            }
            self.stop_requested_after_start_tap = true;
            self.pending_cancel_after_start_tap = true;
            self.pending_auto_send = false;
            self.zone = PttZone::Cancel;
            self.set_state(actions, PttState::Stopping);
            return;
        }
        let send_esc = self.active_cancel_sends_esc;
        self.cancel_slot(actions, TimerSlot::PreKeyStart);
        self.cancel_slot(actions, TimerSlot::Tail);
        self.cancel_slot(actions, TimerSlot::AutoSend);
        self.pending_auto_send = false;
        self.zone = PttZone::Normal;

        if self.dictation_started {
            let async_stop = self.stop_dictation_key(actions, true);
            if async_stop {
                if self.mic_unmuted {
                    self.mic_unmuted = false;
                    actions.push(PttAction::SetMicMuted { muted: true });
                }
                self.pending_cancel_after_start_tap = send_esc;
                return;
            }
        }
        self.session_gen += 1;
        if self.mic_unmuted {
            self.mic_unmuted = false;
            actions.push(PttAction::SetMicMuted { muted: true });
        }
        self.active_hotkey = None;
        self.active_using_phone_mic = false;
        self.set_state(actions, PttState::Idle);
        if send_esc {
            actions.push(PttAction::KeyDown {
                mod_mask: 0,
                hid_usage: HID_ESC,
            });
            actions.push(PttAction::KeyUp {
                mod_mask: 0,
                hid_usage: HID_ESC,
            });
        }
    }

    fn begin_tail_hold(&mut self, actions: &mut Vec<PttAction>, auto_send_enter: bool) {
        if !self.dictation_started {
            self.session_gen += 1;
            self.cancel_all_timers(actions);
            if self.mic_unmuted {
                self.mic_unmuted = false;
                actions.push(PttAction::SetMicMuted { muted: true });
            }
            self.zone = PttZone::Normal;
            self.pending_auto_send = false;
            self.active_hotkey = None;
            self.active_using_phone_mic = false;
            self.set_state(actions, PttState::Idle);
            return;
        }
        if self.start_double_tap_pending {
            self.stop_requested_after_start_tap = true;
            self.pending_cancel_after_start_tap = false;
            self.pending_auto_send = auto_send_enter;
            self.zone = if auto_send_enter {
                PttZone::Send
            } else {
                PttZone::Normal
            };
            self.set_state(actions, PttState::TailHold);
            return;
        }
        self.cancel_slot(actions, TimerSlot::PreKeyStart);
        self.cancel_slot(actions, TimerSlot::Tail);
        self.cancel_slot(actions, TimerSlot::AutoSend);
        self.pending_auto_send = auto_send_enter;
        self.zone = if auto_send_enter {
            PttZone::Send
        } else {
            PttZone::Normal
        };
        self.set_state(actions, PttState::TailHold);
        self.schedule_tail_hold(actions);
    }

    fn schedule_tail_hold(&mut self, actions: &mut Vec<PttAction>) {
        let delay = self.active_tail_hold_ms;
        self.schedule_slot(actions, TimerSlot::Tail, delay);
    }

    fn finish_after_stop(&mut self, actions: &mut Vec<PttAction>, send_cancel_esc: bool) {
        if self.mic_unmuted {
            self.mic_unmuted = false;
            actions.push(PttAction::SetMicMuted { muted: true });
        }
        if send_cancel_esc {
            self.pending_cancel_after_start_tap = false;
            self.pending_auto_send = false;
            let queued = self.pending_start.take();
            self.zone = PttZone::Normal;
            self.active_hotkey = None;
            self.active_using_phone_mic = false;
            self.set_state(actions, PttState::Idle);
            actions.push(PttAction::KeyDown {
                mod_mask: 0,
                hid_usage: HID_ESC,
            });
            actions.push(PttAction::KeyUp {
                mod_mask: 0,
                hid_usage: HID_ESC,
            });
            if let Some(q) = queued {
                self.begin_new_session(actions, q);
            }
            return;
        }
        if let Some(q) = self.pending_start.take() {
            self.pending_auto_send = false;
            self.active_hotkey = None;
            self.active_using_phone_mic = false;
            self.begin_new_session(actions, q);
            return;
        }
        if self.pending_auto_send {
            self.pending_auto_send = false;
            self.zone = PttZone::Send;
            self.set_state(actions, PttState::AutoSending);
            let delay = self.active_auto_send_delay_ms;
            self.schedule_slot(actions, TimerSlot::AutoSend, delay);
        } else {
            self.zone = PttZone::Normal;
            self.active_hotkey = None;
            self.active_using_phone_mic = false;
            self.set_state(actions, PttState::Idle);
        }
    }

    fn fire_dictation_start(&mut self, actions: &mut Vec<PttAction>) {
        let Some(hk) = self.active_hotkey else {
            return;
        };
        if self.dictation_started {
            return;
        }
        self.dictation_started = true;
        match hk.trigger_mode {
            TriggerMode::Hold => {
                self.hold_key_down_sent = true;
                actions.push(PttAction::KeyDown {
                    mod_mask: hk.mod_mask,
                    hid_usage: hk.hid_usage,
                });
            }
            TriggerMode::TapToggle => {
                emit_single_tap(actions, hk);
            }
            TriggerMode::DoubleTapToggle => {
                emit_single_tap(actions, hk);
                self.start_double_tap_pending = true;
                let gap = self.double_tap_gap_ms;
                self.schedule_slot(actions, TimerSlot::StartDoubleTap, gap);
            }
        }
    }

    fn stop_dictation_key(
        &mut self,
        actions: &mut Vec<PttAction>,
        allow_async_double_tap: bool,
    ) -> bool {
        let Some(hk) = self.active_hotkey else {
            return false;
        };
        if !self.dictation_started {
            return false;
        }
        self.dictation_started = false;
        match hk.trigger_mode {
            TriggerMode::Hold => {
                if self.hold_key_down_sent {
                    self.hold_key_down_sent = false;
                    actions.push(PttAction::KeyUp {
                        mod_mask: hk.mod_mask,
                        hid_usage: hk.hid_usage,
                    });
                }
                false
            }
            TriggerMode::TapToggle => {
                emit_single_tap(actions, hk);
                false
            }
            TriggerMode::DoubleTapToggle => {
                emit_single_tap(actions, hk);
                if !allow_async_double_tap {
                    emit_single_tap(actions, hk);
                    return false;
                }
                self.stop_double_tap_pending = true;
                self.set_state(actions, PttState::Stopping);
                let gap = self.double_tap_gap_ms;
                self.schedule_slot(actions, TimerSlot::StopDoubleTap, gap);
                true
            }
        }
    }

    fn slot_mut(&mut self, slot: TimerSlot) -> &mut Option<(u64, u64)> {
        match slot {
            TimerSlot::PreKeyStart => &mut self.pre_key_timer,
            TimerSlot::StartDoubleTap => &mut self.start_double_tap_timer,
            TimerSlot::Tail => &mut self.tail_timer,
            TimerSlot::StopDoubleTap => &mut self.stop_double_tap_timer,
            TimerSlot::AutoSend => &mut self.auto_send_timer,
        }
    }

    fn schedule_slot(&mut self, actions: &mut Vec<PttAction>, slot: TimerSlot, delay_ms: i64) {
        self.cancel_slot(actions, slot);
        let id = self.next_timer_id;
        self.next_timer_id += 1;
        let gen = self.session_gen;
        *self.slot_mut(slot) = Some((id, gen));
        actions.push(PttAction::ScheduleTimer {
            id,
            kind: slot.kind(),
            delay_ms,
        });
    }

    fn cancel_slot(&mut self, actions: &mut Vec<PttAction>, slot: TimerSlot) {
        if let Some((id, _)) = self.slot_mut(slot).take() {
            actions.push(PttAction::CancelTimer { id });
        }
    }

    fn cancel_all_timers(&mut self, actions: &mut Vec<PttAction>) {
        self.cancel_slot(actions, TimerSlot::PreKeyStart);
        self.cancel_slot(actions, TimerSlot::StartDoubleTap);
        self.cancel_slot(actions, TimerSlot::Tail);
        self.cancel_slot(actions, TimerSlot::StopDoubleTap);
        self.cancel_slot(actions, TimerSlot::AutoSend);
    }

    fn set_state(&mut self, actions: &mut Vec<PttAction>, next: PttState) {
        self.state = next;
        actions.push(PttAction::StateChanged {
            state: self.state,
            zone: self.zone,
        });
    }
}

#[derive(Debug, Clone, Copy)]
enum TimerSlot {
    PreKeyStart,
    StartDoubleTap,
    Tail,
    StopDoubleTap,
    AutoSend,
}

impl TimerSlot {
    const fn kind(self) -> PttTimerKind {
        match self {
            Self::PreKeyStart => PttTimerKind::PreKeyStart,
            Self::StartDoubleTap => PttTimerKind::StartDoubleTap,
            Self::Tail => PttTimerKind::TailHold,
            Self::StopDoubleTap => PttTimerKind::StopDoubleTap,
            Self::AutoSend => PttTimerKind::AutoSend,
        }
    }
}

fn emit_single_tap(actions: &mut Vec<PttAction>, hk: HotkeyConfig) {
    actions.push(PttAction::KeyDown {
        mod_mask: hk.mod_mask,
        hid_usage: hk.hid_usage,
    });
    actions.push(PttAction::KeyUp {
        mod_mask: hk.mod_mask,
        hid_usage: hk.hid_usage,
    });
}
