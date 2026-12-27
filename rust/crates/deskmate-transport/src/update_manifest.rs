//! Signed update manifest parsing, signature verification, and mirror prefix helper.
//!
//! Equivalent to `apps/common/include/deskmate/platform/update_manifest.hpp` and
//! `apps/common/src/update_manifest.cpp`.

use crate::update_crypto::{ed25519_verify, hex_decode};
use crate::update_json::parse_json;
use crate::update_semver::{is_c_space, trim_ascii_ws};

pub use crate::update_semver::{compare_semver, is_newer_version, parse_semver, SemVer};

pub const DEFAULT_UPDATE_MANIFEST_URL: &str =
    "https://github.com/SupremacySakura/desk-mate/releases/latest/download/update-manifest.json";

pub const DEFAULT_RELEASES_URL: &str =
    "https://github.com/SupremacySakura/desk-mate/releases/latest";

pub const ALLOWED_RELEASES_URL_PREFIX: &str =
    "https://github.com/SupremacySakura/desk-mate/releases/";

pub const UPDATE_PUBLIC_KEY_HEX: &str =
    "4a4128a91fed00f0bb0f5f157e56f8fae6749b4575dff2d21bdc8546e0d98391";

pub const MAX_UPDATE_ARTIFACT_BYTES: u64 = 256 * 1024 * 1024;

#[derive(Debug, Clone, PartialEq, Eq, Default)]
pub struct UpdateArtifact {
    pub url: String,
    pub sha256: String,
    pub size: u64,
    pub signature: String,
}

#[derive(Debug, Clone, PartialEq, Eq, Default)]
pub struct UpdateManifest {
    pub schema: i32,
    pub version: String,
    pub tag: String,
    pub published_at: String,
    pub release_url: String,
    pub notes: String,
    pub artifact: Option<UpdateArtifact>,
}

fn has_control_or_whitespace(s: &str) -> bool {
    s.bytes().any(|b| b < 0x20 || b == 0x7F || is_c_space(b))
}

fn is_valid_https_url(s: &str) -> bool {
    s.starts_with("https://") && !has_control_or_whitespace(s)
}

fn is_allowed_release_url(s: &str) -> bool {
    s.starts_with(ALLOWED_RELEASES_URL_PREFIX) && !has_control_or_whitespace(s)
}

/// Builds the canonical message signed by Ed25519 for an update artifact.
#[must_use]
pub fn canonical_update_message(
    version: &str,
    platform: &str,
    sha256_hex: &str,
    size: u64,
) -> String {
    format!(
        "deskmate-update-v1\n{version}\n{platform}\n{}\n{size}",
        sha256_hex.to_ascii_lowercase()
    )
}

