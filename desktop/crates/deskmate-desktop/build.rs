use std::env;
use std::path::{Path, PathBuf};

fn find_macos_libusb_lib_dir(manifest_dir: &Path) -> Option<PathBuf> {
    if let Some(prefix) = env::var_os("DESKMATE_LIBUSB_PREFIX") {
        let lib = PathBuf::from(prefix).join("lib");
        if lib.exists() {
            return Some(lib);
        }
    }
    let repo_root = manifest_dir.join("../../..");
    let arch = env::var("CARGO_CFG_TARGET_ARCH").unwrap_or_else(|_| "aarch64".to_string());
    let dm_arch = if arch == "x86_64" { "x86_64" } else { "arm64" };
    let candidates = [
        repo_root
            .join("apps/macos-host/build")
            .join(format!("libusb-{dm_arch}-macos15.0"))
            .join("lib"),
        PathBuf::from("/opt/homebrew/opt/libusb/lib"),
        PathBuf::from("/opt/homebrew/lib"),
        PathBuf::from("/usr/local/opt/libusb/lib"),
        PathBuf::from("/usr/local/lib"),
    ];
    candidates.into_iter().find(|dir| {
        dir.join("libusb-1.0.dylib").exists() || dir.join("libusb-1.0.0.dylib").exists()
    })
}

fn main() {
    println!("cargo:rerun-if-env-changed=DESKMATE_LIBUSB_PREFIX");
    let target_os = env::var("CARGO_CFG_TARGET_OS").unwrap_or_default();
    if target_os != "macos" {
        return;
    }

    if env::var_os("CARGO_FEATURE_NATIVE_SHIM").is_some() {
        println!("cargo:rustc-link-arg-bins=-Wl,-rpath,/usr/lib/swift");
    }

    if env::var_os("CARGO_FEATURE_REAL_BACKEND").is_some() {
        let manifest_dir = PathBuf::from(env::var("CARGO_MANIFEST_DIR").expect("CARGO_MANIFEST_DIR"));
        if let Some(libusb_dir) = find_macos_libusb_lib_dir(&manifest_dir) {
            println!("cargo:rustc-link-arg-bins=-Wl,-rpath,{}", libusb_dir.display());
        }
    }
}
