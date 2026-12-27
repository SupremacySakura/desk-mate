pub mod capability;
pub mod gestures;
pub mod input_focus;
pub mod input_share_routing;
pub mod multi_device_scheduler;
pub mod perf_policy;
pub mod readiness;
pub mod recovery;
pub mod snapback;
pub mod topology;
pub mod trackpad;
pub mod transport;

pub const DM_DESKTOP_CORE_ABI_VERSION: u32 = 1;

/// Returns the compiled desktop-core C-ABI version number.
#[no_mangle]
pub extern "C" fn dm_desktop_core_abi_version() -> u32 {
    DM_DESKTOP_CORE_ABI_VERSION
}

/// Converts a nullable raw pointer + length into a safe slice without UB.
///
/// # Safety
/// If `ptr` is non-null and `len > 0`, `ptr` must point to at least `len`
/// properly aligned, initialized elements of type `T` for the lifetime `'a`.
pub(crate) unsafe fn slice_from_raw<'a, T>(ptr: *const T, len: usize) -> &'a [T] {
    if ptr.is_null() || len == 0 {
        &[]
    } else {
        std::slice::from_raw_parts(ptr, len)
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn abi_version_is_one() {
        assert_eq!(dm_desktop_core_abi_version(), 1);
    }
}
