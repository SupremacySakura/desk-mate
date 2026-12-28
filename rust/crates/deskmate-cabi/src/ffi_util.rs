//! Shared C-ABI primitives, buffer ownership helpers, and callback adapters.

use std::ptr;

use deskmate_protocol::protocol::{ErrorAction, ErrorCode, ProtocolError};

/// Borrowed immutable byte slice passed across the C-ABI boundary.
#[repr(C)]
#[derive(Debug, Clone, Copy)]
pub struct DmSlice {
    pub ptr: *const u8,
    pub len: usize,
}

impl DmSlice {
    pub const EMPTY: Self = Self {
        ptr: ptr::null(),
        len: 0,
    };

    #[inline]
    pub fn from_bytes(bytes: &[u8]) -> Self {
        Self {
            ptr: if bytes.is_empty() {
                ptr::null()
            } else {
                bytes.as_ptr()
            },
            len: bytes.len(),
        }
    }

    #[allow(clippy::should_implement_trait)]
    #[inline]
    pub fn from_str(text: &str) -> Self {
        Self::from_bytes(text.as_bytes())
    }

    /// Borrows the slice as `&[u8]`.
    ///
    /// # Safety
    /// If `self.len > 0`, `self.ptr` must be valid for reads of `self.len` bytes.
    #[allow(clippy::result_unit_err)]
    #[inline]
    pub unsafe fn as_bytes<'a>(self) -> Result<&'a [u8], ()> {
        if self.len == 0 {
            return Ok(&[]);
        }
        if self.ptr.is_null() || self.len > isize::MAX as usize {
            return Err(());
        }
        Ok(unsafe { std::slice::from_raw_parts(self.ptr, self.len) })
    }

    /// Borrows the slice as UTF-8 `&str`.
    ///
    /// # Safety
    /// If `self.len > 0`, `self.ptr` must be valid for reads of `self.len` bytes.
    #[allow(clippy::result_unit_err)]
    #[inline]
    pub unsafe fn as_str<'a>(self) -> Result<&'a str, ()> {
        let bytes = unsafe { self.as_bytes()? };
        std::str::from_utf8(bytes).map_err(|_| ())
    }
}

/// Rust-allocated owned byte buffer returned across the C-ABI boundary.
/// Must be freed with [`dm_cabi_bytes_free`].
#[repr(C)]
#[derive(Debug, Clone, Copy)]
pub struct DmOwnedBytes {
    pub ptr: *mut u8,
    pub len: usize,
    pub cap: usize,
}

impl DmOwnedBytes {
    pub const EMPTY: Self = Self {
        ptr: ptr::null_mut(),
        len: 0,
        cap: 0,
    };

    pub fn from_vec(mut vec: Vec<u8>) -> Self {
        if vec.capacity() == 0 {
            return Self::EMPTY;
        }
        let ptr = vec.as_mut_ptr();
        let len = vec.len();
        let cap = vec.capacity();
        std::mem::forget(vec);
        Self { ptr, len, cap }
    }

    pub fn from_string(s: String) -> Self {
        Self::from_vec(s.into_bytes())
    }
}

/// Generates null-tolerant `Box` handle destructors with C ABI linkage.
macro_rules! dm_free_fn {
    ($($name:ident($ty:ty)),+ $(,)?) => {
        $(
            #[no_mangle]
            pub unsafe extern "C" fn $name(ptr: *mut $ty) {
                if !ptr.is_null() {
                    drop(unsafe { Box::from_raw(ptr) });
                }
            }
        )+
    };
}

/// Generates a `&mut T`-backed C entry point returning `$default` for null handles.
/// The body block runs with `$s` bound to `&mut $hty` and evaluates to `$ret`.
macro_rules! dm_handle_mut {
    ($(
        $name:ident($p:ident: $hty:ty $(, $arg:ident: $aty:ty)* $(,)?) -> $ret:ty
            = $default:expr => |$s:ident| $body:block
    )+)=> {
        $(
            #[no_mangle]
            pub unsafe extern "C" fn $name($p: *mut $hty $(, $arg: $aty)*) -> $ret {
                let Some($s) = (unsafe { $p.as_mut() }) else {
                    let default_ret: $ret = $default;
                    return default_ret;
                };
                $body
            }
        )+
    };
}

/// Generates a `&T`-backed C entry point returning `$default` for null handles.
macro_rules! dm_handle_const {
    ($(
        $name:ident($p:ident: $hty:ty $(, $arg:ident: $aty:ty)* $(,)?) -> $ret:ty
            = $default:expr => |$s:ident| $body:block
    )+)=> {
        $(
            #[no_mangle]
            pub unsafe extern "C" fn $name($p: *const $hty $(, $arg: $aty)*) -> $ret {
                let Some($s) = (unsafe { $p.as_ref() }) else {
                    let default_ret: $ret = $default;
                    return default_ret;
                };
                $body
            }
        )+
    };
}

/// Generates a handle method writing an `Option<T>` result into a required out pointer.
macro_rules! dm_opt_out_fn {
    ($(
        $name:ident($p:ident: $hp:ty, $out:ident: *mut $oty:ty $(, $arg:ident: $aty:ty)* $(,)?)
            [$pm:ident] => |$s:ident| $opt:expr, |$v:ident| $conv:expr
    );+ $(;)?) => {
        $(
            #[no_mangle]
            pub unsafe extern "C" fn $name($p: $hp, $out: *mut $oty $(, $arg: $aty)*) -> bool {
                let (Some($s), Some(out_ref)) = (unsafe { $p.$pm() }, unsafe { $out.as_mut() }) else {
                    return false;
                };
                match $opt {
                    Some($v) => {
                        *out_ref = $conv;
                        true
                    }
                    None => false,
                }
            }
        )+
    };
}

