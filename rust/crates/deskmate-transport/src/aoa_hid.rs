//! AOA 2.0 HID lifecycle controller: non-destructive H0 protocol probing,
//! Boot Keyboard (8 B) and Relative Mouse+Wheel (5 B) reports, chunked report
//! descriptor upload, atomic rollback, and idempotent re-entrant teardown.

use std::sync::{Arc, Mutex};

use crate::aoa::{
    is_aoa_hid_protocol_supported, AOA_GET_PROTOCOL, AOA_REGISTER_HID, AOA_SEND_HID_EVENT,
    AOA_SET_HID_REPORT_DESC, AOA_UNREGISTER_HID,
};

// Platform-neutral USB control transfer error codes (aligned with libusb).
pub const USB_ERR_IO: i32 = -1;
pub const USB_ERR_NO_DEVICE: i32 = -4;
pub const USB_ERR_TIMEOUT: i32 = -7;
pub const USB_ERR_PIPE: i32 = -9;

pub const AOA_HID_KEYBOARD_ID: u16 = 1;
pub const AOA_HID_MOUSE_ID: u16 = 2;
pub const AOA_HID_DEFAULT_MAX_CHUNK_SIZE: usize = 64;

/// Standard USB HID 1.11 Boot Keyboard report descriptor (63 bytes).
/// Input report (8 bytes): `[modifiers, reserved, key1..key6]`
/// Output report (1 byte): `[LEDs (5 bits), padding (3 bits)]`
const KEYBOARD_REPORT_DESCRIPTOR: [u8; 63] = [
    0x05, 0x01, // Usage Page (Generic Desktop)
    0x09, 0x06, // Usage (Keyboard)
    0xA1, 0x01, // Collection (Application)
    0x05, 0x07, //   Usage Page (Keyboard/Keypad)
    0x19, 0xE0, //   Usage Minimum (Left Control)
    0x29, 0xE7, //   Usage Maximum (Right GUI)
    0x15, 0x00, //   Logical Minimum (0)
    0x25, 0x01, //   Logical Maximum (1)
    0x75, 0x01, //   Report Size (1)
    0x95, 0x08, //   Report Count (8)
    0x81, 0x02, //   Input (Data, Variable, Absolute) - modifiers
    0x95, 0x01, //   Report Count (1)
    0x75, 0x08, //   Report Size (8)
    0x81, 0x01, //   Input (Constant, Array, Absolute) - reserved
    0x95, 0x05, //   Report Count (5)
    0x75, 0x01, //   Report Size (1)
    0x05, 0x08, //   Usage Page (LEDs)
    0x19, 0x01, //   Usage Minimum (Num Lock)
    0x29, 0x05, //   Usage Maximum (Kana)
    0x91, 0x02, //   Output (Data, Variable, Absolute) - LEDs
    0x95, 0x01, //   Report Count (1)
    0x75, 0x03, //   Report Size (3)
    0x91, 0x01, //   Output (Constant, Array, Absolute) - LED pad
    0x95, 0x06, //   Report Count (6)
    0x75, 0x08, //   Report Size (8)
    0x15, 0x00, //   Logical Minimum (0)
    0x25, 0x65, //   Logical Maximum (101)
    0x05, 0x07, //   Usage Page (Keyboard/Keypad)
    0x19, 0x00, //   Usage Minimum (0)
    0x29, 0x65, //   Usage Maximum (101)
    0x81, 0x00, //   Input (Data, Array, Absolute) - 6 keycodes
    0xC0, //       End Collection
];

