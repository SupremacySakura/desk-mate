//! Private-LAN address policy and offline pairing URI codec.
//!
//! 1:1 port of `core/include/deskmate/lan_policy.hpp` and `core/src/lan_policy.cpp`.

use crate::lan_crypto::{hex_decode, hex_encode, DEVICE_FINGERPRINT_HEX_LEN};

pub const K_DEFAULT_LAN_CONTROL_PORT: u16 = 19820;
pub const K_DEFAULT_LAN_VIDEO_UDP_PORT: u16 = 19821;
pub const K_DEFAULT_LAN_DISCOVERY_UDP_PORT: u16 = 19822;
pub const K_LAN_MDNS_SERVICE_TYPE: &str = "_deskmate._tcp.local.";

#[derive(Debug, Clone, Copy, PartialEq, Eq, Hash)]
#[repr(u8)]
pub enum LanPolicyError {
    Ok = 0,
    InvalidAddress = 1,
    PublicAddressForbidden = 2,
    InvalidPort = 3,
    InvalidPairingUri = 4,
}

#[derive(Debug, Clone, Copy, PartialEq, Eq, Hash, Default)]
#[repr(u8)]
pub enum LanAddressFamily {
    #[default]
    Unknown = 0,
    IPv4 = 1,
    IPv6 = 2,
}

#[derive(Debug, Clone, PartialEq, Eq, Default)]
pub struct ValidatedLanAddress {
    pub family: LanAddressFamily,
    pub address: String,
    pub zone_id: String,
    pub is_loopback: bool,
}

#[derive(Debug, Clone, PartialEq, Eq)]
pub struct LanPairingEndpoint {
    pub ip: String,
    pub port: u16,
    pub fingerprint_hex: String,
    pub token: [u8; 16],
    pub name: String,
}

impl Default for LanPairingEndpoint {
    fn default() -> Self {
        Self {
            ip: String::new(),
            port: K_DEFAULT_LAN_CONTROL_PORT,
            fingerprint_hex: String::new(),
            token: [0u8; 16],
            name: String::new(),
        }
    }
}

#[must_use]
pub const fn lan_policy_error_name(error: LanPolicyError) -> &'static str {
    match error {
        LanPolicyError::Ok => "ok",
        LanPolicyError::InvalidAddress => "invalid_address",
        LanPolicyError::PublicAddressForbidden => "public_address_forbidden",
        LanPolicyError::InvalidPort => "invalid_port",
        LanPolicyError::InvalidPairingUri => "invalid_pairing_uri",
    }
}

fn hex_val(c: u8) -> i32 {
    match c {
        b'0'..=b'9' => (c - b'0') as i32,
        b'a'..=b'f' => (c - b'a' + 10) as i32,
        b'A'..=b'F' => (c - b'A' + 10) as i32,
        _ => -1,
    }
}

fn is_valid_zone_id(zone: &str) -> bool {
    if zone.is_empty() || zone.len() > 32 {
        return false;
    }
    zone.bytes()
        .all(|c| c.is_ascii_alphanumeric() || c == b'_' || c == b'-' || c == b'.')
}

/// Strict dotted-quad IPv4 parser: no leading zeros, no spaces, no signs.
fn parse_ipv4_literal(text: &str) -> Option<[u8; 4]> {
    let bytes = text.as_bytes();
    if bytes.is_empty() || bytes.len() > 15 {
        return None;
    }
    let mut out = [0u8; 4];
    let mut pos = 0usize;
    for (part, slot) in out.iter_mut().enumerate() {
        if pos >= bytes.len() {
            return None;
        }
        let start = pos;
        while pos < bytes.len() && bytes[pos] != b'.' {
            if !bytes[pos].is_ascii_digit() {
                return None;
            }
            pos += 1;
        }
        let len = pos - start;
        if len == 0 || len > 3 {
            return None;
        }
        if len > 1 && bytes[start] == b'0' {
            return None;
        }
        let mut val: u32 = 0;
        for &b in &bytes[start..pos] {
            val = val * 10 + (b - b'0') as u32;
        }
        if val > 255 {
            return None;
        }
        *slot = val as u8;
        if part < 3 {
            if pos >= bytes.len() || bytes[pos] != b'.' {
                return None;
            }
            pos += 1;
        }
    }
    if pos == bytes.len() {
        Some(out)
    } else {
        None
    }
}