macro_rules! dm_field_val {
    ($m:ident, $field:ident) => {
        $m.$field
    };
    ($m:ident, $field:ident => $val:expr) => {
        $val
    };
}
pub(crate) use dm_field_val;

/// Generates `From<$src> for $dst` (or reference source) field-wise conversions.
/// Plain field names copy `m.field`; `field => expr` maps custom expressions.
macro_rules! dm_from_fields {
    ($($src:ty => $dst:ty |$m:ident| { $($field:ident $(=> $val:expr)?),+ $(,)? }),+ $(,)?) => {
        $(
            impl From<$src> for $dst {
                fn from($m: $src) -> Self {
                    Self {
                        $($field: $crate::ffi_util::dm_field_val!($m, $field $(=> $val)?)),+
                    }
                }
            }
        )+
    };
}

pub(crate) use {dm_free_fn, dm_from_fields, dm_handle_const, dm_handle_mut, dm_opt_out_fn};

#[inline]
pub(crate) fn slice_ptr<T>(slice: &[T]) -> *const T {
    if slice.is_empty() {
        ptr::null()
    } else {
        slice.as_ptr()
    }
}

/// Frees a [`DmOwnedBytes`] previously allocated by `deskmate-cabi`.
///
/// # Safety
/// `buf` must either be empty (`cap == 0`) or have been returned by this library
/// and not yet freed.
#[no_mangle]
pub unsafe extern "C" fn dm_cabi_bytes_free(buf: DmOwnedBytes) {
    if !buf.ptr.is_null() && buf.cap > 0 {
        let _ = unsafe { Vec::from_raw_parts(buf.ptr, buf.len, buf.cap) };
    }
}

/// C-ABI error descriptor mirroring `deskmate::protocol::ProtocolError`.
#[repr(C)]
#[derive(Debug, Clone, Copy)]
pub struct DmProtoError {
    pub code: u32,
    pub action: u32,
    pub detail: DmSlice,
}

impl DmProtoError {
    pub const OK: Self = Self {
        code: ErrorCode::None as u32,
        action: ErrorAction::None as u32,
        detail: DmSlice::EMPTY,
    };

    pub fn from_proto(err: ProtocolError) -> Self {
        Self {
            code: err.code as u32,
            action: err.action as u32,
            detail: DmSlice::from_str(err.detail),
        }
    }

    pub fn invalid_local(detail: &'static str) -> Self {
        Self {
            code: ErrorCode::InvalidLocalArgument as u32,
            action: ErrorAction::RejectLocalArgument as u32,
            detail: DmSlice::from_str(detail),
        }
    }

    pub fn is_ok(self) -> bool {
        self.code == ErrorCode::None as u32
    }
}

/// Helper to safely borrow a caller-provided byte slice.
///
/// # Safety
/// If `len > 0`, `ptr` must be valid for reads of `len` bytes.
#[inline]
pub unsafe fn borrow_bytes<'a>(ptr: *const u8, len: usize) -> Option<&'a [u8]> {
    if len == 0 {
        return Some(&[]);
    }
    if ptr.is_null() || len > isize::MAX as usize {
        return None;
    }
    Some(unsafe { std::slice::from_raw_parts(ptr, len) })
}

/// Helper to safely borrow a caller-provided UTF-8 byte slice.
///
/// # Safety
/// If `len > 0`, `ptr` must be valid for reads of `len` bytes.
#[inline]
pub unsafe fn borrow_utf8<'a>(ptr: *const u8, len: usize) -> Option<&'a str> {
    let bytes = unsafe { borrow_bytes(ptr, len)? };
    std::str::from_utf8(bytes).ok()
}

/// Returns true iff byte ranges `[a, a + a_len)` and `[b, b + b_len)` overlap.
#[inline]
pub(crate) fn byte_ranges_overlap(a: *const u8, a_len: usize, b: *const u8, b_len: usize) -> bool {
    if a_len == 0 || b_len == 0 {
        return false;
    }
    let a_addr = a as usize;
    let b_addr = b as usize;
    if a_addr < b_addr {
        b_addr - a_addr < a_len
    } else {
        a_addr - b_addr < b_len
    }
}

/// Validates that `len` is bounded by both `max_items` and `isize::MAX / size_of::<T>()`.
#[inline]
pub(crate) fn is_valid_slice_len<T>(len: usize, max_items: usize) -> bool {
    let elem = std::mem::size_of::<T>().max(1);
    let arch_max = (isize::MAX as usize) / elem;
    len <= max_items.min(arch_max)
}

/// Copies a static or borrowed UTF-8 string into `out_buf` if it fits, or
/// writes nothing on error. Always writes `*out_len` when `out_len` is non-null.
///
/// # Safety
/// `out_buf` must be writable for `out_capacity` bytes if non-null and non-empty.
#[inline]
pub unsafe fn write_slice_to_owned(out: *mut DmOwnedBytes, bytes: Vec<u8>) {
    if !out.is_null() {
        unsafe { *out = DmOwnedBytes::from_vec(bytes) };
    }
}
