#!/usr/bin/env bash
set -euo pipefail

MODE="lite"
for arg in "$@"; do
  case "$arg" in
    --mode=lite) MODE="lite" ;;
    --mode=real) MODE="real" ;;
    --help|-h)
      echo "Usage: $0 [--mode=lite|--mode=real]"
      exit 0
      ;;
    *)
      echo "Unknown option: $arg" >&2
      exit 2
      ;;
  esac
done

ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
REPO="$(cd "$ROOT/../../.." && pwd)"
MACOS_HOST="$REPO/apps/macos-host"
FFI_INCLUDE="$(cd "$ROOT/../../ffi/include" && pwd)"
FFI_HEADER="$FFI_INCLUDE/deskmate_host_ffi.h"
ARCH="${ARCH:-arm64}"
MIN_MACOS_VERSION="${MIN_MACOS_VERSION:-15.0}"
SDK="$(xcrun --sdk macosx --show-sdk-path)"
SWIFT_TARGET="${ARCH}-apple-macosx${MIN_MACOS_VERSION}"
SWIFT_LIB_TOOLCHAIN="$(dirname "$(xcrun --sdk macosx --find swiftc)")/../lib/swift/macosx"
SWIFT_LIB_TOOLCHAIN="$(cd "$SWIFT_LIB_TOOLCHAIN" && pwd)"

if [[ "$MODE" == "lite" ]]; then
  BUILD_DIR="${BUILD_DIR:-$ROOT/build}"
  MODULE_CACHE="$BUILD_DIR/module-cache"
  STATIC_LIB="$BUILD_DIR/libdeskmate_macos_shim.a"
  C_BIN="$BUILD_DIR/poc_verify_c"

  mkdir -p "$BUILD_DIR" "$MODULE_CACHE"

  echo "==> [lite] Compiling SwiftBackendShim.swift -> $STATIC_LIB ($SWIFT_TARGET)"
  CLANG_MODULE_CACHE_PATH="$MODULE_CACHE/clang" \
  SWIFT_MODULE_CACHE_PATH="$MODULE_CACHE/swift" \
  xcrun --sdk macosx swiftc \
    -sdk "$SDK" \
    -target "$SWIFT_TARGET" \
    -swift-version 5 \
    -module-name DeskMateMacShim \
    -module-cache-path "$MODULE_CACHE/swift" \
    -import-objc-header "$FFI_HEADER" \
    -parse-as-library \
    -emit-library \
    -static \
    -O \
    -o "$STATIC_LIB" \
    "$ROOT/SwiftBackendShim.swift"

  ls -lh "$STATIC_LIB"
  echo "==> Exported @_cdecl symbols:"
  nm -gU "$STATIC_LIB" | grep -E ' _?dm_host_' || true

  echo "==> Linking & running C verification harness ($C_BIN)"
  xcrun --sdk macosx clang \
    -std=c11 \
    -arch "$ARCH" \
    -mmacosx-version-min="$MIN_MACOS_VERSION" \
    -isysroot "$SDK" \
    -I"$FFI_INCLUDE" \
    "$ROOT/poc_verify.c" \
    -framework AppKit \
    -framework CoreGraphics \
    -framework Foundation \
    -L"$SWIFT_LIB_TOOLCHAIN" \
    -L/usr/lib/swift \
    -Wl,-rpath,/usr/lib/swift \
    -Wl,-force_load,"$STATIC_LIB" \
    -o "$C_BIN"

  "$C_BIN"
  echo "==> [lite] Done."
  exit 0
fi

# ---------------------------------------------------------------------------
# Compile native adapters against the Rust C ABI. Cargo links the Rust crates
# into the GPUI executable, while the C harness uses a standalone archive.
# ---------------------------------------------------------------------------
BUILD_DIR="${BUILD_DIR:-$ROOT/build/real}"
OBJ_DIR="$BUILD_DIR/obj-$ARCH"
MODULE_CACHE="$BUILD_DIR/module-cache"
SWIFT_STATIC_LIB="$BUILD_DIR/libdeskmate_swift_backend.a"
STATIC_LIB="$BUILD_DIR/libdeskmate_macos_shim.a"
C_BIN="$BUILD_DIR/poc_verify_c"

