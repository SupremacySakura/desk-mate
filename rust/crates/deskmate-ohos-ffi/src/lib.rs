//! HarmonyOS NEXT (OHOS) hardware media FFI crate (zero external C `-sys` dependencies).

pub mod audio_player;
pub mod backend;
pub mod mic_capturer;
pub mod runtime_bridge;
pub mod sys;
mod video_abi;
pub mod video_decoder;

#[cfg(unix)]
#[no_mangle]
pub extern "C" fn dm_ohos_fd_v1() -> *const deskmate_mobile_engine::fd_abi::FdApi {
    &deskmate_mobile_engine::fd_abi::FD_API
}

#[no_mangle]
pub extern "C" fn dm_wire_v1() -> *const deskmate_protocol::wire_abi::WireApi {
    &deskmate_protocol::wire_abi::WIRE_API
}

pub use deskmate_mobile_core::cabi::dm_mobile_core_v1;

/// Applies a fixed refresh rate using the API available on the running system.
///
/// # Safety
/// `component` must be live. `result` must point to writable storage.
#[no_mangle]
pub unsafe extern "C" fn dm_ohos_rs_set_expected_frame_rate(
    component: *mut sys::OH_NativeXComponent,
    hz: i32,
    result: *mut i32,
) -> bool {
    if component.is_null() || result.is_null() {
        return false;
    }
    let range = sys::OH_NativeXComponent_ExpectedRateRange {
        min: hz,
        max: hz,
        expected: hz,
    };
    let Some(status) = (unsafe { sys::set_expected_frame_rate_range(component, range) }) else {
        return false;
    };
    unsafe { result.write(status) };
    true
}

/// Smoke symbol returning the wire protocol version from the Rust mobile engine.
#[no_mangle]
pub extern "C" fn dm_ohos_rs_protocol_version() -> u16 {
    deskmate_mobile_engine::engine_protocol_version()
}

/// Smoke symbol exercising `deskmate-mobile-core` across the FFI boundary.
#[no_mangle]
pub extern "C" fn dm_ohos_rs_pressure_curve_smoke(raw: f32, gamma: f32) -> f32 {
    deskmate_mobile_core::pressure_curve_smoke(raw, gamma)
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn ohos_ffi_smoke_symbols_work() {
        assert_eq!(
            dm_ohos_rs_protocol_version(),
            deskmate_mobile_engine::engine_protocol_version()
        );
        assert!((dm_ohos_rs_pressure_curve_smoke(0.5, 2.0) - 0.25).abs() < 1e-6);
    }
}