/// Standard USB HID Relative Mouse + Vertical/Horizontal Wheel descriptor (67 bytes).
/// Input report (5 bytes): `[buttons, dx, dy, wheel_v, wheel_h]`
const MOUSE_REPORT_DESCRIPTOR: [u8; 67] = [
    0x05, 0x01, //       Usage Page (Generic Desktop)
    0x09, 0x02, //       Usage (Mouse)
    0xA1, 0x01, //       Collection (Application)
    0x09, 0x01, //         Usage (Pointer)
    0xA1, 0x00, //         Collection (Physical)
    0x05, 0x09, //           Usage Page (Button)
    0x19, 0x01, //           Usage Minimum (Button 1)
    0x29, 0x05, //           Usage Maximum (Button 5)
    0x15, 0x00, //           Logical Minimum (0)
    0x25, 0x01, //           Logical Maximum (1)
    0x95, 0x05, //           Report Count (5)
    0x75, 0x01, //           Report Size (1)
    0x81, 0x02, //           Input (Data, Variable, Absolute) - 5 buttons
    0x95, 0x01, //           Report Count (1)
    0x75, 0x03, //           Report Size (3)
    0x81, 0x01, //           Input (Constant) - 3-bit padding
    0x05, 0x01, //           Usage Page (Generic Desktop)
    0x09, 0x30, //           Usage (X)
    0x09, 0x31, //           Usage (Y)
    0x09, 0x38, //           Usage (Wheel)
    0x15, 0x81, //           Logical Minimum (-127)
    0x25, 0x7F, //           Logical Maximum (127)
    0x75, 0x08, //           Report Size (8)
    0x95, 0x03, //           Report Count (3)
    0x81, 0x06, //           Input (Data, Variable, Relative) - dx, dy, wheel_v
    0x05, 0x0C, //           Usage Page (Consumer)
    0x0A, 0x38, 0x02, //     Usage (AC Pan)
    0x15, 0x81, //           Logical Minimum (-127)
    0x25, 0x7F, //           Logical Maximum (127)
    0x75, 0x08, //           Report Size (8)
    0x95, 0x01, //           Report Count (1)
    0x81, 0x06, //           Input (Data, Variable, Relative) - wheel_h
    0xC0, //               End Collection (Physical)
    0xC0, //             End Collection (Application)
];

/// Error codes returned by [`AoaHidController`].
#[derive(Debug, Clone, Copy, PartialEq, Eq)]
#[repr(u8)]
pub enum AoaHidError {
    Ok = 0,
    ProtocolUnsupported,
    TransportUnavailable,
    DeviceDisconnected,
    RegisterFailed,
    DescriptorFailed,
    SendFailed,
    NotRegistered,
    AlreadyTornDown,
    InvalidArgument,
}

/// Returns a stable snake_case identifier for `error`.
#[must_use]
pub const fn aoa_hid_error_name(error: AoaHidError) -> &'static str {
    match error {
        AoaHidError::Ok => "ok",
        AoaHidError::ProtocolUnsupported => "protocol_unsupported",
        AoaHidError::TransportUnavailable => "transport_unavailable",
        AoaHidError::DeviceDisconnected => "device_disconnected",
        AoaHidError::RegisterFailed => "register_failed",
        AoaHidError::DescriptorFailed => "descriptor_failed",
        AoaHidError::SendFailed => "send_failed",
        AoaHidError::NotRegistered => "not_registered",
        AoaHidError::AlreadyTornDown => "already_torn_down",
        AoaHidError::InvalidArgument => "invalid_argument",
    }
}

/// Standard 8-byte USB HID Boot Keyboard report:
/// `[modifiers, reserved, key1, key2, key3, key4, key5, key6]`.
#[derive(Debug, Clone, Copy, PartialEq, Eq, Default)]
pub struct KeyboardHidReport {
    pub modifiers: u8,
    pub keys: [u8; 6],
}

/// Standard 5-byte USB HID Relative Mouse + Vertical/Horizontal Wheel report:
/// `[buttons, dx, dy, wheel_v, wheel_h]`.
#[derive(Debug, Clone, Copy, PartialEq, Eq, Default)]
pub struct MouseHidReport {
    pub buttons: u8,
    pub dx: i8,
    pub dy: i8,
    pub wheel_v: i8,
    pub wheel_h: i8,
}

const fn clamp_rel_axis(value: i8) -> u8 {
    let clamped = if value < -127 { -127 } else { value };
    clamped as u8
}

#[must_use]
pub const fn encode_keyboard_hid_report(report: &KeyboardHidReport) -> [u8; 8] {
    [
        report.modifiers,
        0x00,
        report.keys[0],
        report.keys[1],
        report.keys[2],
        report.keys[3],
        report.keys[4],
        report.keys[5],
    ]
}

