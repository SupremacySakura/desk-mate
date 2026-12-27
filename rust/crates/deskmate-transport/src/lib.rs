//! Pure-Rust transport abstraction layer (zero C `-sys` dependencies).

pub mod annex_b;
pub mod aoa;
pub mod aoa_hid;
pub mod clipboard_sync;
pub mod connection_diagnostics;
pub mod input_frames;
pub mod input_share;
pub mod lan_client_service;
pub mod lan_discovery;
pub mod lan_host_service;
pub mod lan_service;
pub mod lan_socket;
pub mod performance_diagnostics;
pub mod session_profile;
pub mod update_crypto;
pub mod update_json;
pub mod update_manifest;
pub mod update_semver;
pub mod utf8_path;

/// Returns the wire protocol version advertised by the transport layer.
pub const fn transport_protocol_version() -> u16 {
    deskmate_protocol::PROTOCOL_VERSION
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn transport_matches_protocol_version() {
        assert_eq!(
            transport_protocol_version(),
            deskmate_protocol::PROTOCOL_VERSION
        );
    }
}
