//! Multi-touch pointer snapshot tracker emitting committed Basic Input frames.
//!
//! Equivalent to `apps/common/include/deskmate/platform/input_frames.hpp` and
//! `apps/common/src/input_frames.cpp`.

use std::collections::{BTreeMap, BTreeSet};

use deskmate_protocol::protocol::{
    InputEvent, InputKind, K_INPUT_FLAG_CONTACT_COUNT_MASK, K_INPUT_FLAG_CONTACT_COUNT_SHIFT,
    K_INPUT_FLAG_FRAME_COMMIT, K_INPUT_FLAG_MULTI_TOUCH_FRAME, K_INPUT_FLAG_PRIMARY_BUTTON,
};

/// Single pointer entry inside a complete touch snapshot.
#[derive(Debug, Clone, Copy, PartialEq, Default)]
pub struct TouchSample {
    pub pointer_id: i32,
    pub x: f32,
    pub y: f32,
    pub pressed: bool,
}

fn clamp_unit(value: f32) -> f32 {
    if !value.is_finite() {
        return 0.0;
    }
    value.clamp(0.0, 1.0)
}

/// Encodes `active_contacts` (saturated to 15) alongside the multi-touch frame flag.
#[must_use]
pub fn input_flags_with_contact_count(base_flags: u16, active_contacts: usize) -> u16 {
    let count = (active_contacts.min(15) as u16) << K_INPUT_FLAG_CONTACT_COUNT_SHIFT;
    base_flags | K_INPUT_FLAG_MULTI_TOUCH_FRAME | (count & K_INPUT_FLAG_CONTACT_COUNT_MASK)
}

#[derive(Debug, Clone, Copy, PartialEq, Default)]
struct Position {
    x: f32,
    y: f32,
}

/// Converts a complete MotionEvent/XComponent pointer snapshot into the 28-byte
/// Basic Input frames used by the desktop hosts. Pointer IDs are remapped to
/// stable `0..9` slots, and every emitted packet carries the multi-touch frame,
/// active contact count, primary button, and frame-commit flags.
#[derive(Debug, Clone)]
pub struct TouchTracker {
    max_contacts: u8,
    width: u32,
    height: u32,
    slots: BTreeMap<i32, u8>,
    positions: BTreeMap<u8, Position>,
    primary_slot: i32,
}

impl Default for TouchTracker {
    fn default() -> Self {
        Self::new(10)
    }
}

impl TouchTracker {
    #[must_use]
    pub fn new(max_contacts: u8) -> Self {
        Self {
            max_contacts: max_contacts.clamp(1, 10),
            width: 0,
            height: 0,
            slots: BTreeMap::new(),
            positions: BTreeMap::new(),
            primary_slot: -1,
        }
    }

    pub fn set_viewport(&mut self, width: u32, height: u32) {
        self.width = width;
        self.height = height;
    }

    #[must_use]
    pub const fn viewport_width(&self) -> u32 {
        self.width
    }

    #[must_use]
    pub const fn viewport_height(&self) -> u32 {
        self.height
    }

    #[must_use]
    pub fn active_contacts(&self) -> usize {
        self.positions.len()
    }

    pub fn reset(&mut self) {
        self.slots.clear();
        self.positions.clear();
        self.primary_slot = -1;
    }

    fn allocate_slot(&mut self, pointer_id: i32) -> u8 {
        if let Some(&existing) = self.slots.get(&pointer_id) {
            return existing;
        }
        let mut used = [false; 10];
        for &slot in self.slots.values() {
            if slot < self.max_contacts {
                used[slot as usize] = true;
            }
        }
        for (slot_idx, is_used) in used.iter().enumerate().take(self.max_contacts as usize) {
            if !*is_used {
                let slot = slot_idx as u8;
                self.slots.insert(pointer_id, slot);
                return slot;
            }
        }
        0xFF
    }

