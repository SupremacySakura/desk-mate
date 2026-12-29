use std::cmp::Ordering;
use std::collections::BTreeMap;
use std::sync::{Arc, Mutex, OnceLock, Weak};

use deskmate_transport::annex_b::{
    collect_parameter_sets, is_keyframe_nal, is_parameter_set, looks_like_annex_b, split_annex_b,
    to_annex_b,
};
use deskmate_transport::aoa::{
    aoa_device_id, aoa_display_name, aoa_identity_key, encode_aoa_string,
    format_aoa_host_description, format_aoa_host_serial, is_aoa_accessory, is_aoa_hdc_candidate,
    is_aoa_hid_protocol_supported, is_known_mobile_vendor, select_bulk_endpoints, AoaIdentity,
    EndpointDescriptorView, AOA_GET_PROTOCOL, AOA_REGISTER_HID, AOA_SEND_HID_EVENT,
    AOA_SET_HID_REPORT_DESC, AOA_UNREGISTER_HID,
};
use deskmate_transport::aoa_hid::{
    aoa_hid_error_name, aoa_hid_keyboard_report_descriptor, aoa_hid_mouse_report_descriptor,
    encode_keyboard_hid_report, encode_mouse_hid_report, AoaHidController, AoaHidError,
    KeyboardHidReport, MouseHidReport, UsbControlTransport, AOA_HID_KEYBOARD_ID, AOA_HID_MOUSE_ID,
    USB_ERR_IO, USB_ERR_NO_DEVICE, USB_ERR_PIPE, USB_ERR_TIMEOUT,
};
use deskmate_transport::connection_diagnostics::{
    classify_connection_fault, connection_fault_kind_id, ConnectionDiagnosticSignals,
    ConnectionFaultAction, ConnectionFaultKind, DiagnosticHostPlatform,
};
use deskmate_transport::performance_diagnostics::{
    compute_loss_pct, compute_loss_pct_opt, compute_window_fps, format_performance_stage,
    make_performance_stage_snapshot, staged_presentation_label, CounterWindow, FrameIntervalWindow,
    PerformanceStage, RecoveryRequestSource, RecoveryRequestTracker, StagedPerformanceSnapshot,
};
use deskmate_transport::update_json::parse_json;
use deskmate_transport::update_semver::{compare_semver, is_newer_version, parse_semver, SemVer};

const USB_ERR_INVALID_PARAM: i32 = -2;

type OutInterceptor = Box<dyn Fn(u8, u16, u16, &[u8]) -> i32 + Send + Sync>;

#[derive(Debug, Clone)]
struct RecordedTransfer {
    is_in: bool,
    request: u8,
    value: u16,
    index: u16,
    data: Vec<u8>,
}

#[derive(Default)]
struct FakeUsbState {
    protocol_version: u16,
    protocol_error: i32,
    transfers: Vec<RecordedTransfer>,
    expected_desc_size: BTreeMap<u16, usize>,
    received_desc: BTreeMap<u16, Vec<u8>>,
    register_count: BTreeMap<u16, usize>,
    unregister_count: BTreeMap<u16, usize>,
    currently_registered: BTreeMap<u16, bool>,
    events: Vec<(u16, Vec<u8>)>,
}

struct FakeUsbControlTransport {
    state: Mutex<FakeUsbState>,
    out_interceptor: Mutex<Option<OutInterceptor>>,
}

impl FakeUsbControlTransport {
    fn new(protocol_version: u16) -> Arc<Self> {
        Arc::new(Self {
            state: Mutex::new(FakeUsbState {
                protocol_version,
                ..FakeUsbState::default()
            }),
            out_interceptor: Mutex::new(None),
        })
    }

    fn set_interceptor<F>(&self, f: F)
    where
        F: Fn(u8, u16, u16, &[u8]) -> i32 + Send + Sync + 'static,
    {
        *self.out_interceptor.lock().unwrap() = Some(Box::new(f));
    }

    fn state(&self) -> std::sync::MutexGuard<'_, FakeUsbState> {
        self.state.lock().unwrap()
    }
}

impl UsbControlTransport for FakeUsbControlTransport {
    fn control_in(&self, request: u8, value: u16, index: u16, data: &mut [u8]) -> i32 {
        let mut st = self.state.lock().unwrap();
        st.transfers.push(RecordedTransfer {
            is_in: true,
            request,
            value,
            index,
            data: Vec::new(),
        });
        if request == AOA_GET_PROTOCOL {
            if st.protocol_error != 0 {
                return st.protocol_error;
            }
            if data.len() < 2 {
                return USB_ERR_INVALID_PARAM;
            }
            let bytes = st.protocol_version.to_le_bytes();
            data[0] = bytes[0];
            data[1] = bytes[1];
            return 2;
        }
        USB_ERR_PIPE
    }

    fn control_out(&self, request: u8, value: u16, index: u16, data: &[u8]) -> i32 {
        {
            let mut st = self.state.lock().unwrap();
            st.transfers.push(RecordedTransfer {
                is_in: false,
                request,
                value,
                index,
                data: data.to_vec(),
            });
        }

        // Release both mutexes before invoking the interceptor so re-entrant
        // controller calls inside the callback behave identically to C++.
        let intercept_rc = {
            let guard = self.out_interceptor.lock().unwrap();
            guard.as_ref().map_or(0, |f| f(request, value, index, data))
        };
        if intercept_rc != 0 {
            return intercept_rc;
        }

        let mut st = self.state.lock().unwrap();
        match request {
            AOA_REGISTER_HID => {
                st.expected_desc_size.insert(value, usize::from(index));
                st.received_desc.insert(value, vec![0; usize::from(index)]);
                *st.register_count.entry(value).or_insert(0) += 1;
                st.currently_registered.insert(value, true);
                0
            }
            AOA_SET_HID_REPORT_DESC => {
                let Some(buf) = st.received_desc.get_mut(&value) else {
                    return USB_ERR_PIPE;
                };
                let start = usize::from(index);
                if start + data.len() > buf.len() {
                    return USB_ERR_IO;
                }
                buf[start..start + data.len()].copy_from_slice(data);
                data.len() as i32
            }
            AOA_SEND_HID_EVENT => {
                if !st
                    .currently_registered
                    .get(&value)
                    .copied()
                    .unwrap_or(false)
                {
                    return USB_ERR_PIPE;
                }
                st.events.push((value, data.to_vec()));
                data.len() as i32
            }
            AOA_UNREGISTER_HID => {
                *st.unregister_count.entry(value).or_insert(0) += 1;
                st.currently_registered.insert(value, false);
                0
            }
            _ => USB_ERR_PIPE,
        }
    }
}

// --- Annex-B tests ---

