#!/usr/bin/env python3
"""Render Casks/deskmate.rb from packaging/homebrew/deskmate.rb.tmpl.

Zero external dependencies (Python 3 stdlib only).
"""

from __future__ import annotations

import argparse
from pathlib import Path
import re
import shutil
import subprocess
import sys
import tempfile

REPO_ROOT = Path(__file__).resolve().parent.parent
DEFAULT_TEMPLATE = REPO_ROOT / "packaging" / "homebrew" / "deskmate.rb.tmpl"
SHA256_RE = re.compile(r"^[0-9a-f]{64}$")
VERSION_RE = re.compile(r"^[0-9]+(?:\.[0-9]+)*(?:-[0-9A-Za-z.-]+)?$")


def parse_sha256_input(value: str) -> str:
    """Accept either a 64-char hex digest or a path to a .sha256 sidecar file."""
    candidate = value.strip()
    path = Path(candidate)
    if path.is_file():
        content = path.read_text(encoding="utf-8").strip()
        candidate = content.split()[0] if content else ""
    digest = candidate.lower()
    if not SHA256_RE.match(digest):
        raise ValueError(f"Invalid SHA-256 digest (expected 64 hex chars): {value!r}")
    return digest


def normalize_version(version: str) -> str:
    ver = version.strip()
    if ver.startswith("v"):
        ver = ver[1:]
    if not VERSION_RE.match(ver):
        raise ValueError(f"Invalid version string: {version!r}")
    return ver


def render_cask(
    version: str,
    arm64_sha256: str,
    x86_64_sha256: str,
    template_path: Path = DEFAULT_TEMPLATE,
) -> str:
    ver = normalize_version(version)
    arm_hex = parse_sha256_input(arm64_sha256)
    intel_hex = parse_sha256_input(x86_64_sha256)

    tmpl = template_path.read_text(encoding="utf-8")
    rendered = (
        tmpl.replace("{{VERSION}}", ver)
        .replace("{{SHA256_ARM64}}", arm_hex)
        .replace("{{SHA256_X86_64}}", intel_hex)
    )
    if "{{" in rendered or "}}" in rendered:
        raise ValueError("Unreplaced template placeholder remains in rendered Cask")
    return rendered


def run_self_test() -> int:
    if not DEFAULT_TEMPLATE.is_file():
        raise FileNotFoundError(f"Template not found: {DEFAULT_TEMPLATE}")

    arm_sha = "342672c29d1b7708683200aa7bc70adebd38e33920b61c67240a4c40b060aa18"
    intel_sha = "27444126f31f924a0c170391e995d877fdac64bea5599545de40d662edc6ffb8"

    rendered = render_cask("v1.18.1", arm_sha, intel_sha)
    assert 'cask "deskmate" do' in rendered
    assert 'arch arm: "arm64", intel: "x86_64"' in rendered
    assert 'version "1.18.1"' in rendered
    assert arm_sha in rendered
    assert intel_sha in rendered
    assert "DeskMate-v#{version}-macos-#{arch}.dmg" in rendered
    assert 'app "桌伴副屏.app"' in rendered
    assert "--no-quarantine SupremacySakura/tap/deskmate" in rendered
    assert 'xattr -dr com.apple.quarantine "/Applications/桌伴副屏.app"' in rendered

    with tempfile.TemporaryDirectory() as tmp:
        arm_file = Path(tmp) / "arm64.dmg.sha256"
        intel_file = Path(tmp) / "x86_64.dmg.sha256"
        arm_file.write_text(f"{arm_sha.upper()}  DeskMate-v1.19.0-macos-arm64.dmg\n", encoding="utf-8")
        intel_file.write_text(f"{intel_sha}  DeskMate-v1.19.0-macos-x86_64.dmg\n", encoding="utf-8")
        rendered_files = render_cask("1.19.0", str(arm_file), str(intel_file))
        assert 'version "1.19.0"' in rendered_files
        assert arm_sha in rendered_files

        out_rb = Path(tmp) / "deskmate.rb"
        out_rb.write_text(rendered_files, encoding="utf-8")
        ruby_bin = shutil.which("ruby")
        if ruby_bin:
            subprocess.run([ruby_bin, "-c", str(out_rb)], check=True, stdout=subprocess.DEVNULL)

    for bad_sha in ("abc", "z" * 64, ""):
        try:
            parse_sha256_input(bad_sha)
            raise AssertionError(f"Expected failure for {bad_sha!r}")
        except ValueError:
            pass

    for bad_ver in ("", '1.0"', "1.0\nputs 1"):
        try:
            normalize_version(bad_ver)
            raise AssertionError(f"Expected failure for {bad_ver!r}")
        except ValueError:
            pass

    print("PASS render-homebrew-cask self-test")
    return 0


def main(argv: list[str]) -> int:
    parser = argparse.ArgumentParser(description="Render DeskMate Homebrew Cask")
    parser.add_argument("--self-test", action="store_true", help="Run built-in unit tests")
    parser.add_argument("--version", help="Release version (e.g. 1.19.0 or v1.19.0)")
    parser.add_argument("--arm64-sha256", help="arm64 DMG SHA-256 hex or .sha256 file path")
    parser.add_argument("--x86_64-sha256", help="x86_64 DMG SHA-256 hex or .sha256 file path")
    parser.add_argument("--template", default=str(DEFAULT_TEMPLATE), help="Template path")
    parser.add_argument("--out", default="", help="Output Cask .rb path (stdout if omitted)")
    args = parser.parse_args(argv)

    if args.self_test:
        return run_self_test()

    if not args.version or not args.arm64_sha256 or not args.x86_64_sha256:
        parser.error("--version, --arm64-sha256, and --x86_64-sha256 are required")

    rendered = render_cask(
        version=args.version,
        arm64_sha256=args.arm64_sha256,
        x86_64_sha256=args.x86_64_sha256,
        template_path=Path(args.template),
    )

    if args.out:
        out_path = Path(args.out)
        out_path.parent.mkdir(parents=True, exist_ok=True)
        out_path.write_text(rendered, encoding="utf-8")
        print(f"Wrote {out_path}")
    else:
        sys.stdout.write(rendered)
    return 0


if __name__ == "__main__":
    raise SystemExit(main(sys.argv[1:]))
