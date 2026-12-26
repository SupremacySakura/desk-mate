#!/usr/bin/env bash
# Builds an installable debug or release-signed APK without Gradle.
#
# Gradle would normally drive AGP, which needs network access to Maven for AGP
# and the AndroidX plugins. This script instead uses the SDK build-tools
# (aapt2/d8/zipalign/apksigner) and the NDK's clang directly, so a machine with
# only an installed SDK + NDK can produce a signed APK offline.
#
# Usage:
#   # Default debug APK (CI compatible):
#   ANDROID_HOME=~/Library/Android/sdk NDK=~/Library/Android/sdk/ndk/27.2.12479018 \
#     bash apps/android-client/package_apk.sh
#
#   # Release-signed APK (reads macOS Keychain automatically when unset):
#   SIGN_MODE=release bash apps/android-client/package_apk.sh
#
# Works on macOS and Linux hosts (GitHub Actions ubuntu-latest included): the
# NDK prebuilt toolchain directory is picked from `uname -s`, and the JDK comes
# from `JAVA_HOME`, `javac` on PATH, or Android Studio's bundled JBR.
set -euo pipefail

ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
REPO="$(cd "$ROOT/../.." && pwd)"

# ANDROID_SDK_ROOT / ANDROID_HOME both point at the SDK; fall back to the
# per-platform default install location.
ANDROID_HOME="${ANDROID_SDK_ROOT:-${ANDROID_HOME:-$HOME/Library/Android/sdk}}"
# Fail early with an actionable message: without this the probing below yields
# empty paths and the dependency check reports a misleading "missing build
# dependency: /aapt2".
if [[ ! -d "$ANDROID_HOME" ]]; then
  echo "Android SDK directory not found: $ANDROID_HOME" >&2
  echo "set ANDROID_SDK_ROOT or ANDROID_HOME to an installed Android SDK" >&2
  exit 1
fi
BUILD_TOOLS="${BUILD_TOOLS:-$(ls -d "$ANDROID_HOME"/build-tools/* 2>/dev/null | sort -V | tail -1)}"
PLATFORM_JAR="${PLATFORM_JAR:-$(ls -d "$ANDROID_HOME"/platforms/*/android.jar 2>/dev/null | sort -V | tail -1)}"
NDK="${NDK:-$(ls -d "$ANDROID_HOME"/ndk/* 2>/dev/null | sort -V | tail -1)}"

# The NDK ships one prebuilt host toolchain per directory name; pick the one
# matching this machine instead of hardcoding the macOS layout.
case "$(uname -s)" in
  Darwin) NDK_HOST_TAG="darwin-x86_64" ;;
  Linux)  NDK_HOST_TAG="linux-x86_64" ;;
  *)
    echo "unsupported host OS for the NDK prebuilt toolchain: $(uname -s)" >&2
    echo "supported hosts: macOS (darwin-x86_64), Linux (linux-x86_64)" >&2
    exit 1
    ;;
esac
TOOLCHAIN="$NDK/toolchains/llvm/prebuilt/$NDK_HOST_TAG"
CXX="$TOOLCHAIN/bin/clang++"

# d8/apksigner are JVM launchers, so a JDK is required. Prefer an explicit
# JAVA_HOME, then Android Studio's bundled JBR on macOS, then whatever javac
# is already on PATH (GitHub Actions images and most Linux distros).
#
# `/usr/bin/javac` on macOS is a stub that only prints "Unable to locate a Java
# Runtime", so a candidate is accepted only when javac actually reports a
# version.
jdk_usable() {
  [[ -n "${1:-}" && -x "$1/bin/javac" ]] && "$1/bin/javac" -version >/dev/null 2>&1
}