#[test]
fn annex_b_parameter_set_collection() {
    let h264: [u8; 22] = [
        0x00, 0x00, 0x00, 0x01, 0x67, 0x42, 0x00, 0x1F, // SPS
        0x00, 0x00, 0x01, 0x68, 0xCE, 0x3C, 0x80, // PPS
        0x00, 0x00, 0x00, 0x01, 0x65, 0x88, 0x84, // IDR
    ];
    assert!(looks_like_annex_b(&h264));
    let units = split_annex_b(&h264);
    assert_eq!(units.len(), 3);
    let sets = collect_parameter_sets(&h264, false);
    assert_eq!(
        sets,
        vec![
            0x00, 0x00, 0x00, 0x01, 0x67, 0x42, 0x00, 0x1F, //
            0x00, 0x00, 0x00, 0x01, 0x68, 0xCE, 0x3C, 0x80,
        ]
    );
    assert!(is_keyframe_nal(0x65, false));
    assert!(!is_keyframe_nal(0x41, false));
    // HEVC VPS/SPS/PPS and IRAP keyframe checks
    assert!(is_parameter_set(32 << 1, true));
    assert!(is_parameter_set(33 << 1, true));
    assert!(is_parameter_set(34 << 1, true));
    assert!(!is_parameter_set(1 << 1, true));
    assert!(is_keyframe_nal(19 << 1, true));
    assert!(!is_keyframe_nal(1 << 1, true));
}

#[test]
fn avcc_conversion_to_annex_b() {
    let avcc: [u8; 19] = [
        0x00, 0x00, 0x00, 0x03, 0x67, 0x42, 0x00, //
        0x00, 0x00, 0x00, 0x02, 0x68, 0xCE, //
        0x00, 0x00, 0x00, 0x02, 0x65, 0x88,
    ];
    let annex_b = to_annex_b(&avcc, false);
    assert_eq!(annex_b.len(), avcc.len());
    assert!(looks_like_annex_b(&annex_b));
    assert_eq!(split_annex_b(&annex_b).len(), 3);
    assert!(!collect_parameter_sets(&annex_b, false).is_empty());
}

#[test]
fn to_annex_b_length_prefix_collision_and_passthrough() {
    let annex4 = vec![0x00, 0x00, 0x00, 0x01, 0x40, 0x01, 0x0C, 0x01, 0xFF, 0xFF];
    assert_eq!(to_annex_b(&annex4, true), annex4);

    let annex3 = vec![0x00, 0x00, 0x01, 0x40, 0x01, 0x0C, 0x01, 0xFF, 0xFF];
    assert_eq!(to_annex_b(&annex3, true), annex3);

    let make_hvcc_and_expected = |lengths: &[usize]| {
        let mut hvcc = Vec::new();
        let mut expected = Vec::new();
        for (idx, &len) in lengths.iter().enumerate() {
            hvcc.extend_from_slice(&(len as u32).to_be_bytes());
            expected.extend_from_slice(&[0x00, 0x00, 0x00, 0x01]);
            for i in 0..len {
                let b = (((i * 29) + idx + 5) & 0xFF) as u8;
                hvcc.push(b);
                expected.push(b);
            }
        }
        (hvcc, expected)
    };

    for len in [256usize, 322, 483, 511] {
        let (hvcc, expected) = make_hvcc_and_expected(&[len]);
        assert_eq!(to_annex_b(&hvcc, true), expected);
    }
    let (hvcc, expected) = make_hvcc_and_expected(&[483, 100]);
    assert_eq!(to_annex_b(&hvcc, true), expected);
}

// --- AOA tests ---

#[test]
fn aoa_identity_prefers_serial_then_port() {
    let serial_device = AoaIdentity {
        bus: 2,
        address: 7,
        port_path: "2:1.1".to_string(),
        serial: "MATEPAD-001".to_string(),
        product: "MatePad Pro".to_string(),
        ..AoaIdentity::default()
    };
    assert_eq!(aoa_device_id(&serial_device), "usb:MATEPAD-001");
    assert_eq!(aoa_display_name(&serial_device), "MatePad Pro");
    assert_eq!(aoa_identity_key(&serial_device), "port:2:1.1");

    let port_device = AoaIdentity {
        bus: 2,
        address: 8,
        port_path: "2:1.2".to_string(),
        product: "Mate 80".to_string(),
        ..AoaIdentity::default()
    };
    assert_eq!(aoa_device_id(&port_device), "usb:port:2:1.2");
    assert_ne!(aoa_device_id(&serial_device), aoa_device_id(&port_device));

    let fallback = AoaIdentity {
        bus: 0x0A,
        address: 0x0F,
        ..AoaIdentity::default()
    };
    assert_eq!(aoa_device_id(&fallback), "usb:0a:0f");
    assert_eq!(aoa_display_name(&fallback), "DeskMate device");
}

#[test]
fn aoa_ids_and_endpoint_selection() {
    assert!(!is_aoa_hid_protocol_supported(1));
    assert!(is_aoa_hid_protocol_supported(2));
    assert!(is_aoa_hdc_candidate(0x12D1, 0x5000));
    assert!(!is_aoa_hdc_candidate(0x18D1, 0x2D00));
    assert!(is_aoa_accessory(0x18D1, 0x2D00));
    assert!(is_aoa_accessory(0x18D1, 0x2D05));
    assert!(!is_aoa_accessory(0x18D1, 0x2D06));

    let endpoints = [
        EndpointDescriptorView {
            interface_number: 0,
            attributes: 0x03,
            address: 0x81,
        },
        EndpointDescriptorView {
            interface_number: 1,
            attributes: 0x02,
            address: 0x02,
        },
        EndpointDescriptorView {
            interface_number: 1,
            attributes: 0x02,
            address: 0x82,
        },
        EndpointDescriptorView {
            interface_number: 1,
            attributes: 0x02,
            address: 0x83,
        },
        EndpointDescriptorView {
            interface_number: 2,
            attributes: 0x02,
            address: 0x04,
        },
    ];
    let pair = select_bulk_endpoints(&endpoints).expect("bulk pair should be found");
    assert_eq!(pair.interface_number, 1);
    assert_eq!(pair.endpoint_in, 0x82);
    assert_eq!(pair.endpoint_out, 0x02);

    assert_eq!(encode_aoa_string("DM"), vec![0x44, 0x4D, 0x00]);
    assert_eq!(
        encode_aoa_string("DeskMate"),
        vec![b'D', b'e', b's', b'k', b'M', b'a', b't', b'e', 0x00]
    );
}

#[test]
fn aoa_host_identity_formatting() {
    assert!(format_aoa_host_serial("macos", "").is_empty());
    assert!(format_aoa_host_serial("windows", "   ").is_empty());

    let mac_a = format_aoa_host_serial("macos", "UUID-AAA-111");
    let mac_a_dup = format_aoa_host_serial("macos", "  UUID-AAA-111 ");
    let mac_b = format_aoa_host_serial("macos", "UUID-BBB-222");
    let win_a = format_aoa_host_serial("windows", "UUID-AAA-111");
    let other = format_aoa_host_serial("linux", "UUID-AAA-111");

    assert!(mac_a.starts_with("dm:v1:macos:"));
    assert_eq!(mac_a.len(), 12 + 16);
    assert_eq!(mac_a, mac_a_dup);
    assert_ne!(mac_a, mac_b);
    assert!(win_a.starts_with("dm:v1:windows:"));
    assert_ne!(win_a, mac_a);
    assert!(other.starts_with("dm:v1:desktop:"));

    assert_eq!(
        format_aoa_host_description(""),
        "Wired extended display for HarmonyOS devices"
    );
    assert_eq!(
        format_aoa_host_description("  \t\n "),
        "Wired extended display for HarmonyOS devices"
    );
    assert_eq!(
        format_aoa_host_description("MacBook Pro"),
        "DeskMate · MacBook Pro"
    );
    assert_eq!(
        format_aoa_host_description("  工作室\tPC\n01 "),
        "DeskMate · 工作室PC01"
    );

    let long_zh = "电".repeat(40);
    let desc_zh = format_aoa_host_description(&long_zh);
    assert!(desc_zh.len() <= 96);
    assert!(desc_zh.starts_with("DeskMate · "));
    assert_eq!((desc_zh.len() - "DeskMate · ".len()) % 3, 0);
}