fn classify_ipv4(octets: [u8; 4], allow_loopback: bool) -> (LanPolicyError, bool) {
    let a = octets[0];
    let b = octets[1];

    // Unspecified (0/8), multicast (224/4), reserved/broadcast (240/4).
    if a == 0 || a >= 224 {
        return (LanPolicyError::PublicAddressForbidden, false);
    }
    // Loopback 127.0.0.0/8.
    if a == 127 {
        if allow_loopback {
            return (LanPolicyError::Ok, true);
        }
        return (LanPolicyError::PublicAddressForbidden, false);
    }
    // RFC 1918: 10.0.0.0/8, 172.16.0.0/12, 192.168.0.0/16.
    if a == 10 || (a == 172 && (16..=31).contains(&b)) || (a == 192 && b == 168) {
        return (LanPolicyError::Ok, false);
    }
    // RFC 3927 Link-Local: 169.254.0.0/16.
    if a == 169 && b == 254 {
        return (LanPolicyError::Ok, false);
    }
    // RFC 6598 CGNAT / Tailscale mesh: 100.64.0.0/10.
    if a == 100 && (64..=127).contains(&b) {
        return (LanPolicyError::Ok, false);
    }
    (LanPolicyError::PublicAddressForbidden, false)
}

/// Strict RFC 4291 IPv6 literal parser (without zone id or brackets).
fn parse_ipv6_literal(text: &str) -> Option<[u8; 16]> {
    let bytes = text.as_bytes();
    if bytes.len() < 2 || bytes.len() > 45 {
        return None;
    }
    let mut head = [0u16; 8];
    let mut tail = [0u16; 8];
    let mut head_count = 0usize;
    let mut tail_count = 0usize;
    let mut seen_double_colon = false;

    let mut pos = 0usize;
    if bytes[0] == b':' {
        if bytes[1] != b':' {
            return None;
        }
        seen_double_colon = true;
        pos = 2;
        if pos == bytes.len() {
            return Some([0u8; 16]);
        }
    }

    while pos < bytes.len() {
        let token_start = pos;
        while pos < bytes.len() && bytes[pos] != b':' {
            pos += 1;
        }
        let token = &text[token_start..pos];
        if token.is_empty() {
            return None;
        }

        if token.contains('.') {
            if pos != bytes.len() {
                return None;
            }
            let v4 = parse_ipv4_literal(token)?;
            let hi = ((v4[0] as u16) << 8) | v4[1] as u16;
            let lo = ((v4[2] as u16) << 8) | v4[3] as u16;
            if seen_double_colon {
                if head_count + tail_count + 2 > 7 {
                    return None;
                }
                tail[tail_count] = hi;
                tail[tail_count + 1] = lo;
                tail_count += 2;
            } else {
                if head_count + 2 != 8 {
                    return None;
                }
                head[head_count] = hi;
                head[head_count + 1] = lo;
                head_count += 2;
            }
            break;
        }

        if token.len() > 4 {
            return None;
        }
        let mut group = 0u16;
        for b in token.bytes() {
            let v = hex_val(b);
            if v < 0 {
                return None;
            }
            group = (group << 4) | v as u16;
        }

        if seen_double_colon {
            if head_count + tail_count >= 7 {
                return None;
            }
            tail[tail_count] = group;
            tail_count += 1;
        } else {
            if head_count >= 8 {
                return None;
            }
            head[head_count] = group;
            head_count += 1;
        }

        if pos == bytes.len() {
            break;
        }
        pos += 1;
        if pos == bytes.len() {
            return None;
        }
        if bytes[pos] == b':' {
            if seen_double_colon {
                return None;
            }
            seen_double_colon = true;
            pos += 1;
            if pos == bytes.len() {
                break;
            }
        }
    }

    if !seen_double_colon && head_count != 8 {
        return None;
    }
    if seen_double_colon && head_count + tail_count > 7 {
        return None;
    }

    let mut groups = [0u16; 8];
    groups[..head_count].copy_from_slice(&head[..head_count]);
    let zeros = 8 - head_count - tail_count;
    groups[head_count + zeros..head_count + zeros + tail_count]
        .copy_from_slice(&tail[..tail_count]);
    let mut out = [0u8; 16];
    for (i, g) in groups.iter().enumerate() {
        out[i * 2] = (g >> 8) as u8;
        out[i * 2 + 1] = *g as u8;
    }
    Some(out)
}

