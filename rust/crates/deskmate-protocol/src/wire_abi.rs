use crate::protocol::{
    decode_header, encode_header, ErrorAction, ErrorCode, Header, K_WIRE_HEADER_SIZE,
};

#[repr(C)]
pub struct WireError {
    code: u32,
    action: u32,
    detail: *const u8,
    detail_len: usize,
}

#[repr(C)]
pub struct WireApi {
    pub encode: unsafe extern "C" fn(*const Header, *mut u8),
    pub decode: unsafe extern "C" fn(*const u8, usize, *mut Header) -> WireError,
}

pub static WIRE_API: WireApi = WireApi { encode, decode };

unsafe extern "C" fn encode(header: *const Header, out: *mut u8) {
    if header.is_null() || out.is_null() {
        return;
    }
    let bytes = encode_header(unsafe { &*header });
    unsafe { std::ptr::copy_nonoverlapping(bytes.as_ptr(), out, bytes.len()) };
}

unsafe extern "C" fn decode(bytes: *const u8, len: usize, out: *mut Header) -> WireError {
    if out.is_null() {
        let detail = b"null header output pointer";
        return WireError {
            code: ErrorCode::InvalidLocalArgument as u32,
            action: ErrorAction::RejectLocalArgument as u32,
            detail: detail.as_ptr(),
            detail_len: detail.len(),
        };
    }
    let input = if bytes.is_null() || len < K_WIRE_HEADER_SIZE {
        &[]
    } else {
        unsafe { std::slice::from_raw_parts(bytes, K_WIRE_HEADER_SIZE) }
    };
    match decode_header(input) {
        Ok(header) => {
            unsafe { out.write(header) };
            WireError {
                code: ErrorCode::None as u32,
                action: ErrorAction::None as u32,
                detail: std::ptr::null(),
                detail_len: 0,
            }
        }
        Err(error) => WireError {
            code: error.code as u32,
            action: error.action as u32,
            detail: error.detail.as_ptr(),
            detail_len: error.detail.len(),
        },
    }
}
