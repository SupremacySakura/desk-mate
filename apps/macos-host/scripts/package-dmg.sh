#!/usr/bin/env bash
set -euo pipefail

APP_PATH="${1:?usage: package-dmg.sh /path/to/DeskMate.app /path/to/output.dmg [libusb_prefix] [volume_name] [out_zip]}"
OUT_DMG="${2:?usage: package-dmg.sh /path/to/DeskMate.app /path/to/output.dmg [libusb_prefix] [volume_name] [out_zip]}"
LIBUSB_PREFIX="${3:-}"
if [[ -z "$LIBUSB_PREFIX" ]]; then
  if command -v brew >/dev/null 2>&1 && brew_prefix="$(brew --prefix libusb 2>/dev/null)" && [[ -n "$brew_prefix" ]]; then
    LIBUSB_PREFIX="$brew_prefix"
  elif [[ -d /opt/homebrew ]]; then
    LIBUSB_PREFIX="/opt/homebrew"
  else
    LIBUSB_PREFIX="/usr/local"
  fi
fi
VOL_NAME="${4:-桌伴副屏}"
OUT_ZIP="${5:-${OUT_ZIP:-${OUT_DMG%.dmg}.zip}}"

BIN="$APP_PATH/Contents/MacOS/DeskMate"
FRAMEWORKS_DIR="$APP_PATH/Contents/Frameworks"

if [[ ! -d "$APP_PATH" || ! -x "$BIN" ]]; then
  echo "error: app executable not found at $BIN" >&2
  exit 1
fi

LIBUSB_LINKED_PATH="$(otool -L "$BIN" | awk '/libusb-1\.0.*\.dylib/{print $1; exit}')"
LIBUSB_SRC=""
if [[ -n "$LIBUSB_LINKED_PATH" && -f "$LIBUSB_LINKED_PATH" ]]; then
  LIBUSB_SRC="$LIBUSB_LINKED_PATH"
elif [[ -f "$LIBUSB_PREFIX/lib/libusb-1.0.0.dylib" ]]; then
  LIBUSB_SRC="$LIBUSB_PREFIX/lib/libusb-1.0.0.dylib"
elif [[ -f "$LIBUSB_PREFIX/opt/libusb/lib/libusb-1.0.0.dylib" ]]; then
  LIBUSB_SRC="$LIBUSB_PREFIX/opt/libusb/lib/libusb-1.0.0.dylib"
fi

if [[ -z "$LIBUSB_SRC" || ! -f "$LIBUSB_SRC" ]]; then
  echo "error: could not locate libusb-1.0.0.dylib (linked='$LIBUSB_LINKED_PATH', prefix='$LIBUSB_PREFIX')" >&2
  exit 1
fi

REAL_LIBUSB="$(python3 -c 'import os, sys; print(os.path.realpath(sys.argv[1]))' "$LIBUSB_SRC")"
BUNDLED_DYLIB="$FRAMEWORKS_DIR/libusb-1.0.0.dylib"

mkdir -p "$FRAMEWORKS_DIR"
cp -f "$REAL_LIBUSB" "$BUNDLED_DYLIB"
chmod 755 "$BUNDLED_DYLIB"

BIN_ARCHS="$(lipo -archs "$BIN")"
LIBUSB_ARCHS="$(lipo -archs "$BUNDLED_DYLIB")"
for arch in $BIN_ARCHS; do
  if [[ ! " $LIBUSB_ARCHS " =~ (^|[[:space:]])$arch([[:space:]]|$) ]]; then
    echo "error: architecture mismatch: $BIN ($BIN_ARCHS) requires $arch, but $BUNDLED_DYLIB only has ($LIBUSB_ARCHS)" >&2
    exit 1
  fi
done

install_name_tool -id "@rpath/libusb-1.0.0.dylib" "$BUNDLED_DYLIB"

if [[ -n "$LIBUSB_LINKED_PATH" ]]; then
  install_name_tool -change "$LIBUSB_LINKED_PATH" "@executable_path/../Frameworks/libusb-1.0.0.dylib" "$BIN"
fi

if ! otool -l "$BIN" | grep -q "@executable_path/../Frameworks"; then
  install_name_tool -add_rpath "@executable_path/../Frameworks" "$BIN"
fi
install_name_tool -delete_rpath "$LIBUSB_PREFIX/lib" "$BIN" 2>/dev/null || true
install_name_tool -delete_rpath "/opt/homebrew/lib" "$BIN" 2>/dev/null || true
install_name_tool -delete_rpath "/usr/local/lib" "$BIN" 2>/dev/null || true

