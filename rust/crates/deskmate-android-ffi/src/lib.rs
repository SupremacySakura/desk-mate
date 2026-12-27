//! Android FFI cdylib entry point and zero-`-sys`-dependency media hardware wrappers.

pub mod audio_player;
pub mod backend;
#[cfg(target_os = "android")]
mod jni_bridge;
pub mod mic_capturer;
pub mod sys;
mod video_abi;
pub mod video_decoder;

#[cfg(unix)]
#[no_mangle]
pub extern "C" fn dm_android_fd_v1() -> *const deskmate_mobile_engine::fd_abi::FdApi {
    &deskmate_mobile_engine::fd_abi::FD_API
}

#[no_mangle]
pub extern "C" fn dm_wire_v1() -> *const deskmate_protocol::wire_abi::WireApi {
    &deskmate_protocol::wire_abi::WIRE_API
}

/// Re-exports the shared `deskmate-mobile-core` C-ABI dispatch table entry point.
pub use deskmate_mobile_core::cabi::dm_mobile_core_v1;

/// Smoke symbol returning the wire protocol version from the Rust mobile engine.
#[no_mangle]
pub extern "C" fn dm_android_rs_protocol_version() -> u16 {
    deskmate_mobile_engine::engine_protocol_version()
}

/// Smoke symbol exercising `deskmate-mobile-core` across the FFI boundary.
#[no_mangle]
pub extern "C" fn dm_android_rs_pressure_curve_smoke(raw: f32, gamma: f32) -> f32 {
    deskmate_mobile_core::pressure_curve_smoke(raw, gamma)
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn android_ffi_smoke_symbols_work() {
        assert_eq!(
            dm_android_rs_protocol_version(),
            deskmate_mobile_engine::engine_protocol_version()
        );
        assert!((dm_android_rs_pressure_curve_smoke(0.5, 2.0) - 0.25).abs() < 1e-6);
    }
}