#[test]
fn known_mobile_vendor_coverage() {
    assert!(is_known_mobile_vendor(0x12D1));
    assert!(is_known_mobile_vendor(0x18D1));
    assert!(is_known_mobile_vendor(0x1004));
    assert!(is_known_mobile_vendor(0x0BB4));
    assert!(is_known_mobile_vendor(0x1949));
    assert!(is_known_mobile_vendor(0x2AE5));
    assert!(is_known_mobile_vendor(0x29A9));
    assert!(!is_known_mobile_vendor(0x05AC));
    assert!(!is_known_mobile_vendor(0x046D));
}

// --- AOA HID tests ---

#[test]
fn aoa_hid_protocol_v1_rejected_and_probe_is_non_destructive() {
    let usb = FakeUsbControlTransport::new(1);
    let probed = AoaHidController::probe_protocol_version(usb.as_ref());
    assert_eq!(probed, Some(1));
    {
        let st = usb.state();
        assert_eq!(st.transfers.len(), 1);
        assert!(st.transfers[0].is_in);
        assert_eq!(st.transfers[0].request, AOA_GET_PROTOCOL);
    }

    let controller = AoaHidController::new(usb.clone());
    assert_eq!(
        controller.register_devices(probed.unwrap()),
        AoaHidError::ProtocolUnsupported
    );
    assert!(!controller.is_registered());
    assert!(!controller.is_torn_down());
    assert_eq!(usb.state().transfers.len(), 1);

    assert_eq!(
        controller.send_keyboard_report(&KeyboardHidReport::default()),
        AoaHidError::NotRegistered
    );
    assert_eq!(
        controller.send_mouse_report(&MouseHidReport::default()),
        AoaHidError::NotRegistered
    );
    assert_eq!(usb.state().transfers.len(), 1);

    usb.state().protocol_error = USB_ERR_PIPE;
    assert_eq!(AoaHidController::probe_protocol_version(usb.as_ref()), None);
}

#[test]
fn aoa_hid_descriptors_and_report_encoding() {
    let kb_desc = aoa_hid_keyboard_report_descriptor();
    let mouse_desc = aoa_hid_mouse_report_descriptor();
    assert_eq!(kb_desc.len(), 63);
    assert_eq!(&kb_desc[..4], &[0x05, 0x01, 0x09, 0x06]);
    assert_eq!(kb_desc.last().copied(), Some(0xC0));
    assert_eq!(mouse_desc.len(), 67);
    assert_eq!(&mouse_desc[..4], &[0x05, 0x01, 0x09, 0x02]);
    assert_eq!(mouse_desc.last().copied(), Some(0xC0));

    let kb = KeyboardHidReport {
        modifiers: 0x03,
        keys: [0x04, 0x05, 0, 0, 0, 0],
    };
    assert_eq!(
        encode_keyboard_hid_report(&kb),
        [0x03, 0x00, 0x04, 0x05, 0, 0, 0, 0]
    );

    let mouse = MouseHidReport {
        buttons: 0xFF,
        dx: -128,
        dy: 42,
        wheel_v: -3,
        wheel_h: 5,
    };
    assert_eq!(
        encode_mouse_hid_report(&mouse),
        [0x1F, (-127i8) as u8, 42, (-3i8) as u8, 5]
    );
    assert_eq!(aoa_hid_error_name(AoaHidError::Ok), "ok");
    assert_eq!(
        aoa_hid_error_name(AoaHidError::ProtocolUnsupported),
        "protocol_unsupported"
    );
}

#[test]
fn aoa_hid_protocol_v2_full_lifecycle_and_chunked_descriptors() {
    let usb = FakeUsbControlTransport::new(2);
    let probed = AoaHidController::probe_protocol_version(usb.as_ref());
    assert_eq!(probed, Some(2));

    let controller = AoaHidController::with_max_chunk_size(usb.clone(), 20);
    assert_eq!(
        controller.register_devices(probed.unwrap()),
        AoaHidError::Ok
    );
    assert!(controller.is_registered());
    assert!(!controller.is_torn_down());

    {
        let st = usb.state();
        assert_eq!(
            st.received_desc
                .get(&AOA_HID_KEYBOARD_ID)
                .map(Vec::as_slice),
            Some(aoa_hid_keyboard_report_descriptor())
        );
        assert_eq!(
            st.received_desc.get(&AOA_HID_MOUSE_ID).map(Vec::as_slice),
            Some(aoa_hid_mouse_report_descriptor())
        );
        let mut kb_chunks = 0usize;
        let mut mouse_chunks = 0usize;
        let mut kb_offset = 0u16;
        let mut mouse_offset = 0u16;
        for t in &st.transfers {
            if t.request == AOA_SET_HID_REPORT_DESC {
                assert!(t.data.len() <= 20);
                if t.value == AOA_HID_KEYBOARD_ID {
                    assert_eq!(t.index, kb_offset);
                    kb_offset += t.data.len() as u16;
                    kb_chunks += 1;
                } else if t.value == AOA_HID_MOUSE_ID {
                    assert_eq!(t.index, mouse_offset);
                    mouse_offset += t.data.len() as u16;
                    mouse_chunks += 1;
                }
            }
        }
        assert_eq!(kb_chunks, 4); // 63 = 20+20+20+3
        assert_eq!(mouse_chunks, 4); // 67 = 20+20+20+7
        assert_eq!(
            usize::from(kb_offset),
            aoa_hid_keyboard_report_descriptor().len()
        );
        assert_eq!(
            usize::from(mouse_offset),
            aoa_hid_mouse_report_descriptor().len()
        );
    }

    let kb = KeyboardHidReport {
        modifiers: 0x08,
        keys: [0x06, 0, 0, 0, 0, 0],
    };
    assert_eq!(controller.send_keyboard_report(&kb), AoaHidError::Ok);
    assert_eq!(controller.active_keyboard_state(), kb);

    let mouse = MouseHidReport {
        buttons: 0x01,
        dx: 12,
        dy: -8,
        wheel_v: 1,
        wheel_h: -2,
    };
    assert_eq!(controller.send_mouse_report(&mouse), AoaHidError::Ok);
    assert_eq!(controller.active_mouse_buttons(), 0x01);

    assert_eq!(controller.release_all(), AoaHidError::Ok);
    assert_eq!(
        controller.active_keyboard_state(),
        KeyboardHidReport::default()
    );
    assert_eq!(controller.active_mouse_buttons(), 0);
    {
        let st = usb.state();
        assert_eq!(st.events.len(), 4);
        assert_eq!(st.events[2], (AOA_HID_KEYBOARD_ID, vec![0; 8]));
        assert_eq!(st.events[3], (AOA_HID_MOUSE_ID, vec![0; 5]));
    }

    assert_eq!(controller.unregister_all(), AoaHidError::Ok);
    assert!(!controller.is_registered());
    assert!(controller.is_torn_down());
    let st = usb.state();
    assert_eq!(st.unregister_count.get(&AOA_HID_KEYBOARD_ID), Some(&1));
    assert_eq!(st.unregister_count.get(&AOA_HID_MOUSE_ID), Some(&1));
    assert_eq!(
        st.currently_registered.get(&AOA_HID_KEYBOARD_ID),
        Some(&false)
    );
    assert_eq!(st.currently_registered.get(&AOA_HID_MOUSE_ID), Some(&false));
}