#[must_use]
pub const fn encode_mouse_hid_report(report: &MouseHidReport) -> [u8; 5] {
    [
        report.buttons & 0x1F,
        clamp_rel_axis(report.dx),
        clamp_rel_axis(report.dy),
        clamp_rel_axis(report.wheel_v),
        clamp_rel_axis(report.wheel_h),
    ]
}

#[must_use]
pub fn aoa_hid_keyboard_report_descriptor() -> &'static [u8] {
    &KEYBOARD_REPORT_DESCRIPTOR
}

#[must_use]
pub fn aoa_hid_mouse_report_descriptor() -> &'static [u8] {
    &MOUSE_REPORT_DESCRIPTOR
}

/// Evidence summary matching DeskMate v2.5.0 PRD Section 5.1 (H0-H4).
#[derive(Debug, Clone, PartialEq, Eq, Default)]
pub struct AoaHidProbeSummary {
    pub vid: u16,
    pub pid: u16,
    pub protocol_version: u16,
    pub usb_mode: String,
    pub register_ok: bool,
    pub descriptor_ok: bool,
    pub event_ok: bool,
    pub unregister_ok: bool,
    pub coexistence_ok: bool,
    pub failure_reason: String,
}

/// Abstract USB control endpoint interface shared by unit tests and platform
/// backends (libusb, IOKit, WinUSB, OHOS/Android USB host).
///
/// Return value: number of bytes transferred (`>= 0`), or a negative error code
/// (such as [`USB_ERR_NO_DEVICE`], [`USB_ERR_PIPE`], [`USB_ERR_TIMEOUT`], [`USB_ERR_IO`]).
pub trait UsbControlTransport: Send + Sync {
    fn control_in(&self, request: u8, value: u16, index: u16, data: &mut [u8]) -> i32;
    fn control_out(&self, request: u8, value: u16, index: u16, data: &[u8]) -> i32;
}

#[derive(Debug, Clone, Copy, PartialEq, Eq)]
enum ControllerState {
    Idle,
    Registering,
    Registered,
    TornDown,
}

struct Inner {
    transport: Option<Arc<dyn UsbControlTransport>>,
    max_chunk_size: usize,
    state: ControllerState,
    disconnected: bool,
    registered_ids: Vec<u16>,
    active_keyboard: KeyboardHidReport,
    active_mouse_buttons: u8,
}

impl Inner {
    fn transition_to_torn_down(&mut self, disconnected: bool) {
        self.state = ControllerState::TornDown;
        if disconnected {
            self.disconnected = true;
        }
        self.transport = None;
        self.registered_ids.clear();
        self.active_keyboard = KeyboardHidReport::default();
        self.active_mouse_buttons = 0;
    }
}

/// Manages the AOA 2.0 HID lifecycle (register, chunked descriptor upload,
/// atomic rollback, event forwarding, `release_all`, and idempotent teardown).
///
/// Internal mutex guards are never held across [`UsbControlTransport`] calls so
/// re-entrant `unregister_all()` or `on_transport_disconnected()` calls from
/// transport callbacks cannot deadlock.
pub struct AoaHidController {
    inner: Mutex<Inner>,
}

impl AoaHidController {
    /// Creates a new controller with [`AOA_HID_DEFAULT_MAX_CHUNK_SIZE`].
    #[must_use]
    pub fn new(transport: Arc<dyn UsbControlTransport>) -> Self {
        Self::with_max_chunk_size(transport, AOA_HID_DEFAULT_MAX_CHUNK_SIZE)
    }

    /// Creates a new controller with an explicit maximum descriptor chunk size.
    #[must_use]
    pub fn with_max_chunk_size(
        transport: Arc<dyn UsbControlTransport>,
        max_chunk_size: usize,
    ) -> Self {
        Self {
            inner: Mutex::new(Inner {
                transport: Some(transport),
                max_chunk_size,
                state: ControllerState::Idle,
                disconnected: false,
                registered_ids: Vec::new(),
                active_keyboard: KeyboardHidReport::default(),
                active_mouse_buttons: 0,
            }),
        }
    }