if otool -L "$BIN" | grep -E '/opt/homebrew|/usr/local' >/dev/null; then
  echo "error: binary still references non-system dylibs:" >&2
  otool -L "$BIN" >&2
  exit 1
fi

PLIST="$APP_PATH/Contents/Info.plist"
MIN_MACOS_VERSION="${MIN_MACOS_VERSION:-}"
if [[ -z "$MIN_MACOS_VERSION" && -f "$PLIST" ]]; then
  MIN_MACOS_VERSION="$(/usr/libexec/PlistBuddy -c 'Print :LSMinimumSystemVersion' "$PLIST" 2>/dev/null || true)"
fi
MIN_MACOS_VERSION="${MIN_MACOS_VERSION:-15.0}"

verify_minos() {
  local target="$1"
  local max_ver="$2"
  python3 - "$target" "$max_ver" <<'PYEOF'
import re, subprocess, sys

path, max_ver_str = sys.argv[1], sys.argv[2]
def parse_ver(v):
    parts = [int(x) for x in v.split(".") if x.isdigit()]
    while len(parts) < 3:
        parts.append(0)
    return tuple(parts[:3])

out = subprocess.check_output(["otool", "-l", path], text=True)
versions = []
cur_cmd = None
for line in out.splitlines():
    m_cmd = re.match(r"^\s*cmd\s+(\S+)", line)
    if m_cmd:
        cur_cmd = m_cmd.group(1)
        continue
    if cur_cmd == "LC_BUILD_VERSION":
        m = re.match(r"^\s*minos\s+([0-9]+(?:\.[0-9]+)*)\s*$", line)
        if m:
            versions.append(m.group(1))
    elif cur_cmd == "LC_VERSION_MIN_MACOSX":
        m = re.match(r"^\s*version\s+([0-9]+(?:\.[0-9]+)*)\s*$", line)
        if m:
            versions.append(m.group(1))

if not versions:
    print(f"error: could not determine macOS minos for {path}", file=sys.stderr)
    sys.exit(1)

max_ver = parse_ver(max_ver_str)
bad = [v for v in versions if parse_ver(v) > max_ver]
if bad:
    print(
        f"error: {path} requires macOS {', '.join(bad)}, exceeding LSMinimumSystemVersion {max_ver_str}. "
        f"Build libusb with scripts/build-libusb.sh or run `make dmg`.",
        file=sys.stderr,
    )
    sys.exit(1)
print(f"Verified macOS minos ({', '.join(versions)} <= {max_ver_str}): {path}")
PYEOF
}

verify_minos "$BIN" "$MIN_MACOS_VERSION"
verify_minos "$BUNDLED_DYLIB" "$MIN_MACOS_VERSION"
MR_DYLIB="$FRAMEWORKS_DIR/libDMMediaRemoteAdapter.dylib"
if [[ -f "$MR_DYLIB" ]]; then
  verify_minos "$MR_DYLIB" "$MIN_MACOS_VERSION"
fi

SIGN_ID="${CODESIGN_IDENTITY:-}"
if [[ -z "$SIGN_ID" ]]; then
  if security find-identity -v -p codesigning 2>/dev/null | grep -Fq '"DeskMate Local Signer"'; then
    SIGN_ID="DeskMate Local Signer"
  else
    SIGN_ID="-"
  fi
fi

echo "Signing $(basename "$APP_PATH") with identity: $SIGN_ID"
codesign --force --sign "$SIGN_ID" "$BUNDLED_DYLIB"
if [[ -f "$MR_DYLIB" ]]; then
  codesign --force --sign "$SIGN_ID" "$MR_DYLIB"
fi
codesign --force --deep --sign "$SIGN_ID" "$APP_PATH"
codesign --verify --deep --strict "$APP_PATH"

STAGE_DIR="$(mktemp -d)"
cleanup() {
  rm -rf "$STAGE_DIR"
}
trap cleanup EXIT

cp -R "$APP_PATH" "$STAGE_DIR/$(basename "$APP_PATH")"
ln -s /Applications "$STAGE_DIR/Applications"

mkdir -p "$(dirname "$OUT_DMG")"
rm -f "$OUT_DMG"
hdiutil create -volname "$VOL_NAME" -srcfolder "$STAGE_DIR" -ov -format UDZO "$OUT_DMG" >/dev/null

if [[ -n "$OUT_ZIP" ]]; then
  mkdir -p "$(dirname "$OUT_ZIP")"
  rm -f "$OUT_ZIP"
  ditto -c -k --sequesterRsrc --keepParent "$APP_PATH" "$OUT_ZIP"
  echo "Created updater ZIP: $OUT_ZIP"
fi

echo "Created self-contained DMG: $OUT_DMG"
otool -L "$BIN" | grep -E 'libusb|Frameworks' || true