DIST_LIBUSB_PREFIX="$MACOS_HOST/build/libusb-${ARCH}-macos${MIN_MACOS_VERSION}"
if [[ -z "${LIBUSB_PREFIX:-}" ]]; then
  if [[ -f "$DIST_LIBUSB_PREFIX/lib/libusb-1.0.0.dylib" ]]; then
    LIBUSB_PREFIX="$DIST_LIBUSB_PREFIX"
  else
    LIBUSB_PREFIX="$(brew --prefix libusb 2>/dev/null || { test -d /opt/homebrew && echo /opt/homebrew || echo /usr/local; })"
  fi
fi

DESKTOP_CORE_INC="$REPO/desktop-core/include"
RUST_TARGET="aarch64-apple-darwin"
if [[ "$ARCH" == "x86_64" ]]; then
  RUST_TARGET="x86_64-apple-darwin"
fi
CABI_DIR="$REPO/rust/crates/deskmate-cabi"
CABI_LIB="$MACOS_HOST/build/obj-$ARCH/cabi-target/$RUST_TARGET/release/libdeskmate_cabi.a"

mkdir -p "$BUILD_DIR" "$OBJ_DIR" "$MODULE_CACHE"

make -C "$MACOS_HOST" native-contract-lib ARCH="$ARCH" MIN_MACOS_VERSION="$MIN_MACOS_VERSION"

BRIDGE_INCLUDES=(
  -I"$CABI_DIR/cpp/include"
  -I"$CABI_DIR/include"
  -I"$MACOS_HOST/include"
  -I"$MACOS_HOST/Sources/include"
  -I"$MACOS_HOST/AudioDriver"
  -I"$LIBUSB_PREFIX/include"
)
BRIDGE_FLAGS=(
  -std=c++20 -Wall -Wextra -Wno-deprecated-enum-enum-conversion
  -O2 -arch "$ARCH" -mmacosx-version-min="$MIN_MACOS_VERSION" -isysroot "$SDK"
  "${BRIDGE_INCLUDES[@]}"
)

echo "==> [real] Compiling Bridge*.cpp"
BRIDGE_OBJS=()
for src in "$MACOS_HOST"/Sources/Bridge*.cpp; do
  obj="$OBJ_DIR/$(basename "${src%.cpp}").o"
  xcrun --sdk macosx clang++ "${BRIDGE_FLAGS[@]}" -c "$src" -o "$obj"
  BRIDGE_OBJS+=("$obj")
done

echo "==> [real] Compiling DMVirtualDisplay.m & DMVirtualHID.m"
OBJC_OBJS=()
for name in DMVirtualDisplay DMVirtualHID; do
  src="$MACOS_HOST/Sources/${name}.m"
  obj="$OBJ_DIR/${name}.o"
  CLANG_MODULE_CACHE_PATH="$MODULE_CACHE/clang" \
    xcrun --sdk macosx clang \
    -arch "$ARCH" -isysroot "$SDK" -mmacosx-version-min="$MIN_MACOS_VERSION" \
    -fobjc-arc -fmodules \
    -I"$MACOS_HOST/Sources/include" -I"$DESKTOP_CORE_INC" \
    -c "$src" -o "$obj"
  OBJC_OBJS+=("$obj")
done

