pub mod ffi;
pub mod mock;
#[cfg(feature = "native-shim")]
pub mod native;
pub mod traits;
pub mod tray;
pub mod window_level;

pub use ffi::DM_HOST_FFI_ABI_VERSION;
pub use mock::MockHostBackend;
#[cfg(feature = "native-shim")]
pub use native::NativeHostBackend;
pub use traits::{
    DisplayCaptureBackend, DisplayPlacement, DockPolicy, HostBackendEvent, NativeDisplay,
    PlatformBackend, PlatformError, SystemChromeBackend,
};
pub use tray::{TrayCommand, TrayMenuHandle};
pub use window_level::{get_native_window_level, set_native_window_topmost};

/// Keeps the Rust C ABI crate linked for the native Host shim.
#[used]
static DESKMATE_WIRE_V1_ANCHOR: extern "C" fn() -> bool = {
    extern "C" fn wire_v1_linked() -> bool {
        !deskmate_cabi::dm_wire_v1().is_null()
    }
    wire_v1_linked
};

/// Returns `true` when the Rust wire header codec ABI (`dm_wire_v1`) is linked.
pub fn wire_v1_is_linked() -> bool {
    DESKMATE_WIRE_V1_ANCHOR()
}