    /// Non-destructive H0 query: sends only `AOA_GET_PROTOCOL` (51). Does NOT
    /// register HID devices or emit input events.
    #[must_use]
    pub fn probe_protocol_version(transport: &dyn UsbControlTransport) -> Option<u16> {
        let mut buffer = [0u8; 2];
        let rc = transport.control_in(AOA_GET_PROTOCOL, 0, 0, &mut buffer);
        if rc < 2 {
            return None;
        }
        Some(u16::from_le_bytes(buffer))
    }

    fn rollback_ids(&self, transport: &dyn UsbControlTransport, ids: &[u16]) {
        for &id in ids.iter().rev() {
            let rc = transport.control_out(AOA_UNREGISTER_HID, id, 0, &[]);
            if rc == USB_ERR_NO_DEVICE {
                let mut inner = self.lock_inner();
                inner.transition_to_torn_down(true);
                return;
            }
        }
    }

    fn upload_descriptor(
        &self,
        transport: &dyn UsbControlTransport,
        max_chunk_size: usize,
        hid_id: u16,
        desc: &[u8],
    ) -> Result<(), (AoaHidError, bool)> {
        let mut offset = 0usize;
        while offset < desc.len() {
            {
                let inner = self.lock_inner();
                if inner.state == ControllerState::TornDown {
                    let err = if inner.disconnected {
                        AoaHidError::DeviceDisconnected
                    } else {
                        AoaHidError::AlreadyTornDown
                    };
                    return Err((err, inner.disconnected));
                }
            }
            let chunk_len = max_chunk_size.min(desc.len() - offset);
            let rc = transport.control_out(
                AOA_SET_HID_REPORT_DESC,
                hid_id,
                offset as u16,
                &desc[offset..offset + chunk_len],
            );
            if rc < 0 {
                if rc == USB_ERR_NO_DEVICE {
                    return Err((AoaHidError::DeviceDisconnected, true));
                }
                return Err((AoaHidError::DescriptorFailed, false));
            }
            offset += chunk_len;
        }
        Ok(())
    }

    fn finish_failure(
        &self,
        transport: &dyn UsbControlTransport,
        err: AoaHidError,
        disconnected: bool,
    ) -> AoaHidError {
        let to_rollback = {
            let mut inner = self.lock_inner();
            if disconnected {
                inner.transition_to_torn_down(true);
                Vec::new()
            } else if inner.state == ControllerState::TornDown {
                // unregister_all() or on_transport_disconnected() already took
                // ownership of registered_ids; do not double-unregister.
                Vec::new()
            } else {
                let ids = std::mem::take(&mut inner.registered_ids);
                inner.state = ControllerState::Idle;
                ids
            }
        };
        if !disconnected && !to_rollback.is_empty() {
            self.rollback_ids(transport, &to_rollback);
        }
        err
    }

