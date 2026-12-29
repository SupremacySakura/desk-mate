#!/usr/bin/env python3
"""DeskMate release manifest generator and RFC 8032 Ed25519 signer/verifier.

Zero external dependencies (Python 3 stdlib only).

Canonical per-artifact signed payload (exact ASCII, LF-separated):
    deskmate-update-v1\n<version>\n<platform>\n<sha256_lowercase_hex>\n<size_decimal>

Subcommands:
    self-test
    keygen --out <key_file>
    pubkey --key <key_file_or_env:VAR>
    generate --version <ver> --tag <tag> --release-url <url> --notes <str|@file>
             --key <key_file_or_env:VAR> --artifact <platform>=<file>:<url> [...]
             --out <manifest.json> [--published-at <iso8601>]
             [--allowed-repo <owner/repo>]
    verify --manifest <manifest.json> --pubkey <64-hex-chars>
           [--allowed-repo <owner/repo>]
    check-bundle --dir <release-dir> --manifest <update-manifest.json>
                 --pubkey <64-hex-chars> [--allowed-repo <owner/repo>]
                 [--require-android] [--require-harmonyos]
"""

from __future__ import annotations

import argparse
from datetime import datetime, timedelta, timezone
import hashlib
import json
import os
from pathlib import Path
import posixpath
import re
import secrets
import sys
import tempfile
from urllib.parse import unquote, urlsplit

DEFAULT_ALLOWED_REPO = "SupremacySakura/desk-mate"
ALLOWED_ARTIFACT_HOSTS = frozenset({
    "github.com",
    "objects.githubusercontent.com",
    "release-assets.githubusercontent.com",
})
MAX_UPDATE_ARTIFACT_BYTES = 256 * 1024 * 1024
BUNDLE_ARTIFACT_EXTENSIONS = frozenset({".dmg", ".zip", ".exe", ".apk", ".hap"})

_SEMVER_RE = re.compile(
    r"\A(?:0|[1-9][0-9]*)\.(?:0|[1-9][0-9]*)\.(?:0|[1-9][0-9]*)"
    r"(?:-(?:0|[1-9][0-9]*|[0-9]*[A-Za-z-][0-9A-Za-z-]*)"
    r"(?:\.(?:0|[1-9][0-9]*|[0-9]*[A-Za-z-][0-9A-Za-z-]*))*)?"
    r"(?:\+[0-9A-Za-z-]+(?:\.[0-9A-Za-z-]+)*)?\Z"
)
_SHA256_LOWER_RE = re.compile(r"\A[0-9a-f]{64}\Z")
_SHA256_ANY_RE = re.compile(r"\A[0-9a-fA-F]{64}\Z")
_SIG_LOWER_RE = re.compile(r"\A[0-9a-f]{128}\Z")
_PUBKEY_RE = re.compile(r"\A[0-9a-fA-F]{64}\Z")
_ISO8601_UTC_RE = re.compile(
    r"\A\d{4}-\d{2}-\d{2}T\d{2}:\d{2}:\d{2}(?:\.\d{1,6})?(?:Z|\+00:00|-00:00)\Z"
)
_REPO_RE = re.compile(r"\A[A-Za-z0-9_.-]+/[A-Za-z0-9_.-]+\Z")
_PLATFORM_RE = re.compile(r"\A[A-Za-z0-9][A-Za-z0-9._-]*\Z")
_SIDECAR_LINE_RE = re.compile(r"\A([0-9a-fA-F]{64})(?:[ \t]+\*?(.+))?\Z")

# --- RFC 8032 Ed25519 primitives (pure Python stdlib) ---

P = 2**255 - 19
L = 2**252 + 27742317777372353535851937790883648493


def _inv(z: int) -> int:
    return pow(z, P - 2, P)


