//! Entry point for the macOS privileged `DeskMateUsbNetHelper` daemon (Rust rewrite).

mod dhcp;
mod feth_bpf;
mod ipc;
mod libusb_ffi;
mod rndis;
mod sys;
mod usb_rndis;

use crate::ipc::{
    HelperIpcServer, USB_NET_DEFAULT_SUPPORT_DIR, USB_NET_HELPER_BUILD, USB_NET_HELPER_VERSION,
};
use crate::usb_rndis::UsbRndisManager;
use std::env;
use std::ffi::c_int;
use std::fs;
use std::os::unix::fs::MetadataExt;
use std::process::ExitCode;
use std::sync::atomic::{AtomicBool, Ordering};
use std::thread;
use std::time::Duration;

static SHOULD_EXIT: AtomicBool = AtomicBool::new(false);

extern "C" fn handle_signal(_sig: c_int) {
    SHOULD_EXIT.store(true, Ordering::Release);
}

fn print_usage(argv0: &str) {
    eprintln!(
        "Usage: {argv0} [options]\n  \
         --version              Print helper version and exit\n  \
         --foreground           Run in foreground (with USB scanning)\n  \
         --no-usb               Skip USB scanning (IPC-only test mode)\n  \
         --config-dir PATH      Override config/state directory\n  \
         --socket PATH          Override Unix control socket path\n  \
         --owner-uid UID        Authorize UID to connect to socket"
    );
}

fn main() -> ExitCode {
    let args: Vec<String> = env::args().collect();
    let argv0 = args
        .first()
        .map(String::as_str)
        .unwrap_or("DeskMateUsbNetHelper");

    let mut support_dir = USB_NET_DEFAULT_SUPPORT_DIR.to_string();
    let mut socket_path_override = String::new();
    let mut foreground = false;
    let mut skip_usb = false;
    let mut owner_uid = sys::current_euid();
    let mut owner_uid_explicit = false;

    let mut i = 1usize;
    while i < args.len() {
        let arg = args[i].as_str();
        match arg {
            "--version" => {
                println!(
                    "DeskMateUsbNetHelper {} (build {})",
                    USB_NET_HELPER_VERSION, USB_NET_HELPER_BUILD
                );
                return ExitCode::SUCCESS;
            }
            "--foreground" => {
                foreground = true;
            }
            "--no-usb" => {
                skip_usb = true;
            }
            "--help" | "-h" => {
                print_usage(argv0);
                return ExitCode::SUCCESS;
            }
            "--config-dir" if i + 1 < args.len() => {
                i += 1;
                support_dir = args[i].clone();
            }
            "--socket" if i + 1 < args.len() => {
                i += 1;
                socket_path_override = args[i].clone();
            }
            "--owner-uid" if i + 1 < args.len() => {
                i += 1;
                match args[i].parse::<u32>() {
                    Ok(uid) => {
                        owner_uid = uid;
                        owner_uid_explicit = true;
                    }
                    Err(_) => {
                        eprintln!("invalid --owner-uid");
                        return ExitCode::from(2);
                    }
                }
            }
            _ => {
                eprintln!("unknown option: {arg}");
                print_usage(argv0);
                return ExitCode::from(2);
            }
        }
        i += 1;
    }

    let _ = fs::create_dir_all(&support_dir);

    let config_path = format!("{}/config.json", support_dir);
    let managed_path = format!("{}/managed_interfaces.txt", support_dir);
    let socket_path = if !socket_path_override.is_empty() {
        socket_path_override
    } else {
        format!("{}/control.sock", support_dir)
    };

    sys::ignore_sigpipe();
    sys::install_signal_handler(sys::SIGTERM, handle_signal);
    sys::install_signal_handler(sys::SIGINT, handle_signal);

    if !owner_uid_explicit && sys::current_euid() == 0 {
        if let Ok(meta) = fs::metadata(&config_path) {
            if meta.uid() != 0 {
                owner_uid = meta.uid();
            }
        }
    }

    let mut manager = UsbRndisManager::new(config_path, managed_path, skip_usb);
    if let Err(err) = manager.start() {
        eprintln!("DeskMateUsbNetHelper failed to start: {err}");
        return ExitCode::from(1);
    }

    let mut ipc = HelperIpcServer::new(socket_path.clone(), owner_uid, manager.handlers());
    if let Err(err) = ipc.start() {
        eprintln!("DeskMateUsbNetHelper IPC failed: {err}");
        manager.stop();
        return ExitCode::from(1);
    }

    eprintln!(
        "DeskMateUsbNetHelper {} started (foreground={}, no_usb={}, socket={})",
        USB_NET_HELPER_VERSION,
        if foreground { 1 } else { 0 },
        if skip_usb { 1 } else { 0 },
        socket_path
    );

    while !SHOULD_EXIT.load(Ordering::Acquire) && !manager.had_undrained_transfers() {
        thread::sleep(Duration::from_millis(100));
    }

    let restart_for_undrained = manager.had_undrained_transfers();
    ipc.stop();
    manager.stop();
    if restart_for_undrained {
        eprintln!(
            "DeskMateUsbNetHelper exiting due to undrained USB transfers so launchd can respawn cleanly"
        );
        return ExitCode::from(1);
    }
    ExitCode::SUCCESS
}