fn percent_encode(input: &str) -> String {
    const HEX: &[u8; 16] = b"0123456789ABCDEF";
    let mut out = String::with_capacity(input.len());
    for c in input.bytes() {
        let unreserved =
            c.is_ascii_alphanumeric() || c == b'-' || c == b'_' || c == b'.' || c == b'~';
        if unreserved {
            out.push(c as char);
        } else {
            out.push('%');
            out.push(HEX[((c >> 4) & 0x0f) as usize] as char);
            out.push(HEX[(c & 0x0f) as usize] as char);
        }
    }
    out
}

fn percent_decode(input: &str) -> Option<String> {
    let bytes = input.as_bytes();
    let mut out = Vec::with_capacity(bytes.len());
    let mut i = 0usize;
    while i < bytes.len() {
        if bytes[i] == b'%' {
            if i + 2 >= bytes.len() {
                return None;
            }
            let hi = hex_val(bytes[i + 1]);
            let lo = hex_val(bytes[i + 2]);
            if hi < 0 || lo < 0 {
                return None;
            }
            out.push(((hi << 4) | lo) as u8);
            i += 3;
        } else {
            out.push(bytes[i]);
            i += 1;
        }
    }
    String::from_utf8(out).ok()
}

fn parse_port(text: &str) -> Option<u16> {
    let bytes = text.as_bytes();
    if bytes.is_empty() || bytes.len() > 5 {
        return None;
    }
    if bytes.len() > 1 && bytes[0] == b'0' {
        return None;
    }
    let mut val: u32 = 0;
    for &b in bytes {
        if !b.is_ascii_digit() {
            return None;
        }
        val = val * 10 + (b - b'0') as u32;
    }
    if val == 0 || val > 65535 {
        return None;
    }
    Some(val as u16)
}

fn is_hex_string(s: &str, expected_len: usize) -> bool {
    s.len() == expected_len && s.bytes().all(|c| hex_val(c) >= 0)
}

