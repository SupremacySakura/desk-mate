//! Minimal `libusb-1.0` C FFI bindings with ABI-verified struct layouts.

use crate::sys::Timeval;
use std::ffi::{c_char, c_int, c_uchar, c_uint, c_void, CStr};

// ---- libusb return / error codes ----
pub const LIBUSB_SUCCESS: c_int = 0;
pub const LIBUSB_ERROR_ACCESS: c_int = -3;
pub const LIBUSB_ERROR_NO_DEVICE: c_int = -4;
pub const LIBUSB_ERROR_BUSY: c_int = -6;

// ---- libusb request / descriptor / endpoint masks ----
pub const LIBUSB_REQUEST_TYPE_CLASS: u8 = 0x20;
pub const LIBUSB_RECIPIENT_INTERFACE: u8 = 0x01;
pub const LIBUSB_ENDPOINT_OUT: u8 = 0x00;
pub const LIBUSB_ENDPOINT_IN: u8 = 0x80;
pub const LIBUSB_ENDPOINT_DIR_MASK: u8 = 0x80;
pub const LIBUSB_TRANSFER_TYPE_MASK: u8 = 0x03;
pub const LIBUSB_TRANSFER_TYPE_BULK: u8 = 0x02;

// ---- libusb transfer status codes ----
pub const LIBUSB_TRANSFER_COMPLETED: c_int = 0;
pub const LIBUSB_TRANSFER_NO_DEVICE: c_int = 5;

/// Opaque libusb context.
#[repr(C)]
pub struct LibusbContext {
    _private: [u8; 0],
}

/// Opaque libusb device.
#[repr(C)]
pub struct LibusbDevice {
    _private: [u8; 0],
}

/// Opaque libusb device handle.
#[repr(C)]
pub struct LibusbDeviceHandle {
    _private: [u8; 0],
}

/// Verified `struct libusb_device_descriptor` (18 bytes, align 2).
#[repr(C)]
#[derive(Clone, Copy, Debug, Default)]
pub struct LibusbDeviceDescriptor {
    pub b_length: u8,
    pub b_descriptor_type: u8,
    pub bcd_usb: u16,
    pub b_device_class: u8,
    pub b_device_sub_class: u8,
    pub b_device_protocol: u8,
    pub b_max_packet_size0: u8,
    pub id_vendor: u16,
    pub id_product: u16,
    pub bcd_device: u16,
    pub i_manufacturer: u8,
    pub i_product: u8,
    pub i_serial_number: u8,
    pub b_num_configurations: u8,
}

/// Verified `struct libusb_endpoint_descriptor` (32 bytes, align 8).
#[repr(C)]
pub struct LibusbEndpointDescriptor {
    pub b_length: u8,
    pub b_descriptor_type: u8,
    pub b_endpoint_address: u8,
    pub bm_attributes: u8,
    pub w_max_packet_size: u16,
    pub b_interval: u8,
    pub b_refresh: u8,
    pub b_synch_address: u8,
    pub extra: *const c_uchar,
    pub extra_length: c_int,
}

/// Verified `struct libusb_interface_descriptor` (40 bytes, align 8).
#[repr(C)]
pub struct LibusbInterfaceDescriptor {
    pub b_length: u8,
    pub b_descriptor_type: u8,
    pub b_interface_number: u8,
    pub b_alternate_setting: u8,
    pub b_num_endpoints: u8,
    pub b_interface_class: u8,
    pub b_interface_sub_class: u8,
    pub b_interface_protocol: u8,
    pub i_interface: u8,
    pub endpoint: *const LibusbEndpointDescriptor,
    pub extra: *const c_uchar,
    pub extra_length: c_int,
}

/// Verified `struct libusb_interface` (16 bytes, align 8).
#[repr(C)]
pub struct LibusbInterface {
    pub altsetting: *const LibusbInterfaceDescriptor,
    pub num_altsetting: c_int,
}

/// Verified `struct libusb_config_descriptor` (40 bytes, align 8).
#[repr(C)]
pub struct LibusbConfigDescriptor {
    pub b_length: u8,
    pub b_descriptor_type: u8,
    pub w_total_length: u16,
    pub b_num_interfaces: u8,
    pub b_configuration_value: u8,
    pub i_configuration: u8,
    pub bm_attributes: u8,
    pub max_power: u8,
    pub interface: *const LibusbInterface,
    pub extra: *const c_uchar,
    pub extra_length: c_int,
}