    /// Registers boot keyboard (`id=1`) and relative mouse+wheel (`id=2`) and
    /// uploads their report descriptors in chunks. If any step fails after a
    /// device ID is registered, already-registered IDs are rolled back via
    /// `AOA_UNREGISTER_HID` (unless the device disconnected with `USB_ERR_NO_DEVICE`).
    #[must_use]
    pub fn register_devices(&self, protocol_version: u16) -> AoaHidError {
        if !is_aoa_hid_protocol_supported(protocol_version) {
            return AoaHidError::ProtocolUnsupported;
        }

        let (transport, max_chunk_size) = {
            let mut inner = self.lock_inner();
            if inner.max_chunk_size == 0 || inner.max_chunk_size > usize::from(u16::MAX) {
                return AoaHidError::InvalidArgument;
            }
            if inner.state == ControllerState::TornDown {
                return if inner.disconnected {
                    AoaHidError::DeviceDisconnected
                } else {
                    AoaHidError::AlreadyTornDown
                };
            }
            if inner.state == ControllerState::Registered {
                return AoaHidError::Ok;
            }
            if inner.state == ControllerState::Registering {
                return AoaHidError::InvalidArgument;
            }
            let Some(transport) = inner.transport.clone() else {
                return AoaHidError::TransportUnavailable;
            };
            inner.state = ControllerState::Registering;
            (transport, inner.max_chunk_size)
        };

        let specs: [(u16, &[u8]); 2] = [
            (AOA_HID_KEYBOARD_ID, aoa_hid_keyboard_report_descriptor()),
            (AOA_HID_MOUSE_ID, aoa_hid_mouse_report_descriptor()),
        ];

        let mut created_ids = Vec::with_capacity(2);
        for (hid_id, descriptor) in specs {
            {
                let inner = self.lock_inner();
                if inner.state == ControllerState::TornDown {
                    let err = if inner.disconnected {
                        AoaHidError::DeviceDisconnected
                    } else {
                        AoaHidError::AlreadyTornDown
                    };
                    let disconnected = inner.disconnected;
                    drop(inner);
                    return self.finish_failure(transport.as_ref(), err, disconnected);
                }
            }

            let reg_rc =
                transport.control_out(AOA_REGISTER_HID, hid_id, descriptor.len() as u16, &[]);
            if reg_rc < 0 {
                let gone = reg_rc == USB_ERR_NO_DEVICE;
                let err = if gone {
                    AoaHidError::DeviceDisconnected
                } else {
                    AoaHidError::RegisterFailed
                };
                return self.finish_failure(transport.as_ref(), err, gone);
            }

            created_ids.push(hid_id);
            let race = {
                let mut inner = self.lock_inner();
                if inner.state == ControllerState::TornDown {
                    Some(inner.disconnected)
                } else {
                    inner.registered_ids.clone_from(&created_ids);
                    None
                }
            };
            if let Some(race_disconnected) = race {
                if !race_disconnected {
                    self.rollback_ids(transport.as_ref(), &[hid_id]);
                }
                return if race_disconnected {
                    AoaHidError::DeviceDisconnected
                } else {
                    AoaHidError::AlreadyTornDown
                };
            }

            if let Err((desc_err, disconnected)) =
                self.upload_descriptor(transport.as_ref(), max_chunk_size, hid_id, descriptor)
            {
                return self.finish_failure(transport.as_ref(), desc_err, disconnected);
            }
        }

        let mut inner = self.lock_inner();
        if inner.state == ControllerState::TornDown {
            return if inner.disconnected {
                AoaHidError::DeviceDisconnected
            } else {
                AoaHidError::AlreadyTornDown
            };
        }
        inner.state = ControllerState::Registered;
        inner.registered_ids = created_ids;
        AoaHidError::Ok
    }

    /// Sends an 8-byte Boot Keyboard report.
    #[must_use]
    pub fn send_keyboard_report(&self, report: &KeyboardHidReport) -> AoaHidError {
        let transport = {
            let inner = self.lock_inner();
            if inner.state == ControllerState::TornDown {
                return AoaHidError::AlreadyTornDown;
            }
            if inner.state != ControllerState::Registered {
                return AoaHidError::NotRegistered;
            }
            let Some(transport) = inner.transport.clone() else {
                return AoaHidError::TransportUnavailable;
            };
            transport
        };

        let bytes = encode_keyboard_hid_report(report);
        let rc = transport.control_out(AOA_SEND_HID_EVENT, AOA_HID_KEYBOARD_ID, 0, &bytes);
        if rc < 0 {
            if rc == USB_ERR_NO_DEVICE {
                let mut inner = self.lock_inner();
                inner.transition_to_torn_down(true);
                return AoaHidError::DeviceDisconnected;
            }
            return AoaHidError::SendFailed;
        }

        let mut inner = self.lock_inner();
        if inner.state == ControllerState::Registered {
            inner.active_keyboard = *report;
        }
        AoaHidError::Ok
    }

