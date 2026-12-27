//! USB Android Open Accessory (AOA 1.0 / 2.0) constants, identity helpers,
//! and bulk endpoint selection logic.

use crate::update_semver::trim_ascii_ws;

/// Huawei HDC vendor/product IDs used during accessory switching.
pub const HDC_VENDOR_ID: u16 = 0x12D1;
pub const HDC_PRODUCT_ID: u16 = 0x5000;

/// Google AOA accessory vendor/product ID range.
pub const ACCESSORY_VENDOR_ID: u16 = 0x18D1;
pub const ACCESSORY_PRODUCT_ID_MIN: u16 = 0x2D00;
pub const ACCESSORY_PRODUCT_ID_MAX: u16 = 0x2D05;

/// AOA 1.0 control requests.
pub const AOA_GET_PROTOCOL: u8 = 51;
pub const AOA_SEND_STRING: u8 = 52;
pub const AOA_START: u8 = 53;

/// AOA 2.0 HID control requests (requires protocol version >= 2).
pub const AOA_REGISTER_HID: u8 = 54;
pub const AOA_UNREGISTER_HID: u8 = 55;
pub const AOA_SET_HID_REPORT_DESC: u8 = 56;
pub const AOA_SEND_HID_EVENT: u8 = 57;
pub const AOA_MIN_HID_PROTOCOL_VERSION: u16 = 2;

/// Returns `true` if `protocol_version` supports AOA 2.0 HID requests.
#[must_use]
pub const fn is_aoa_hid_protocol_supported(protocol_version: u16) -> bool {
    protocol_version >= AOA_MIN_HID_PROTOCOL_VERSION
}

/// Returns `true` if VID/PID matches Google AOA accessory mode (`18D1:2D00..2D05`).
#[must_use]
pub const fn is_aoa_accessory(vendor_id: u16, product_id: u16) -> bool {
    vendor_id == ACCESSORY_VENDOR_ID
        && product_id >= ACCESSORY_PRODUCT_ID_MIN
        && product_id <= ACCESSORY_PRODUCT_ID_MAX
}

/// Returns `true` if VID/PID matches a Huawei HDC candidate (`12D1:5000`).
#[must_use]
pub const fn is_aoa_hdc_candidate(vendor_id: u16, product_id: u16) -> bool {
    vendor_id == HDC_VENDOR_ID && product_id == HDC_PRODUCT_ID
}

/// Returns `true` if `vendor_id` belongs to a known mobile device manufacturer.
#[must_use]
pub const fn is_known_mobile_vendor(vendor_id: u16) -> bool {
    matches!(
        vendor_id,
        0x12D1 // Huawei / Honor (HDC / HiSuite / MTP)
            | 0x18D1 // Google / Android
            | 0x04E8 // Samsung
            | 0x2717 // Xiaomi
            | 0x22D9 // OPPO / Realme
            | 0x2A70 // OnePlus
            | 0x2D95 // vivo
            | 0x3511 // Honor
            | 0x22B8 // Motorola
            | 0x0FCE // Sony
            | 0x2970 // ZUK / Lenovo mobile
            | 0x2A45 // Meizu
            | 0x17EF // Lenovo
            | 0x0B05 // ASUS
            | 0x19D2 // ZTE
            | 0x0E8D // MediaTek Android
            | 0x05C6 // Qualcomm Android
            | 0x1004 // LG
            | 0x0BB4 // HTC
            | 0x1949 // Amazon
            | 0x2AE5 // Fairphone
            | 0x29A9 // Smartisan
    )
}

/// USB identity metadata for an AOA link candidate.
#[derive(Debug, Clone, PartialEq, Eq, Default)]
pub struct AoaIdentity {
    pub bus: u8,
    pub address: u8,
    pub port_path: String,
    pub serial: String,
    pub manufacturer: String,
    pub product: String,
}

fn hex_byte(value: u8) -> String {
    const DIGITS: &[u8; 16] = b"0123456789abcdef";
    let mut s = String::with_capacity(2);
    s.push(DIGITS[((value >> 4) & 0x0F) as usize] as char);
    s.push(DIGITS[(value & 0x0F) as usize] as char);
    s
}

/// Stable identity for a link: serial is preferred, then physical port path,
/// then bus/address fallback.
#[must_use]
pub fn aoa_device_id(identity: &AoaIdentity) -> String {
    let serial = trim_ascii_ws(&identity.serial);
    if !serial.is_empty() {
        return format!("usb:{serial}");
    }
    if !identity.port_path.is_empty() {
        return format!("usb:port:{}", identity.port_path);
    }
    format!(
        "usb:{}:{}",
        hex_byte(identity.bus),
        hex_byte(identity.address)
    )
}

/// Human-readable display name: product, then serial, then `"DeskMate device"`.
#[must_use]
pub fn aoa_display_name(identity: &AoaIdentity) -> String {
    let product = trim_ascii_ws(&identity.product);
    if !product.is_empty() {
        return product.to_string();
    }
    let serial = trim_ascii_ws(&identity.serial);
    if !serial.is_empty() {
        return serial.to_string();
    }
    "DeskMate device".to_string()
}