    fn append_committed_flags(&self, events: &mut [InputEvent], active_count: usize) {
        if events.is_empty() {
            return;
        }
        let last_idx = events.len() - 1;
        for (index, event) in events.iter_mut().enumerate() {
            let mut flags = input_flags_with_contact_count(0, active_count);
            let is_up = matches!(event.kind, InputKind::TouchUp | InputKind::TouchCancel);
            if !is_up && i32::from(event.pointer_id) == self.primary_slot {
                flags |= K_INPUT_FLAG_PRIMARY_BUTTON;
            }
            if index == last_idx {
                flags |= K_INPUT_FLAG_FRAME_COMMIT;
            }
            event.flags = flags;
        }
    }

    pub fn update(&mut self, samples: &[TouchSample], cancel: bool) -> Vec<InputEvent> {
        let mut events = Vec::new();
        if self.width == 0 || self.height == 0 {
            return events;
        }
        if cancel {
            return self.release_all(true);
        }

        let mut present = BTreeSet::new();
        for sample in samples {
            if sample.pressed {
                present.insert(sample.pointer_id);
            }
        }

        let width_f = self.width as f32;
        let height_f = self.height as f32;

        // Release contacts that disappeared from the snapshot or became unpressed
        // before processing newly pressed pointers, matching the HarmonyOS
        // XComponent implementation.
        let to_release: Vec<(i32, u8)> = self
            .slots
            .iter()
            .filter(|(id, _)| !present.contains(id))
            .map(|(&id, &slot)| (id, slot))
            .collect();

        for (pointer_id, slot) in to_release {
            let mut position = self
                .positions
                .get(&slot)
                .copied()
                .unwrap_or(Position { x: 0.5, y: 0.5 });
            for sample in samples {
                if sample.pointer_id == pointer_id && !sample.pressed {
                    position.x = clamp_unit(sample.x / width_f);
                    position.y = clamp_unit(sample.y / height_f);
                    break;
                }
            }
            events.push(InputEvent {
                kind: InputKind::TouchUp,
                pointer_id: slot,
                x: position.x,
                y: position.y,
                ..InputEvent::default()
            });
            self.positions.remove(&slot);
            self.slots.remove(&pointer_id);
        }

        for sample in samples {
            if !sample.pressed {
                continue;
            }
            let slot = self.allocate_slot(sample.pointer_id);
            if slot == 0xFF {
                continue;
            }
            let x = clamp_unit(sample.x / width_f);
            let y = clamp_unit(sample.y / height_f);
            match self.positions.get_mut(&slot) {
                None => {
                    self.positions.insert(slot, Position { x, y });
                    if self.primary_slot < 0 {
                        self.primary_slot = i32::from(slot);
                    }
                    events.push(InputEvent {
                        kind: InputKind::TouchDown,
                        pointer_id: slot,
                        x,
                        y,
                        ..InputEvent::default()
                    });
                }
                Some(previous) => {
                    let dx = x - previous.x;
                    let dy = y - previous.y;
                    *previous = Position { x, y };
                    if dx == 0.0 && dy == 0.0 {
                        continue;
                    }
                    events.push(InputEvent {
                        kind: InputKind::TouchMove,
                        pointer_id: slot,
                        x,
                        y,
                        dx,
                        dy,
                        ..InputEvent::default()
                    });
                }
            }
        }

        if self.primary_slot >= 0 && !self.positions.contains_key(&(self.primary_slot as u8)) {
            self.primary_slot = self
                .positions
                .keys()
                .next()
                .map_or(-1, |&slot| i32::from(slot));
        }

        let active_count = self.positions.len();
        self.append_committed_flags(&mut events, active_count);
        events
    }

    pub fn release_all(&mut self, cancel: bool) -> Vec<InputEvent> {
        let mut events = Vec::with_capacity(self.slots.len());
        let kind = if cancel {
            InputKind::TouchCancel
        } else {
            InputKind::TouchUp
        };
        for &slot in self.slots.values() {
            let pos = self
                .positions
                .get(&slot)
                .copied()
                .unwrap_or(Position { x: 0.5, y: 0.5 });
            events.push(InputEvent {
                kind,
                pointer_id: slot,
                x: pos.x,
                y: pos.y,
                ..InputEvent::default()
            });
        }
        self.slots.clear();
        self.positions.clear();
        self.primary_slot = -1;
        self.append_committed_flags(&mut events, 0);
        events
    }
}