SWIFT_BACKEND_FILES=("$MACOS_HOST"/Sources/*.swift)
SWIFT_BACKEND_FILES+=(
  "$ROOT/EmbeddedStubs.swift"
  "$ROOT/RealBackendJson.swift"
  "$ROOT/SwiftBackendShimReal.swift"
)

echo "==> [real] Compiling ${#SWIFT_BACKEND_FILES[@]} Swift backend files (-DDESKMATE_EMBEDDED_BACKEND)"
CLANG_MODULE_CACHE_PATH="$MODULE_CACHE/clang" \
SWIFT_MODULE_CACHE_PATH="$MODULE_CACHE/swift" \
xcrun --sdk macosx swiftc \
  -sdk "$SDK" \
  -target "$SWIFT_TARGET" \
  -swift-version 5 \
  -D DESKMATE_EMBEDDED_BACKEND \
  -module-name DeskMateMacShim \
  -module-cache-path "$MODULE_CACHE/swift" \
  -import-objc-header "$ROOT/real_bridging_header.h" \
  -Xcc -I"$MACOS_HOST/include" \
  -Xcc -I"$DESKTOP_CORE_INC" \
  -Xcc -I"$FFI_INCLUDE" \
  -parse-as-library \
  -emit-library \
  -static \
  -O \
  -o "$SWIFT_STATIC_LIB" \
  "${SWIFT_BACKEND_FILES[@]}"

echo "==> [real] Archiving into $STATIC_LIB (excluding libdeskmate_desktop_core.a and libdeskmate_cabi.a)"
libtool -static -o "$STATIC_LIB" \
  "$SWIFT_STATIC_LIB" \
  "${BRIDGE_OBJS[@]}" \
  "${OBJC_OBJS[@]}"

ls -lh "$STATIC_LIB"
echo "==> Exported @_cdecl symbols:"
nm -gU "$STATIC_LIB" | grep -E ' _?dm_host_' || true
FRAMEWORKS=(
  -framework Accelerate
  -framework AppKit
  -framework AudioToolbox
  -framework CoreAudio
  -framework CoreFoundation
  -framework CoreGraphics
  -framework CoreImage
  -framework CoreMedia
  -framework CoreVideo
  -framework IOKit
  -framework ScreenCaptureKit
  -framework VideoToolbox
  -framework ApplicationServices
  -framework ServiceManagement
  -framework UserNotifications
)

echo "==> [real] Rust link flags reference:"
echo "  LIBUSB_PREFIX=$LIBUSB_PREFIX"
echo "  STATIC_LIB=$STATIC_LIB"
echo "  FRAMEWORKS: Accelerate AppKit AudioToolbox CoreAudio CoreFoundation CoreGraphics CoreImage CoreMedia CoreVideo IOKit ScreenCaptureKit VideoToolbox ApplicationServices ServiceManagement UserNotifications"
echo "  LIBS: -lc++ -lusb-1.0 -L$LIBUSB_PREFIX/lib -L$SWIFT_LIB_TOOLCHAIN -L/usr/lib/swift -Wl,-rpath,/usr/lib/swift -Wl,-rpath,$LIBUSB_PREFIX/lib"

echo "==> [real] Linking C verification harness and checking ABI version ($C_BIN)"
xcrun --sdk macosx clang \
  -std=c11 \
  -arch "$ARCH" \
  -mmacosx-version-min="$MIN_MACOS_VERSION" \
  -isysroot "$SDK" \
  -I"$FFI_INCLUDE" \
  "$ROOT/poc_verify.c" \
  "${POC_EXTRA_INPUTS[@]+"${POC_EXTRA_INPUTS[@]}"}" \
  "${FRAMEWORKS[@]}" \
  -lc++ \
  -L"$LIBUSB_PREFIX/lib" -lusb-1.0 \
  -L"$SWIFT_LIB_TOOLCHAIN" \
  -L/usr/lib/swift \
  -Wl,-rpath,/usr/lib/swift \
  -Wl,-rpath,"$LIBUSB_PREFIX/lib" \
  -Wl,-force_load,"$STATIC_LIB" \
  "$CABI_LIB" \
  -o "$C_BIN"

# The full harness creates a real host and applies a system display layout.
# Packaging runs only the ABI check before any host is created.
"$C_BIN" --abi-only
echo "==> [real] Done."