# Resolves a symlink chain without `readlink -f`, which BSD readlink (macOS
# before 12) does not support.
resolve_path() {
  local target="$1"
  local depth=0
  while [[ -L "$target" && $depth -lt 32 ]]; do
    local link
    link="$(readlink "$target")"
    case "$link" in
      /*) target="$link" ;;
      *)  target="$(dirname "$target")/$link" ;;
    esac
    depth=$((depth + 1))
  done
  printf '%s\n' "$target"
}

if ! jdk_usable "${JAVA_HOME:-}"; then
  JAVA_HOME=""
  for candidate in "/Applications/Android Studio.app/Contents/jbr/Contents/Home" \
                   "$(/usr/libexec/java_home 2>/dev/null || true)"; do
    if jdk_usable "$candidate"; then
      JAVA_HOME="$candidate"
      break
    fi
  done
fi
if [[ -z "$JAVA_HOME" ]]; then
  JAVAC_ON_PATH="$(command -v javac || true)"
  # Resolve symlinked /usr/bin shims before deriving JAVA_HOME from them.
  JAVAC_REAL="$(resolve_path "$JAVAC_ON_PATH")"
  CANDIDATE_HOME="$(cd "$(dirname "$JAVAC_REAL")/.." 2>/dev/null && pwd || true)"
  if jdk_usable "$CANDIDATE_HOME"; then
    JAVA_HOME="$CANDIDATE_HOME"
  fi
fi
if [[ -z "$JAVA_HOME" ]]; then
  echo "missing a working JDK: set JAVA_HOME to a JDK that provides javac" >&2
  echo "(Android Studio's bundled JBR, or a Temurin/OpenJDK install, both work)" >&2
  exit 1
fi
export JAVA_HOME
# d8/apksigner are JVM launchers that need java on PATH.
export PATH="$JAVA_HOME/bin:$PATH"

# core/src/lifecycle.cpp needs 128-bit intermediate values; they are computed
# with portable 64-bit limbs, so 32-bit ARM would still work, but only 64-bit
# ABIs are packaged.
ABIS="${ABIS:-arm64-v8a x86_64}"
API="${API:-26}"
VERSION_NAME="${VERSION_NAME:-2.4.0}"
VERSION_CODE="${VERSION_CODE:-29}"
SIGN_MODE="${SIGN_MODE:-}"
if [[ -z "$SIGN_MODE" ]]; then
  if [[ -n "${RELEASE_KEYSTORE:-}" ]]; then
    SIGN_MODE="release"
  else
    SIGN_MODE="debug"
  fi
fi
case "$SIGN_MODE" in
  debug|release) ;;
  *)
    echo "unsupported SIGN_MODE: $SIGN_MODE (expected debug or release)" >&2
    exit 1
    ;;
esac
OUT="$ROOT/app/build/outputs/apk/$SIGN_MODE"
WORK="$ROOT/app/build/manual"

for required in "$BUILD_TOOLS/aapt2" "$BUILD_TOOLS/d8" "$BUILD_TOOLS/zipalign" \
                "$BUILD_TOOLS/apksigner" "$PLATFORM_JAR" "$CXX"; do
  if [[ ! -e "$required" ]]; then
    echo "missing build dependency: $required" >&2
    echo "set ANDROID_SDK_ROOT / ANDROID_HOME / NDK / PLATFORM_JAR / BUILD_TOOLS or install the SDK NDK" >&2
    exit 1
  fi
done

abi_target() {
  case "$1" in
    arm64-v8a)   echo aarch64-linux-android ;;
    armeabi-v7a) echo armv7a-linux-androideabi ;;
    x86_64)      echo x86_64-linux-android ;;
    *) echo "unsupported ABI: $1" >&2; return 1 ;;
  esac
}

rm -rf "$WORK"
mkdir -p "$WORK/res" "$WORK/classes" "$WORK/dex" "$WORK/apk" "$OUT"

echo "==> aapt2 compile"
"$BUILD_TOOLS/aapt2" compile --dir "$ROOT/app/src/main/res" -o "$WORK/res.zip"

echo "==> aapt2 link"
# AGP supplies the package attribute; aapt2 link needs it on the manifest.
sed 's|<manifest xmlns:android="http://schemas.android.com/apk/res/android">|&|' \
  "$ROOT/app/src/main/AndroidManifest.xml" \
  | sed 's|<manifest |<manifest package="dev.deskmate.client" |' \
  > "$WORK/AndroidManifest.xml"
"$BUILD_TOOLS/aapt2" link \
  -o "$WORK/base.apk" \
  --manifest "$WORK/AndroidManifest.xml" \
  -I "$PLATFORM_JAR" \
  --java "$WORK/gen" \
  --min-sdk-version "$API" \
  --target-sdk-version 35 \
  --version-code "$VERSION_CODE" --version-name "$VERSION_NAME" \
  "$WORK/res.zip"

echo "==> javac"
JAVA_FILES=()
while IFS= read -r -d '' file; do
  JAVA_FILES+=("$file")
done < <(find "$WORK/gen" "$ROOT/app/src/main/java" -name '*.java' -print0)
"$JAVA_HOME/bin/javac" -source 17 -target 17 -Xlint:-options \
  -classpath "$PLATFORM_JAR" \
  -d "$WORK/classes" \
  "${JAVA_FILES[@]}"

echo "==> d8"
CLASS_FILES=()
while IFS= read -r -d '' file; do
  CLASS_FILES+=("$file")
done < <(find "$WORK/classes" -name '*.class' -print0)
"$BUILD_TOOLS/d8" --min-api "$API" --output "$WORK/dex" "${CLASS_FILES[@]}"

CORE="$REPO/core/src"
COMMON="$REPO/apps/common/src"
CPP="$ROOT/app/src/main/cpp"
SOURCES=()
for source in "$CORE"/*.cpp "$COMMON"/*.cpp "$CPP"/*.cpp; do
  case "$source" in
    *_test.cpp) continue ;;
  esac
  SOURCES+=("$source")
done
for ABI in $ABIS; do
  TARGET="$(abi_target "$ABI")"
  echo "==> native ($ABI)"
  mkdir -p "$WORK/lib/$ABI"
  "$CXX" --target="$TARGET$API" -std=c++20 -O3 -fPIC -shared -fexceptions \
    -DANDROID \
    -I"$REPO/core/include" -I"$REPO/apps/common/include" -I"$CPP" \
    "${SOURCES[@]}" \
    -laaudio -landroid -llog -lmediandk -lEGL -lGLESv2 \
    -Wl,--no-undefined \
    -Wl,-z,max-page-size=16384 \
    -static-libstdc++ \
    -o "$WORK/lib/$ABI/libdeskmate_client.so"
  "$TOOLCHAIN/bin/llvm-strip" --strip-unneeded "$WORK/lib/$ABI/libdeskmate_client.so"
done

echo "==> package"
cp "$WORK/base.apk" "$WORK/unsigned.apk"
cd "$WORK"
zip -q -j unsigned.apk dex/classes.dex
zip -q -r unsigned.apk lib
cd - >/dev/null

"$BUILD_TOOLS/zipalign" -P 16 -f 4 "$WORK/unsigned.apk" "$WORK/aligned.apk"

DIST_ANDROID="$REPO/dist/android"
mkdir -p "$DIST_ANDROID"

sha256_file() {
  local target="$1"
  if command -v shasum >/dev/null 2>&1; then
    shasum -a 256 "$target" | awk '{print $1}'
  else
    sha256sum "$target" | awk '{print $1}'
  fi
}

if [[ "$SIGN_MODE" == "release" ]]; then
  KEYSTORE="${RELEASE_KEYSTORE:-$HOME/deskmate-signing/android/deskmate-android-release.jks}"
  KEY_ALIAS="${RELEASE_KEY_ALIAS:-deskmate-release}"
  KEYCHAIN_SERVICE="dev.deskmate.android.release-keystore"
  if [[ ! -f "$KEYSTORE" ]]; then
    echo "release keystore not found: $KEYSTORE" >&2
    exit 1
  fi

  KS_PASS="${RELEASE_KEYSTORE_PASS:-}"
  if [[ -z "$KS_PASS" && "$(uname -s)" == "Darwin" ]] && command -v security >/dev/null 2>&1; then
    KS_PASS="$(security find-generic-password -s "$KEYCHAIN_SERVICE" -a "$KEY_ALIAS" -w 2>/dev/null || true)"
  fi
  if [[ -z "$KS_PASS" ]]; then
    echo "missing release keystore password: set RELEASE_KEYSTORE_PASS or store it in macOS Keychain ($KEYCHAIN_SERVICE / $KEY_ALIAS)" >&2
    exit 1
  fi
  KEY_PASS="${RELEASE_KEY_PASS:-$KS_PASS}"

  FINAL_APK="$OUT/app-release.apk"
  echo "==> apksigner (release)"
  APKSIGNER_KS_PASS="$KS_PASS" APKSIGNER_KEY_PASS="$KEY_PASS" \
    "$BUILD_TOOLS/apksigner" sign \
    --ks "$KEYSTORE" \
    --ks-pass env:APKSIGNER_KS_PASS \
    --key-pass env:APKSIGNER_KEY_PASS \
    --ks-key-alias "$KEY_ALIAS" \
    --out "$FINAL_APK" "$WORK/aligned.apk"
  unset APKSIGNER_KS_PASS APKSIGNER_KEY_PASS KS_PASS KEY_PASS

  echo "==> apksigner verify"
  CERT_OUT="$("$BUILD_TOOLS/apksigner" verify --print-certs "$FINAL_APK")"
  printf '%s\n' "$CERT_OUT"
  ACTUAL_SHA256="$(printf '%s\n' "$CERT_OUT" \
    | sed -n 's/.*SHA-256 digest: *\([0-9a-fA-F:]*\).*/\1/p' \
    | head -1 | tr -d ':' | tr 'A-F' 'a-f')"
  if [[ -n "${EXPECTED_CERT_SHA256:-}" ]]; then
    WANT_SHA256="$(printf '%s' "$EXPECTED_CERT_SHA256" | tr -d ':' | tr -d '[:space:]' | tr 'A-F' 'a-f')"
    if [[ -z "$ACTUAL_SHA256" || "$ACTUAL_SHA256" != "$WANT_SHA256" ]]; then
      echo "release certificate SHA-256 mismatch: expected $WANT_SHA256, got ${ACTUAL_SHA256:-<empty>}" >&2
      exit 1
    fi
    echo "Verified certificate SHA-256 matches EXPECTED_CERT_SHA256."
  fi

  DIST_APK_NAME="DeskMate-v${VERSION_NAME}-android.apk"
  DIST_APK="$DIST_ANDROID/$DIST_APK_NAME"
  DIST_SHA="$DIST_APK.sha256"
  cp -f "$FINAL_APK" "$DIST_APK"
  APK_SHA256="$(sha256_file "$DIST_APK")"
  printf '%s  %s\n' "$APK_SHA256" "$DIST_APK_NAME" > "$DIST_SHA"

  echo
  echo "APK: $FINAL_APK"
  echo "Dist APK: $DIST_APK"
  echo "SHA-256: $DIST_SHA ($APK_SHA256)"
  "$BUILD_TOOLS/aapt2" dump badging "$FINAL_APK" | head -3
else
  # Keep the key outside WORK: WORK is wiped every run, and a fresh key would
  # make the new APK fail to install over a previously installed build.
  KEYSTORE="$ROOT/app/build/debug.keystore"
  if [[ ! -f "$KEYSTORE" ]]; then
    "$JAVA_HOME/bin/keytool" -genkeypair -keystore "$KEYSTORE" \
      -storepass android -keypass android -alias androiddebugkey \
      -keyalg RSA -keysize 2048 -validity 10000 \
      -dname "CN=Android Debug,O=Android,C=US" >/dev/null 2>&1
  fi

  FINAL_APK="$OUT/app-debug.apk"
  "$BUILD_TOOLS/apksigner" sign --ks "$KEYSTORE" --ks-pass pass:android \
    --key-pass pass:android --ks-key-alias androiddebugkey \
    --out "$FINAL_APK" "$WORK/aligned.apk"

  DIST_APK="$DIST_ANDROID/DeskMate-v${VERSION_NAME}-android-debug.apk"
  cp -f "$FINAL_APK" "$DIST_APK"

  echo
  echo "APK: $FINAL_APK"
  echo "Dist APK: $DIST_APK"
  "$BUILD_TOOLS/aapt2" dump badging "$FINAL_APK" | head -3
fi
