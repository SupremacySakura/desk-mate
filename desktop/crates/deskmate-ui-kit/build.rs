//! Embeds every Quiet Glyph SVG from `shared/icons/svg/` into the binary.
//!
//! Packaged builds (macOS `.app`, Windows portable exe) run on machines where
//! the source tree does not exist, so the asset source must not depend on
//! on-disk icons. Generating the table here means newly added SVGs are picked
//! up automatically instead of relying on a hand-maintained allowlist.

use std::env;
use std::fmt::Write as _;
use std::fs;
use std::path::PathBuf;

fn main() {
    let manifest_dir = PathBuf::from(env::var("CARGO_MANIFEST_DIR").expect("CARGO_MANIFEST_DIR"));
    let svg_dir = manifest_dir.join("../../../shared/icons/svg");
    println!("cargo:rerun-if-changed={}", svg_dir.display());

    // Deliberately not canonicalized: on Windows that yields `\\?\` verbatim
    // paths, which are needlessly fragile inside `include_bytes!`.
    assert!(
        svg_dir.is_dir(),
        "shared icons dir {} not found",
        svg_dir.display()
    );

    let mut files: Vec<(String, PathBuf)> = fs::read_dir(&svg_dir)
        .unwrap_or_else(|e| panic!("read {}: {e}", svg_dir.display()))
        .filter_map(|entry| entry.ok())
        .map(|entry| entry.path())
        .filter(|path| path.extension().and_then(|s| s.to_str()) == Some("svg"))
        .filter_map(|path| {
            let name = path.file_name()?.to_str()?.to_owned();
            Some((name, path))
        })
        .collect();
    files.sort_by(|a, b| a.0.cmp(&b.0));

    let mut out = String::from(
        "/// `(file name, SVG bytes)` for every icon in `shared/icons/svg/`, sorted by name.\n\
         pub static EMBEDDED_ICONS: &[(&str, &[u8])] = &[\n",
    );
    for (name, path) in &files {
        println!("cargo:rerun-if-changed={}", path.display());
        writeln!(
            out,
            "    ({name:?}, include_bytes!({:?})),",
            path.display().to_string()
        )
        .unwrap();
    }
    out.push_str("];\n");

    let out_path = PathBuf::from(env::var("OUT_DIR").expect("OUT_DIR")).join("embedded_icons.rs");
    fs::write(&out_path, out).unwrap_or_else(|e| panic!("write {}: {e}", out_path.display()));
}