D = (-121665 * _inv(121666)) % P
I = pow(2, (P - 1) // 4, P)

By = (4 * _inv(5)) % P


def _xrecover(y: int) -> int:
    xx = (y * y - 1) * _inv(D * y * y + 1) % P
    x = pow(xx, (P + 3) // 8, P)
    if (x * x - xx) % P != 0:
        x = (x * I) % P
    if x % 2 != 0:
        x = P - x
    return x


Bx = _xrecover(By)
B_EXT = (Bx % P, By % P, 1, (Bx * By) % P)
NEUTRAL_EXT = (0, 1, 1, 0)


def _edwards_add(pt1: tuple[int, int, int, int],
                 pt2: tuple[int, int, int, int]) -> tuple[int, int, int, int]:
    x1, y1, z1, t1 = pt1
    x2, y2, z2, t2 = pt2
    a = ((y1 - x1) * (y2 - x2)) % P
    b = ((y1 + x1) * (y2 + x2)) % P
    c = (t1 * 2 * D * t2) % P
    dd = (z1 * 2 * z2) % P
    e = (b - a) % P
    f = (dd - c) % P
    g = (dd + c) % P
    h = (b + a) % P
    return ((e * f) % P, (g * h) % P, (f * g) % P, (e * h) % P)


def _scalarmult(pt: tuple[int, int, int, int], e: int) -> tuple[int, int, int, int]:
    acc = NEUTRAL_EXT
    cur = pt
    while e > 0:
        if e & 1:
            acc = _edwards_add(acc, cur)
        cur = _edwards_add(cur, cur)
        e >>= 1
    return acc


def _encodepoint(pt: tuple[int, int, int, int]) -> bytes:
    x, y, z, _ = pt
    zi = _inv(z)
    xp = (x * zi) % P
    yp = (y * zi) % P
    enc = yp | ((xp & 1) << 255)
    return enc.to_bytes(32, "little")


def _decodepoint(s: bytes) -> tuple[int, int, int, int] | None:
    if len(s) != 32:
        return None
    val = int.from_bytes(s, "little")
    sign = val >> 255
    y = val & ((1 << 255) - 1)
    if y >= P:
        return None
    u = (y * y - 1) % P
    v = (D * y * y + 1) % P
    v3 = (v * v * v) % P
    v7 = (v3 * v3 * v) % P
    x = (u * v3 * pow((u * v7) % P, (P - 5) // 8, P)) % P
    vx2 = (v * x * x) % P
    if vx2 == u:
        pass
    elif vx2 == (-u) % P:
        x = (x * I) % P
    else:
        return None
    if x == 0 and sign == 1:
        return None
    if (x & 1) != sign:
        x = P - x
    return (x, y, 1, (x * y) % P)


def _clamp_scalar(h_prefix: bytes) -> int:
    a = bytearray(h_prefix[:32])
    a[0] &= 248
    a[31] &= 63
    a[31] |= 64
    return int.from_bytes(a, "little")


def ed25519_public_key_from_seed(seed: bytes) -> bytes:
    if len(seed) != 32:
        raise ValueError("Ed25519 seed must be 32 bytes")
    h = hashlib.sha512(seed).digest()
    a = _clamp_scalar(h)
    return _encodepoint(_scalarmult(B_EXT, a))


def ed25519_sign(seed: bytes, message: bytes) -> bytes:
    if len(seed) != 32:
        raise ValueError("Ed25519 seed must be 32 bytes")
    h = hashlib.sha512(seed).digest()
    a = _clamp_scalar(h)
    prefix = h[32:]
    pk = _encodepoint(_scalarmult(B_EXT, a))
    r = int.from_bytes(hashlib.sha512(prefix + message).digest(), "little") % L
    r_point = _encodepoint(_scalarmult(B_EXT, r))
    k = int.from_bytes(
        hashlib.sha512(r_point + pk + message).digest(), "little"
    ) % L
    s = (r + k * a) % L
    return r_point + s.to_bytes(32, "little")


def ed25519_verify(pubkey: bytes, message: bytes, signature: bytes) -> bool:
    if len(pubkey) != 32 or len(signature) != 64:
        return False
    a_pt = _decodepoint(pubkey)
    r_pt = _decodepoint(signature[:32])
    if a_pt is None or r_pt is None:
        return False
    s = int.from_bytes(signature[32:], "little")
    if s >= L:
        return False
    k = int.from_bytes(
        hashlib.sha512(signature[:32] + pubkey + message).digest(), "little"
    ) % L
    lhs = _encodepoint(_scalarmult(B_EXT, s))
    rhs = _encodepoint(_edwards_add(r_pt, _scalarmult(a_pt, k)))
    return lhs == rhs


# --- Validation & manifest helpers ---


def _has_control_or_whitespace(value: str) -> bool:
    return any(ord(ch) < 0x20 or ord(ch) == 0x7F or ch.isspace() for ch in value)


def validate_allowed_repo(repo: str) -> str:
    if not isinstance(repo, str) or not _REPO_RE.match(repo):
        raise ValueError(f"invalid --allowed-repo (expected owner/repo): {repo!r}")
    owner, name = repo.split("/", 1)
    if owner in {".", ".."} or name in {".", ".."}:
        raise ValueError(f"invalid --allowed-repo segment: {repo!r}")
    return repo


def validate_semver(version: object) -> str:
    if not isinstance(version, str) or not version or not _SEMVER_RE.match(version):
        raise ValueError(f"invalid SemVer version: {version!r}")
    return version


def validate_published_at(value: object) -> str:
    if not isinstance(value, str) or not value or not _ISO8601_UTC_RE.match(value):
        raise ValueError(
            f"invalid published_at (expected ISO-8601 UTC timestamp): {value!r}"
        )
    normalized = value[:-1] + "+00:00" if value.endswith("Z") else value
    try:
        dt = datetime.fromisoformat(normalized)
    except ValueError as exc:
        raise ValueError(f"invalid published_at timestamp: {value!r}") from exc
    if dt.tzinfo is None or dt.utcoffset() != timedelta(0):
        raise ValueError(f"published_at must be UTC: {value!r}")
    return value


def validate_platform(platform: object) -> str:
    if not isinstance(platform, str) or not _PLATFORM_RE.match(platform):
        raise ValueError(f"invalid platform identifier: {platform!r}")
    if ".." in platform:
        raise ValueError(f"invalid platform identifier (path traversal): {platform!r}")
    return platform


def _parse_strict_https_url(url: object, label: str) -> tuple[str, str]:
    if not isinstance(url, str) or not url.startswith("https://"):
        raise ValueError(f"{label} must be an https:// URL: {url!r}")
    if _has_control_or_whitespace(url) or "\\" in url:
        raise ValueError(f"{label} contains control, whitespace, or backslash characters: {url!r}")
    parsed = urlsplit(url)
    if parsed.scheme != "https":
        raise ValueError(f"{label} scheme must be https: {url!r}")
    if parsed.username is not None or parsed.password is not None or "@" in parsed.netloc:
        raise ValueError(f"{label} must not contain credentials: {url!r}")
    if parsed.port is not None:
        raise ValueError(f"{label} must not contain an explicit port: {url!r}")
    if parsed.fragment:
        raise ValueError(f"{label} must not contain a fragment: {url!r}")
    host = (parsed.hostname or "").lower()
    if not host or parsed.netloc.lower() != host:
        raise ValueError(f"{label} has invalid host/authority: {url!r}")
    raw_path = parsed.path
    if not raw_path.startswith("/") or "//" in raw_path:
        raise ValueError(f"{label} has invalid path: {url!r}")
    for candidate_path in (raw_path, unquote(raw_path)):
        if _has_control_or_whitespace(candidate_path) or "\\" in candidate_path:
            raise ValueError(f"{label} path contains forbidden characters: {url!r}")
        if any(seg in {".", ".."} for seg in candidate_path.split("/")):
            raise ValueError(f"{label} path contains traversal segment: {url!r}")
    return host, raw_path


def validate_release_url(url: object, allowed_repo: str = DEFAULT_ALLOWED_REPO) -> str:
    repo = validate_allowed_repo(allowed_repo)
    host, path = _parse_strict_https_url(url, "release_url")
    if host != "github.com":
        raise ValueError(f"release_url host must be github.com: {url!r}")
    prefix = f"/{repo}/releases/"
    if not path.startswith(prefix) or len(path) <= len(prefix):
        raise ValueError(f"release_url must start with https://github.com{prefix}: {url!r}")
    return str(url)


def validate_artifact_url(url: object, label: str = "artifact url",
                          allowed_repo: str = DEFAULT_ALLOWED_REPO) -> str:
    repo = validate_allowed_repo(allowed_repo)
    host, path = _parse_strict_https_url(url, label)
    if host not in ALLOWED_ARTIFACT_HOSTS:
        raise ValueError(f"{label} host is not allowed ({host}): {url!r}")
    if host == "github.com":
        prefix = f"/{repo}/releases/download/"
        if not path.startswith(prefix):
            raise ValueError(
                f"{label} on github.com must start with https://github.com{prefix}: {url!r}"
            )
        tail = path[len(prefix):]
        parts = tail.split("/")
        if len(parts) < 2 or any(not part for part in parts):
            raise ValueError(
                f"{label} on github.com must include <tag>/<asset> after /releases/download/: {url!r}"
            )
    else:
        if len(path) <= 1 or path.endswith("/"):
            raise ValueError(f"{label} must point to an asset path: {url!r}")
    return str(url)


def validate_sha256_lower(value: object, label: str = "sha256") -> str:
    if not isinstance(value, str) or not _SHA256_LOWER_RE.match(value):
        raise ValueError(f"{label} must be 64 lowercase hex characters: {value!r}")
    return value


def validate_artifact_size(value: object, label: str = "size") -> int:
    if isinstance(value, bool) or not isinstance(value, int):
        raise ValueError(f"{label} must be an integer: {value!r}")
    if value <= 0:
        raise ValueError(f"{label} must be > 0 (got {value})")
    if value > MAX_UPDATE_ARTIFACT_BYTES:
        raise ValueError(
            f"{label} exceeds MAX_UPDATE_ARTIFACT_BYTES ({MAX_UPDATE_ARTIFACT_BYTES}): {value}"
        )
    return value


def validate_signature_hex(value: object, label: str = "signature") -> str:
    if not isinstance(value, str) or not _SIG_LOWER_RE.match(value):
        raise ValueError(f"{label} must be 128 lowercase hex characters")
    return value


def _load_json_no_duplicates(text: str) -> object:
    def _reject_duplicates(pairs: list[tuple[str, object]]) -> dict[str, object]:
        obj: dict[str, object] = {}
        for key, val in pairs:
            if key in obj:
                raise ValueError(f"duplicate JSON object key: {key!r}")
            obj[key] = val
        return obj

    return json.loads(text, object_pairs_hook=_reject_duplicates)


def _decode_pubkey(pubkey_hex: str) -> bytes:
    cleaned = pubkey_hex.strip()
    if not _PUBKEY_RE.match(cleaned):
        raise ValueError("pubkey must be 32 bytes (64 hex chars)")
    return bytes.fromhex(cleaned)


def canonical_update_message(version: str, platform: str, sha256_hex: str,
                             size: int) -> bytes:
    payload = f"deskmate-update-v1\n{version}\n{platform}\n{sha256_hex}\n{size}"
    return payload.encode("ascii")


def verify_manifest_data(data: object, pubkey_hex: str,
                         allowed_repo: str = DEFAULT_ALLOWED_REPO) -> dict[str, object]:
    """Validate manifest schema, fields, URLs, and Ed25519 signatures."""
    pk = _decode_pubkey(pubkey_hex)
    repo = validate_allowed_repo(allowed_repo)

    if not isinstance(data, dict):
        raise ValueError("manifest root must be a JSON object")
    schema = data.get("schema")
    if isinstance(schema, bool) or schema != 1:
        raise ValueError(f"unsupported schema: {schema!r}")

    version = validate_semver(data.get("version"))
    if "tag" in data:
        tag = data["tag"]
        if not isinstance(tag, str) or not tag or _has_control_or_whitespace(tag):
            raise ValueError(f"invalid tag: {tag!r}")
    validate_published_at(data.get("published_at"))
    validate_release_url(data.get("release_url"), allowed_repo=repo)
    if "notes" in data and not isinstance(data["notes"], str):
        raise ValueError("notes must be a string")

    artifacts = data.get("artifacts")
    if not isinstance(artifacts, dict) or not artifacts:
        raise ValueError("manifest has no artifacts")

    for platform, item in artifacts.items():
        validate_platform(platform)
        if not isinstance(item, dict):
            raise ValueError(f"{platform}: artifact entry must be a JSON object")
        validate_artifact_url(
            item.get("url"), label=f"{platform}: url", allowed_repo=repo
        )
        sha256_hex = validate_sha256_lower(item.get("sha256"), label=f"{platform}: sha256")
        size = validate_artifact_size(item.get("size"), label=f"{platform}: size")
        sig_hex = validate_signature_hex(item.get("signature"), label=f"{platform}: signature")
        sig = bytes.fromhex(sig_hex)
        msg = canonical_update_message(version, platform, sha256_hex, size)
        if not ed25519_verify(pk, msg, sig):
            raise ValueError(f"{platform}: Ed25519 signature verification FAILED")
    return data


def _load_seed(spec: str) -> bytes:
    if spec.startswith("env:"):
        var_name = spec[4:]
        raw = os.environ.get(var_name, "").strip()
        if not raw:
            raise ValueError(f"environment variable {var_name} is empty")
    else:
        raw = Path(spec).read_text(encoding="utf-8").strip()
    if not _PUBKEY_RE.match(raw):
        raise ValueError("signing key must be 32 bytes (64 hex chars)")
    return bytes.fromhex(raw)


def _load_notes(spec: str) -> str:
    if spec.startswith("@"):
        return Path(spec[1:]).read_text(encoding="utf-8").strip()
    return spec


def _sha256_file(path: Path) -> tuple[str, int]:
    h = hashlib.sha256()
    total = 0
    with path.open("rb") as fh:
        while True:
            chunk = fh.read(65536)
            if not chunk:
                break
            total += len(chunk)
            h.update(chunk)
    return h.hexdigest().lower(), total


def _parse_sha256_sidecar(sidecar_path: Path, target_name: str) -> str:
    content = sidecar_path.read_text(encoding="utf-8").strip()
    lines = [line.strip() for line in content.splitlines() if line.strip()]
    if len(lines) != 1:
        raise ValueError(
            f"{sidecar_path.name}: expected exactly 1 checksum line, got {len(lines)}"
        )
    match = _SIDECAR_LINE_RE.match(lines[0])
    if not match:
        raise ValueError(f"{sidecar_path.name}: malformed SHA-256 sidecar line")
    digest_hex, listed_name = match.group(1).lower(), match.group(2)
    if not _SHA256_ANY_RE.match(digest_hex):
        raise ValueError(f"{sidecar_path.name}: invalid SHA-256 digest")
    if listed_name is not None:
        listed_clean = listed_name.strip()
        if not listed_clean:
            raise ValueError(f"{sidecar_path.name}: empty filename in sidecar")
        listed_base = posixpath.basename(listed_clean.replace("\\", "/"))
        if listed_base != target_name:
            raise ValueError(
                f"{sidecar_path.name}: filename mismatch (expected {target_name}, got {listed_clean})"
            )
    return digest_hex


# --- Subcommands ---


def _assert_raises(label: str, fn) -> None:
    try:
        fn()
    except ValueError:
        return
    raise AssertionError(f"expected ValueError for negative case: {label}")


def _run_manifest_and_bundle_self_tests() -> None:
    import copy

    seed = bytes.fromhex(
        "9d61b19deffd5a60ba844af492ec2cc44449c5697b326919703bac031cae7f60"
    )
    pk_hex = ed25519_public_key_from_seed(seed).hex()

    def sign_manifest(version: str, platform: str, url: str, sha: str, size: int,
                      *, published_at: str = "2026-12-29T05:00:00Z",
                      release_url: str = "https://github.com/SupremacySakura/desk-mate/releases/tag/v2.5.2",
                      extra_artifacts: dict[str, dict[str, object]] | None = None) -> dict[str, object]:
        msg = canonical_update_message(version, platform, sha, size)
        sig = ed25519_sign(seed, msg).hex()
        artifacts: dict[str, dict[str, object]] = {
            platform: {
                "url": url,
                "sha256": sha,
                "size": size,
                "signature": sig,
            }
        }
        if extra_artifacts:
            artifacts.update(extra_artifacts)
        return {
            "schema": 1,
            "version": version,
            "tag": f"v{version}",
            "published_at": published_at,
            "release_url": release_url,
            "notes": "self-test notes",
            "artifacts": artifacts,
        }

    with tempfile.TemporaryDirectory() as tmp:
        root = Path(tmp)
        dmg_bytes = b"deskmate-dmg-payload"
        zip_bytes = b"deskmate-zip-payload"
        exe_bytes = b"deskmate-exe-payload"
        apk_bytes = b"deskmate-apk-payload"
        hap_bytes = b"deskmate-hap-payload"

        files = {
            "macos-arm64": ("DeskMate-v2.5.2-macos-arm64.dmg", dmg_bytes),
            "macos-zip": ("DeskMate-v2.5.2-macos-arm64.zip", zip_bytes),
            "windows-x64": ("DeskMate-v2.5.2-windows-x64.exe", exe_bytes),
            "android": ("DeskMate-v2.5.2-android.apk", apk_bytes),
            "harmonyos": ("DeskMate-v2.5.2-harmonyos-signed.hap", hap_bytes),
        }
        hashes: dict[str, tuple[str, int]] = {}
        for platform, (name, payload) in files.items():
            fp = root / name
            fp.write_bytes(payload)
            digest, sz = _sha256_file(fp)
            hashes[platform] = (digest, sz)

        # Positive manifest tests across allowed hosts, SemVer prerelease, UTC offsets
        sha_dmg, size_dmg = hashes["macos-arm64"]
        base_url = "https://github.com/SupremacySakura/desk-mate/releases/download/v2.5.2/DeskMate-v2.5.2-macos-arm64.dmg"
        valid_manifest = sign_manifest("2.5.2", "macos-arm64", base_url, sha_dmg, size_dmg)
        verify_manifest_data(valid_manifest, pk_hex)

        pre_manifest = sign_manifest(
            "2.5.2-rc.1",
            "macos-arm64",
            "https://objects.githubusercontent.com/assets/DeskMate-v2.5.2-rc.1.dmg",
            sha_dmg,
            size_dmg,
            published_at="2026-12-29T05:00:00+00:00",
            release_url="https://github.com/SupremacySakura/desk-mate/releases/tag/v2.5.2-rc.1",
        )
        verify_manifest_data(pre_manifest, pk_hex)

        ra_manifest = sign_manifest(
            "2.5.2",
            "macos-arm64",
            "https://release-assets.githubusercontent.com/assets/DeskMate-v2.5.2-macos-arm64.dmg",
            sha_dmg,
            size_dmg,
        )
        verify_manifest_data(ra_manifest, pk_hex)

        # Custom --allowed-repo positive & negative
        fork_manifest = sign_manifest(
            "2.5.2",
            "macos-arm64",
            "https://github.com/my-fork/desk-mate/releases/download/v2.5.2/app.dmg",
            sha_dmg,
            size_dmg,
            release_url="https://github.com/my-fork/desk-mate/releases/tag/v2.5.2",
        )
        verify_manifest_data(fork_manifest, pk_hex, allowed_repo="my-fork/desk-mate")
        _assert_raises(
            "fork repo rejected under default allowed_repo",
            lambda: verify_manifest_data(fork_manifest, pk_hex),
        )

        # Negative verify tests
        bad_urls = [
            ("http url", "http://github.com/SupremacySakura/desk-mate/releases/download/v2.5.2/a.dmg"),
            ("foreign host", "https://evil.example/SupremacySakura/desk-mate/releases/download/v2.5.2/a.dmg"),
            ("credentials in url", "https://user:pass@github.com/SupremacySakura/desk-mate/releases/download/v2.5.2/a.dmg"),
            ("explicit port", "https://github.com:443/SupremacySakura/desk-mate/releases/download/v2.5.2/a.dmg"),
            ("raw path traversal", "https://github.com/SupremacySakura/desk-mate/releases/download/v2.5.2/../a.dmg"),
            ("encoded path traversal", "https://github.com/SupremacySakura/desk-mate/releases/download/v2.5.2/%2e%2e/a.dmg"),
            ("wrong repo prefix", "https://github.com/other/repo/releases/download/v2.5.2/a.dmg"),
            ("missing releases/download", "https://github.com/SupremacySakura/desk-mate/raw/main/a.dmg"),
            ("missing asset segment", "https://github.com/SupremacySakura/desk-mate/releases/download/v2.5.2"),
            ("whitespace in url", "https://github.com/SupremacySakura/desk-mate/releases/download/v2.5.2/a b.dmg"),
            ("fragment in url", "https://github.com/SupremacySakura/desk-mate/releases/download/v2.5.2/a.dmg#x"),
        ]
        for label, bad_url in bad_urls:
            m = sign_manifest("2.5.2", "macos-arm64", bad_url, sha_dmg, size_dmg)
            _assert_raises(label, lambda m=m: verify_manifest_data(m, pk_hex))

        # Uppercase / short sha256
        _assert_raises(
            "uppercase sha256",
            lambda: verify_manifest_data(
                sign_manifest("2.5.2", "macos-arm64", base_url, sha_dmg.upper(), size_dmg),
                pk_hex,
            ),
        )
        _assert_raises(
            "short sha256",
            lambda: verify_manifest_data(
                sign_manifest("2.5.2", "macos-arm64", base_url, sha_dmg[:63], size_dmg),
                pk_hex,
            ),
        )

        # Size validation
        for bad_size in (0, -5, True, MAX_UPDATE_ARTIFACT_BYTES + 1):
            m = copy.deepcopy(valid_manifest)
            m["artifacts"]["macos-arm64"]["size"] = bad_size  # type: ignore[index]
            _assert_raises(f"bad size {bad_size!r}", lambda m=m: verify_manifest_data(m, pk_hex))

        # SemVer validation
        for bad_ver in ("v2.5.2", "2.5", "2.5.2 ", "01.2.3", "2.5.2-", "not-semver", "2.5.2\n"):
            m = copy.deepcopy(valid_manifest)
            m["version"] = bad_ver
            _assert_raises(f"bad version {bad_ver!r}", lambda m=m: verify_manifest_data(m, pk_hex))

        # published_at validation
        for bad_ts in ("", None, "2026-12-29", "2026-12-29T05:00:00", "2026-12-29T05:00:00+08:00", "not-a-date"):
            m = copy.deepcopy(valid_manifest)
            m["published_at"] = bad_ts
            _assert_raises(f"bad published_at {bad_ts!r}", lambda m=m: verify_manifest_data(m, pk_hex))

        # release_url validation
        _assert_raises(
            "bad release_url host",
            lambda: verify_manifest_data(
                sign_manifest("2.5.2", "macos-arm64", base_url, sha_dmg, size_dmg,
                              release_url="https://evil.example/SupremacySakura/desk-mate/releases/tag/v2.5.2"),
                pk_hex,
            ),
        )

        # Empty/missing/non-object artifacts & root
        _assert_raises("root not dict", lambda: verify_manifest_data([], pk_hex))
        for bad_schema in (2, "1", True):
            m = copy.deepcopy(valid_manifest)
            m["schema"] = bad_schema
            _assert_raises(f"bad schema {bad_schema!r}", lambda m=m: verify_manifest_data(m, pk_hex))
        m_empty = copy.deepcopy(valid_manifest)
        m_empty["artifacts"] = {}
        _assert_raises("empty artifacts", lambda: verify_manifest_data(m_empty, pk_hex))
        m_missing = copy.deepcopy(valid_manifest)
        del m_missing["artifacts"]
        _assert_raises("missing artifacts", lambda: verify_manifest_data(m_missing, pk_hex))
        m_nonobj = copy.deepcopy(valid_manifest)
        m_nonobj["artifacts"] = {"macos-arm64": "not-an-object"}
        _assert_raises("non-object artifact entry", lambda: verify_manifest_data(m_nonobj, pk_hex))

        # Tampered signature & uppercase signature
        m_tampered = copy.deepcopy(valid_manifest)
        orig_sig = bytearray.fromhex(m_tampered["artifacts"]["macos-arm64"]["signature"])  # type: ignore[index]
        orig_sig[0] ^= 0x01
        m_tampered["artifacts"]["macos-arm64"]["signature"] = orig_sig.hex()  # type: ignore[index]
        _assert_raises("tampered signature", lambda: verify_manifest_data(m_tampered, pk_hex))

        m_upper_sig = copy.deepcopy(valid_manifest)
        m_upper_sig["artifacts"]["macos-arm64"]["signature"] = (  # type: ignore[index]
            m_upper_sig["artifacts"]["macos-arm64"]["signature"].upper()  # type: ignore[index]
        )
        _assert_raises("uppercase signature", lambda: verify_manifest_data(m_upper_sig, pk_hex))

        # Duplicate JSON key rejected
        dup_json = '{"schema": 1, "schema": 1}'
        _assert_raises("duplicate json key", lambda: _load_json_no_duplicates(dup_json))

        # --- check-bundle tests ---
        all_artifacts: dict[str, dict[str, object]] = {}
        for platform, (name, _) in files.items():
            digest, sz = hashes[platform]
            url = f"https://github.com/SupremacySakura/desk-mate/releases/download/v2.5.2/{name}"
            msg = canonical_update_message("2.5.2", platform, digest, sz)
            all_artifacts[platform] = {
                "url": url,
                "sha256": digest,
                "size": sz,
                "signature": ed25519_sign(seed, msg).hex(),
            }
        bundle_manifest = {
            "schema": 1,
            "version": "2.5.2",
            "tag": "v2.5.2",
            "published_at": "2026-12-29T05:00:00Z",
            "release_url": "https://github.com/SupremacySakura/desk-mate/releases/tag/v2.5.2",
            "notes": "",
            "artifacts": all_artifacts,
        }
        manifest_path = root / "update-manifest.json"
        manifest_path.write_text(json.dumps(bundle_manifest, indent=2) + "\n", encoding="utf-8")

        # Write sidecars in all 3 supported formats (double-space, binary *, bare)
        (root / "DeskMate-v2.5.2-macos-arm64.dmg.sha256").write_text(
            f"{hashes['macos-arm64'][0]}  DeskMate-v2.5.2-macos-arm64.dmg\n", encoding="utf-8"
        )
        (root / "DeskMate-v2.5.2-macos-arm64.zip.sha256").write_text(
            f"{hashes['macos-zip'][0]} *DeskMate-v2.5.2-macos-arm64.zip\n", encoding="utf-8"
        )
        (root / "DeskMate-v2.5.2-windows-x64.exe.sha256").write_text(
            f"{hashes['windows-x64'][0]}\n", encoding="utf-8"
        )
        (root / "DeskMate-v2.5.2-android.apk.sha256").write_text(
            f"{hashes['android'][0]}  DeskMate-v2.5.2-android.apk\n", encoding="utf-8"
        )
        (root / "DeskMate-v2.5.2-harmonyos-signed.hap.sha256").write_text(
            f"{hashes['harmonyos'][0]}  DeskMate-v2.5.2-harmonyos-signed.hap\n", encoding="utf-8"
        )

        # Positive full bundle check
        check_bundle(
            str(root),
            str(manifest_path),
            pk_hex,
            require_android=True,
            require_harmonyos=True,
            quiet=True,
        )

        # Orphaned .sha256 sidecar
        orphan = root / "DeskMate-v2.5.2-missing.dmg.sha256"
        orphan.write_text(f"{sha_dmg}  DeskMate-v2.5.2-missing.dmg\n", encoding="utf-8")
        _assert_raises(
            "orphaned sha256 sidecar",
            lambda: check_bundle(str(root), str(manifest_path), pk_hex, quiet=True),
        )
        orphan.unlink()

        # Mismatched .sha256 sidecar hash
        dmg_sidecar = root / "DeskMate-v2.5.2-macos-arm64.dmg.sha256"
        orig_sidecar_text = dmg_sidecar.read_text(encoding="utf-8")
        dmg_sidecar.write_text(f"{'0' * 64}  DeskMate-v2.5.2-macos-arm64.dmg\n", encoding="utf-8")
        _assert_raises(
            "mismatched sidecar hash",
            lambda: check_bundle(str(root), str(manifest_path), pk_hex, quiet=True),
        )
        # Mismatched sidecar filename
        dmg_sidecar.write_text(f"{hashes['macos-arm64'][0]}  wrong-name.dmg\n", encoding="utf-8")
        _assert_raises(
            "mismatched sidecar filename",
            lambda: check_bundle(str(root), str(manifest_path), pk_hex, quiet=True),
        )
        dmg_sidecar.write_text(orig_sidecar_text, encoding="utf-8")

        # Manifest vs local file size mismatch (signed manifest claims size+1)
        bad_size_manifest = copy.deepcopy(bundle_manifest)
        bad_size_msg = canonical_update_message("2.5.2", "macos-arm64", sha_dmg, size_dmg + 1)
        bad_size_manifest["artifacts"]["macos-arm64"]["size"] = size_dmg + 1  # type: ignore[index]
        bad_size_manifest["artifacts"]["macos-arm64"]["signature"] = ed25519_sign(seed, bad_size_msg).hex()  # type: ignore[index]
        bad_size_path = root / "bad-size.json"
        bad_size_path.write_text(json.dumps(bad_size_manifest) + "\n", encoding="utf-8")
        _assert_raises(
            "manifest vs local file size mismatch",
            lambda: check_bundle(str(root), str(bad_size_path), pk_hex, quiet=True),
        )

        # Manifest vs local file sha256 mismatch (local file tampered without updating manifest)
        dmg_file = root / "DeskMate-v2.5.2-macos-arm64.dmg"
        dmg_file.write_bytes(b"tampered-dmg-payload")
        new_sha, _ = _sha256_file(dmg_file)
        dmg_sidecar.write_text(f"{new_sha}  DeskMate-v2.5.2-macos-arm64.dmg\n", encoding="utf-8")
        _assert_raises(
            "manifest vs local file sha256 mismatch",
            lambda: check_bundle(str(root), str(manifest_path), pk_hex, quiet=True),
        )
        dmg_file.write_bytes(dmg_bytes)
        dmg_sidecar.write_text(orig_sidecar_text, encoding="utf-8")

        # --require-android / --require-harmonyos
        apk_file = root / "DeskMate-v2.5.2-android.apk"
        apk_sidecar = root / "DeskMate-v2.5.2-android.apk.sha256"
        apk_file.unlink()
        apk_sidecar.unlink()
        _assert_raises(
            "require-android missing apk",
            lambda: check_bundle(str(root), str(manifest_path), pk_hex, require_android=True, quiet=True),
        )
        apk_file.write_bytes(apk_bytes)
        apk_sidecar.write_text(f"{hashes['android'][0]}  DeskMate-v2.5.2-android.apk\n", encoding="utf-8")

        hap_file = root / "DeskMate-v2.5.2-harmonyos-signed.hap"
        hap_sidecar = root / "DeskMate-v2.5.2-harmonyos-signed.hap.sha256"
        hap_file.unlink()
        hap_sidecar.unlink()
        _assert_raises(
            "require-harmonyos missing hap",
            lambda: check_bundle(str(root), str(manifest_path), pk_hex, require_harmonyos=True, quiet=True),
        )

        # CLI generate -> verify round-trip
        key_file = root / "test.key"
        key_file.write_text(seed.hex() + "\n", encoding="utf-8")
        gen_out = root / "generated.json"
        gen_args = argparse.Namespace(
            version="2.5.2",
            tag="v2.5.2",
            release_url="https://github.com/SupremacySakura/desk-mate/releases/tag/v2.5.2",
            notes="round-trip",
            published_at="2026-12-29T05:00:00Z",
            key=str(key_file),
            artifact=[f"macos-arm64={dmg_file}:{base_url}"],
            out=str(gen_out),
            allowed_repo=DEFAULT_ALLOWED_REPO,
        )
        assert cmd_generate(gen_args, quiet=True) == 0
        assert cmd_verify(str(gen_out), pk_hex, quiet=True) == 0


def cmd_self_test() -> int:
    # RFC 8032 Section 7.1 test vectors 1, 2, 3
    vectors = [
        (
            "9d61b19deffd5a60ba844af492ec2cc44449c5697b326919703bac031cae7f60",
            "d75a980182b10ab7d54bfed3c964073a0ee172f3daa62325af021a68f707511a",
            "",
            "e5564300c360ac729086e2cc806e828a84877f1eb8e5d974d873e06522490155"
            "5fb8821590a33bacc61e39701cf9b46bd25bf5f0595bbe24655141438e7a100b",
        ),
        (
            "4ccd089b28ff96da9db6c346ec114e0f5b8a319f35aba624da8cf6ed4fb8a6fb",
            "3d4017c3e843895a92b70aa74d1b7ebc9c982ccf2ec4968cc0cd55f12af4660c",
            "72",
            "92a009a9f0d4cab8720e820b5f642540a2b27b5416503f8fb3762223ebdb69da"
            "085ac1e43e15996e458f3613d0f11d8c387b2eaeb4302aeeb00d291612bb0c00",
        ),
        (
            "c5aa8df43f9f837bedb7442f31dcb7b166d38535076f094b85ce3a2e0b4458f7",
            "fc51cd8e6218a1a38da47ed00230f0580816ed13ba3303ac5deb911548908025",
            "af82",
            "6291d657deec24024827e69c3abe01a30ce548a284743a445e3680d7db5ac3ac"
            "18ff9b538d16f290ae67f760984dc6594a7c15e9716ed28dc027beceea1ec40a",
        ),
    ]
    for idx, (sk_hex, pk_hex, msg_hex, sig_hex) in enumerate(vectors, 1):
        seed = bytes.fromhex(sk_hex)
        pk_exp = bytes.fromhex(pk_hex)
        msg = bytes.fromhex(msg_hex)
        sig_exp = bytes.fromhex(sig_hex)

        pk = ed25519_public_key_from_seed(seed)
        assert pk == pk_exp, f"vector {idx} public key mismatch"
        sig = ed25519_sign(seed, msg)
        assert sig == sig_exp, f"vector {idx} signature mismatch"
        assert ed25519_verify(pk, msg, sig), f"vector {idx} verify failed"

        bad_sig = bytearray(sig)
        bad_sig[0] ^= 0x01
        assert not ed25519_verify(pk, msg, bytes(bad_sig)), (
            f"vector {idx} accepted tampered signature"
        )
        assert not ed25519_verify(pk, msg + b"\x00", sig), (
            f"vector {idx} accepted tampered message"
        )

    _run_manifest_and_bundle_self_tests()
    print("PASS RFC 8032 Ed25519 + strict manifest + check-bundle self-test")
    return 0


def cmd_keygen(out_path: str) -> int:
    target = Path(out_path).expanduser()
    if target.exists():
        print(f"Key already exists at {target}; refusing to overwrite.",
              file=sys.stderr)
        seed = _load_seed(str(target))
        pk = ed25519_public_key_from_seed(seed)
        print(f"PUBLIC_KEY_HEX={pk.hex()}")
        return 0
    target.parent.mkdir(parents=True, exist_ok=True)
    seed = secrets.token_bytes(32)
    flags = os.O_WRONLY | os.O_CREAT | os.O_EXCL
    fd = os.open(str(target), flags, 0o600)
    with os.fdopen(fd, "w", encoding="utf-8") as fh:
        fh.write(seed.hex() + "\n")
    os.chmod(target, 0o600)
    pk = ed25519_public_key_from_seed(seed)
    print(f"KEY_PATH={target}")
    print(f"PUBLIC_KEY_HEX={pk.hex()}")
    return 0


def cmd_pubkey(key_spec: str) -> int:
    seed = _load_seed(key_spec)
    pk = ed25519_public_key_from_seed(seed)
    print(f"PUBLIC_KEY_HEX={pk.hex()}")
    return 0


def cmd_generate(args: argparse.Namespace, *, quiet: bool = False) -> int:
    repo = validate_allowed_repo(args.allowed_repo)
    version = validate_semver(args.version)
    tag = args.tag or f"v{version}"
    if not isinstance(tag, str) or not tag or _has_control_or_whitespace(tag):
        raise ValueError(f"invalid --tag: {tag!r}")
    release_url = validate_release_url(args.release_url, allowed_repo=repo)
    published_at = validate_published_at(
        args.published_at or datetime.now(timezone.utc).strftime("%Y-%m-%dT%H:%M:%SZ")
    )
    seed = _load_seed(args.key)
    pk = ed25519_public_key_from_seed(seed)
    notes = _load_notes(args.notes) if args.notes else ""
    artifacts: dict[str, dict[str, object]] = {}
    for entry in args.artifact:
        if "=" not in entry:
            raise ValueError(f"invalid --artifact spec (expected platform=file:url): {entry}")
        platform, rest = entry.split("=", 1)
        validate_platform(platform)
        if platform in artifacts:
            raise ValueError(f"duplicate --artifact platform: {platform}")
        if ":https://" not in rest:
            raise ValueError(f"artifact spec missing :https:// URL: {entry}")
        idx = rest.index(":https://")
        file_str = rest[:idx]
        url = validate_artifact_url(
            rest[idx + 1:], label=f"{platform}: url", allowed_repo=repo
        )
        local_file = Path(file_str)
        if not local_file.is_file():
            raise FileNotFoundError(f"artifact file not found: {local_file}")
        sha256_hex, size = _sha256_file(local_file)
        validate_sha256_lower(sha256_hex, label=f"{platform}: sha256")
        validate_artifact_size(size, label=f"{platform}: size")
        msg = canonical_update_message(version, platform, sha256_hex, size)
        sig = ed25519_sign(seed, msg)
        if not ed25519_verify(pk, msg, sig):
            raise RuntimeError(f"self-verification failed for generated signature ({platform})")
        artifacts[platform] = {
            "url": url,
            "sha256": sha256_hex,
            "size": size,
            "signature": sig.hex(),
        }

    manifest = {
        "schema": 1,
        "version": version,
        "tag": tag,
        "published_at": published_at,
        "release_url": release_url,
        "notes": notes,
        "artifacts": artifacts,
    }
    verify_manifest_data(manifest, pk.hex(), allowed_repo=repo)
    out = Path(args.out)
    out.parent.mkdir(parents=True, exist_ok=True)
    out.write_text(
        json.dumps(manifest, ensure_ascii=False, indent=2) + "\n",
        encoding="utf-8",
    )
    if not quiet:
        print(f"Wrote signed update manifest: {out} (pubkey={pk.hex()})")
    return 0


def cmd_verify(manifest_path: str, pubkey_hex: str,
               allowed_repo: str = DEFAULT_ALLOWED_REPO, *,
               quiet: bool = False) -> int:
    data = _load_json_no_duplicates(Path(manifest_path).read_text(encoding="utf-8"))
    verified = verify_manifest_data(data, pubkey_hex, allowed_repo=allowed_repo)
    version = verified["version"]
    artifacts = verified["artifacts"]
    assert isinstance(artifacts, dict)
    if not quiet:
        for platform, item in artifacts.items():
            sha = item["sha256"]
            size = item["size"]
            print(f"PASS {platform}: v{version} ({size} bytes, sha256={sha[:12]}...)")
    return 0


def check_bundle(release_dir: str, manifest_path: str, pubkey_hex: str, *,
                 allowed_repo: str = DEFAULT_ALLOWED_REPO,
                 require_android: bool = False,
                 require_harmonyos: bool = False,
                 quiet: bool = False) -> int:
    bundle_root = Path(release_dir)
    if not bundle_root.is_dir():
        raise ValueError(f"release directory does not exist: {bundle_root}")

    data = _load_json_no_duplicates(Path(manifest_path).read_text(encoding="utf-8"))
    verified = verify_manifest_data(data, pubkey_hex, allowed_repo=allowed_repo)
    artifacts = verified["artifacts"]
    assert isinstance(artifacts, dict)
    version = verified["version"]

    hash_cache: dict[Path, tuple[str, int]] = {}

    def get_file_hash_and_size(fp: Path) -> tuple[str, int]:
        if fp not in hash_cache:
            hash_cache[fp] = _sha256_file(fp)
        return hash_cache[fp]

    entries = sorted(p for p in bundle_root.iterdir() if p.is_file())
    local_artifacts = [
        p for p in entries if p.suffix.lower() in BUNDLE_ARTIFACT_EXTENSIONS
    ]
    sidecars = [p for p in entries if p.name.endswith(".sha256")]

    # 1. Verify every .sha256 sidecar points to an existing local file and matches.
    for sidecar in sidecars:
        target_name = sidecar.name[:-len(".sha256")]
        target_path = bundle_root / target_name
        if not target_path.is_file():
            raise ValueError(
                f"orphaned checksum sidecar (target file missing): {sidecar.name}"
            )
        expected_sha = _parse_sha256_sidecar(sidecar, target_name)
        actual_sha, _ = get_file_hash_and_size(target_path)
        if actual_sha != expected_sha:
            raise ValueError(
                f"checksum mismatch for {target_name}: sidecar={expected_sha} actual={actual_sha}"
            )
        if not quiet:
            print(f"PASS sidecar {sidecar.name}: {actual_sha[:12]}...")

    # 2. Verify every manifest artifact present locally matches sha256 and exact byte size.
    for platform, item in artifacts.items():
        url = item["url"]
        asset_name = posixpath.basename(urlsplit(url).path)
        if not asset_name or asset_name in {".", ".."}:
            raise ValueError(f"{platform}: could not derive asset filename from URL {url!r}")
        local_path = bundle_root / asset_name
        if local_path.is_file():
            actual_sha, actual_size = get_file_hash_and_size(local_path)
            if actual_size != item["size"]:
                raise ValueError(
                    f"{platform} ({asset_name}): size mismatch "
                    f"(manifest={item['size']}, local={actual_size})"
                )
            if actual_sha != item["sha256"]:
                raise ValueError(
                    f"{platform} ({asset_name}): sha256 mismatch "
                    f"(manifest={item['sha256']}, local={actual_sha})"
                )
            if not quiet:
                print(
                    f"PASS bundle {platform} ({asset_name}): "
                    f"v{version} ({actual_size} bytes, sha256={actual_sha[:12]}...)"
                )

    # 3. Optional required platform artifact checks.
    if require_android:
        apks = [p for p in local_artifacts if p.suffix.lower() == ".apk"]
        if not apks:
            raise ValueError(f"missing required Android APK (.apk) in {bundle_root}")
        if not quiet:
            print(f"PASS require-android: {', '.join(p.name for p in apks)}")

    if require_harmonyos:
        haps = [p for p in local_artifacts if p.suffix.lower() == ".hap"]
        if not haps:
            raise ValueError(f"missing required HarmonyOS HAP (.hap) in {bundle_root}")
        if not quiet:
            print(f"PASS require-harmonyos: {', '.join(p.name for p in haps)}")

    return 0


def main(argv: list[str]) -> int:
    parser = argparse.ArgumentParser(description="DeskMate signed update manifest tool")
    sub = parser.add_subparsers(dest="cmd", required=True)

    sub.add_parser("self-test", help="Verify Ed25519 vectors, manifest validation, and check-bundle")

    p_kg = sub.add_parser("keygen", help="Generate Ed25519 signing seed")
    p_kg.add_argument("--out", required=True, help="Output key path (0600)")

    p_pk = sub.add_parser("pubkey", help="Print public key hex from seed")
    p_pk.add_argument("--key", required=True, help="Key path or env:VAR")

    p_gen = sub.add_parser("generate", help="Generate and sign update-manifest.json")
    p_gen.add_argument("--version", required=True)
    p_gen.add_argument("--tag", default="")
    p_gen.add_argument("--release-url", required=True)
    p_gen.add_argument("--notes", default="")
    p_gen.add_argument("--published-at", default="")
    p_gen.add_argument("--key", required=True, help="Key file path or env:VAR")
    p_gen.add_argument("--artifact", action="append", required=True,
                       help="platform=local_file:https://download_url")
    p_gen.add_argument("--out", required=True)
    p_gen.add_argument("--allowed-repo", default=DEFAULT_ALLOWED_REPO,
                       help="Allowed GitHub owner/repo prefix")

    p_ver = sub.add_parser("verify", help="Verify schema, URLs, fields, and signatures in a manifest")
    p_ver.add_argument("--manifest", required=True)
    p_ver.add_argument("--pubkey", required=True, help="64-hex-char Ed25519 pubkey")
    p_ver.add_argument("--allowed-repo", default=DEFAULT_ALLOWED_REPO,
                       help="Allowed GitHub owner/repo prefix")

    p_chk = sub.add_parser("check-bundle", help="Verify a release bundle directory against a signed manifest")
    p_chk.add_argument("--dir", required=True, help="Directory containing release artifacts and .sha256 sidecars")
    p_chk.add_argument("--manifest", required=True, help="Path to update-manifest.json")
    p_chk.add_argument("--pubkey", required=True, help="64-hex-char Ed25519 pubkey")
    p_chk.add_argument("--allowed-repo", default=DEFAULT_ALLOWED_REPO,
                       help="Allowed GitHub owner/repo prefix")
    p_chk.add_argument("--require-android", action="store_true",
                       help="Fail if no Android .apk is present in --dir")
    p_chk.add_argument("--require-harmonyos", action="store_true",
                       help="Fail if no HarmonyOS .hap is present in --dir")

    args = parser.parse_args(argv)
    try:
        if args.cmd == "self-test":
            return cmd_self_test()
        if args.cmd == "keygen":
            return cmd_keygen(args.out)
        if args.cmd == "pubkey":
            return cmd_pubkey(args.key)
        if args.cmd == "generate":
            return cmd_generate(args)
        if args.cmd == "verify":
            return cmd_verify(args.manifest, args.pubkey, allowed_repo=args.allowed_repo)
        if args.cmd == "check-bundle":
            return check_bundle(
                args.dir,
                args.manifest,
                args.pubkey,
                allowed_repo=args.allowed_repo,
                require_android=args.require_android,
                require_harmonyos=args.require_harmonyos,
            )
    except (ValueError, FileNotFoundError, json.JSONDecodeError) as exc:
        print(f"ERROR: {exc}", file=sys.stderr)
        return 1
    return 1


if __name__ == "__main__":
    raise SystemExit(main(sys.argv[1:]))
