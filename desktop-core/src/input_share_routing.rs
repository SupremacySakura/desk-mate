use std::collections::BTreeMap;

use crate::capability::HostOs;

// USB HID Keyboard/Keypad usage page (0x07) constants used by default OS conflict checks.
pub const HID_USAGE_D: u16 = 0x07;
pub const HID_USAGE_L: u16 = 0x0F;
pub const HID_USAGE_Q: u16 = 0x14;
pub const HID_USAGE_ESC: u16 = 0x29;
pub const HID_USAGE_SPACE: u16 = 0x2C;
pub const HID_USAGE_DELETE_FORWARD: u16 = 0x4C;

/// User-facing guidance when returning via natural slide-back is unverified.
pub const RETURN_HOTKEY_GUIDANCE: &str = "按快捷键返回本机";
/// User-facing guidance when bidirectional natural edge crossing is verified.
pub const RETURN_BIDIRECTIONAL_GUIDANCE: &str = "滑回边缘或按快捷键返回本机";

/// Bitflags for hotkey modifier keys (T11).
pub struct HotkeyModifiers;

impl HotkeyModifiers {
    pub const CTRL: u8 = 0x01;
    pub const ALT: u8 = 0x02;
    pub const SHIFT: u8 = 0x04;
    pub const META: u8 = 0x08;
    pub const ALL: u8 = Self::CTRL | Self::ALT | Self::SHIFT | Self::META;
}

/// Platform-independent hotkey binding descriptor using USB HID usage codes.
#[derive(Clone, Debug, PartialEq, Eq, Hash)]
pub struct HotkeyCombo {
    pub modifiers: u8,
    pub hid_usage: u16,
    pub display_label: String,
}

impl HotkeyCombo {
    pub fn new(modifiers: u8, hid_usage: u16, display_label: impl Into<String>) -> Self {
        Self {
            modifiers: modifiers & HotkeyModifiers::ALL,
            hid_usage,
            display_label: display_label.into(),
        }
    }

    /// Returns the normalized `(modifiers, hid_usage)` signature used for conflict matching.
    pub const fn key_signature(&self) -> (u8, u16) {
        (self.modifiers & HotkeyModifiers::ALL, self.hid_usage)
    }

    /// Compares physical key combinations ignoring `display_label`.
    pub fn matches(&self, other: &HotkeyCombo) -> bool {
        self.key_signature() == other.key_signature()
    }

    /// Checks whether at least one modifier and a non-zero HID usage are present.
    pub const fn has_modifier_and_key(&self) -> bool {
        (self.modifiers & HotkeyModifiers::ALL) != 0 && self.hid_usage != 0
    }
}

/// Conflict classification when validating or registering hotkeys (T11 / PRD 5.3).
#[derive(Clone, Copy, Debug, PartialEq, Eq, Hash)]
pub enum HotkeyConflictKind {
    None,
    OsReservedSecurity,
    ConflictsWithOtherBinding,
    ExternalToolConflict,
    InvalidNoModifier,
}

/// Routing decision for a local keyboard event while InputShare is active.
#[derive(Clone, Copy, Debug, PartialEq, Eq, Hash)]
pub enum LocalKeyAction {
    EmergencyReclaim,
    ToggleFocus,
    KeepLocalOsSecurity,
    ForwardableToRemote,
}

/// Returns `true` for OS-reserved security / lock / system combos that must stay local.
///
/// - macOS: `Meta+Ctrl+Q` (lock), `Meta+Alt+Esc` (force quit), `Meta+Space` (Spotlight)
/// - Windows: `Meta+L` (lock), `Ctrl+Alt+Del` (SAS)
/// - Unknown: conservatively protects both macOS and Windows reserved combos.
pub fn is_os_reserved_security_combo(host_os: HostOs, combo: &HotkeyCombo) -> bool {
    let sig = combo.key_signature();
    let mac_reserved = sig == (HotkeyModifiers::META | HotkeyModifiers::CTRL, HID_USAGE_Q)
        || sig == (HotkeyModifiers::META | HotkeyModifiers::ALT, HID_USAGE_ESC)
        || sig == (HotkeyModifiers::META, HID_USAGE_SPACE);
    let win_reserved = sig == (HotkeyModifiers::META, HID_USAGE_L)
        || sig
            == (
                HotkeyModifiers::CTRL | HotkeyModifiers::ALT,
                HID_USAGE_DELETE_FORWARD,
            );

    match host_os {
        HostOs::MacOs => mac_reserved,
        HostOs::Windows => win_reserved,
        HostOs::Unknown => mac_reserved || win_reserved,
    }
}

#[derive(Clone, Copy, Debug, PartialEq, Eq)]
enum HotkeySlot {
    Toggle,
    EmergencyReclaim,
}

/// Manages InputShare toggle & emergency reclaim hotkeys with conflict detection (T11).
///
/// Guarantee: InputShare takeover is forbidden whenever `is_reclaim_available()` is `false`.
#[derive(Clone, Debug, PartialEq, Eq)]
pub struct HotkeyRegistry {
    host_os: HostOs,
    toggle_hotkey: Option<HotkeyCombo>,
    emergency_reclaim_hotkey: Option<HotkeyCombo>,
    external_conflicts: Vec<HotkeyCombo>,
}

impl HotkeyRegistry {
    pub fn new(host_os: HostOs) -> Self {
        Self {
            host_os,
            toggle_hotkey: None,
            emergency_reclaim_hotkey: None,
            external_conflicts: Vec::new(),
        }
    }

    pub fn host_os(&self) -> HostOs {
        self.host_os
    }

    pub fn toggle_hotkey(&self) -> Option<&HotkeyCombo> {
        self.toggle_hotkey.as_ref()
    }

    pub fn emergency_reclaim_hotkey(&self) -> Option<&HotkeyCombo> {
        self.emergency_reclaim_hotkey.as_ref()
    }

    pub fn external_conflicts(&self) -> &[HotkeyCombo] {
        &self.external_conflicts
    }

    pub fn set_external_conflicts(&mut self, conflicts: Vec<HotkeyCombo>) {
        self.external_conflicts = conflicts;
    }

    pub fn add_external_conflict(&mut self, conflict: HotkeyCombo) {
        if !self.external_conflicts.iter().any(|c| c.matches(&conflict)) {
            self.external_conflicts.push(conflict);
        }
    }

    pub fn clear_external_conflicts(&mut self) {
        self.external_conflicts.clear();
    }

    pub fn clear_toggle_hotkey(&mut self) {
        self.toggle_hotkey = None;
    }

    pub fn clear_emergency_reclaim_hotkey(&mut self) {
        self.emergency_reclaim_hotkey = None;
    }

    fn detect_conflict(&self, combo: &HotkeyCombo, slot: HotkeySlot) -> HotkeyConflictKind {
        if !combo.has_modifier_and_key() {
            return HotkeyConflictKind::InvalidNoModifier;
        }
        if is_os_reserved_security_combo(self.host_os, combo) {
            return HotkeyConflictKind::OsReservedSecurity;
        }
        let other = match slot {
            HotkeySlot::Toggle => self.emergency_reclaim_hotkey.as_ref(),
            HotkeySlot::EmergencyReclaim => self.toggle_hotkey.as_ref(),
        };
        if other.is_some_and(|existing| existing.matches(combo)) {
            return HotkeyConflictKind::ConflictsWithOtherBinding;
        }
        if self.external_conflicts.iter().any(|ext| ext.matches(combo)) {
            return HotkeyConflictKind::ExternalToolConflict;
        }
        HotkeyConflictKind::None
    }