/// Strictly parses and validates an IP literal against the private-LAN
/// whitelist without invoking DNS / `getaddrinfo`.
#[must_use]
pub fn validate_lan_address(
    mut ip: &str,
    allow_loopback: bool,
    out: Option<&mut ValidatedLanAddress>,
) -> LanPolicyError {
    if ip.is_empty() {
        return LanPolicyError::InvalidAddress;
    }

    if ip.starts_with('[') && ip.ends_with(']') {
        ip = &ip[1..ip.len() - 1];
        if !ip.contains(':') {
            return LanPolicyError::InvalidAddress;
        }
    }

    if !ip.contains(':') {
        let Some(v4) = parse_ipv4_literal(ip) else {
            return LanPolicyError::InvalidAddress;
        };
        let (err, loopback) = classify_ipv4(v4, allow_loopback);
        if err != LanPolicyError::Ok {
            return err;
        }
        if let Some(target) = out {
            target.family = LanAddressFamily::IPv4;
            target.address = ip.to_string();
            target.zone_id.clear();
            target.is_loopback = loopback;
        }
        return LanPolicyError::Ok;
    }

    let (addr_part, zone_part) = if let Some(pct) = ip.find('%') {
        let zone = &ip[pct + 1..];
        if !is_valid_zone_id(zone) {
            return LanPolicyError::InvalidAddress;
        }
        (&ip[..pct], zone)
    } else {
        (ip, "")
    };

    let Some(v6) = parse_ipv6_literal(addr_part) else {
        return LanPolicyError::InvalidAddress;
    };

    // IPv4-mapped IPv6 ::ffff:a.b.c.d
    if v6[..10].iter().all(|&b| b == 0) && v6[10] == 0xff && v6[11] == 0xff {
        if !zone_part.is_empty() {
            return LanPolicyError::InvalidAddress;
        }
        let embedded = [v6[12], v6[13], v6[14], v6[15]];
        let (err, loopback) = classify_ipv4(embedded, allow_loopback);
        if err != LanPolicyError::Ok {
            return err;
        }
        if let Some(target) = out {
            target.family = LanAddressFamily::IPv6;
            target.address = addr_part.to_string();
            target.zone_id.clear();
            target.is_loopback = loopback;
        }
        return LanPolicyError::Ok;
    }

    // Unspecified "::"
    if v6.iter().all(|&b| b == 0) {
        return LanPolicyError::PublicAddressForbidden;
    }

    // Loopback "::1"
    if v6[..15].iter().all(|&b| b == 0) && v6[15] == 1 {
        if !allow_loopback || !zone_part.is_empty() {
            return if zone_part.is_empty() {
                LanPolicyError::PublicAddressForbidden
            } else {
                LanPolicyError::InvalidAddress
            };
        }
        if let Some(target) = out {
            target.family = LanAddressFamily::IPv6;
            target.address = addr_part.to_string();
            target.zone_id.clear();
            target.is_loopback = true;
        }
        return LanPolicyError::Ok;
    }

    // Link-Local fe80::/10
    if v6[0] == 0xfe && (v6[1] & 0xc0) == 0x80 {
        if let Some(target) = out {
            target.family = LanAddressFamily::IPv6;
            target.address = addr_part.to_string();
            target.zone_id = zone_part.to_string();
            target.is_loopback = false;
        }
        return LanPolicyError::Ok;
    }

    // Zone ID is only valid on link-local IPv6 addresses.
    if !zone_part.is_empty() {
        return LanPolicyError::InvalidAddress;
    }

    // ULA fc00::/7
    if (v6[0] & 0xfe) == 0xfc {
        if let Some(target) = out {
            target.family = LanAddressFamily::IPv6;
            target.address = addr_part.to_string();
            target.zone_id.clear();
            target.is_loopback = false;
        }
        return LanPolicyError::Ok;
    }

    LanPolicyError::PublicAddressForbidden
}

/// Returns `true` iff `ip` is a strict dotted-quad IPv4 literal in RFC 6598
/// CGNAT / Tailscale mesh range (`100.64.0.0/10`).
#[must_use]
pub fn is_cgnat_lan_ipv4(ip: &str) -> bool {
    parse_ipv4_literal(ip).is_some_and(|v4| v4[0] == 100 && (64..=127).contains(&v4[1]))
}

/// Encodes an offline LAN pairing QR URI:
/// `deskmate://pair?v=2&ip=<ip>&port=<1..65535>&fp=<16hex>&tok=<32hex>&name=<encoded>`
///
/// Returns an empty string if `endpoint` fails validation.
#[must_use]
pub fn encode_pairing_uri(endpoint: &LanPairingEndpoint, allow_loopback: bool) -> String {
    if endpoint.port == 0
        || validate_lan_address(&endpoint.ip, allow_loopback, None) != LanPolicyError::Ok
        || !is_hex_string(&endpoint.fingerprint_hex, DEVICE_FINGERPRINT_HEX_LEN)
        || endpoint.name.len() > 128
    {
        return String::new();
    }
    let fp_lower = endpoint.fingerprint_hex.to_ascii_lowercase();
    let mut ip_encoded = String::with_capacity(endpoint.ip.len());
    for c in endpoint.ip.chars() {
        if c == '%' {
            ip_encoded.push_str("%25");
        } else {
            ip_encoded.push(c);
        }
    }
    let tok_hex = hex_encode(&endpoint.token);
    format!(
        "deskmate://pair?v=2&ip={ip_encoded}&port={}&fp={fp_lower}&tok={tok_hex}&name={}",
        endpoint.port,
        percent_encode(&endpoint.name)
    )
}

