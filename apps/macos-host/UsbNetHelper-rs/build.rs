use std::env;
use std::path::{Path, PathBuf};

fn find_libusb_lib_dir() -> Option<PathBuf> {
    if let Ok(prefix) = env::var("LIBUSB_PREFIX") {
        let p = Path::new(&prefix);
        let lib = p.join("lib");
        if lib.join("libusb-1.0.dylib").exists() || lib.join("libusb-1.0.0.dylib").exists() {
            return Some(lib);
        }
        if p.join("libusb-1.0.dylib").exists() || p.join("libusb-1.0.0.dylib").exists() {
            return Some(p.to_path_buf());
        }
    }

    for candidate in &[
        "/opt/homebrew/opt/libusb/lib",
        "/usr/local/opt/libusb/lib",
    ] {
        let p = Path::new(candidate);
        if p.join("libusb-1.0.dylib").exists() || p.join("libusb-1.0.0.dylib").exists() {
            return Some(p.to_path_buf());
        }
    }
    None
}

fn main() {
    println!("cargo:rerun-if-env-changed=LIBUSB_PREFIX");
    let lib_dir = find_libusb_lib_dir().unwrap_or_else(|| {
        panic!(
            "Could not locate libusb-1.0 dylib. Set LIBUSB_PREFIX or install libusb via Homebrew."
        )
    });
    println!("cargo:rustc-link-search=native={}", lib_dir.display());
    println!("cargo:rustc-link-lib=dylib=usb-1.0");
}