    /// Previews whether `combo` conflicts when bound to the focus toggle hotkey.
    pub fn check_toggle_conflict(&self, combo: &HotkeyCombo) -> HotkeyConflictKind {
        self.detect_conflict(combo, HotkeySlot::Toggle)
    }

    /// Previews whether `combo` conflicts when bound to the emergency reclaim hotkey.
    pub fn check_emergency_reclaim_conflict(&self, combo: &HotkeyCombo) -> HotkeyConflictKind {
        self.detect_conflict(combo, HotkeySlot::EmergencyReclaim)
    }

    /// Attempts to bind the focus toggle hotkey; leaves existing binding unchanged on conflict.
    pub fn set_toggle_hotkey(&mut self, combo: HotkeyCombo) -> Result<(), HotkeyConflictKind> {
        let conflict = self.detect_conflict(&combo, HotkeySlot::Toggle);
        if conflict != HotkeyConflictKind::None {
            return Err(conflict);
        }
        self.toggle_hotkey = Some(combo);
        Ok(())
    }

    /// Attempts to bind the always-local emergency reclaim hotkey; leaves existing binding unchanged on conflict.
    pub fn set_emergency_reclaim_hotkey(
        &mut self,
        combo: HotkeyCombo,
    ) -> Result<(), HotkeyConflictKind> {
        let conflict = self.detect_conflict(&combo, HotkeySlot::EmergencyReclaim);
        if conflict != HotkeyConflictKind::None {
            return Err(conflict);
        }
        self.emergency_reclaim_hotkey = Some(combo);
        Ok(())
    }

    /// Must return `true` before entering InputShare.
    ///
    /// Re-validates the currently bound emergency reclaim hotkey against OS reserved combos,
    /// the toggle hotkey, and any updated external tool conflicts.
    pub fn is_reclaim_available(&self) -> bool {
        self.emergency_reclaim_hotkey.as_ref().is_some_and(|combo| {
            self.detect_conflict(combo, HotkeySlot::EmergencyReclaim) == HotkeyConflictKind::None
        })
    }

    /// Classifies a local key event with strict always-local safety priority:
    /// OS security combos and emergency reclaim are never forwarded to a remote device.
    pub fn classify_local_key_event(&self, combo: &HotkeyCombo) -> LocalKeyAction {
        if is_os_reserved_security_combo(self.host_os, combo) {
            return LocalKeyAction::KeepLocalOsSecurity;
        }
        if self
            .emergency_reclaim_hotkey
            .as_ref()
            .is_some_and(|reclaim| reclaim.matches(combo))
        {
            return LocalKeyAction::EmergencyReclaim;
        }
        if self
            .toggle_hotkey
            .as_ref()
            .is_some_and(|toggle| toggle.matches(combo))
        {
            return LocalKeyAction::ToggleFocus;
        }
        LocalKeyAction::ForwardableToRemote
    }
}

/// Graduated natural edge crossing capability tier (PRD 5.3 / T36).
#[derive(Clone, Copy, Debug, Default, PartialEq, Eq, PartialOrd, Ord, Hash)]
pub enum EdgeCrossingTier {
    /// Baseline: natural edge crossing disabled; hotkey switching only.
    #[default]
    Tier0HotkeyOnly,
    /// Verified host edge entry only; slide-back disabled until return boundary is verified.
    Tier1HostEdgeEntry,
    /// Both host edge entry and remote slide-back return boundary are verified.
    Tier2BidirectionalVerified,
}

/// Cardinal edge of a host display.
#[derive(Clone, Copy, Debug, PartialEq, Eq, Hash)]
pub enum ScreenEdge {
    Left,
    Right,
    Top,
    Bottom,
}

impl ScreenEdge {
    pub const fn opposite(self) -> Self {
        match self {
            Self::Left => Self::Right,
            Self::Right => Self::Left,
            Self::Top => Self::Bottom,
            Self::Bottom => Self::Top,
        }
    }

    pub const ALL: [ScreenEdge; 4] = [Self::Left, Self::Right, Self::Top, Self::Bottom];
}

/// Host display rectangle in global logical desktop coordinates.
///
/// Supports negative origins (monitors left/above primary), mixed DPI (`scale_factor`),
/// and quarter-turn rotations (`rotation_deg`). Coordinates are expected in post-rotation
/// desktop space matching OS display APIs (`CGDisplayBounds` / `MONITORINFO`).
#[derive(Clone, Copy, Debug, PartialEq)]
pub struct HostDisplayRect {
    pub display_id: u32,
    pub x: f64,
    pub y: f64,
    pub width: f64,
    pub height: f64,
    pub scale_factor: f64,
    pub rotation_deg: u16,
}

impl HostDisplayRect {
    pub fn is_valid(&self) -> bool {
        self.x.is_finite()
            && self.y.is_finite()
            && self.width.is_finite()
            && self.height.is_finite()
            && self.scale_factor.is_finite()
            && self.width > 0.0
            && self.height > 0.0
            && self.scale_factor > 0.0
    }

    pub fn min_x(&self) -> f64 {
        self.x
    }

    pub fn max_x(&self) -> f64 {
        self.x + self.width
    }

    pub fn min_y(&self) -> f64 {
        self.y
    }

    pub fn max_y(&self) -> f64 {
        self.y + self.height
    }

    pub fn edge_range(&self, edge: ScreenEdge) -> (f64, f64) {
        match edge {
            ScreenEdge::Left | ScreenEdge::Right => (self.min_y(), self.max_y()),
            ScreenEdge::Top | ScreenEdge::Bottom => (self.min_x(), self.max_x()),
        }
    }
}

/// Pure input-routing zone adjacent to a host display edge.
///
/// Never creates a virtual display or modifies OS display topology.
#[derive(Clone, Debug, PartialEq)]
pub struct LogicalRemoteZone {
    pub device_id: String,
    pub attached_display_id: u32,
    pub edge: ScreenEdge,
    pub offset_along_edge: f64,
    pub span_length: f64,
    pub crossing_tier: EdgeCrossingTier,
}

/// Host pointer sample used to evaluate natural edge crossing intent.
#[derive(Clone, Copy, Debug, PartialEq)]
pub struct PointerInputSnapshot {
    pub x: f64,
    pub y: f64,
    pub dx: f64,
    pub dy: f64,
    pub buttons_held_mask: u8,
    pub keys_or_modifiers_held: bool,
    pub timestamp_ms: u64,
}

/// Tunable safety thresholds for natural edge crossing.
#[derive(Clone, Copy, Debug, PartialEq)]
pub struct EdgeCrossingConfig {
    pub corner_deadzone_px: f64,
    pub min_dwell_ms: u64,
    pub min_push_px: f64,
    pub edge_tolerance_px: f64,
}

impl Default for EdgeCrossingConfig {
    fn default() -> Self {
        Self {
            corner_deadzone_px: 24.0,
            min_dwell_ms: 60,
            min_push_px: 12.0,
            edge_tolerance_px: 2.0,
        }
    }
}

/// Explicit reason why an edge crossing attempt was blocked.
#[derive(Clone, Copy, Debug, PartialEq, Eq, Hash)]
pub enum EdgeBlockReason {
    TierDisallowsEdgeEntry,
    TierDisallowsSlideBack,
    CornerDeadZone,
    ButtonHeldDragging,
    KeysStillHeld,
    InsufficientDwellOrPush,
    EmptyGapBetweenDisplays,
    TargetDisappeared,
}

