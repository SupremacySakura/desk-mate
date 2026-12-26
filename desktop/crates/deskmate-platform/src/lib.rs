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