/// Parses and validates an offline LAN pairing QR URI.
pub fn parse_pairing_uri(
    uri: &str,
    out: &mut LanPairingEndpoint,
    allow_loopback: bool,
) -> LanPolicyError {
    const PREFIX: &str = "deskmate://pair?";
    let Some(query) = uri.strip_prefix(PREFIX) else {
        return LanPolicyError::InvalidPairingUri;
    };
    if query.is_empty() {
        return LanPolicyError::InvalidPairingUri;
    }

    let mut has_v = false;
    let mut has_ip = false;
    let mut has_port = false;
    let mut has_fp = false;
    let mut has_tok = false;
    let mut has_name = false;

    let mut ip_val = String::new();
    let mut port_val = 0u16;
    let mut fp_val = String::new();
    let mut tok_val = [0u8; 16];
    let mut name_val = String::new();

    if query.ends_with('&') {
        return LanPolicyError::InvalidPairingUri;
    }

    for pair in query.split('&') {
        let Some((key, val)) = pair.split_once('=') else {
            return LanPolicyError::InvalidPairingUri;
        };
        match key {
            "v" => {
                if has_v || val != "2" {
                    return LanPolicyError::InvalidPairingUri;
                }
                has_v = true;
            }
            "ip" => {
                if has_ip {
                    return LanPolicyError::InvalidPairingUri;
                }
                let Some(decoded) = percent_decode(val) else {
                    return LanPolicyError::InvalidPairingUri;
                };
                ip_val = decoded;
                has_ip = true;
            }
            "port" => {
                if has_port {
                    return LanPolicyError::InvalidPairingUri;
                }
                let Some(p) = parse_port(val) else {
                    return LanPolicyError::InvalidPort;
                };
                port_val = p;
                has_port = true;
            }
            "fp" => {
                if has_fp || !is_hex_string(val, DEVICE_FINGERPRINT_HEX_LEN) {
                    return LanPolicyError::InvalidPairingUri;
                }
                fp_val = val.to_ascii_lowercase();
                has_fp = true;
            }
            "tok" => {
                if has_tok || !is_hex_string(val, 32) {
                    return LanPolicyError::InvalidPairingUri;
                }
                let mut decoded = Vec::new();
                if !hex_decode(val, &mut decoded) || decoded.len() != 16 {
                    return LanPolicyError::InvalidPairingUri;
                }
                tok_val.copy_from_slice(&decoded);
                has_tok = true;
            }
            "name" => {
                if has_name {
                    return LanPolicyError::InvalidPairingUri;
                }
                let Some(decoded) = percent_decode(val) else {
                    return LanPolicyError::InvalidPairingUri;
                };
                if decoded.len() > 128 {
                    return LanPolicyError::InvalidPairingUri;
                }
                name_val = decoded;
                has_name = true;
            }
            _ => return LanPolicyError::InvalidPairingUri,
        }
    }

    if !has_v || !has_ip || !has_port || !has_fp || !has_tok || !has_name {
        return LanPolicyError::InvalidPairingUri;
    }

    let ip_err = validate_lan_address(&ip_val, allow_loopback, None);
    if ip_err != LanPolicyError::Ok {
        return ip_err;
    }

    out.ip = ip_val;
    out.port = port_val;
    out.fingerprint_hex = fp_val;
    out.token = tok_val;
    out.name = name_val;
    LanPolicyError::Ok
}