/// Output event produced by `EdgeCrossingRouter`.
#[derive(Clone, Debug, PartialEq)]
pub enum EdgeCrossingEvent {
    None,
    /// Natural entry transfers pointer control only; first explicit click transfers keyboard.
    EnterRemotePointerOnly {
        device_id: String,
        entry_ratio: f64,
        return_guidance: &'static str,
    },
    /// Validated return crossing back to the adjacent host display edge (Tier 2 only).
    ReturnToHost {
        host_display_id: u32,
        host_x: f64,
        host_y: f64,
    },
    BlockedReason(EdgeBlockReason),
}

#[derive(Clone, Debug)]
struct EdgePressureState {
    device_id: String,
    started_ms: u64,
    last_ms: u64,
    accumulated_push: f64,
}

const NORM_RETURN_EDGE_TOL: f64 = 0.01;

/// Pure geometry and safety router for graduated bidirectional natural edge crossing (T36).
#[derive(Clone, Debug)]
pub struct EdgeCrossingRouter {
    config: EdgeCrossingConfig,
    host_displays: Vec<HostDisplayRect>,
    zones: BTreeMap<String, LogicalRemoteZone>,
    pressure: Option<EdgePressureState>,
}

impl Default for EdgeCrossingRouter {
    fn default() -> Self {
        Self::new(EdgeCrossingConfig::default())
    }
}

impl EdgeCrossingRouter {
    pub fn new(config: EdgeCrossingConfig) -> Self {
        Self {
            config,
            host_displays: Vec::new(),
            zones: BTreeMap::new(),
            pressure: None,
        }
    }

    pub fn config(&self) -> EdgeCrossingConfig {
        self.config
    }

    pub fn host_displays(&self) -> &[HostDisplayRect] {
        &self.host_displays
    }

    pub fn remote_zone(&self, device_id: &str) -> Option<&LogicalRemoteZone> {
        self.zones.get(device_id)
    }

    /// Replaces the current host display layout (e.g. hotplug, resize, rotation).
    ///
    /// Invalidates and removes any logical remote zones attached to removed displays.
    pub fn update_host_displays(&mut self, displays: Vec<HostDisplayRect>) {
        self.host_displays = displays
            .into_iter()
            .filter(HostDisplayRect::is_valid)
            .collect();
        self.zones.retain(|_, zone| {
            self.host_displays
                .iter()
                .any(|d| d.display_id == zone.attached_display_id)
        });
        if let Some(p) = &self.pressure {
            if !self.zones.contains_key(&p.device_id) {
                self.pressure = None;
            }
        }
    }

    /// Registers or replaces a logical remote crossing zone.
    pub fn set_remote_zone(&mut self, zone: LogicalRemoteZone) {
        if let Some(p) = &self.pressure {
            if p.device_id == zone.device_id {
                self.pressure = None;
            }
        }
        self.zones.insert(zone.device_id.clone(), zone);
    }

    /// Removes a logical remote crossing zone by device ID.
    pub fn remove_remote_zone(&mut self, device_id: &str) {
        self.zones.remove(device_id);
        if self
            .pressure
            .as_ref()
            .is_some_and(|p| p.device_id == device_id)
        {
            self.pressure = None;
        }
    }

    /// Resets any accumulated anti-glance edge dwell/push state.
    pub fn reset_pressure(&mut self) {
        self.pressure = None;
    }

    fn find_host_display(&self, display_id: u32) -> Option<&HostDisplayRect> {
        self.host_displays
            .iter()
            .find(|d| d.display_id == display_id)
    }

    fn clamped_contact_segment(
        host: &HostDisplayRect,
        zone: &LogicalRemoteZone,
    ) -> Option<(f64, f64)> {
        if !zone.offset_along_edge.is_finite()
            || !zone.span_length.is_finite()
            || zone.span_length <= 0.0
        {
            return None;
        }
        let (edge_start, edge_end) = host.edge_range(zone.edge);
        let raw_start = edge_start + zone.offset_along_edge;
        let raw_end = raw_start + zone.span_length;
        let seg_start = raw_start.max(edge_start);
        let seg_end = raw_end.min(edge_end);
        if seg_end > seg_start {
            Some((seg_start, seg_end))
        } else {
            None
        }
    }

    fn edge_coord_and_push(
        host: &HostDisplayRect,
        edge: ScreenEdge,
        snapshot: &PointerInputSnapshot,
        tol: f64,
    ) -> Option<(f64, f64)> {
        match edge {
            ScreenEdge::Right => {
                if (snapshot.x - host.max_x()).abs() <= tol
                    && snapshot.y >= host.min_y() - tol
                    && snapshot.y <= host.max_y() + tol
                    && snapshot.dx > 0.0
                {
                    Some((snapshot.y, snapshot.dx))
                } else {
                    None
                }
            }
            ScreenEdge::Left => {
                if (snapshot.x - host.min_x()).abs() <= tol
                    && snapshot.y >= host.min_y() - tol
                    && snapshot.y <= host.max_y() + tol
                    && snapshot.dx < 0.0
                {
                    Some((snapshot.y, -snapshot.dx))
                } else {
                    None
                }
            }
            ScreenEdge::Bottom => {
                if (snapshot.y - host.max_y()).abs() <= tol
                    && snapshot.x >= host.min_x() - tol
                    && snapshot.x <= host.max_x() + tol
                    && snapshot.dy > 0.0
                {
                    Some((snapshot.x, snapshot.dy))
                } else {
                    None
                }
            }
            ScreenEdge::Top => {
                if (snapshot.y - host.min_y()).abs() <= tol
                    && snapshot.x >= host.min_x() - tol
                    && snapshot.x <= host.max_x() + tol
                    && snapshot.dy < 0.0
                {
                    Some((snapshot.x, -snapshot.dy))
                } else {
                    None
                }
            }
        }
    }

    fn has_adjacent_host_display(
        &self,
        source_display_id: u32,
        edge: ScreenEdge,
        host: &HostDisplayRect,
        pos_along: f64,
        tol: f64,
    ) -> bool {
        self.host_displays
            .iter()
            .filter(|other| other.display_id != source_display_id)
            .any(|other| match edge {
                ScreenEdge::Right => {
                    other.min_x() <= host.max_x() + tol
                        && other.max_x() > host.max_x() + tol
                        && pos_along >= other.min_y() - tol
                        && pos_along <= other.max_y() + tol
                }
                ScreenEdge::Left => {
                    other.max_x() >= host.min_x() - tol
                        && other.min_x() < host.min_x() - tol
                        && pos_along >= other.min_y() - tol
                        && pos_along <= other.max_y() + tol
                }
                ScreenEdge::Bottom => {
                    other.min_y() <= host.max_y() + tol
                        && other.max_y() > host.max_y() + tol
                        && pos_along >= other.min_x() - tol
                        && pos_along <= other.max_x() + tol
                }
                ScreenEdge::Top => {
                    other.max_y() >= host.min_y() - tol
                        && other.min_y() < host.min_y() - tol
                        && pos_along >= other.min_x() - tol
                        && pos_along <= other.max_x() + tol
                }
            })
    }

    fn is_in_corner_deadzone(
        &self,
        host: &HostDisplayRect,
        edge: ScreenEdge,
        pos_along: f64,
    ) -> bool {
        let (edge_start, edge_end) = host.edge_range(edge);
        let dz = self.config.corner_deadzone_px.max(0.0);
        pos_along < edge_start + dz || pos_along > edge_end - dz
    }

