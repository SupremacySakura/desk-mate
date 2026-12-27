use std::ffi::c_void;
use std::fs::File;
use std::os::windows::io::{AsRawHandle, FromRawHandle, OwnedHandle, RawHandle};
use std::ptr::{null, null_mut};

const TOKEN_QUERY: u32 = 0x0008;
const TOKEN_USER: u32 = 1;
const GENERIC_ALL: u32 = 0x1000_0000;
const SET_ACCESS: u32 = 2;
const TRUSTEE_IS_SID: u32 = 0;
const TRUSTEE_IS_USER: u32 = 1;
const SE_FILE_OBJECT: u32 = 1;
const PROTECTED_DACL_SECURITY_INFORMATION: u32 = 0x8000_0004;

#[repr(C)]
struct UserSid {
    sid: *mut c_void,
    attributes: u32,
}

#[repr(C)]
struct Trustee {
    multiple_trustee: *const Trustee,
    operation: u32,
    form: u32,
    kind: u32,
    name: *mut u16,
}

#[repr(C)]
struct ExplicitAccess {
    permissions: u32,
    mode: u32,
    inheritance: u32,
    trustee: Trustee,
}

#[link(name = "advapi32")]
extern "system" {
    fn OpenProcessToken(process: RawHandle, access: u32, token: *mut RawHandle) -> i32;
    fn GetTokenInformation(
        token: RawHandle,
        class: u32,
        info: *mut c_void,
        capacity: u32,
        size: *mut u32,
    ) -> i32;
    fn SetEntriesInAclW(
        count: u32,
        entries: *const ExplicitAccess,
        old_acl: *const c_void,
        new_acl: *mut *mut c_void,
    ) -> u32;
    fn SetSecurityInfo(
        handle: RawHandle,
        object_type: u32,
        security_info: u32,
        owner: *const c_void,
        group: *const c_void,
        dacl: *const c_void,
        sacl: *const c_void,
    ) -> u32;
}

#[link(name = "kernel32")]
extern "system" {
    fn GetCurrentProcess() -> RawHandle;
    fn LocalFree(memory: *mut c_void) -> *mut c_void;
}

// Preserve the Windows Host's best-effort owner-only DACL. Apply it through
// the exclusively opened file handle before writing the persisted identity.
pub(super) fn restrict_to_current_user(file: &File) {
    let mut token = null_mut();
    if unsafe { OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &mut token) } == 0 {
        return;
    }
    let token = unsafe { OwnedHandle::from_raw_handle(token) };
    let mut size = 0;
    unsafe { GetTokenInformation(token.as_raw_handle(), TOKEN_USER, null_mut(), 0, &mut size) };
    let capacity = size;
    if !(std::mem::size_of::<UserSid>() as u32..=4096).contains(&capacity) {
        return;
    }
    let mut info = vec![0usize; (capacity as usize).div_ceil(std::mem::size_of::<usize>())];
    if unsafe {
        GetTokenInformation(
            token.as_raw_handle(),
            TOKEN_USER,
            info.as_mut_ptr().cast(),
            capacity,
            &mut size,
        )
    } == 0
    {
        return;
    }
    // The SID returned inside the aligned token buffer is borrowed until SetEntriesInAclW.
    let user = unsafe { &*info.as_ptr().cast::<UserSid>() };
    let entry = ExplicitAccess {
        permissions: GENERIC_ALL,
        mode: SET_ACCESS,
        inheritance: 0,
        trustee: Trustee {
            multiple_trustee: null(),
            operation: 0,
            form: TRUSTEE_IS_SID,
            kind: TRUSTEE_IS_USER,
            name: user.sid.cast(),
        },
    };
    let mut acl = null_mut();
    if unsafe { SetEntriesInAclW(1, &entry, null(), &mut acl) } == 0 && !acl.is_null() {
        unsafe {
            SetSecurityInfo(
                file.as_raw_handle(),
                SE_FILE_OBJECT,
                PROTECTED_DACL_SECURITY_INFORMATION,
                null(),
                null(),
                acl,
                null(),
            );
            LocalFree(acl);
        }
    }
}
