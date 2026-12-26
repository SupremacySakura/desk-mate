#!/usr/bin/env bash
# Packages the macOS GPUI desktop host
# into a self-contained app bundle at `dist/macos/桌伴副屏.app`.
#
# Follows repository AGENTS.md output conventions: never emits artifacts into
# the repository root.
#
# Usage:
#   bash desktop/scripts/package-macos-gpui.sh           # package existing release binary
#   bash desktop/scripts/package-macos-gpui.sh --build   # rebuild macOS real shim + Cargo release first
#   bash desktop/scripts/package-macos-gpui.sh --verify  # also run --smoke-test on the bundled binary
#
# Overridable environment variables:
#   ARCH               arm64 (default: uname -m)
#   MIN_MACOS_VERSION  15.0
#   LIBUSB_PREFIX      explicit libusb prefix directory
#   OUT_APP            dist/macos/桌伴副屏.app
set -euo pipefail

REPO="$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd)"
MACOS_HOST="$REPO/apps/macos-host"
MACOS_HOST_BUILD="$MACOS_HOST/build"
DESKTOP_DIR="$REPO/desktop"
ARCH="${ARCH:-$(uname -m)}"
MIN_MACOS_VERSION="${MIN_MACOS_VERSION:-15.0}"
OUT_APP="${OUT_APP:-$REPO/dist/macos/桌伴副屏.app}"
RUST_ARCH="aarch64"
if [[ "$ARCH" == "x86_64" ]]; then
  RUST_ARCH="x86_64"
fi
RUST_TARGET="$RUST_ARCH-apple-darwin"
CARGO_TARGET_ARGS=()
CARGO_RELEASE_DIR=release
if [[ "$ARCH" != "$(uname -m)" ]]; then
  CARGO_TARGET_ARGS=(--target "$RUST_TARGET")
  CARGO_RELEASE_DIR="$RUST_TARGET/release"
fi
SDK_BUILD_DIR="$DESKTOP_DIR/native-shims/macos/build/real-$ARCH"
CARGO_TARGET_DIR="${CARGO_TARGET_DIR:-$DESKTOP_DIR/target}"
RELEASE_BIN="$CARGO_TARGET_DIR/$CARGO_RELEASE_DIR/deskmate-desktop"

DO_BUILD=0
DO_VERIFY=0
for arg in "$@"; do
  case "$arg" in
    --build) DO_BUILD=1 ;;
    --verify) DO_VERIFY=1 ;;
    -h|--help)
      sed -n '2,18p' "${BASH_SOURCE[0]}" | sed 's/^# \{0,1\}//'
      exit 0
      ;;
    *)
      echo "error: unknown argument: $arg" >&2
      exit 2
      ;;
  esac
done

export PATH="$HOME/.cargo/bin:$PATH"
export MACOSX_DEPLOYMENT_TARGET="$MIN_MACOS_VERSION"

# Locate libusb-1.0.0.dylib (prefer macOS 15.0 targeted build in apps/macos-host/build/).
if [[ -z "${LIBUSB_PREFIX:-}" ]]; then
  DIST_LIBUSB="$MACOS_HOST_BUILD/libusb-${ARCH}-macos${MIN_MACOS_VERSION}"
  if [[ -f "$DIST_LIBUSB/lib/libusb-1.0.0.dylib" ]]; then
    LIBUSB_PREFIX="$DIST_LIBUSB"
  elif command -v brew >/dev/null 2>&1 && [[ -f "$(brew --prefix libusb 2>/dev/null || true)/lib/libusb-1.0.0.dylib" ]]; then
    LIBUSB_PREFIX="$(brew --prefix libusb)"
  elif [[ -f "/opt/homebrew/lib/libusb-1.0.0.dylib" ]]; then
    LIBUSB_PREFIX="/opt/homebrew"
  elif [[ -f "/usr/local/lib/libusb-1.0.0.dylib" ]]; then
    LIBUSB_PREFIX="/usr/local"
  else
    LIBUSB_PREFIX=""
  fi
fi

if [[ ! -f "${LIBUSB_PREFIX:-}/lib/libusb-1.0.0.dylib" ]]; then
  echo "error: libusb not found; set LIBUSB_PREFIX or run make -C apps/macos-host libusb" >&2
  exit 1
fi

if [[ "$DO_BUILD" == "1" ]]; then
  make -C "$MACOS_HOST" helpers ARCH="$ARCH" MIN_MACOS_VERSION="$MIN_MACOS_VERSION" LIBUSB_PREFIX="$LIBUSB_PREFIX"
  ARCH="$ARCH" MIN_MACOS_VERSION="$MIN_MACOS_VERSION" BUILD_DIR="$SDK_BUILD_DIR" LIBUSB_PREFIX="$LIBUSB_PREFIX" \
    bash "$DESKTOP_DIR/native-shims/macos/build_macos_shim.sh" --mode=real
  CARGO_TARGET_DIR="$CARGO_TARGET_DIR" DESKMATE_NATIVE_LIB_DIR="$SDK_BUILD_DIR" DESKMATE_LIBUSB_PREFIX="$LIBUSB_PREFIX" \
    cargo build --locked --release --manifest-path "$DESKTOP_DIR/Cargo.toml" ${CARGO_TARGET_ARGS[@]+"${CARGO_TARGET_ARGS[@]}"} \
      --package deskmate-desktop --features real-backend
fi

if [[ ! -x "$RELEASE_BIN" ]]; then
  echo "error: missing release binary at $RELEASE_BIN (re-run with --build)" >&2
  exit 1
fi