#[test]
fn aoa_hid_partial_failure_atomic_rollback() {
    // Case 1: keyboard OK, mouse REGISTER_HID fails -> keyboard rolled back.
    {
        let usb = FakeUsbControlTransport::new(2);
        usb.set_interceptor(|req, val, _, _| {
            if req == AOA_REGISTER_HID && val == AOA_HID_MOUSE_ID {
                USB_ERR_IO
            } else {
                0
            }
        });
        let controller = AoaHidController::new(usb.clone());
        assert_eq!(controller.register_devices(2), AoaHidError::RegisterFailed);
        assert!(!controller.is_registered());
        assert!(!controller.is_torn_down());
        let st = usb.state();
        assert_eq!(st.register_count.get(&AOA_HID_KEYBOARD_ID), Some(&1));
        assert_eq!(st.unregister_count.get(&AOA_HID_KEYBOARD_ID), Some(&1));
        assert_eq!(st.unregister_count.get(&AOA_HID_MOUSE_ID), None);
        assert_eq!(
            st.currently_registered.get(&AOA_HID_KEYBOARD_ID),
            Some(&false)
        );
    }

    // Case 2: mouse descriptor 2nd chunk fails -> both mouse and keyboard rolled back.
    {
        let usb = FakeUsbControlTransport::new(2);
        usb.set_interceptor(|req, val, idx, _| {
            if req == AOA_SET_HID_REPORT_DESC && val == AOA_HID_MOUSE_ID && idx > 0 {
                USB_ERR_TIMEOUT
            } else {
                0
            }
        });
        let controller = AoaHidController::with_max_chunk_size(usb.clone(), 64);
        assert_eq!(
            controller.register_devices(2),
            AoaHidError::DescriptorFailed
        );
        assert!(!controller.is_registered());
        let st = usb.state();
        assert_eq!(st.unregister_count.get(&AOA_HID_MOUSE_ID), Some(&1));
        assert_eq!(st.unregister_count.get(&AOA_HID_KEYBOARD_ID), Some(&1));
        assert_eq!(st.currently_registered.get(&AOA_HID_MOUSE_ID), Some(&false));
        assert_eq!(
            st.currently_registered.get(&AOA_HID_KEYBOARD_ID),
            Some(&false)
        );
    }
}

#[test]
fn aoa_hid_disconnect_mid_send_and_no_double_release() {
    let usb = FakeUsbControlTransport::new(2);
    let controller = AoaHidController::new(usb.clone());
    assert_eq!(controller.register_devices(2), AoaHidError::Ok);

    let kb = KeyboardHidReport {
        modifiers: 0,
        keys: [0x04, 0, 0, 0, 0, 0],
    };
    assert_eq!(controller.send_keyboard_report(&kb), AoaHidError::Ok);

    usb.set_interceptor(|req, _, _, _| {
        if req == AOA_SEND_HID_EVENT {
            USB_ERR_NO_DEVICE
        } else {
            0
        }
    });
    let transfers_before = usb.state().transfers.len();
    assert_eq!(
        controller.send_keyboard_report(&kb),
        AoaHidError::DeviceDisconnected
    );
    assert!(controller.is_torn_down());
    assert!(controller.is_disconnected());
    assert!(!controller.is_registered());
    assert_eq!(
        controller.active_keyboard_state(),
        KeyboardHidReport::default()
    );
    assert_eq!(usb.state().transfers.len(), transfers_before + 1);

    assert_eq!(
        controller.send_keyboard_report(&kb),
        AoaHidError::AlreadyTornDown
    );
    assert_eq!(
        controller.send_mouse_report(&MouseHidReport::default()),
        AoaHidError::AlreadyTornDown
    );
    assert_eq!(controller.release_all(), AoaHidError::AlreadyTornDown);
    assert_eq!(controller.unregister_all(), AoaHidError::Ok);
    let st = usb.state();
    assert_eq!(st.transfers.len(), transfers_before + 1);
    assert_eq!(st.unregister_count.get(&AOA_HID_KEYBOARD_ID), None);
    assert_eq!(st.unregister_count.get(&AOA_HID_MOUSE_ID), None);
}

#[test]
fn aoa_hid_reentrant_unregister_and_late_callbacks() {
    let usb = FakeUsbControlTransport::new(2);
    let controller = Arc::new(AoaHidController::new(usb.clone()));
    assert_eq!(controller.register_devices(2), AoaHidError::Ok);

    let reentered = Arc::new(Mutex::new(false));
    let reentrant_err = Arc::new(OnceLock::new());
    let weak_ctrl: Weak<AoaHidController> = Arc::downgrade(&controller);
    let reentered_clone = reentered.clone();
    let reentrant_err_clone = reentrant_err.clone();
    usb.set_interceptor(move |req, _, _, _| {
        if req == AOA_UNREGISTER_HID {
            let mut flag = reentered_clone.lock().unwrap();
            if !*flag {
                *flag = true;
                drop(flag);
                if let Some(ctrl) = weak_ctrl.upgrade() {
                    let _ = reentrant_err_clone.set(ctrl.unregister_all());
                }
            }
        }
        0
    });

    assert_eq!(controller.unregister_all(), AoaHidError::Ok);
    assert!(*reentered.lock().unwrap());
    assert_eq!(reentrant_err.get().copied(), Some(AoaHidError::Ok));
    {
        let st = usb.state();
        assert_eq!(st.unregister_count.get(&AOA_HID_KEYBOARD_ID), Some(&1));
        assert_eq!(st.unregister_count.get(&AOA_HID_MOUSE_ID), Some(&1));
    }

    assert_eq!(controller.unregister_all(), AoaHidError::Ok);
    controller.on_transport_disconnected();
    {
        let st = usb.state();
        assert_eq!(st.unregister_count.get(&AOA_HID_KEYBOARD_ID), Some(&1));
        assert_eq!(st.unregister_count.get(&AOA_HID_MOUSE_ID), Some(&1));
    }

    let after_teardown = usb.state().transfers.len();
    assert_eq!(
        controller.send_keyboard_report(&KeyboardHidReport::default()),
        AoaHidError::AlreadyTornDown
    );
    assert_eq!(
        controller.send_mouse_report(&MouseHidReport::default()),
        AoaHidError::AlreadyTornDown
    );
    assert_eq!(
        controller.register_devices(2),
        AoaHidError::DeviceDisconnected
    );
    assert_eq!(usb.state().transfers.len(), after_teardown);
}

