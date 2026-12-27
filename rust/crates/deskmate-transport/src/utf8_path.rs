//! Cross-platform UTF-8 filesystem path helpers.
//!
//! Port of `apps/common/include/deskmate/platform/utf8_path.hpp`.

use std::path::{Path, PathBuf};

/// Converts a UTF-8 path string into a `PathBuf`.
#[must_use]
pub fn utf8_to_fs_path(path: &str) -> PathBuf {
    if path.is_empty() {
        return PathBuf::new();
    }
    PathBuf::from(path)
}

/// Converts a filesystem `Path` into a UTF-8 `String` without failing on
/// non-UTF-8 OS strings (lossy fallback on non-UTF-8 platform paths).
#[must_use]
pub fn fs_path_to_utf8(path: &Path) -> String {
    if path.as_os_str().is_empty() {
        return String::new();
    }
    path.to_string_lossy().into_owned()
}

/// Appends a UTF-8 / ASCII suffix (such as `".tmp"`) to a filesystem path
/// without losing existing extension components.
#[must_use]
pub fn append_fs_suffix(path: &Path, suffix: &str) -> PathBuf {
    let mut os = path.as_os_str().to_os_string();
    os.push(suffix);
    PathBuf::from(os)
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn roundtrip_and_suffix_preserve_utf8() {
        let p = utf8_to_fs_path("/tmp/桌伴/identity.json");
        assert_eq!(fs_path_to_utf8(&p), "/tmp/桌伴/identity.json");
        let tmp = append_fs_suffix(&p, ".tmp");
        assert_eq!(fs_path_to_utf8(&tmp), "/tmp/桌伴/identity.json.tmp");
        assert_eq!(fs_path_to_utf8(&utf8_to_fs_path("")), "");
    }
}