    /// Evaluates whether a host pointer sample should naturally enter a remote device zone.
    ///
    /// Never transfers keyboard focus (`EnterRemotePointerOnly`); enforces corner dead-zone,
    /// drag/held-key blocks, adjacent host-display protection, gap blocking, and dwell/push filtering.
    pub fn evaluate_host_pointer_edge(
        &mut self,
        snapshot: &PointerInputSnapshot,
    ) -> EdgeCrossingEvent {
        if !snapshot.x.is_finite()
            || !snapshot.y.is_finite()
            || !snapshot.dx.is_finite()
            || !snapshot.dy.is_finite()
        {
            self.pressure = None;
            return EdgeCrossingEvent::None;
        }

        let tol = self.config.edge_tolerance_px.max(0.0);
        let mut saw_edge_gap_on_zoned_edge = false;
        let mut saw_target_disappeared = false;
        let mut saw_corner_deadzone = false;

        // First pass: check zones whose actual clamped contact segment contains the pointer.
        let mut matched_zone: Option<(LogicalRemoteZone, HostDisplayRect, f64, f64, f64, f64)> =
            None;

        for zone in self.zones.values() {
            let Some(host) = self.find_host_display(zone.attached_display_id).copied() else {
                saw_target_disappeared = true;
                continue;
            };
            let Some((pos_along, push)) =
                Self::edge_coord_and_push(&host, zone.edge, snapshot, tol)
            else {
                continue;
            };

            if self.is_in_corner_deadzone(&host, zone.edge, pos_along) {
                saw_corner_deadzone = true;
                continue;
            }

            // Never hijack crossings into an adjacent physical/virtual host display.
            if self.has_adjacent_host_display(host.display_id, zone.edge, &host, pos_along, tol) {
                continue;
            }

            match Self::clamped_contact_segment(&host, zone) {
                Some((seg_start, seg_end)) if pos_along >= seg_start && pos_along <= seg_end => {
                    matched_zone = Some((zone.clone(), host, seg_start, seg_end, pos_along, push));
                    break;
                }
                _ => {
                    saw_edge_gap_on_zoned_edge = true;
                }
            }
        }

        let Some((zone, _host, seg_start, seg_end, pos_along, push)) = matched_zone else {
            self.pressure = None;
            if saw_corner_deadzone {
                return EdgeCrossingEvent::BlockedReason(EdgeBlockReason::CornerDeadZone);
            }
            if saw_edge_gap_on_zoned_edge {
                return EdgeCrossingEvent::BlockedReason(EdgeBlockReason::EmptyGapBetweenDisplays);
            }
            if saw_target_disappeared && self.host_displays.is_empty() {
                return EdgeCrossingEvent::BlockedReason(EdgeBlockReason::TargetDisappeared);
            }
            return EdgeCrossingEvent::None;
        };

        // Safety gates before dwell/push accumulation.
        if zone.crossing_tier == EdgeCrossingTier::Tier0HotkeyOnly {
            self.pressure = None;
            return EdgeCrossingEvent::BlockedReason(EdgeBlockReason::TierDisallowsEdgeEntry);
        }
        if snapshot.buttons_held_mask != 0 {
            self.pressure = None;
            return EdgeCrossingEvent::BlockedReason(EdgeBlockReason::ButtonHeldDragging);
        }
        if snapshot.keys_or_modifiers_held {
            self.pressure = None;
            return EdgeCrossingEvent::BlockedReason(EdgeBlockReason::KeysStillHeld);
        }

        let (dwell_ms, total_push) = match &mut self.pressure {
            Some(p) if p.device_id == zone.device_id && snapshot.timestamp_ms >= p.last_ms => {
                p.last_ms = snapshot.timestamp_ms;
                p.accumulated_push += push;
                (
                    snapshot.timestamp_ms.saturating_sub(p.started_ms),
                    p.accumulated_push,
                )
            }
            _ => {
                self.pressure = Some(EdgePressureState {
                    device_id: zone.device_id.clone(),
                    started_ms: snapshot.timestamp_ms,
                    last_ms: snapshot.timestamp_ms,
                    accumulated_push: push,
                });
                (0, push)
            }
        };

        if dwell_ms < self.config.min_dwell_ms || total_push < self.config.min_push_px {
            return EdgeCrossingEvent::BlockedReason(EdgeBlockReason::InsufficientDwellOrPush);
        }

        self.pressure = None;
        let span = (seg_end - seg_start).max(f64::EPSILON);
        let entry_ratio = ((pos_along - seg_start) / span).clamp(0.0, 1.0);
        let return_guidance = match zone.crossing_tier {
            EdgeCrossingTier::Tier1HostEdgeEntry => RETURN_HOTKEY_GUIDANCE,
            EdgeCrossingTier::Tier2BidirectionalVerified => RETURN_BIDIRECTIONAL_GUIDANCE,
            EdgeCrossingTier::Tier0HotkeyOnly => unreachable!(),
        };

        EdgeCrossingEvent::EnterRemotePointerOnly {
            device_id: zone.device_id,
            entry_ratio,
            return_guidance,
        }
    }

