use std::env;
use std::path::{Path, PathBuf};
use std::process::Command;

fn main() {
    println!("cargo:rerun-if-env-changed=DESKMATE_NATIVE_LIB_DIR");
    println!("cargo:rerun-if-env-changed=DESKMATE_LIBUSB_PREFIX");
    println!("cargo:rerun-if-env-changed=DESKMATE_LIBUSB_LIB_DIR");

    if env::var_os("CARGO_FEATURE_NATIVE_SHIM").is_none() {
        return;
    }

    let real_backend = env::var_os("CARGO_FEATURE_REAL_BACKEND").is_some();
    let manifest_dir = PathBuf::from(env::var("CARGO_MANIFEST_DIR").expect("CARGO_MANIFEST_DIR"));
    let target_os = env::var("CARGO_CFG_TARGET_OS").unwrap_or_default();

    match target_os.as_str() {
        "macos" => link_macos(&manifest_dir, real_backend),
        "windows" => link_windows(&manifest_dir, real_backend),
        other => {
            println!("cargo:warning=native-shim feature is a no-op on target_os={other}");
        }
    }
}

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
        dir.join("libusb-1.0.dylib").exists()
            || dir.join("libusb-1.0.0.dylib").exists()
            || dir.join("libusb-1.0.a").exists()
    })
}

fn link_macos(manifest_dir: &Path, real_backend: bool) {
    let default_subdir = if real_backend {
        "../../native-shims/macos/build/real"
    } else {
        "../../native-shims/macos/build"
    };
    let lib_dir = env::var_os("DESKMATE_NATIVE_LIB_DIR")
        .map(PathBuf::from)
        .unwrap_or_else(|| manifest_dir.join(default_subdir));
    let static_lib = lib_dir.join("libdeskmate_macos_shim.a");

    println!("cargo:rerun-if-changed={}", static_lib.display());
    if !static_lib.exists() {
        let mode = if real_backend { " --mode=real" } else { "" };
        panic!(
            "Missing macOS native shim static library at {}. Run `bash desktop/native-shims/macos/build_macos_shim.sh{mode}` first or set DESKMATE_NATIVE_LIB_DIR.",
            static_lib.display()
        );
    }

    let swift_lib_toolchain = Command::new("xcrun")
        .args(["--sdk", "macosx", "--find", "swiftc"])
        .output()
        .ok()
        .filter(|o| o.status.success())
        .and_then(|o| String::from_utf8(o.stdout).ok())
        .map(|s| PathBuf::from(s.trim()))
        .and_then(|swiftc| swiftc.parent().map(|bin| bin.join("../lib/swift/macosx")))
        .and_then(|p| p.canonicalize().ok());

    println!("cargo:rustc-link-search=native={}", lib_dir.display());
    println!("cargo:rustc-link-search=native=/usr/lib/swift");
    if let Some(tc_dir) = swift_lib_toolchain {
        println!("cargo:rustc-link-search=native={}", tc_dir.display());
    }

    println!("cargo:rustc-link-lib=static:+whole-archive=deskmate_macos_shim");

    if real_backend {
        if let Some(libusb_dir) = find_macos_libusb_lib_dir(manifest_dir) {
            println!("cargo:rustc-link-search=native={}", libusb_dir.display());
        } else {
            println!("cargo:warning=Could not locate libusb-1.0 lib dir; set DESKMATE_LIBUSB_PREFIX if linking fails.");
        }
        println!("cargo:rustc-link-lib=c++");
        println!("cargo:rustc-link-lib=usb-1.0");
        for fw in [
            "Accelerate",
            "AppKit",
            "AudioToolbox",
            "CoreAudio",
            "CoreFoundation",
            "CoreGraphics",
            "CoreImage",
            "CoreMedia",
            "CoreVideo",
            "IOKit",
            "ScreenCaptureKit",
            "VideoToolbox",
            "ApplicationServices",
            "ServiceManagement",
            "UserNotifications",
        ] {
            println!("cargo:rustc-link-lib=framework={fw}");
        }
    } else {
        println!("cargo:rustc-link-lib=framework=AppKit");
        println!("cargo:rustc-link-lib=framework=CoreGraphics");
        println!("cargo:rustc-link-lib=framework=Foundation");
    }

    println!("cargo:rustc-link-arg=-Wl,-rpath,/usr/lib/swift");
}

fn link_windows(manifest_dir: &Path, real_backend: bool) {
    let default_subdir = if real_backend {
        "../../native-shims/windows/build/real"
    } else {
        "../../native-shims/windows/build"
    };
    let lib_dir = env::var_os("DESKMATE_NATIVE_LIB_DIR")
        .map(PathBuf::from)
        .unwrap_or_else(|| manifest_dir.join(default_subdir));
    let static_lib = lib_dir.join("deskmate_windows_shim.lib");

    println!("cargo:rerun-if-changed={}", static_lib.display());
    if !static_lib.exists() {
        panic!(
            "Missing Windows native shim static library at {}. Build the Windows shim first or set DESKMATE_NATIVE_LIB_DIR.",
            static_lib.display()
        );
    }

    println!("cargo:rustc-link-search=native={}", lib_dir.display());

    if real_backend {
        let libusb_dir = env::var_os("DESKMATE_LIBUSB_LIB_DIR")
            .map(PathBuf::from)
            .unwrap_or_else(|| PathBuf::from(r"C:\dm\deps\libusb-msvc\lib"));
        println!("cargo:rustc-link-search=native={}", libusb_dir.display());

        for archive in ["deskmate_windows_backend.lib", "deskmate_platform_common.lib", "deskmate_protocol.lib"] {
            println!("cargo:rerun-if-changed={}", lib_dir.join(archive).display());
        }
        println!("cargo:rerun-if-changed={}", libusb_dir.join("libusb-1.0.lib").display());

        // Exact verified link order; `deskmate_desktop_core` is NOT linked here because
        // Rust `deskmate-app` provides the single authoritative copy.
        println!("cargo:rustc-link-lib=static=deskmate_windows_shim");
        println!("cargo:rustc-link-lib=static=deskmate_windows_backend");
        println!("cargo:rustc-link-lib=static=deskmate_platform_common");
        println!("cargo:rustc-link-lib=static=deskmate_protocol");
        // Pass the original MSVC archive to the final executable linker.
        println!("cargo:rustc-link-lib=static:-bundle=libusb-1.0");

        for sys_lib in [
            "dwmapi",
            "d3d10",
            "d3d11",
            "dxgi",
            "windowsapp",
            "d3dcompiler",
            "dxguid",
            "mfplat",
            "mfreadwrite",
            "mfuuid",
            "wmcodecdspuuid",
            "shcore",
            "shell32",
            "advapi32",
            "wtsapi32",
            "winmm",
            "avrt",
            "winhttp",
            "ws2_32",
            "iphlpapi",
            "bcrypt",
            "ntdll",
            "userenv",
            "synchronization",
            "imm32",
            "windowscodecs",
            "ole32",
            "oleaut32",
            "user32",
            "gdi32",
            "setupapi",
            "cfgmgr32",
        ] {
            println!("cargo:rustc-link-lib={sys_lib}");
        }
    } else {
        println!("cargo:rustc-link-lib=static=deskmate_windows_shim");
        println!("cargo:rustc-link-lib=user32");
        println!("cargo:rustc-link-lib=gdi32");
        println!("cargo:rustc-link-lib=shcore");
    }
}