echo "==> Assembling app bundle: $OUT_APP"
rm -rf "$OUT_APP"
mkdir -p \
  "$OUT_APP/Contents/MacOS" \
  "$OUT_APP/Contents/Frameworks" \
  "$OUT_APP/Contents/Resources/icons" \
  "$OUT_APP/Contents/Library/Helpers" \
  "$OUT_APP/Contents/Library/Audio/Plug-Ins/HAL"

# Main executable (matches CFBundleExecutable=DeskMate in apps/macos-host/Info.plist)
BIN_DST="$OUT_APP/Contents/MacOS/DeskMate"
cp -f "$RELEASE_BIN" "$BIN_DST"
chmod 755 "$BIN_DST"

# Bundle metadata & icon assets
cp -f "$MACOS_HOST/Info.plist" "$OUT_APP/Contents/Info.plist"
cp -f "$MACOS_HOST/Resources/AppIcon.icns" "$OUT_APP/Contents/Resources/AppIcon.icns"
if [[ -d "$REPO/shared/icons/svg" ]]; then
  cp -f "$REPO/shared/icons/svg/"*.svg "$OUT_APP/Contents/Resources/icons/"
fi
if [[ -f "$MACOS_HOST/Resources/dm-mediaremote-adapter.pl" ]]; then
  cp -f "$MACOS_HOST/Resources/dm-mediaremote-adapter.pl" "$OUT_APP/Contents/Resources/dm-mediaremote-adapter.pl"
  chmod 755 "$OUT_APP/Contents/Resources/dm-mediaremote-adapter.pl"
fi

# Native resources provide media controls, USB networking and the virtual microphone.
OBJ_DIR="$MACOS_HOST_BUILD/obj-$ARCH"
cp -p "$OBJ_DIR/libDMMediaRemoteAdapter.dylib" "$OUT_APP/Contents/Frameworks/"
cp -p "$OBJ_DIR/DeskMateUsbNetHelper" "$OUT_APP/Contents/Library/Helpers/"
cp -R "$MACOS_HOST_BUILD/DeskMateVirtualMic.driver" "$OUT_APP/Contents/Library/Audio/Plug-Ins/HAL/"

# Bundle libusb-1.0.0.dylib & rewrite install names for full portability
if [[ -n "$LIBUSB_PREFIX" && -f "$LIBUSB_PREFIX/lib/libusb-1.0.0.dylib" ]]; then
  REAL_LIBUSB="$(python3 -c 'import os, sys; print(os.path.realpath(sys.argv[1]))' "$LIBUSB_PREFIX/lib/libusb-1.0.0.dylib")"
  LIBUSB_DST="$OUT_APP/Contents/Frameworks/libusb-1.0.0.dylib"
  cp -f "$REAL_LIBUSB" "$LIBUSB_DST"
  chmod 755 "$LIBUSB_DST"
  install_name_tool -id "@rpath/libusb-1.0.0.dylib" "$LIBUSB_DST"

  if ! otool -l "$BIN_DST" | grep -A2 LC_RPATH | grep '@executable_path/../Frameworks' >/dev/null; then
    install_name_tool -add_rpath "@executable_path/../Frameworks" "$BIN_DST"
  fi
  LINKED_LIBUSB="$(otool -L "$BIN_DST" | awk '/libusb-1\.0.*\.dylib/{print $1; exit}')"
  if [[ -n "$LINKED_LIBUSB" && "$LINKED_LIBUSB" != "@rpath/libusb-1.0.0.dylib" && "$LINKED_LIBUSB" != "@executable_path/../Frameworks/libusb-1.0.0.dylib" ]]; then
    install_name_tool -change "$LINKED_LIBUSB" "@executable_path/../Frameworks/libusb-1.0.0.dylib" "$BIN_DST"
  elif [[ "$LINKED_LIBUSB" == "@rpath/libusb-1.0.0.dylib" ]]; then
    install_name_tool -change "@rpath/libusb-1.0.0.dylib" "@executable_path/../Frameworks/libusb-1.0.0.dylib" "$BIN_DST"
  fi
  # Remove dev-machine absolute Homebrew rpaths if present.
  for dev_rpath in "$LIBUSB_PREFIX/lib" "/opt/homebrew/lib" "/usr/local/lib"; do
    install_name_tool -delete_rpath "$dev_rpath" "$BIN_DST" 2>/dev/null || true
  done
else
  echo "    (warning: libusb-1.0.0.dylib not found; bundle may fail to launch without libusb)" >&2
fi

SIGN_ID="${CODESIGN_IDENTITY:-}"
if [[ -z "$SIGN_ID" ]]; then
  SIGN_ID="-"
  if security find-identity -v -p codesigning 2>/dev/null | grep -F '"DeskMate Local Signer"' >/dev/null; then
    SIGN_ID="DeskMate Local Signer"
  fi
fi
echo "==> Signing bundle with $SIGN_ID"
codesign --force --deep --sign "$SIGN_ID" "$OUT_APP"

echo "==> Verifying linkage (otool -L)"
otool -L "$BIN_DST"
if otool -L "$BIN_DST" | grep -E '(/opt/homebrew|/usr/local)/.*libusb' >/dev/null; then
  echo "error: binary still references an absolute Homebrew/local libusb path" >&2
  exit 1
fi
codesign --verify --deep --strict "$OUT_APP"

BUNDLE_SIZE="$(du -sh "$OUT_APP" | awk '{print $1}')"
echo "==> Packaged: $OUT_APP ($BUNDLE_SIZE)"

if [[ "$DO_VERIFY" == "1" ]]; then
  echo "==> Running bundled --smoke-test"
  "$BIN_DST" --smoke-test
fi
