#!/usr/bin/env bash
set -euo pipefail

APP="${1:?usage: contract.sh /path/to/DeskMate.app}"
BIN="$APP/Contents/MacOS/DeskMate"
PLIST="$APP/Contents/Info.plist"
SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
ICON_SRC="$(cd "$SCRIPT_DIR/../../.." && pwd)/shared/icons/svg"

fail() {
  echo "FAIL: $*" >&2
  exit 1
}

[[ -x "$BIN" ]] || fail "missing executable: $BIN"
[[ -f "$PLIST" ]] || fail "missing Info.plist"
[[ -f "$APP/Contents/Resources/AppIcon.icns" ]] || fail "missing AppIcon.icns"
shopt -s nullglob
glyph_sources=("$ICON_SRC"/*.svg)
(( ${#glyph_sources[@]} > 0 )) || fail "missing Quiet Glyph sources: $ICON_SRC"
for source in "${glyph_sources[@]}"; do
  icon="${source##*/}"
  [[ -f "$APP/Contents/Resources/icons/$icon" ]] \
    || fail "missing bundled Quiet Glyph: $icon"
done
echo "PASS Quiet Glyph resources"

/usr/libexec/PlistBuddy -c 'Print :LSUIElement' "$PLIST" | grep -qx false \
  || fail "the desktop client must launch as a regular app"
/usr/libexec/PlistBuddy -c 'Print :CFBundleIdentifier' "$PLIST" | grep -qx 'dev.deskmate.host' \
  || fail "unexpected bundle identifier"
/usr/libexec/PlistBuddy -c 'Print :NSScreenCaptureUsageDescription' "$PLIST" >/dev/null \
  || fail "missing screen capture usage description"
echo "PASS bundle metadata"

help="$("$BIN" --help 2>&1)"
grep -q 'DeskMate GPUI' <<<"$help" || fail "the bundle must contain the GPUI app"
grep -q -- '--list-displays' <<<"$help" || fail "--help must document --list-displays"
grep -q -- '--smoke-test' <<<"$help" || fail "--help must document --smoke-test"
"$BIN" --unknown-flag >/dev/null 2>&1 && fail "unknown flag was accepted"
echo "PASS GPUI command-line interface"

if grep -q 'CGVirtualDisplaySession\|Gate0VirtualDisplay' "$BIN" 2>/dev/null; then
  fail "probe-era symbol leaked into the product binary"
fi
echo "PASS no probe-era symbols"

otool -L "$BIN" | grep 'libusb-1.0' >/dev/null || fail "libusb is not linked"
otool -L "$BIN" | grep 'ScreenCaptureKit' >/dev/null || fail "ScreenCaptureKit is not linked"
otool -L "$BIN" | grep 'VideoToolbox' >/dev/null || fail "VideoToolbox is not linked"
if otool -L "$BIN" | grep -F '/SwiftUI.framework/' >/dev/null; then
  fail "the GPUI app must not link SwiftUI"
fi
echo "PASS required frameworks"

if [[ -n "${EXPECTED_ARCH:-}" ]]; then
  bin_archs="$(lipo -archs "$BIN")"
  grep -qw "$EXPECTED_ARCH" <<<"$bin_archs" \
    || fail "expected architecture $EXPECTED_ARCH, got: $bin_archs"
  echo "PASS binary architecture ($EXPECTED_ARCH)"
fi

min_macos="$(/usr/libexec/PlistBuddy -c 'Print :LSMinimumSystemVersion' "$PLIST" 2>/dev/null || echo 15.0)"
python3 - "$BIN" "$min_macos" <<'PYEOF' || fail "binary minos exceeds LSMinimumSystemVersion ($min_macos)"
import re, subprocess, sys
path, maxv = sys.argv[1], sys.argv[2]
pv = lambda s: tuple(([int(x) for x in s.split(".") if x.isdigit()] + [0, 0, 0])[:3])
out = subprocess.check_output(["otool", "-l", path], text=True)
vers, cmd = [], None
for line in out.splitlines():
    m = re.match(r"^\s*cmd\s+(\S+)", line)
    if m:
        cmd = m.group(1)
        continue
    if cmd == "LC_BUILD_VERSION":
        m = re.match(r"^\s*minos\s+([0-9]+(?:\.[0-9]+)*)\s*$", line)
        if m:
            vers.append(m.group(1))
    elif cmd == "LC_VERSION_MIN_MACOSX":
        m = re.match(r"^\s*version\s+([0-9]+(?:\.[0-9]+)*)\s*$", line)
        if m:
            vers.append(m.group(1))
if not vers or any(pv(v) > pv(maxv) for v in vers):
    sys.exit(1)
PYEOF
echo "PASS binary minimum macOS version (<= $min_macos)"