// --- Connection diagnostics tests ---

#[test]
fn connection_diagnostics_guards_and_all_five_classes() {
    // Guards -> None
    {
        let mut s = ConnectionDiagnosticSignals {
            platform: DiagnosticHostPlatform::Windows,
            service_running: false,
            windows_missing_winusb: true,
            ..ConnectionDiagnosticSignals::default()
        };
        assert_eq!(
            classify_connection_fault(&s).kind,
            ConnectionFaultKind::None
        );

        s.service_running = true;
        s.has_active_streaming_session = true;
        s.port_busy_error = true;
        s.in_awaiting_client_hello = true;
        s.awaiting_client_hello_ms = 20_000;
        assert_eq!(
            classify_connection_fault(&s).kind,
            ConnectionFaultKind::None
        );

        s.has_active_streaming_session = false;
        s.has_healthy_active_session = true;
        assert_eq!(
            classify_connection_fault(&s).kind,
            ConnectionFaultKind::None
        );

        s.has_healthy_active_session = false;
        s.system_sleeping = true;
        assert_eq!(
            classify_connection_fault(&s).kind,
            ConnectionFaultKind::None
        );
    }

    // Priority 1 (Windows): WindowsMissingWinUsb
    {
        let mut s = ConnectionDiagnosticSignals {
            platform: DiagnosticHostPlatform::Windows,
            service_running: true,
            windows_missing_winusb: true,
            port_busy_error: true,
            in_awaiting_client_hello: true,
            awaiting_client_hello_ms: 12_000,
            ..ConnectionDiagnosticSignals::default()
        };
        let r = classify_connection_fault(&s);
        assert_eq!(r.kind, ConnectionFaultKind::WindowsMissingWinUsb);
        assert_eq!(r.action, ConnectionFaultAction::BindWinUsb);
        assert!(r.is_warning);
        assert_eq!(r.kind_id, "windows_missing_winusb");
        assert!(r.diagnostic_summary.contains("WindowsMissingWinUsb: true"));

        s.platform = DiagnosticHostPlatform::MacOS;
        assert_eq!(
            classify_connection_fault(&s).kind,
            ConnectionFaultKind::PortOccupied
        );
    }

    // Priority 2: PortOccupied
    {
        let mut s = ConnectionDiagnosticSignals {
            platform: DiagnosticHostPlatform::MacOS,
            service_running: true,
            has_enumerated_mobile_or_accessory: true,
            port_busy_error: true,
            occupying_processes: vec!["adb".to_string(), "hdc".to_string()],
            in_awaiting_client_hello: true,
            awaiting_client_hello_ms: 15_000,
            consecutive_aoa_protocol_failures: 3,
            ..ConnectionDiagnosticSignals::default()
        };
        let mac_res = classify_connection_fault(&s);
        assert_eq!(mac_res.kind, ConnectionFaultKind::PortOccupied);
        assert_eq!(mac_res.action, ConnectionFaultAction::CopyStopCommand);
        assert_eq!(mac_res.stop_command, "adb kill-server && hdc kill");
        assert_eq!(mac_res.title, "USB 接口访问受阻");
        assert!(mac_res.message.contains("adb"));
        assert!(mac_res.message.contains("hdc"));
        assert!(mac_res.diagnostic_summary.contains("PortBusyError: true"));
        assert!(mac_res
            .diagnostic_summary
            .contains("OccupyingProcesses: adb、hdc"));

        s.platform = DiagnosticHostPlatform::Windows;
        let win_res = classify_connection_fault(&s);
        assert_eq!(win_res.kind, ConnectionFaultKind::PortOccupied);
        assert_eq!(win_res.action, ConnectionFaultAction::KillOccupiedProcess);
        assert!(win_res.stop_command.is_empty());
    }

    // Priority 3: DeviceAuthPending
    {
        let mut s = ConnectionDiagnosticSignals {
            platform: DiagnosticHostPlatform::MacOS,
            service_running: true,
            in_awaiting_client_hello: true,
            awaiting_client_hello_ms: 7_999,
            waiting_elapsed_ms: 10_000,
            ..ConnectionDiagnosticSignals::default()
        };
        assert_eq!(
            classify_connection_fault(&s).kind,
            ConnectionFaultKind::None
        );

        s.awaiting_client_hello_ms = 8_000;
        let auth = classify_connection_fault(&s);
        assert_eq!(auth.kind, ConnectionFaultKind::DeviceAuthPending);
        assert_eq!(auth.action, ConnectionFaultAction::RetryReconnect);
        assert!(auth.is_warning);
        assert!(auth.message.contains("8 秒"));

        s.awaiting_client_hello_ms = 32_937;
        s.active_device_label = "\"HDC Device\"".into();
        s.last_usb_error = "hello_timeout (retrying the session, device has not answered)".into();
        s.occupying_processes = vec!["adb".into(), "hdc".into()];
        let stalled = classify_connection_fault(&s);
        assert_eq!(stalled.kind, ConnectionFaultKind::DeviceAuthPending);
        assert_eq!(stalled.action, ConnectionFaultAction::RetryReconnect);
        assert!(!stalled.title.contains("允许"));
        assert!(stalled.message.contains("32 秒"));
        assert!(stalled.message.contains("允许"));
        assert!(stalled.message.contains("没有弹窗"));
        assert!(stalled.message.contains("关闭「USB 网络共享」"));
        assert!(stalled.message.contains("重新插入数据线"));
        assert!(stalled.stop_command.is_empty());
    }

    // Priority 4: SuspectedNonAoa
    {
        let mut s = ConnectionDiagnosticSignals {
            platform: DiagnosticHostPlatform::Windows,
            service_running: true,
            has_enumerated_mobile_or_accessory: true,
            consecutive_aoa_protocol_failures: 1,
            suspected_device_label: "Xiaomi Phone (2717:ff48)".to_string(),
            ..ConnectionDiagnosticSignals::default()
        };
        assert_eq!(
            classify_connection_fault(&s).kind,
            ConnectionFaultKind::None
        );

        s.consecutive_aoa_protocol_failures = 2;
        let non_aoa = classify_connection_fault(&s);
        assert_eq!(non_aoa.kind, ConnectionFaultKind::SuspectedNonAoa);
        assert_eq!(non_aoa.action, ConnectionFaultAction::CopyDiagnostic);
        assert!(non_aoa.is_warning);
        assert!(non_aoa.message.contains("Xiaomi Phone (2717:ff48)"));
        assert!(non_aoa
            .diagnostic_summary
            .contains("SuspectedDevice: Xiaomi Phone (2717:ff48)"));
    }

    // Priority 5: ChargingOnlyCable
    {
        let mut s = ConnectionDiagnosticSignals {
            platform: DiagnosticHostPlatform::MacOS,
            service_running: true,
            waiting_elapsed_ms: 5_999,
            ..ConnectionDiagnosticSignals::default()
        };
        assert_eq!(
            classify_connection_fault(&s).kind,
            ConnectionFaultKind::None
        );

        s.waiting_elapsed_ms = 6_000;
        let cable = classify_connection_fault(&s);
        assert_eq!(cable.kind, ConnectionFaultKind::ChargingOnlyCable);
        assert_eq!(cable.action, ConnectionFaultAction::RetryReconnect);
        assert!(!cable.is_warning);
        assert_eq!(
            connection_fault_kind_id(ConnectionFaultKind::ChargingOnlyCable),
            "charging_only_cable"
        );

        s.has_blocked_device = true;
        assert_eq!(
            classify_connection_fault(&s).kind,
            ConnectionFaultKind::None
        );
        s.has_blocked_device = false;
        s.has_manually_disconnected_device = true;
        assert_eq!(
            classify_connection_fault(&s).kind,
            ConnectionFaultKind::None
        );
        s.has_manually_disconnected_device = false;
        s.has_pnp_aoa_node = true;
        assert_eq!(
            classify_connection_fault(&s).kind,
            ConnectionFaultKind::None
        );
    }
}