/// Port-path keyed identity when available, otherwise falls back to `aoa_device_id`.
#[must_use]
pub fn aoa_identity_key(identity: &AoaIdentity) -> String {
    if !identity.port_path.is_empty() {
        return format!("port:{}", identity.port_path);
    }
    aoa_device_id(identity)
}

/// Selected bulk IN/OUT endpoint pair on a USB interface.
#[derive(Debug, Clone, Copy, PartialEq, Eq, Default)]
pub struct EndpointPair {
    pub interface_number: u8,
    pub endpoint_in: u8,
    pub endpoint_out: u8,
}

/// Platform-neutral view of a USB endpoint descriptor.
#[derive(Debug, Clone, Copy, PartialEq, Eq, Default)]
pub struct EndpointDescriptorView {
    pub interface_number: u8,
    pub attributes: u8,
    pub address: u8,
}

/// Finds the first bulk IN/OUT endpoint pair sharing an interface number.
#[must_use]
pub fn select_bulk_endpoints(endpoints: &[EndpointDescriptorView]) -> Option<EndpointPair> {
    const BULK_MASK: u8 = 0x03;
    const BULK_TYPE: u8 = 0x02;
    const DIRECTION_MASK: u8 = 0x80;

    for descriptor in endpoints {
        if (descriptor.attributes & BULK_MASK) != BULK_TYPE {
            continue;
        }
        let interface_number = descriptor.interface_number;
        let mut candidate_in: Option<u8> = None;
        let mut candidate_out: Option<u8> = None;
        for candidate in endpoints {
            if candidate.interface_number != interface_number
                || (candidate.attributes & BULK_MASK) != BULK_TYPE
            {
                continue;
            }
            if (candidate.address & DIRECTION_MASK) != 0 {
                if candidate_in.is_none() {
                    candidate_in = Some(candidate.address);
                }
            } else if candidate_out.is_none() {
                candidate_out = Some(candidate.address);
            }
        }
        if let (Some(endpoint_in), Some(endpoint_out)) = (candidate_in, candidate_out) {
            return Some(EndpointPair {
                interface_number,
                endpoint_in,
                endpoint_out,
            });
        }
    }
    None
}

/// Encodes a UTF-8 string as a NUL-terminated byte buffer for `AOA_SEND_STRING` (52).
#[must_use]
pub fn encode_aoa_string(text: &str) -> Vec<u8> {
    let mut bytes = Vec::with_capacity(text.len() + 1);
    bytes.extend_from_slice(text.as_bytes());
    bytes.push(0);
    bytes
}

/// Formats a deterministic per-computer AOA serial (`dm:v1:<os>:<hash16>`)
/// using FNV-1a 64-bit, or an empty string if `stable_machine_id` is blank.
#[must_use]
pub fn format_aoa_host_serial(os_tag: &str, stable_machine_id: &str) -> String {
    let trimmed_id = trim_ascii_ws(stable_machine_id);
    if trimmed_id.is_empty() {
        return String::new();
    }
    let trimmed_os = trim_ascii_ws(os_tag);
    let normalized_os = match trimmed_os {
        "macos" | "windows" => trimmed_os,
        _ => "desktop",
    };

    let mut hash: u64 = 14695981039346656037;
    let mut mix_byte = |b: u8| {
        hash ^= u64::from(b);
        hash = hash.wrapping_mul(1099511628211);
    };
    for &b in normalized_os.as_bytes() {
        mix_byte(b);
    }
    mix_byte(b':');
    for &b in trimmed_id.as_bytes() {
        mix_byte(b);
    }

    const HEX_DIGITS: &[u8; 16] = b"0123456789abcdef";
    let mut hex = String::with_capacity(16);
    for shift in (0..=60).rev().step_by(4) {
        hex.push(HEX_DIGITS[((hash >> shift) & 0x0F) as usize] as char);
    }
    format!("dm:v1:{normalized_os}:{hex}")
}

/// Formats a safe, UTF-8 boundary-preserving AOA description carrying the computer name.
#[must_use]
pub fn format_aoa_host_description(host_name: &str) -> String {
    const FALLBACK: &str = "Wired extended display for HarmonyOS devices";
    const PREFIX: &str = "DeskMate · ";
    const MAX_DESCRIPTION_BYTES: usize = 96;

    let cleaned_bytes: Vec<u8> = host_name
        .bytes()
        .filter(|&b| b >= 0x20 && b != 0x7F)
        .collect();
    // Filtering only removes ASCII control bytes (< 0x20 and 0x7F), so UTF-8 stays valid.
    let cleaned_owned = String::from_utf8(cleaned_bytes).unwrap_or_default();
    let mut cleaned = trim_ascii_ws(&cleaned_owned);
    if cleaned.is_empty() {
        return FALLBACK.to_string();
    }

    let max_name_bytes = MAX_DESCRIPTION_BYTES - PREFIX.len();
    if cleaned.len() > max_name_bytes {
        let bytes = cleaned.as_bytes();
        let mut cut = max_name_bytes;
        while cut > 0 && (bytes[cut] & 0xC0) == 0x80 {
            cut -= 1;
        }
        cleaned = trim_ascii_ws(&cleaned[..cut]);
    }
    if cleaned.is_empty() {
        return FALLBACK.to_string();
    }
    format!("{PREFIX}{cleaned}")
}