pub type LibusbTransferCbFn = Option<extern "C" fn(transfer: *mut LibusbTransfer)>;

/// Verified `struct libusb_transfer` (64 bytes, align 8).
#[repr(C)]
pub struct LibusbTransfer {
    pub dev_handle: *mut LibusbDeviceHandle,
    pub flags: u8,
    pub endpoint: c_uchar,
    pub transfer_type: c_uchar,
    pub timeout: c_uint,
    pub status: c_int,
    pub length: c_int,
    pub actual_length: c_int,
    pub callback: LibusbTransferCbFn,
    pub user_data: *mut c_void,
    pub buffer: *mut c_uchar,
    pub num_iso_packets: c_int,
}

extern "C" {
    pub fn libusb_init(ctx: *mut *mut LibusbContext) -> c_int;
    pub fn libusb_exit(ctx: *mut LibusbContext);
    pub fn libusb_error_name(errcode: c_int) -> *const c_char;
    pub fn libusb_handle_events_timeout_completed(
        ctx: *mut LibusbContext,
        tv: *mut Timeval,
        completed: *mut c_int,
    ) -> c_int;

    pub fn libusb_get_device_list(
        ctx: *mut LibusbContext,
        list: *mut *mut *mut LibusbDevice,
    ) -> isize;
    pub fn libusb_free_device_list(list: *mut *mut LibusbDevice, unref_devices: c_int);
    pub fn libusb_get_bus_number(dev: *mut LibusbDevice) -> u8;
    pub fn libusb_get_device_address(dev: *mut LibusbDevice) -> u8;
    pub fn libusb_get_device_descriptor(
        dev: *mut LibusbDevice,
        desc: *mut LibusbDeviceDescriptor,
    ) -> c_int;
    pub fn libusb_get_active_config_descriptor(
        dev: *mut LibusbDevice,
        config: *mut *mut LibusbConfigDescriptor,
    ) -> c_int;
    pub fn libusb_get_config_descriptor(
        dev: *mut LibusbDevice,
        config_index: u8,
        config: *mut *mut LibusbConfigDescriptor,
    ) -> c_int;
    pub fn libusb_free_config_descriptor(config: *mut LibusbConfigDescriptor);

    pub fn libusb_open(dev: *mut LibusbDevice, dev_handle: *mut *mut LibusbDeviceHandle) -> c_int;
    pub fn libusb_close(dev_handle: *mut LibusbDeviceHandle);
    pub fn libusb_set_auto_detach_kernel_driver(
        dev_handle: *mut LibusbDeviceHandle,
        enable: c_int,
    ) -> c_int;
    pub fn libusb_claim_interface(
        dev_handle: *mut LibusbDeviceHandle,
        interface_number: c_int,
    ) -> c_int;
    pub fn libusb_release_interface(
        dev_handle: *mut LibusbDeviceHandle,
        interface_number: c_int,
    ) -> c_int;
    pub fn libusb_get_string_descriptor_ascii(
        dev_handle: *mut LibusbDeviceHandle,
        desc_index: u8,
        data: *mut c_uchar,
        length: c_int,
    ) -> c_int;
    pub fn libusb_control_transfer(
        dev_handle: *mut LibusbDeviceHandle,
        request_type: u8,
        b_request: u8,
        w_value: u16,
        w_index: u16,
        data: *mut c_uchar,
        w_length: u16,
        timeout: c_uint,
    ) -> c_int;

    pub fn libusb_alloc_transfer(iso_packets: c_int) -> *mut LibusbTransfer;
    pub fn libusb_free_transfer(transfer: *mut LibusbTransfer);
    pub fn libusb_submit_transfer(transfer: *mut LibusbTransfer) -> c_int;
    pub fn libusb_cancel_transfer(transfer: *mut LibusbTransfer) -> c_int;
}

/// Safe equivalent of the C inline helper `libusb_fill_bulk_transfer`.
#[allow(clippy::too_many_arguments)]
pub unsafe fn fill_bulk_transfer(
    transfer: *mut LibusbTransfer,
    dev_handle: *mut LibusbDeviceHandle,
    endpoint: u8,
    buffer: *mut u8,
    length: c_int,
    callback: LibusbTransferCbFn,
    user_data: *mut c_void,
    timeout: c_uint,
) {
    let t = &mut *transfer;
    t.dev_handle = dev_handle;
    t.endpoint = endpoint;
    t.transfer_type = LIBUSB_TRANSFER_TYPE_BULK;
    t.timeout = timeout;
    t.buffer = buffer;
    t.length = length;
    t.user_data = user_data;
    t.callback = callback;
}