#[test]
fn issue_41_adb_coexistence_and_port_busy_contract() {
    let s = ConnectionDiagnosticSignals {
        platform: DiagnosticHostPlatform::MacOS,
        service_running: true,
        has_enumerated_mobile_or_accessory: true,
        port_busy_error: false,
        occupying_processes: vec!["adb".to_string()],
        last_usb_error: "transient timeout".to_string(),
        ..ConnectionDiagnosticSignals::default()
    };
    assert_eq!(
        classify_connection_fault(&s).kind,
        ConnectionFaultKind::None
    );

    let mut auth_s = s.clone();
    auth_s.in_awaiting_client_hello = true;
    auth_s.awaiting_client_hello_ms = 9_000;
    assert_eq!(
        classify_connection_fault(&auth_s).kind,
        ConnectionFaultKind::DeviceAuthPending
    );

    let empty_proc_busy = ConnectionDiagnosticSignals {
        platform: DiagnosticHostPlatform::MacOS,
        service_running: true,
        has_enumerated_mobile_or_accessory: true,
        port_busy_error: true,
        occupying_processes: Vec::new(),
        ..ConnectionDiagnosticSignals::default()
    };
    let mac_res = classify_connection_fault(&empty_proc_busy);
    assert_eq!(mac_res.kind, ConnectionFaultKind::PortOccupied);
    assert!(mac_res.stop_command.is_empty());
    assert_eq!(mac_res.action, ConnectionFaultAction::RetryReconnect);
    assert_eq!(mac_res.action_label, "重新扫描");
    assert!(mac_res.message.contains("可能正被其他程序占用"));
}

// --- Performance diagnostics tests ---

#[test]
fn performance_counter_window_zero_cross_and_rollback() {
    let mut window = CounterWindow::new(1000);
    let first = window.observe(5, 100);
    assert_eq!(first.cumulative, 5);
    assert_eq!(first.window_delta, 5);
    assert_eq!(first.epoch, 0);
    assert!(!first.rollback_detected);

    let same = window.observe(5, 500);
    assert_eq!(same.window_delta, 5);
    assert_eq!(same.last_completed_window_delta, 0);

    let crossed = window.observe(8, 1200);
    assert_eq!(crossed.window_delta, 3);
    assert_eq!(crossed.last_completed_window_delta, 5);
    assert_eq!(crossed.window_elapsed_ns, 700);
    assert_eq!(crossed.last_completed_window_elapsed_ns, 400);
    assert_eq!(crossed.window_started_ns, 1100);

    let mut exact_boundary = CounterWindow::new(1000);
    let _ = exact_boundary.observe(4, 100);
    let exact_cross = exact_boundary.observe(6, 1100);
    assert_eq!(exact_cross.window_delta, 0);
    assert_eq!(exact_cross.window_elapsed_ns, 0);
    assert_eq!(exact_cross.last_completed_window_delta, 6);
    assert_eq!(exact_cross.last_completed_window_elapsed_ns, 1000);
    assert_eq!(exact_cross.window_started_ns, 1100);
    let exact_after = exact_boundary.observe(7, 1200);
    assert_eq!(exact_after.window_delta, 1);
    assert_eq!(exact_after.window_elapsed_ns, 100);

    let zero = window.sample(2500);
    assert_eq!(zero.window_delta, 0);
    assert_eq!(zero.last_completed_window_delta, 3);
    assert_eq!(zero.last_completed_window_elapsed_ns, 700);
    assert_eq!(compute_window_fps(0, 1_000_000_000), 0.0);

    let rollback = window.observe(2, 2600);
    assert_eq!(rollback.cumulative, 2);
    assert_eq!(rollback.window_delta, 0);
    assert!(rollback.rollback_detected);
    assert_eq!(rollback.rollback_count, 1);
    assert_eq!(rollback.epoch, 1);
    assert_eq!(rollback.last_completed_window_delta, 0);

    let resumed = window.observe(4, 2800);
    assert_eq!(resumed.window_delta, 2);
    assert!(resumed.rollback_detected);
    assert_eq!(compute_window_fps(2, 1_000_000_000), 2.0);

    let stage_snap = make_performance_stage_snapshot(PerformanceStage::Encode, &resumed);
    let formatted = format_performance_stage(&stage_snap);
    assert!(formatted.contains("encode frames=4"));
    assert!(formatted.contains("rollback=1 current"));

    window.reset(3000);
    let reset = window.observe(1, 3100);
    assert_eq!(reset.epoch, 2);
    assert_eq!(reset.rollback_count, 1);

    let mut persistent = CounterWindow::new(1000);
    let _ = persistent.observe(500, 100);
    persistent.rebase(500, 2000);
    let rebased = persistent.sample(2200);
    assert_eq!(rebased.cumulative, 500);
    assert_eq!(rebased.window_delta, 0);
    assert_eq!(rebased.epoch, 1);
    assert_eq!(rebased.window_elapsed_ns, 200);
    assert_eq!(persistent.observe(504, 2300).window_delta, 4);

    let mut steady = CounterWindow::new(5_000_000_000);
    let step_ns = 100_000_000u64;
    for tick in 0..=60u64 {
        let now = tick * step_ns;
        let frames = steady.observe(tick * 6, now);
        if tick > 0 && tick != 50 {
            let fps = compute_window_fps(frames.window_delta, frames.window_elapsed_ns);
            assert!(fps > 59.9 && fps < 60.1);
        }
        if tick == 50 {
            assert_eq!(frames.last_completed_window_delta, 300);
            assert_eq!(frames.last_completed_window_elapsed_ns, 5_000_000_000);
        }
    }

    let mut multiple_boundaries = CounterWindow::new(1000);
    let _ = multiple_boundaries.observe(0, 0);
    let _ = multiple_boundaries.observe(3, 100);
    let after_two = multiple_boundaries.observe(7, 2000);
    assert_eq!(after_two.window_delta, 0);
    assert_eq!(after_two.last_completed_window_delta, 4);
    assert_eq!(after_two.last_completed_window_elapsed_ns, 1900);
}