    /// Sends a 5-byte Relative Mouse + Vertical/Horizontal Wheel report.
    #[must_use]
    pub fn send_mouse_report(&self, report: &MouseHidReport) -> AoaHidError {
        let transport = {
            let inner = self.lock_inner();
            if inner.state == ControllerState::TornDown {
                return AoaHidError::AlreadyTornDown;
            }
            if inner.state != ControllerState::Registered {
                return AoaHidError::NotRegistered;
            }
            let Some(transport) = inner.transport.clone() else {
                return AoaHidError::TransportUnavailable;
            };
            transport
        };

        let bytes = encode_mouse_hid_report(report);
        let rc = transport.control_out(AOA_SEND_HID_EVENT, AOA_HID_MOUSE_ID, 0, &bytes);
        if rc < 0 {
            if rc == USB_ERR_NO_DEVICE {
                let mut inner = self.lock_inner();
                inner.transition_to_torn_down(true);
                return AoaHidError::DeviceDisconnected;
            }
            return AoaHidError::SendFailed;
        }

        let mut inner = self.lock_inner();
        if inner.state == ControllerState::Registered {
            inner.active_mouse_buttons = report.buttons & 0x1F;
        }
        AoaHidError::Ok
    }

    /// Sends zeroed keyboard and mouse reports to release any held state.
    #[must_use]
    pub fn release_all(&self) -> AoaHidError {
        let kb_err = self.send_keyboard_report(&KeyboardHidReport::default());
        if matches!(
            kb_err,
            AoaHidError::DeviceDisconnected
                | AoaHidError::AlreadyTornDown
                | AoaHidError::NotRegistered
        ) {
            return kb_err;
        }
        let mouse_err = self.send_mouse_report(&MouseHidReport::default());
        if kb_err != AoaHidError::Ok {
            kb_err
        } else {
            mouse_err
        }
    }

    /// Re-entrant safe and idempotent teardown. Unregisters each active HID ID
    /// at most once and transitions permanently to the torn-down state.
    #[must_use]
    pub fn unregister_all(&self) -> AoaHidError {
        let (transport, ids_to_unregister) = {
            let mut inner = self.lock_inner();
            if inner.state == ControllerState::TornDown {
                return AoaHidError::Ok;
            }
            let transport = inner.transport.clone();
            let ids = std::mem::take(&mut inner.registered_ids);
            inner.transition_to_torn_down(false);
            (transport, ids)
        };

        let Some(transport) = transport else {
            return AoaHidError::Ok;
        };
        if ids_to_unregister.is_empty() {
            return AoaHidError::Ok;
        }

        let mut first_error = AoaHidError::Ok;
        for &id in ids_to_unregister.iter().rev() {
            let rc = transport.control_out(AOA_UNREGISTER_HID, id, 0, &[]);
            if rc < 0 {
                if rc == USB_ERR_NO_DEVICE {
                    let mut inner = self.lock_inner();
                    inner.disconnected = true;
                    return AoaHidError::DeviceDisconnected;
                }
                if first_error == AoaHidError::Ok {
                    first_error = AoaHidError::SendFailed;
                }
            }
        }
        first_error
    }

    /// Re-entrant safe and idempotent notification that the underlying transport
    /// is gone. Emits no USB traffic and detaches the transport cleanly.
    pub fn on_transport_disconnected(&self) {
        let mut inner = self.lock_inner();
        inner.transition_to_torn_down(true);
    }

    #[must_use]
    pub fn is_registered(&self) -> bool {
        self.lock_inner().state == ControllerState::Registered
    }

    #[must_use]
    pub fn is_torn_down(&self) -> bool {
        self.lock_inner().state == ControllerState::TornDown
    }

    #[must_use]
    pub fn is_disconnected(&self) -> bool {
        self.lock_inner().disconnected
    }

    #[must_use]
    pub fn active_keyboard_state(&self) -> KeyboardHidReport {
        self.lock_inner().active_keyboard
    }

    #[must_use]
    pub fn active_mouse_buttons(&self) -> u8 {
        self.lock_inner().active_mouse_buttons
    }

    fn lock_inner(&self) -> std::sync::MutexGuard<'_, Inner> {
        self.inner
            .lock()
            .unwrap_or_else(std::sync::PoisonError::into_inner)
    }
}