binary_strings="$(strings "$BIN")"
if grep -Eq 'BEGIN (RSA |EC )?PRIVATE KEY|password=' <<<"$binary_strings"; then
  fail "binary contains signing material"
fi
echo "PASS no signing material"

if grep -q 'set_configuration' <<<"$binary_strings"; then
  fail "accessory teardown must not reconfigure the device (it strands it in AOA)"
fi
grep -q 'usb interface claimed; waiting for ClientHello (accessory permission unknown)' <<<"$binary_strings" \
  || fail "missing the USB handshake diagnostic in the state log"
echo "PASS AOA teardown and diagnostics"

MIC_DRIVER="$APP/Contents/Library/Audio/Plug-Ins/HAL/DeskMateVirtualMic.driver"
MIC_BIN="$MIC_DRIVER/Contents/MacOS/DeskMateVirtualMic"
MIC_PLIST="$MIC_DRIVER/Contents/Info.plist"
[[ -f "$MIC_BIN" ]] || fail "missing bundled DeskMateVirtualMic.driver binary"
[[ -f "$MIC_PLIST" ]] || fail "missing bundled DeskMateVirtualMic.driver Info.plist"
mic_archs="$(lipo -archs "$MIC_BIN")"
grep -qw 'arm64' <<<"$mic_archs" || fail "DeskMateVirtualMic missing arm64 slice: $mic_archs"
grep -qw 'x86_64' <<<"$mic_archs" || fail "DeskMateVirtualMic missing x86_64 slice: $mic_archs"
non_sys_deps="$(otool -L "$MIC_BIN" | grep -E '^[[:space:]]+/' | awk '{print $1}' | grep -Ev '^(/System/Library/|/usr/lib/)' || true)"
[[ -z "$non_sys_deps" ]] || fail "DeskMateVirtualMic has non-system dylib dependencies: $non_sys_deps"
/usr/libexec/PlistBuddy -c 'Print :CFPlugInFactories:A9F1C2D4-7B83-4E2A-9D51-6C3E8F1A2B40' "$MIC_PLIST" | grep -qx 'DeskMateVirtualMicFactory' \
  || fail "DeskMateVirtualMic Info.plist missing factory entry"
echo "PASS bundled DeskMateVirtualMic.driver (universal arm64 + x86_64, zero external dylibs)"

USBNET_HELPER="$APP/Contents/Library/Helpers/DeskMateUsbNetHelper"
[[ -x "$USBNET_HELPER" ]] || fail "missing executable DeskMateUsbNetHelper"
helper_ver="$("$USBNET_HELPER" --version 2>&1)"
grep -q 'DeskMateUsbNetHelper ' <<<"$helper_ver" || fail "unexpected DeskMateUsbNetHelper --version output: $helper_ver"
if [[ -n "${EXPECTED_ARCH:-}" ]]; then
  helper_archs="$(lipo -archs "$USBNET_HELPER")"
  grep -qw "$EXPECTED_ARCH" <<<"$helper_archs" \
    || fail "DeskMateUsbNetHelper expected arch $EXPECTED_ARCH, got: $helper_archs"
fi
python3 - "$USBNET_HELPER" "$min_macos" <<'PYEOF' || fail "DeskMateUsbNetHelper minos exceeds LSMinimumSystemVersion ($min_macos)"
import re, subprocess, sys
path, maxv = sys.argv[1], sys.argv[2]
pv = lambda s: tuple(([int(x) for x in s.split(".") if x.isdigit()] + [0, 0, 0])[:3])
out = subprocess.check_output(["otool", "-l", path], text=True)
vers, cmd = [], None
for line in out.splitlines():
    m = re.match(r"^\s*cmd\s+(\S+)", line)
    if m:
        cmd = m.group(1)
        continue
    if cmd == "LC_BUILD_VERSION":
        m = re.match(r"^\s*minos\s+([0-9]+(?:\.[0-9]+)*)\s*$", line)
        if m:
            vers.append(m.group(1))
    elif cmd == "LC_VERSION_MIN_MACOSX":
        m = re.match(r"^\s*version\s+([0-9]+(?:\.[0-9]+)*)\s*$", line)
        if m:
            vers.append(m.group(1))
if not vers or any(pv(v) > pv(maxv) for v in vers):
    sys.exit(1)
PYEOF
if otool -L "$USBNET_HELPER" | grep -E '/opt/homebrew|/usr/local' >/dev/null; then
  fail "DeskMateUsbNetHelper references non-system dylibs"
fi
if otool -l "$USBNET_HELPER" | grep -A2 LC_RPATH | grep -E '/opt/homebrew|/usr/local' >/dev/null; then
  fail "DeskMateUsbNetHelper contains non-system rpaths"
fi
echo "PASS bundled DeskMateUsbNetHelper ($helper_ver, no external prefix refs)"

echo "all host contract checks passed"
