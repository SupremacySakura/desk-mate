#!/usr/bin/env bash
# Builds (or verifies) a self-contained libusb-1.0 shared library targeting a
# specific macOS deployment target (default 15.0) so packaged .app bundles do
# not inherit a higher minos from the build host's Homebrew bottle.
#
# Usage:
#   build-libusb.sh /path/to/install-prefix [arch] [min_macos_version]
#   build-libusb.sh --check /path/to/prefix-or-dylib [arch] [min_macos_version]
set -euo pipefail

CHECK_ONLY=0
if [[ "${1:-}" == "--check" ]]; then
  CHECK_ONLY=1
  shift
fi

OUT_PREFIX="${1:?usage: build-libusb.sh [--check] /path/to/install-prefix [arch] [min_macos_version]}"
ARCH="${2:-$(uname -m)}"
MIN_MACOS="${3:-15.0}"
LIBUSB_VERSION="${LIBUSB_VERSION:-1.0.30}"
LIBUSB_URL="${LIBUSB_URL:-https://github.com/libusb/libusb/releases/download/v${LIBUSB_VERSION}/libusb-${LIBUSB_VERSION}.tar.bz2}"
LIBUSB_TARBALL="${LIBUSB_TARBALL:-}"

if [[ -f "$OUT_PREFIX" ]]; then
  DYLIB="$OUT_PREFIX"
else
  DYLIB="$OUT_PREFIX/lib/libusb-1.0.0.dylib"
fi

check_dylib_ok() {
  local dylib="$1"
  [[ -f "$dylib" ]] || return 1
  local archs
  archs="$(lipo -archs "$dylib" 2>/dev/null || true)"
  [[ " $archs " == *" $ARCH "* ]] || return 1
  if nm -u "$dylib" 2>/dev/null | grep -qw '_pipe2'; then
    return 1
  fi
  python3 - "$dylib" "$MIN_MACOS" <<'PYEOF'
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
    sys.exit(1)
max_ver = parse_ver(max_ver_str)
for v in versions:
    if parse_ver(v) > max_ver:
        sys.exit(1)
PYEOF
}

if [[ "$CHECK_ONLY" -eq 1 ]]; then
  check_dylib_ok "$DYLIB"
  exit $?
fi

if check_dylib_ok "$DYLIB"; then
  echo "Using cached libusb ($ARCH, minos <= $MIN_MACOS): $DYLIB"
  exit 0
fi

SDK="$(xcrun --sdk macosx --show-sdk-path)"
CC="$(xcrun --sdk macosx -f clang)"
NCPU="$(sysctl -n hw.ncpu 2>/dev/null || echo 4)"

WORK_DIR="$(mktemp -d)"
cleanup() {
  rm -rf "$WORK_DIR"
}
trap cleanup EXIT

TARBALL="$WORK_DIR/libusb-${LIBUSB_VERSION}.tar.bz2"
if [[ -n "$LIBUSB_TARBALL" && -f "$LIBUSB_TARBALL" ]]; then
  cp "$LIBUSB_TARBALL" "$TARBALL"
else
  echo "Downloading libusb ${LIBUSB_VERSION} from ${LIBUSB_URL}..."
  curl -fL --retry 3 --retry-delay 2 "$LIBUSB_URL" -o "$TARBALL"
fi

tar -xjf "$TARBALL" -C "$WORK_DIR"
SRC_DIR="$WORK_DIR/libusb-${LIBUSB_VERSION}"
if [[ ! -x "$SRC_DIR/configure" ]]; then
  echo "error: configure script not found in $SRC_DIR" >&2
  exit 1
fi

rm -rf "$OUT_PREFIX"
mkdir -p "$OUT_PREFIX"

echo "Building libusb ${LIBUSB_VERSION} (arch=${ARCH}, minos=${MIN_MACOS})..."
(
  cd "$SRC_DIR"
  export MACOSX_DEPLOYMENT_TARGET="$MIN_MACOS"
  # Pass -Werror=unguarded-availability-new so configure rejects symbols
  # introduced in newer SDKs (e.g. pipe2 on macOS 27 SDK) and falls back to
  # macOS 15-safe POSIX APIs.
  ./configure \
    --prefix="$OUT_PREFIX" \
    --disable-static \
    --enable-shared \
    --disable-dependency-tracking \
    ac_cv_func_pipe2=no \
    CC="$CC" \
    CFLAGS="-arch ${ARCH} -mmacosx-version-min=${MIN_MACOS} -isysroot ${SDK} -O2 -Werror=unguarded-availability-new" \
    LDFLAGS="-arch ${ARCH} -mmacosx-version-min=${MIN_MACOS} -isysroot ${SDK}" \
    >/dev/null
  make -j"$NCPU" >/dev/null
  make install >/dev/null
)

if nm -u "$DYLIB" | grep -qw '_pipe2'; then
  echo "error: built libusb unexpectedly references _pipe2 (unavailable on macOS ${MIN_MACOS}): $DYLIB" >&2
  exit 1
fi

if ! check_dylib_ok "$DYLIB"; then
  echo "error: built libusb failed arch/minos verification: $DYLIB" >&2
  otool -l "$DYLIB" | grep -A 4 -E 'LC_BUILD_VERSION|LC_VERSION_MIN_MACOSX' >&2 || true
  exit 1
fi

echo "Built libusb ${LIBUSB_VERSION} (${ARCH}, minos <= ${MIN_MACOS}): $DYLIB"