pub fn error_name(code: c_int) -> String {
    let ptr = unsafe { libusb_error_name(code) };
    if ptr.is_null() {
        code.to_string()
    } else {
        unsafe { CStr::from_ptr(ptr) }.to_string_lossy().into_owned()
    }
}

#[cfg(test)]
mod tests {
    use super::*;
    use std::mem::{align_of, offset_of, size_of};

    #[test]
    fn libusb_abi_layouts_match_headers() {
        assert_eq!(size_of::<LibusbDeviceDescriptor>(), 18);
        assert_eq!(align_of::<LibusbDeviceDescriptor>(), 2);
        assert_eq!(offset_of!(LibusbDeviceDescriptor, id_vendor), 8);
        assert_eq!(offset_of!(LibusbDeviceDescriptor, id_product), 10);
        assert_eq!(offset_of!(LibusbDeviceDescriptor, i_manufacturer), 14);
        assert_eq!(offset_of!(LibusbDeviceDescriptor, i_product), 15);

        assert_eq!(size_of::<LibusbEndpointDescriptor>(), 32);
        assert_eq!(align_of::<LibusbEndpointDescriptor>(), 8);
        assert_eq!(offset_of!(LibusbEndpointDescriptor, b_endpoint_address), 2);
        assert_eq!(offset_of!(LibusbEndpointDescriptor, bm_attributes), 3);

        assert_eq!(size_of::<LibusbInterfaceDescriptor>(), 40);
        assert_eq!(align_of::<LibusbInterfaceDescriptor>(), 8);
        assert_eq!(offset_of!(LibusbInterfaceDescriptor, b_interface_number), 2);
        assert_eq!(offset_of!(LibusbInterfaceDescriptor, b_num_endpoints), 4);
        assert_eq!(offset_of!(LibusbInterfaceDescriptor, b_interface_class), 5);
        assert_eq!(
            offset_of!(LibusbInterfaceDescriptor, b_interface_sub_class),
            6
        );
        assert_eq!(
            offset_of!(LibusbInterfaceDescriptor, b_interface_protocol),
            7
        );
        assert_eq!(offset_of!(LibusbInterfaceDescriptor, endpoint), 16);
        assert_eq!(offset_of!(LibusbInterfaceDescriptor, extra), 24);
        assert_eq!(offset_of!(LibusbInterfaceDescriptor, extra_length), 32);

        assert_eq!(size_of::<LibusbInterface>(), 16);
        assert_eq!(offset_of!(LibusbInterface, altsetting), 0);
        assert_eq!(offset_of!(LibusbInterface, num_altsetting), 8);

        assert_eq!(size_of::<LibusbConfigDescriptor>(), 40);
        assert_eq!(offset_of!(LibusbConfigDescriptor, b_num_interfaces), 4);
        assert_eq!(offset_of!(LibusbConfigDescriptor, interface), 16);
        assert_eq!(offset_of!(LibusbConfigDescriptor, extra), 24);
        assert_eq!(offset_of!(LibusbConfigDescriptor, extra_length), 32);

        assert_eq!(size_of::<LibusbTransfer>(), 64);
        assert_eq!(align_of::<LibusbTransfer>(), 8);
        assert_eq!(offset_of!(LibusbTransfer, dev_handle), 0);
        assert_eq!(offset_of!(LibusbTransfer, flags), 8);
        assert_eq!(offset_of!(LibusbTransfer, endpoint), 9);
        assert_eq!(offset_of!(LibusbTransfer, transfer_type), 10);
        assert_eq!(offset_of!(LibusbTransfer, timeout), 12);
        assert_eq!(offset_of!(LibusbTransfer, status), 16);
        assert_eq!(offset_of!(LibusbTransfer, length), 20);
        assert_eq!(offset_of!(LibusbTransfer, actual_length), 24);
        assert_eq!(offset_of!(LibusbTransfer, callback), 32);
        assert_eq!(offset_of!(LibusbTransfer, user_data), 40);
        assert_eq!(offset_of!(LibusbTransfer, buffer), 48);
        assert_eq!(offset_of!(LibusbTransfer, num_iso_packets), 56);
    }
}