    /// Evaluates whether a remote pointer sample should slide back onto the adjacent host display.
    ///
    /// - `Tier0HotkeyOnly` and `Tier1HostEdgeEntry` always return `BlockedReason(TierDisallowsSlideBack)`.
    /// - `Tier2BidirectionalVerified` maps clean opposing-edge crossings back to exact host `(x, y)`.
    #[allow(clippy::too_many_arguments)]
    pub fn evaluate_remote_return_edge(
        &self,
        device_id: &str,
        norm_pos_x: f64,
        norm_pos_y: f64,
        push_dx: f64,
        push_dy: f64,
        buttons_held: u8,
        keys_held: bool,
    ) -> EdgeCrossingEvent {
        let Some(zone) = self.zones.get(device_id) else {
            return EdgeCrossingEvent::BlockedReason(EdgeBlockReason::TargetDisappeared);
        };
        let Some(host) = self.find_host_display(zone.attached_display_id) else {
            return EdgeCrossingEvent::BlockedReason(EdgeBlockReason::TargetDisappeared);
        };

        if zone.crossing_tier != EdgeCrossingTier::Tier2BidirectionalVerified {
            return EdgeCrossingEvent::BlockedReason(EdgeBlockReason::TierDisallowsSlideBack);
        }

        if !norm_pos_x.is_finite()
            || !norm_pos_y.is_finite()
            || !push_dx.is_finite()
            || !push_dy.is_finite()
        {
            return EdgeCrossingEvent::None;
        }

        let Some((seg_start, seg_end)) = Self::clamped_contact_segment(host, zone) else {
            return EdgeCrossingEvent::BlockedReason(EdgeBlockReason::EmptyGapBetweenDisplays);
        };

        // Determine opposing edge and parallel normalized coordinate.
        let (on_return_edge, pushing_to_host, norm_along) = match zone.edge.opposite() {
            ScreenEdge::Left => (
                norm_pos_x <= NORM_RETURN_EDGE_TOL,
                push_dx < 0.0,
                norm_pos_y,
            ),
            ScreenEdge::Right => (
                norm_pos_x >= 1.0 - NORM_RETURN_EDGE_TOL,
                push_dx > 0.0,
                norm_pos_y,
            ),
            ScreenEdge::Top => (
                norm_pos_y <= NORM_RETURN_EDGE_TOL,
                push_dy < 0.0,
                norm_pos_x,
            ),
            ScreenEdge::Bottom => (
                norm_pos_y >= 1.0 - NORM_RETURN_EDGE_TOL,
                push_dy > 0.0,
                norm_pos_x,
            ),
        };

        if !on_return_edge || !pushing_to_host {
            return EdgeCrossingEvent::None;
        }
        if buttons_held != 0 {
            return EdgeCrossingEvent::BlockedReason(EdgeBlockReason::ButtonHeldDragging);
        }
        if keys_held {
            return EdgeCrossingEvent::BlockedReason(EdgeBlockReason::KeysStillHeld);
        }

        let host_along = seg_start + norm_along.clamp(0.0, 1.0) * (seg_end - seg_start);
        let (host_x, host_y) = match zone.edge {
            ScreenEdge::Right => (host.max_x(), host_along),
            ScreenEdge::Left => (host.min_x(), host_along),
            ScreenEdge::Bottom => (host_along, host.max_y()),
            ScreenEdge::Top => (host_along, host.min_y()),
        };

        EdgeCrossingEvent::ReturnToHost {
            host_display_id: host.display_id,
            host_x,
            host_y,
        }
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    fn combo(modifiers: u8, hid_usage: u16, label: &str) -> HotkeyCombo {
        HotkeyCombo::new(modifiers, hid_usage, label)
    }

    fn display(
        id: u32,
        x: f64,
        y: f64,
        width: f64,
        height: f64,
        scale: f64,
        rotation_deg: u16,
    ) -> HostDisplayRect {
        HostDisplayRect {
            display_id: id,
            x,
            y,
            width,
            height,
            scale_factor: scale,
            rotation_deg,
        }
    }

    fn ptr(
        x: f64,
        y: f64,
        dx: f64,
        dy: f64,
        buttons: u8,
        keys_held: bool,
        ts: u64,
    ) -> PointerInputSnapshot {
        PointerInputSnapshot {
            x,
            y,
            dx,
            dy,
            buttons_held_mask: buttons,
            keys_or_modifiers_held: keys_held,
            timestamp_ms: ts,
        }
    }

    // --- T11 Hotkey Registry & Safety Tests ---

    #[test]
    fn hotkey_os_reserved_security_combos_rejected_per_os() {
        // macOS
        let mut mac = HotkeyRegistry::new(HostOs::MacOs);
        let mac_lock = combo(
            HotkeyModifiers::META | HotkeyModifiers::CTRL,
            HID_USAGE_Q,
            "Cmd+Ctrl+Q",
        );
        let mac_force_quit = combo(
            HotkeyModifiers::META | HotkeyModifiers::ALT,
            HID_USAGE_ESC,
            "Cmd+Opt+Esc",
        );
        let mac_spotlight = combo(HotkeyModifiers::META, HID_USAGE_SPACE, "Cmd+Space");

        assert!(is_os_reserved_security_combo(HostOs::MacOs, &mac_lock));
        assert!(is_os_reserved_security_combo(
            HostOs::MacOs,
            &mac_force_quit
        ));
        assert!(is_os_reserved_security_combo(HostOs::MacOs, &mac_spotlight));
        assert_eq!(
            mac.set_emergency_reclaim_hotkey(mac_lock.clone()),
            Err(HotkeyConflictKind::OsReservedSecurity)
        );
        assert_eq!(
            mac.set_toggle_hotkey(mac_force_quit),
            Err(HotkeyConflictKind::OsReservedSecurity)
        );
        assert_eq!(
            mac.set_toggle_hotkey(mac_spotlight),
            Err(HotkeyConflictKind::OsReservedSecurity)
        );
        assert!(!mac.is_reclaim_available());

        // Windows
        let mut win = HotkeyRegistry::new(HostOs::Windows);
        let win_lock = combo(HotkeyModifiers::META, HID_USAGE_L, "Win+L");
        let win_sas = combo(
            HotkeyModifiers::CTRL | HotkeyModifiers::ALT,
            HID_USAGE_DELETE_FORWARD,
            "Ctrl+Alt+Del",
        );
        assert!(is_os_reserved_security_combo(HostOs::Windows, &win_lock));
        assert!(is_os_reserved_security_combo(HostOs::Windows, &win_sas));
        assert!(!is_os_reserved_security_combo(HostOs::MacOs, &win_lock));
        assert!(!is_os_reserved_security_combo(HostOs::Windows, &mac_lock));
        assert_eq!(
            win.set_emergency_reclaim_hotkey(win_lock),
            Err(HotkeyConflictKind::OsReservedSecurity)
        );
        assert_eq!(
            win.set_toggle_hotkey(win_sas),
            Err(HotkeyConflictKind::OsReservedSecurity)
        );
        assert!(!win.is_reclaim_available());

        // Unknown OS conservatively blocks both sets.
        assert!(is_os_reserved_security_combo(HostOs::Unknown, &mac_lock));
        assert!(is_os_reserved_security_combo(
            HostOs::Unknown,
            &combo(HotkeyModifiers::META, HID_USAGE_L, "Win+L")
        ));
    }

    #[test]
    fn hotkey_rejects_duplicate_toggle_and_emergency_bindings() {
        let mut reg = HotkeyRegistry::new(HostOs::MacOs);
        let reclaim = combo(
            HotkeyModifiers::CTRL | HotkeyModifiers::ALT,
            HID_USAGE_ESC,
            "Ctrl+Opt+Esc",
        );
        reg.set_emergency_reclaim_hotkey(reclaim.clone()).unwrap();
        assert!(reg.is_reclaim_available());

        // Same key signature with different label must still conflict.
        let dup = combo(
            HotkeyModifiers::CTRL | HotkeyModifiers::ALT,
            HID_USAGE_ESC,
            "⌃⌥⎋",
        );
        assert_eq!(
            reg.set_toggle_hotkey(dup),
            Err(HotkeyConflictKind::ConflictsWithOtherBinding)
        );
        assert!(reg.toggle_hotkey().is_none());

        let toggle = combo(
            HotkeyModifiers::CTRL | HotkeyModifiers::SHIFT,
            HID_USAGE_D,
            "Ctrl+Shift+D",
        );
        reg.set_toggle_hotkey(toggle.clone()).unwrap();
        // Attempting to rebind emergency reclaim onto toggle fails atomically and preserves prior reclaim.
        assert_eq!(
            reg.set_emergency_reclaim_hotkey(toggle),
            Err(HotkeyConflictKind::ConflictsWithOtherBinding)
        );
        assert_eq!(reg.emergency_reclaim_hotkey(), Some(&reclaim));
        assert!(reg.is_reclaim_available());
    }

    #[test]
    fn hotkey_rejects_external_tool_conflict_and_restores_reclaim_on_valid_rebind() {
        let mut reg = HotkeyRegistry::new(HostOs::Windows);
        let ext = combo(
            HotkeyModifiers::CTRL | HotkeyModifiers::ALT,
            HID_USAGE_SPACE,
            "Ctrl+Alt+Space",
        );
        reg.add_external_conflict(ext.clone());

        assert_eq!(
            reg.check_emergency_reclaim_conflict(&ext),
            HotkeyConflictKind::ExternalToolConflict
        );
        assert_eq!(
            reg.set_emergency_reclaim_hotkey(ext.clone()),
            Err(HotkeyConflictKind::ExternalToolConflict)
        );
        assert!(!reg.is_reclaim_available());

        // Valid rebind restores reclaim availability.
        let valid_reclaim = combo(
            HotkeyModifiers::CTRL | HotkeyModifiers::ALT | HotkeyModifiers::SHIFT,
            HID_USAGE_ESC,
            "Ctrl+Alt+Shift+Esc",
        );
        reg.set_emergency_reclaim_hotkey(valid_reclaim.clone())
            .unwrap();
        assert!(reg.is_reclaim_available());

        // If external conflicts update later to collide with the active reclaim binding,
        // `is_reclaim_available()` immediately turns false.
        reg.add_external_conflict(valid_reclaim);
        assert!(!reg.is_reclaim_available());

        // Rebinding to a clean combo restores reclaim availability.
        let clean = combo(
            HotkeyModifiers::CTRL | HotkeyModifiers::ALT,
            HID_USAGE_Q,
            "Ctrl+Alt+Q",
        );
        reg.set_emergency_reclaim_hotkey(clean).unwrap();
        assert!(reg.is_reclaim_available());
    }

    #[test]
    fn hotkey_rejects_missing_modifier_or_zero_usage() {
        let mut reg = HotkeyRegistry::new(HostOs::MacOs);
        assert_eq!(
            reg.set_toggle_hotkey(combo(0, HID_USAGE_Q, "Q")),
            Err(HotkeyConflictKind::InvalidNoModifier)
        );
        assert_eq!(
            reg.set_emergency_reclaim_hotkey(combo(HotkeyModifiers::CTRL, 0, "Ctrl")),
            Err(HotkeyConflictKind::InvalidNoModifier)
        );
        assert!(!reg.is_reclaim_available());
    }

    #[test]
    fn classify_local_key_event_keeps_emergency_and_os_security_local() {
        let mut reg = HotkeyRegistry::new(HostOs::MacOs);
        let reclaim = combo(
            HotkeyModifiers::CTRL | HotkeyModifiers::ALT,
            HID_USAGE_ESC,
            "Ctrl+Opt+Esc",
        );
        let toggle = combo(
            HotkeyModifiers::CTRL | HotkeyModifiers::SHIFT,
            HID_USAGE_D,
            "Ctrl+Shift+D",
        );
        let lock = combo(
            HotkeyModifiers::META | HotkeyModifiers::CTRL,
            HID_USAGE_Q,
            "Cmd+Ctrl+Q",
        );
        let normal = combo(HotkeyModifiers::CTRL, HID_USAGE_L, "Ctrl+L");

        reg.set_emergency_reclaim_hotkey(reclaim.clone()).unwrap();
        reg.set_toggle_hotkey(toggle.clone()).unwrap();

        assert_eq!(
            reg.classify_local_key_event(&lock),
            LocalKeyAction::KeepLocalOsSecurity
        );
        assert_eq!(
            reg.classify_local_key_event(&reclaim),
            LocalKeyAction::EmergencyReclaim
        );
        assert_eq!(
            reg.classify_local_key_event(&toggle),
            LocalKeyAction::ToggleFocus
        );
        assert_eq!(
            reg.classify_local_key_event(&normal),
            LocalKeyAction::ForwardableToRemote
        );

        // Even if an external conflict is added later, reclaim stays local.
        reg.add_external_conflict(reclaim.clone());
        assert_eq!(
            reg.classify_local_key_event(&reclaim),
            LocalKeyAction::EmergencyReclaim
        );
    }

    // --- T36 Graduated Bidirectional Natural Edge Crossing Tests ---

    #[test]
    fn edge_crossing_tier0_blocks_natural_entry_and_slide_back() {
        let mut router = EdgeCrossingRouter::default();
        router.update_host_displays(vec![display(1, 0.0, 0.0, 1920.0, 1080.0, 1.0, 0)]);
        router.set_remote_zone(LogicalRemoteZone {
            device_id: "tab-0".into(),
            attached_display_id: 1,
            edge: ScreenEdge::Right,
            offset_along_edge: 0.0,
            span_length: 1080.0,
            crossing_tier: EdgeCrossingTier::Tier0HotkeyOnly,
        });

        assert_eq!(
            router.evaluate_host_pointer_edge(&ptr(1920.0, 500.0, 20.0, 0.0, 0, false, 100)),
            EdgeCrossingEvent::BlockedReason(EdgeBlockReason::TierDisallowsEdgeEntry)
        );
        assert_eq!(
            router.evaluate_remote_return_edge("tab-0", 0.0, 0.5, -20.0, 0.0, 0, false),
            EdgeCrossingEvent::BlockedReason(EdgeBlockReason::TierDisallowsSlideBack)
        );
    }

    #[test]
    fn edge_crossing_tier1_enters_pointer_only_with_hotkey_guidance_and_blocks_slide_back() {
        let mut router = EdgeCrossingRouter::default();
        router.update_host_displays(vec![display(1, 0.0, 0.0, 1920.0, 1080.0, 1.0, 0)]);
        router.set_remote_zone(LogicalRemoteZone {
            device_id: "tab-1".into(),
            attached_display_id: 1,
            edge: ScreenEdge::Right,
            offset_along_edge: 0.0,
            span_length: 1080.0,
            crossing_tier: EdgeCrossingTier::Tier1HostEdgeEntry,
        });

        // First push starts dwell timer -> blocked as insufficient dwell.
        assert_eq!(
            router.evaluate_host_pointer_edge(&ptr(1920.0, 540.0, 8.0, 0.0, 0, false, 100)),
            EdgeCrossingEvent::BlockedReason(EdgeBlockReason::InsufficientDwellOrPush)
        );
        // Sustained dwell & push crosses pointer-only with explicit hotkey return guidance.
        assert_eq!(
            router.evaluate_host_pointer_edge(&ptr(1920.0, 540.0, 8.0, 0.0, 0, false, 170)),
            EdgeCrossingEvent::EnterRemotePointerOnly {
                device_id: "tab-1".into(),
                entry_ratio: 0.5,
                return_guidance: "按快捷键返回本机",
            }
        );
        // Tier 1 NEVER promises slide-back return.
        assert_eq!(
            router.evaluate_remote_return_edge("tab-1", 0.0, 0.5, -20.0, 0.0, 0, false),
            EdgeCrossingEvent::BlockedReason(EdgeBlockReason::TierDisallowsSlideBack)
        );
    }

    #[test]
    fn edge_crossing_negative_coordinates_left_and_top_monitors() {
        let mut router = EdgeCrossingRouter::default();
        router.update_host_displays(vec![
            display(1, 0.0, 0.0, 1920.0, 1080.0, 1.0, 0),
            display(2, -1440.0, -900.0, 1440.0, 900.0, 2.0, 0),
        ]);
        router.set_remote_zone(LogicalRemoteZone {
            device_id: "left-pad".into(),
            attached_display_id: 2,
            edge: ScreenEdge::Left,
            offset_along_edge: 0.0,
            span_length: 900.0,
            crossing_tier: EdgeCrossingTier::Tier2BidirectionalVerified,
        });
        router.set_remote_zone(LogicalRemoteZone {
            device_id: "top-pad".into(),
            attached_display_id: 2,
            edge: ScreenEdge::Top,
            offset_along_edge: 0.0,
            span_length: 1440.0,
            crossing_tier: EdgeCrossingTier::Tier2BidirectionalVerified,
        });

        // Cross left edge at y = -450 (ratio 0.5 of -900..0).
        assert_eq!(
            router.evaluate_host_pointer_edge(&ptr(-1440.0, -450.0, -10.0, 0.0, 0, false, 10)),
            EdgeCrossingEvent::BlockedReason(EdgeBlockReason::InsufficientDwellOrPush)
        );
        assert_eq!(
            router.evaluate_host_pointer_edge(&ptr(-1440.0, -450.0, -10.0, 0.0, 0, false, 80)),
            EdgeCrossingEvent::EnterRemotePointerOnly {
                device_id: "left-pad".into(),
                entry_ratio: 0.5,
                return_guidance: RETURN_BIDIRECTIONAL_GUIDANCE,
            }
        );
        // Round-trip back from left-pad's RIGHT edge returns to (-1440, -450).
        assert_eq!(
            router.evaluate_remote_return_edge("left-pad", 1.0, 0.5, 15.0, 0.0, 0, false),
            EdgeCrossingEvent::ReturnToHost {
                host_display_id: 2,
                host_x: -1440.0,
                host_y: -450.0,
            }
        );

        // Cross top edge at x = -1080 (ratio 0.25 of -1440..0).
        assert_eq!(
            router.evaluate_host_pointer_edge(&ptr(-1080.0, -900.0, 0.0, -8.0, 0, false, 200)),
            EdgeCrossingEvent::BlockedReason(EdgeBlockReason::InsufficientDwellOrPush)
        );
        assert_eq!(
            router.evaluate_host_pointer_edge(&ptr(-1080.0, -900.0, 0.0, -8.0, 0, false, 270)),
            EdgeCrossingEvent::EnterRemotePointerOnly {
                device_id: "top-pad".into(),
                entry_ratio: 0.25,
                return_guidance: RETURN_BIDIRECTIONAL_GUIDANCE,
            }
        );
        // Round-trip back from top-pad's BOTTOM edge returns to (-1080, -900).
        assert_eq!(
            router.evaluate_remote_return_edge("top-pad", 0.25, 1.0, 0.0, 12.0, 0, false),
            EdgeCrossingEvent::ReturnToHost {
                host_display_id: 2,
                host_x: -1080.0,
                host_y: -900.0,
            }
        );
    }

    #[test]
    fn edge_crossing_mixed_dpi_and_rotated_display_round_trip() {
        let mut router = EdgeCrossingRouter::default();
        // Rotated portrait secondary display (1080x1920 logical, 2x HiDPI, 90 deg)
        router.update_host_displays(vec![
            display(1, 0.0, 0.0, 1920.0, 1080.0, 1.0, 0),
            display(2, -1080.0, -400.0, 1080.0, 1920.0, 2.0, 90),
        ]);
        router.set_remote_zone(LogicalRemoteZone {
            device_id: "portrait-tab".into(),
            attached_display_id: 2,
            edge: ScreenEdge::Bottom,
            offset_along_edge: 100.0,
            span_length: 800.0,
            crossing_tier: EdgeCrossingTier::Tier2BidirectionalVerified,
        });

        // Segment along X is [-980, -180]; x = -580 => entry_ratio = 0.5.
        assert_eq!(
            router.evaluate_host_pointer_edge(&ptr(-580.0, 1520.0, 0.0, 10.0, 0, false, 0)),
            EdgeCrossingEvent::BlockedReason(EdgeBlockReason::InsufficientDwellOrPush)
        );
        let entry =
            router.evaluate_host_pointer_edge(&ptr(-580.0, 1520.0, 0.0, 10.0, 0, false, 65));
        assert_eq!(
            entry,
            EdgeCrossingEvent::EnterRemotePointerOnly {
                device_id: "portrait-tab".into(),
                entry_ratio: 0.5,
                return_guidance: RETURN_BIDIRECTIONAL_GUIDANCE,
            }
        );

        let ret =
            router.evaluate_remote_return_edge("portrait-tab", 0.5, 0.0, 0.0, -10.0, 0, false);
        assert_eq!(
            ret,
            EdgeCrossingEvent::ReturnToHost {
                host_display_id: 2,
                host_x: -580.0,
                host_y: 1520.0,
            }
        );
    }

    #[test]
    fn edge_crossing_rejects_corner_deadzone() {
        let mut router = EdgeCrossingRouter::default();
        router.update_host_displays(vec![display(1, 0.0, 0.0, 1920.0, 1080.0, 1.0, 0)]);
        router.set_remote_zone(LogicalRemoteZone {
            device_id: "tab".into(),
            attached_display_id: 1,
            edge: ScreenEdge::Right,
            offset_along_edge: 0.0,
            span_length: 1080.0,
            crossing_tier: EdgeCrossingTier::Tier2BidirectionalVerified,
        });

        // Top corner (y = 10 < 24) and bottom corner (y = 1070 > 1056) blocked.
        assert_eq!(
            router.evaluate_host_pointer_edge(&ptr(1920.0, 10.0, 20.0, 0.0, 0, false, 100)),
            EdgeCrossingEvent::BlockedReason(EdgeBlockReason::CornerDeadZone)
        );
        assert_eq!(
            router.evaluate_host_pointer_edge(&ptr(1920.0, 1070.0, 20.0, 0.0, 0, false, 200)),
            EdgeCrossingEvent::BlockedReason(EdgeBlockReason::CornerDeadZone)
        );
    }

    #[test]
    fn edge_crossing_rejects_fast_glance_by_and_insufficient_push() {
        let mut router = EdgeCrossingRouter::default();
        router.update_host_displays(vec![display(1, 0.0, 0.0, 1920.0, 1080.0, 1.0, 0)]);
        router.set_remote_zone(LogicalRemoteZone {
            device_id: "tab".into(),
            attached_display_id: 1,
            edge: ScreenEdge::Right,
            offset_along_edge: 0.0,
            span_length: 1080.0,
            crossing_tier: EdgeCrossingTier::Tier2BidirectionalVerified,
        });

        // Fast single-frame glance (push=40 >= 12, dwell=0 < 60) -> rejected.
        assert_eq!(
            router.evaluate_host_pointer_edge(&ptr(1920.0, 500.0, 40.0, 0.0, 0, false, 100)),
            EdgeCrossingEvent::BlockedReason(EdgeBlockReason::InsufficientDwellOrPush)
        );
        // Pointer leaves edge -> pressure resets.
        assert_eq!(
            router.evaluate_host_pointer_edge(&ptr(1800.0, 500.0, -20.0, 0.0, 0, false, 120)),
            EdgeCrossingEvent::None
        );

        // Long dwell with tiny push (push=4 < 12) -> still rejected.
        assert_eq!(
            router.evaluate_host_pointer_edge(&ptr(1920.0, 500.0, 2.0, 0.0, 0, false, 200)),
            EdgeCrossingEvent::BlockedReason(EdgeBlockReason::InsufficientDwellOrPush)
        );
        assert_eq!(
            router.evaluate_host_pointer_edge(&ptr(1920.0, 500.0, 2.0, 0.0, 0, false, 300)),
            EdgeCrossingEvent::BlockedReason(EdgeBlockReason::InsufficientDwellOrPush)
        );
        // Additional push meets threshold and succeeds.
        assert_eq!(
            router.evaluate_host_pointer_edge(&ptr(1920.0, 500.0, 10.0, 0.0, 0, false, 310)),
            EdgeCrossingEvent::EnterRemotePointerOnly {
                device_id: "tab".into(),
                entry_ratio: 500.0 / 1080.0,
                return_guidance: RETURN_BIDIRECTIONAL_GUIDANCE,
            }
        );
    }

    #[test]
    fn edge_crossing_rejects_drag_button_held_and_keys_held() {
        let mut router = EdgeCrossingRouter::default();
        router.update_host_displays(vec![display(1, 0.0, 0.0, 1920.0, 1080.0, 1.0, 0)]);
        router.set_remote_zone(LogicalRemoteZone {
            device_id: "tab".into(),
            attached_display_id: 1,
            edge: ScreenEdge::Right,
            offset_along_edge: 0.0,
            span_length: 1080.0,
            crossing_tier: EdgeCrossingTier::Tier2BidirectionalVerified,
        });

        assert_eq!(
            router.evaluate_host_pointer_edge(&ptr(1920.0, 500.0, 30.0, 0.0, 0x01, false, 100)),
            EdgeCrossingEvent::BlockedReason(EdgeBlockReason::ButtonHeldDragging)
        );
        assert_eq!(
            router.evaluate_host_pointer_edge(&ptr(1920.0, 500.0, 30.0, 0.0, 0, true, 200)),
            EdgeCrossingEvent::BlockedReason(EdgeBlockReason::KeysStillHeld)
        );

        // Return path enforces the same clean-state invariants.
        assert_eq!(
            router.evaluate_remote_return_edge("tab", 0.0, 0.5, -20.0, 0.0, 0x01, false),
            EdgeCrossingEvent::BlockedReason(EdgeBlockReason::ButtonHeldDragging)
        );
        assert_eq!(
            router.evaluate_remote_return_edge("tab", 0.0, 0.5, -20.0, 0.0, 0, true),
            EdgeCrossingEvent::BlockedReason(EdgeBlockReason::KeysStillHeld)
        );
    }

    #[test]
    fn edge_crossing_blocks_empty_gap_outside_zone_contact_segment() {
        let mut router = EdgeCrossingRouter::default();
        router.update_host_displays(vec![display(1, 0.0, 0.0, 1920.0, 1080.0, 1.0, 0)]);
        // Remote zone only occupies y in [200, 600].
        router.set_remote_zone(LogicalRemoteZone {
            device_id: "tab".into(),
            attached_display_id: 1,
            edge: ScreenEdge::Right,
            offset_along_edge: 200.0,
            span_length: 400.0,
            crossing_tier: EdgeCrossingTier::Tier2BidirectionalVerified,
        });

        // y = 800 is outside [200, 600] and not in corner dead-zone -> gap!
        assert_eq!(
            router.evaluate_host_pointer_edge(&ptr(1920.0, 800.0, 20.0, 0.0, 0, false, 100)),
            EdgeCrossingEvent::BlockedReason(EdgeBlockReason::EmptyGapBetweenDisplays)
        );
        // y = 400 is inside [200, 600] -> entry_ratio = 0.5.
        assert_eq!(
            router.evaluate_host_pointer_edge(&ptr(1920.0, 400.0, 10.0, 0.0, 0, false, 200)),
            EdgeCrossingEvent::BlockedReason(EdgeBlockReason::InsufficientDwellOrPush)
        );
        assert_eq!(
            router.evaluate_host_pointer_edge(&ptr(1920.0, 400.0, 10.0, 0.0, 0, false, 280)),
            EdgeCrossingEvent::EnterRemotePointerOnly {
                device_id: "tab".into(),
                entry_ratio: 0.5,
                return_guidance: RETURN_BIDIRECTIONAL_GUIDANCE,
            }
        );
    }

    #[test]
    fn edge_crossing_protects_adjacent_host_monitor_overlap() {
        let mut router = EdgeCrossingRouter::default();
        // Host monitor 2 touches monitor 1's right edge for y in [0, 500].
        router.update_host_displays(vec![
            display(1, 0.0, 0.0, 1920.0, 1080.0, 1.0, 0),
            display(2, 1920.0, 0.0, 1920.0, 500.0, 1.0, 0),
        ]);
        router.set_remote_zone(LogicalRemoteZone {
            device_id: "tab".into(),
            attached_display_id: 1,
            edge: ScreenEdge::Right,
            offset_along_edge: 0.0,
            span_length: 1080.0,
            crossing_tier: EdgeCrossingTier::Tier2BidirectionalVerified,
        });

        // At y = 250, adjacent host monitor 2 owns the shared border -> no remote hijack.
        assert_eq!(
            router.evaluate_host_pointer_edge(&ptr(1920.0, 250.0, 20.0, 0.0, 0, false, 100)),
            EdgeCrossingEvent::None
        );
        assert_eq!(
            router.evaluate_host_pointer_edge(&ptr(1920.0, 250.0, 20.0, 0.0, 0, false, 200)),
            EdgeCrossingEvent::None
        );

        // At y = 750, no host monitor sits across the edge -> remote zone is reachable.
        assert_eq!(
            router.evaluate_host_pointer_edge(&ptr(1920.0, 750.0, 12.0, 0.0, 0, false, 300)),
            EdgeCrossingEvent::BlockedReason(EdgeBlockReason::InsufficientDwellOrPush)
        );
        assert_eq!(
            router.evaluate_host_pointer_edge(&ptr(1920.0, 750.0, 12.0, 0.0, 0, false, 370)),
            EdgeCrossingEvent::EnterRemotePointerOnly {
                device_id: "tab".into(),
                entry_ratio: 750.0 / 1080.0,
                return_guidance: RETURN_BIDIRECTIONAL_GUIDANCE,
            }
        );
    }

    #[test]
    fn edge_crossing_display_hotplug_cleans_up_orphaned_zones() {
        let mut router = EdgeCrossingRouter::default();
        let d1 = display(1, 0.0, 0.0, 1920.0, 1080.0, 1.0, 0);
        let d2 = display(2, 1920.0, 0.0, 1920.0, 1080.0, 1.0, 0);
        router.update_host_displays(vec![d1, d2]);
        router.set_remote_zone(LogicalRemoteZone {
            device_id: "tab-on-d2".into(),
            attached_display_id: 2,
            edge: ScreenEdge::Right,
            offset_along_edge: 0.0,
            span_length: 1080.0,
            crossing_tier: EdgeCrossingTier::Tier2BidirectionalVerified,
        });
        router.set_remote_zone(LogicalRemoteZone {
            device_id: "tab-on-d1".into(),
            attached_display_id: 1,
            edge: ScreenEdge::Left,
            offset_along_edge: 0.0,
            span_length: 1080.0,
            crossing_tier: EdgeCrossingTier::Tier2BidirectionalVerified,
        });

        // Unplug display 2 -> zone attached to display 2 must be invalidated immediately.
        router.update_host_displays(vec![d1]);
        assert!(router.remote_zone("tab-on-d2").is_none());
        assert!(router.remote_zone("tab-on-d1").is_some());
        assert_eq!(
            router.evaluate_remote_return_edge("tab-on-d2", 0.0, 0.5, -20.0, 0.0, 0, false),
            EdgeCrossingEvent::BlockedReason(EdgeBlockReason::TargetDisappeared)
        );
        // Zone on display 1 remains unaffected.
        assert_eq!(
            router.evaluate_remote_return_edge("tab-on-d1", 1.0, 0.5, 20.0, 0.0, 0, false),
            EdgeCrossingEvent::ReturnToHost {
                host_display_id: 1,
                host_x: 0.0,
                host_y: 540.0,
            }
        );
    }

    #[test]
    fn edge_crossing_ignores_non_finite_pointer_and_return_coordinates() {
        let mut router = EdgeCrossingRouter::default();
        router.update_host_displays(vec![display(1, 0.0, 0.0, 1920.0, 1080.0, 1.0, 0)]);
        router.set_remote_zone(LogicalRemoteZone {
            device_id: "tab".into(),
            attached_display_id: 1,
            edge: ScreenEdge::Right,
            offset_along_edge: 0.0,
            span_length: 1080.0,
            crossing_tier: EdgeCrossingTier::Tier2BidirectionalVerified,
        });

        assert_eq!(
            router.evaluate_host_pointer_edge(&ptr(f64::NAN, 500.0, 20.0, 0.0, 0, false, 10)),
            EdgeCrossingEvent::None
        );
        assert_eq!(
            router.evaluate_remote_return_edge("tab", 0.0, f64::INFINITY, -10.0, 0.0, 0, false),
            EdgeCrossingEvent::None
        );
    }
}