#[test]
fn performance_recovery_sources_and_elapsed() {
    let mut tracker = RecoveryRequestTracker::new();
    tracker.observe_request(RecoveryRequestSource::PeerRequest, 7, 1000);
    tracker.observe_completion(7, 1500);
    let snap = tracker.snapshot();
    assert_eq!(snap.requests, 1);
    assert_eq!(snap.peer_requests, 1);
    assert_eq!(snap.completed, 1);
    assert_eq!(snap.pending, 0);
    assert_eq!(snap.last_wait_ns, 500);
    assert_eq!(snap.max_wait_ns, 500);
    assert_eq!(snap.last_source, "peer_request");

    tracker.observe_request(RecoveryRequestSource::QueueOverflow, 8, 2000);
    tracker.observe_request(RecoveryRequestSource::QueueOverflow, 8, 2100);
    assert_eq!(tracker.snapshot().requests, 2);
    assert_eq!(tracker.snapshot().superseded, 0);
    tracker.observe_request(RecoveryRequestSource::RenderStall, 9, 2600);
    let snap = tracker.snapshot();
    assert_eq!(snap.requests, 3);
    assert_eq!(snap.client_requests, 2);
    assert_eq!(snap.completed, 1);
    assert_eq!(snap.superseded, 1);
    assert_eq!(snap.pending, 1);
    assert_eq!(snap.last_source, "render_stall");
    tracker.observe_completion(8, 2700);
    assert_eq!(tracker.snapshot().completed, 1);
    tracker.observe_completion(9, 3200);
    assert_eq!(tracker.snapshot().completed, 2);
    assert_eq!(tracker.snapshot().last_wait_ns, 600);
    assert_eq!(tracker.snapshot().max_wait_ns, 600);

    tracker.reset(4000);
    assert_eq!(tracker.snapshot().requests, 0);
    assert_eq!(tracker.snapshot().pending, 0);
    assert_eq!(tracker.snapshot().epoch, 4);
}

#[test]
fn staged_performance_diagnostics_and_percentiles() {
    let mut empty = StagedPerformanceSnapshot::default();
    assert!(empty.target_refresh_hz.is_none());
    assert!(empty.capture_new_fps.is_none());
    assert!(empty.capture_idle_repeat_fps.is_none());
    assert!(empty.encode_fps.is_none());
    assert!(empty.send_fps.is_none());
    assert!(empty.receive_fps.is_none());
    assert!(empty.decode_output_fps.is_none());
    assert!(empty.render_commit_fps.is_none());
    assert!(empty.system_present_fps.is_none());
    assert!(empty.active_frame_interval_p95_ms.is_none());
    assert!(empty.active_frame_interval_p99_ms.is_none());
    assert!(empty.static_frame_interval_p95_ms.is_none());
    assert!(empty.static_frame_interval_p99_ms.is_none());
    assert!(empty.user_bitrate_cap_mbps.is_none());
    assert!(empty.encoder_target_mbps.is_none());
    assert!(empty.source_bitrate_mbps.is_none());
    assert!(empty.wire_bitrate_mbps.is_none());
    assert!(!empty.wire_includes_fec);
    assert!(empty.send_queue_depth.is_none());
    assert!(empty.send_queue_wait_ms.is_none());
    assert!(empty.link_rtt_ms.is_none());
    assert!(empty.encode_ms.is_none());
    assert!(empty.decode_ms.is_none());
    assert!(empty.packets_lost.is_none());
    assert!(empty.packets_total.is_none());
    assert!(empty.is_video_mode);
    assert!(!empty.is_idle_paced);

    assert!(compute_loss_pct(0, 0).is_none());
    assert!(compute_loss_pct(5, 0).is_none());
    assert!(compute_loss_pct_opt(empty.packets_lost, empty.packets_total).is_none());
    assert!(compute_loss_pct_opt(Some(3), None).is_none());
    assert!(compute_loss_pct_opt(Some(3), Some(0)).is_none());
    assert!((compute_loss_pct(0, 100).unwrap() - 0.0).abs() < 1e-9);
    assert!((compute_loss_pct(3, 200).unwrap() - 1.5).abs() < 1e-9);
    assert!((compute_loss_pct(150, 100).unwrap() - 100.0).abs() < 1e-9);

    assert_eq!(staged_presentation_label(&empty), "unconfirmed");
    empty.link_rtt_ms = Some(2.5);
    empty.decode_output_fps = Some(60.0);
    assert_eq!(staged_presentation_label(&empty), "unconfirmed");
    empty.render_commit_fps = Some(59.8);
    assert_eq!(staged_presentation_label(&empty), "render_committed");
    empty.system_present_fps = Some(59.5);
    assert_eq!(staged_presentation_label(&empty), "system_presented");
    empty.system_present_fps = Some(0.0);
    assert_eq!(staged_presentation_label(&empty), "system_presented");

    let mut win = FrameIntervalWindow::new(100);
    assert!(win.active_p95_ms().is_none());
    assert!(win.sync_stream(10, 1, "dev-a"));

    let mut ts_ns = 1_000_000_000u64;
    win.record_frame(ts_ns, false);
    for ms in 1..=100u64 {
        ts_ns += ms * 1_000_000;
        win.record_frame(ts_ns, false);
    }
    win.record_frame(ts_ns - 50_000_000, false);
    assert_eq!(win.active_sample_count(), 100);
    assert_eq!(win.static_sample_count(), 0);
    assert!((win.active_p95_ms().unwrap() - 95.0).abs() < 1e-9);
    assert!((win.active_p99_ms().unwrap() - 99.0).abs() < 1e-9);
    assert!(win.static_p95_ms().is_none());

    for i in 1..=10 {
        win.record_interval_ms(f64::from(i * 100), true);
    }
    assert_eq!(win.static_sample_count(), 10);
    assert!((win.static_p95_ms().unwrap() - 1000.0).abs() < 1e-9);
    assert!((win.static_p99_ms().unwrap() - 1000.0).abs() < 1e-9);
    assert!((win.active_p95_ms().unwrap() - 95.0).abs() < 1e-9);

    let mut bounded = FrameIntervalWindow::new(4);
    for v in [10.0, 20.0, 30.0, 40.0, 50.0] {
        bounded.record_interval_ms(v, false);
    }
    assert_eq!(bounded.active_sample_count(), 4);
    assert!((bounded.active_p95_ms().unwrap() - 50.0).abs() < 1e-9);
    bounded.reset(20, 2, "dev-a");
    assert_eq!(bounded.active_sample_count(), 0);
    assert!(bounded.active_p95_ms().is_none());

    let mut snap = StagedPerformanceSnapshot::default();
    win.apply_to(&mut snap);
    assert_eq!(snap.video_stream_id, 10);
    assert_eq!(snap.session_generation, 1);
    assert_eq!(snap.sample_count, 110);
    assert!(snap.active_frame_interval_p95_ms.is_some());
    assert!(snap.static_frame_interval_p95_ms.is_some());

    win.record_frame_for_stream(ts_ns + 16_000_000, false, 10, 2, "dev-a");
    assert_eq!(win.total_sample_count(), 0);
    assert_eq!(win.session_generation(), 2);
    win.apply_to(&mut snap);
    assert!(snap.active_frame_interval_p95_ms.is_none());
    assert!(snap.static_frame_interval_p95_ms.is_none());
    assert_eq!(snap.sample_count, 0);

    win.record_interval_ms(16.0, false);
    assert!(win.sync_stream(10, 2, "dev-b"));
    assert_eq!(win.total_sample_count(), 0);
    assert_eq!(win.device_id(), "dev-b");
    win.record_interval_ms(16.0, false);
    assert!(!win.sync_stream(10, 2, "dev-b"));
    assert_eq!(win.active_sample_count(), 1);
}