/// Parses and validates an `update-manifest.json` document for `platform_key`.
pub fn parse_update_manifest(json: &str, platform_key: &str) -> Result<UpdateManifest, String> {
    let root = parse_json(json).ok_or_else(|| "更新清单 JSON 格式无效".to_string())?;
    if root.as_object().is_none() {
        return Err("更新清单 JSON 格式无效".to_string());
    }

    let schema_ok = root.find("schema").and_then(|v| v.as_u64()) == Some(1);
    if !schema_ok {
        return Err("不支持的更新清单版本".to_string());
    }

    let version = root
        .find("version")
        .and_then(|v| v.as_str())
        .ok_or_else(|| "更新清单缺少有效版本号".to_string())?;
    if parse_semver(version).is_none() {
        return Err("更新清单缺少有效版本号".to_string());
    }

    let tag = root
        .find("tag")
        .and_then(|v| v.as_str())
        .map_or_else(|| format!("v{version}"), str::to_string);
    let published_at = root
        .find("published_at")
        .and_then(|v| v.as_str())
        .unwrap_or("")
        .to_string();
    let release_url = root
        .find("release_url")
        .and_then(|v| v.as_str())
        .filter(|s| is_allowed_release_url(s))
        .unwrap_or(DEFAULT_RELEASES_URL)
        .to_string();
    let notes = root
        .find("notes")
        .and_then(|v| v.as_str())
        .unwrap_or("")
        .to_string();

    let mut out = UpdateManifest {
        schema: 1,
        version: version.to_string(),
        tag,
        published_at,
        release_url,
        notes,
        artifact: None,
    };

    let artifacts = root
        .find("artifacts")
        .filter(|v| v.as_object().is_some())
        .ok_or_else(|| "更新清单缺少 artifacts 字段".to_string())?;

    let Some(item) = artifacts.find(platform_key) else {
        return Ok(out);
    };
    if item.as_object().is_none() {
        return Err("平台安装包描述格式无效".to_string());
    }

    let url = item
        .find("url")
        .and_then(|v| v.as_str())
        .filter(|s| is_valid_https_url(s))
        .ok_or_else(|| "安装包下载地址必须为 HTTPS".to_string())?;

    let mut tmp = Vec::new();
    let sha_str = item
        .find("sha256")
        .and_then(|v| v.as_str())
        .filter(|s| s.len() == 64 && hex_decode(s, &mut tmp) && tmp.len() == 32)
        .ok_or_else(|| "安装包 SHA-256 格式无效".to_string())?;

    let size = item
        .find("size")
        .and_then(|v| v.as_u64())
        .filter(|&n| n > 0 && n <= MAX_UPDATE_ARTIFACT_BYTES)
        .ok_or_else(|| "安装包文件大小超出允许范围".to_string())?;

    let sig_str = item
        .find("signature")
        .and_then(|v| v.as_str())
        .filter(|s| s.len() == 128 && hex_decode(s, &mut tmp) && tmp.len() == 64)
        .ok_or_else(|| "安装包数字签名格式无效".to_string())?;

    out.artifact = Some(UpdateArtifact {
        url: url.to_string(),
        sha256: sha_str.to_ascii_lowercase(),
        size,
        signature: sig_str.to_ascii_lowercase(),
    });
    Ok(out)
}

/// Verifies the Ed25519 signature over the canonical update metadata message.
#[must_use]
pub fn verify_artifact_signature(
    version: &str,
    platform: &str,
    artifact: &UpdateArtifact,
    pubkey_hex: &str,
) -> bool {
    let mut pk_bytes = Vec::new();
    if !hex_decode(pubkey_hex, &mut pk_bytes) || pk_bytes.len() != 32 {
        return false;
    }
    let mut sig_bytes = Vec::new();
    if !hex_decode(&artifact.signature, &mut sig_bytes) || sig_bytes.len() != 64 {
        return false;
    }
    let mut pk = [0u8; 32];
    let mut sig = [0u8; 64];
    pk.copy_from_slice(&pk_bytes);
    sig.copy_from_slice(&sig_bytes);

    let msg = canonical_update_message(version, platform, &artifact.sha256, artifact.size);
    ed25519_verify(&pk, msg.as_bytes(), &sig)
}

/// Safely prepends an HTTPS GitHub mirror prefix if `url` points to a supported
/// GitHub release host.
#[must_use]
pub fn apply_mirror_prefix(url: &str, mirror_prefix: &str) -> String {
    let trimmed = trim_ascii_ws(mirror_prefix);
    if trimmed.is_empty() || !is_valid_https_url(trimmed) {
        return url.to_string();
    }
    let prefix = if trimmed.ends_with('/') {
        trimmed.to_string()
    } else {
        format!("{trimmed}/")
    };
    if url.starts_with(&prefix) {
        return url.to_string();
    }
    if !url.starts_with("https://github.com/")
        && !url.starts_with("https://objects.githubusercontent.com/")
        && !url.starts_with("https://release-assets.githubusercontent.com/")
    {
        return url.to_string();
    }
    format!("{prefix}{url}")
}