// --- SemVer & MiniJsonParser tests ---

#[test]
fn semver_parsing_and_precedence() {
    let a = parse_semver("1.2.0").unwrap();
    assert_eq!((a.major, a.minor, a.patch), (1, 2, 0));
    assert!(a.prerelease.is_empty());

    let b = parse_semver("v1.10.2-beta.1").unwrap();
    assert_eq!((b.major, b.minor, b.patch), (1, 10, 2));
    assert_eq!(b.prerelease, "beta.1");

    assert!(parse_semver("1.2").is_none());
    assert!(parse_semver("01.2.0").is_none());
    assert!(parse_semver("1.2.0-").is_none());
    assert!(parse_semver("abc").is_none());

    assert!(is_newer_version("1.2.1", "1.2.0"));
    assert!(is_newer_version("v1.10.0", "1.2.9"));
    assert!(is_newer_version("1.3.0", "1.3.0-beta.1"));
    assert!(!is_newer_version("1.2.0", "1.2.0"));
    assert!(!is_newer_version("1.1.9", "1.2.0"));
    assert!(!is_newer_version("1.3.0-beta.1", "1.3.0"));
    assert_eq!(
        compare_semver(
            &SemVer {
                major: 1,
                minor: 2,
                patch: 0,
                prerelease: String::new(),
            },
            &SemVer {
                major: 1,
                minor: 2,
                patch: 0,
                prerelease: String::new(),
            }
        ),
        Ordering::Equal
    );

    assert!(is_newer_version("2.4.0-beta.10", "2.4.0-beta.2"));
    assert!(!is_newer_version("2.4.0-beta.2", "2.4.0-beta.10"));
    assert!(is_newer_version("1.0.0-alpha", "1.0.0-1"));
    assert!(!is_newer_version("1.0.0-1", "1.0.0-alpha"));

    let spec_order = [
        "1.0.0-alpha",
        "1.0.0-alpha.1",
        "1.0.0-alpha.beta",
        "1.0.0-beta",
        "1.0.0-beta.2",
        "1.0.0-beta.11",
        "1.0.0-rc.1",
        "1.0.0",
    ];
    for (i, &vi_str) in spec_order.iter().enumerate() {
        let vi = parse_semver(vi_str).unwrap();
        assert_eq!(compare_semver(&vi, &vi), Ordering::Equal);
        for &vj_str in &spec_order[i + 1..] {
            let vj = parse_semver(vj_str).unwrap();
            assert_eq!(compare_semver(&vi, &vj), Ordering::Less);
            assert_eq!(compare_semver(&vj, &vi), Ordering::Greater);
            assert!(is_newer_version(vj_str, vi_str));
            assert!(!is_newer_version(vi_str, vj_str));
        }
    }

    assert!(is_newer_version(
        "1.0.0-beta.999999999999999999999999999999",
        "1.0.0-beta.999999999999999999999999999998"
    ));
    assert!(is_newer_version(
        "1.0.0-beta.1000000000000000000000000000000",
        "1.0.0-beta.999999999999999999999999999999"
    ));
    assert_eq!(
        compare_semver(
            &SemVer {
                major: 1,
                minor: 0,
                patch: 0,
                prerelease: "0001".to_string(),
            },
            &SemVer {
                major: 1,
                minor: 0,
                patch: 0,
                prerelease: "1".to_string(),
            }
        ),
        Ordering::Equal
    );
    assert_eq!(
        compare_semver(
            &SemVer {
                major: 1,
                minor: 0,
                patch: 0,
                prerelease: "0002".to_string(),
            },
            &SemVer {
                major: 1,
                minor: 0,
                patch: 0,
                prerelease: "10".to_string(),
            }
        ),
        Ordering::Less
    );
    assert_eq!(
        compare_semver(
            &SemVer {
                major: 1,
                minor: 0,
                patch: 0,
                prerelease: "12a".to_string(),
            },
            &SemVer {
                major: 1,
                minor: 0,
                patch: 0,
                prerelease: "12".to_string(),
            }
        ),
        Ordering::Greater
    );
}

#[test]
fn update_json_parsing_and_hardening() {
    let manifest = r#"{
      "schema": 1,
      "version": "1.3.0",
      "ok": true,
      "none": null,
      "artifacts": {
        "windows-x64": {
          "size": 1024000
        }
      },
      "list": [1, -2, 3.5, 1e10]
    }"#;
    let parsed = parse_json(manifest).expect("valid manifest json");
    assert_eq!(parsed.find("schema").and_then(|v| v.as_u64()), Some(1));
    assert_eq!(
        parsed.find("version").and_then(|v| v.as_str()),
        Some("1.3.0")
    );
    assert_eq!(parsed.find("ok").and_then(|v| v.as_bool()), Some(true));
    assert_eq!(
        parsed
            .find("artifacts")
            .and_then(|v| v.find("windows-x64"))
            .and_then(|v| v.find("size"))
            .and_then(|v| v.as_u64()),
        Some(1_024_000)
    );
    let list = parsed.find("list").and_then(|v| v.as_array()).unwrap();
    assert_eq!(list.len(), 4);
    assert_eq!(list[0].as_u64(), Some(1));
    assert_eq!(list[1].as_u64(), None);
    assert_eq!(list[2].as_u64(), None);
    assert_eq!(list[3].as_u64(), None);

    // Deep nesting (> 32) rejected.
    let deep = format!("{}1{}", "{\"a\":".repeat(40), "}".repeat(40));
    assert!(parse_json(&deep).is_none());

    // Duplicate keys rejected.
    assert!(parse_json(r#"{"schema":1,"schema":1,"version":"1.3.0"}"#).is_none());

    // \u0000 rejected.
    assert!(parse_json(r#"{"notes":"a\u0000b"}"#).is_none());

    // Lone surrogates and bad pairs rejected.
    assert!(parse_json(r#"{"notes":"\uD83D"}"#).is_none());
    assert!(parse_json(r#"{"notes":"\uDE00"}"#).is_none());
    assert!(parse_json(r#"{"notes":"\uD83D\u0041"}"#).is_none());

    // Valid surrogate pair decoded to UTF-8.
    let good = parse_json(r#"{"notes":"\uD83D\uDE00"}"#).unwrap();
    assert_eq!(good.find("notes").and_then(|v| v.as_str()), Some("😀"));

    // Trailing garbage rejected.
    assert!(parse_json(r#"{"a":1} trailing"#).is_none());
}
