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

if [[ -n "$LIBUSB_LINKED_PATH" && "$LIBUSB_LINKED_PATH" != "@executable_path/../Frameworks/libusb-1.0.0.dylib" ]]; then
  install_name_tool -change "$LIBUSB_LINKED_PATH" "@executable_path/../Frameworks/libusb-1.0.0.dylib" "$BIN"
fi

if ! otool -l "$BIN" | grep -F "@executable_path/../Frameworks" >/dev/null; then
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

USB_NET_HELPER="$APP_PATH/Contents/Library/Helpers/DeskMateUsbNetHelper"
if [[ -f "$USB_NET_HELPER" ]]; then
  HELPER_ARCHS="$(lipo -archs "$USB_NET_HELPER")"
  for arch in $BIN_ARCHS; do
    if [[ ! " $HELPER_ARCHS " =~ (^|[[:space:]])$arch([[:space:]]|$) ]]; then
      echo "error: architecture mismatch: $USB_NET_HELPER ($HELPER_ARCHS) missing $arch" >&2
      exit 1
    fi
  done
  HELPER_LIBUSB="$(otool -L "$USB_NET_HELPER" | awk '/libusb-1\.0.*\.dylib/{print $1; exit}')"
  if [[ -n "$HELPER_LIBUSB" && "$HELPER_LIBUSB" != "@rpath/libusb-1.0.0.dylib" ]]; then
    install_name_tool -change "$HELPER_LIBUSB" "@rpath/libusb-1.0.0.dylib" "$USB_NET_HELPER"
  fi
  if ! otool -l "$USB_NET_HELPER" | grep -F "@loader_path" >/dev/null; then
    install_name_tool -add_rpath "@loader_path" "$USB_NET_HELPER"
  fi
  if ! otool -l "$USB_NET_HELPER" | grep -F "@executable_path/../../Frameworks" >/dev/null; then
    install_name_tool -add_rpath "@executable_path/../../Frameworks" "$USB_NET_HELPER"
  fi
  install_name_tool -delete_rpath "$LIBUSB_PREFIX/lib" "$USB_NET_HELPER" 2>/dev/null || true
  install_name_tool -delete_rpath "/opt/homebrew/lib" "$USB_NET_HELPER" 2>/dev/null || true
  install_name_tool -delete_rpath "/usr/local/lib" "$USB_NET_HELPER" 2>/dev/null || true
  if otool -L "$USB_NET_HELPER" | grep -E '/opt/homebrew|/usr/local' >/dev/null; then
    echo "error: DeskMateUsbNetHelper still references non-system dylibs:" >&2
    otool -L "$USB_NET_HELPER" >&2
    exit 1
  fi
  if otool -l "$USB_NET_HELPER" | grep -A2 LC_RPATH | grep -E '/opt/homebrew|/usr/local' >/dev/null; then
    echo "error: DeskMateUsbNetHelper still has non-system rpaths:" >&2
    otool -l "$USB_NET_HELPER" | grep -A2 LC_RPATH >&2
    exit 1
  fi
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
if [[ -f "$USB_NET_HELPER" ]]; then
  verify_minos "$USB_NET_HELPER" "$MIN_MACOS_VERSION"
fi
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
if [[ -f "$USB_NET_HELPER" ]]; then
  codesign --force --sign "$SIGN_ID" "$USB_NET_HELPER"
fi
codesign --force --deep --sign "$SIGN_ID" "$APP_PATH"
codesign --verify --deep --strict "$APP_PATH"

SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
MACOS_HOST_ROOT="$(cd "$SCRIPT_DIR/.." && pwd)"
BG_PNG="$MACOS_HOST_ROOT/Resources/dmg-background.png"
VOL_ICNS="$MACOS_HOST_ROOT/Resources/AppIcon.icns"
DSSTORE_WRITER="$SCRIPT_DIR/write_dmg_dsstore.py"
APP_BASENAME="$(basename "$APP_PATH")"

STAGE_DIR="$(mktemp -d)"
MOUNT_DIR="$(cd "$(mktemp -d)" && pwd -P)"
TMP_RW_DIR="$(mktemp -d)"
TMP_RW_DMG="$TMP_RW_DIR/deskmate-rw.dmg"

cleanup() {
  if mount | grep -Fq " on $MOUNT_DIR "; then
    hdiutil detach "$MOUNT_DIR" -force -quiet >/dev/null 2>&1 || true
  fi
  rm -rf "$STAGE_DIR" "$MOUNT_DIR" "$TMP_RW_DIR"
}
trap cleanup EXIT

cp -R "$APP_PATH" "$STAGE_DIR/$APP_BASENAME"
ln -s /Applications "$STAGE_DIR/Applications"

cat > "$STAGE_DIR/首次打开说明.txt" <<'EOF'
桌伴副屏 DeskMate — 首次安装与打开说明
========================================

1. 安装应用
   将「桌伴副屏.app」拖入「Applications（应用程序）」文件夹即可完成安装
   （安装包已内置 libusb，无需安装 Xcode）。

2. 首次打开若遇到「已损坏 / 无法验证开发者」提示
   由于应用使用本地签名、未经 Apple 付费公证，macOS Gatekeeper 会拦截首次运行。
   拖入「应用程序」后，打开「终端（Terminal）」执行一次以下命令即可解除隔离：

     xattr -dr com.apple.quarantine "/Applications/桌伴副屏.app"

   也可以在「应用程序」中按住 Control 键点击「桌伴副屏.app」→ 选择「打开」，
   或在「系统设置 → 隐私与安全性」底部点击「仍要打开」。

3. Homebrew 一键安装（免隔离弹窗）
   如果你使用 Homebrew，可直接在终端执行：

     brew install --cask --no-quarantine SupremacySakura/tap/deskmate

4. 权限说明
   - 屏幕录制与系统音频录制：必需，用于采集扩展屏画面与系统音频。
   - 辅助功能：仅反向触控 / 键盘注入时需要，不授权仍可正常接收画面。

更多文档与常见问题：https://supremacysakura.github.io/desk-mate/docs/guides/macos/
EOF

if [[ -f "$BG_PNG" ]]; then
  mkdir -p "$STAGE_DIR/.background"
  cp -f "$BG_PNG" "$STAGE_DIR/.background/background.png"
fi

if [[ -f "$VOL_ICNS" ]]; then
  cp -f "$VOL_ICNS" "$STAGE_DIR/.VolumeIcon.icns"
fi

mkdir -p "$(dirname "$OUT_DMG")"
rm -f "$OUT_DMG"

create_styled_dmg() {
  local setfile_bin=""
  setfile_bin="$(command -v SetFile 2>/dev/null || xcrun -f SetFile 2>/dev/null || true)"

  hdiutil create -volname "$VOL_NAME" -srcfolder "$STAGE_DIR" -ov -format UDRW -fs HFS+ "$TMP_RW_DMG" >/dev/null || return 1
  hdiutil attach -readwrite -noverify -noautoopen -mountpoint "$MOUNT_DIR" "$TMP_RW_DMG" >/dev/null || return 1

  if [[ -d "$MOUNT_DIR/.background" ]]; then
    chflags hidden "$MOUNT_DIR/.background" 2>/dev/null || true
    [[ -n "$setfile_bin" ]] && "$setfile_bin" -a V "$MOUNT_DIR/.background" 2>/dev/null || true
  fi
  if [[ -f "$MOUNT_DIR/.VolumeIcon.icns" ]]; then
    chflags hidden "$MOUNT_DIR/.VolumeIcon.icns" 2>/dev/null || true
    [[ -n "$setfile_bin" ]] && "$setfile_bin" -a V "$MOUNT_DIR/.VolumeIcon.icns" 2>/dev/null || true
    [[ -n "$setfile_bin" ]] && "$setfile_bin" -a C "$MOUNT_DIR" 2>/dev/null || true
  fi

  if [[ -f "$DSSTORE_WRITER" && -f "$MOUNT_DIR/.background/background.png" ]]; then
    python3 "$DSSTORE_WRITER" \
      --mount "$MOUNT_DIR" \
      --volname "$VOL_NAME" \
      --bg ".background/background.png" \
      --bounds "{{200, 240}, {660, 420}}" \
      --icon-size 80 \
      --app-name "$APP_BASENAME" \
      --guide-name "首次打开说明.txt" \
      --alias-mount "/Volumes/$VOL_NAME" || return 1
  fi

  sync
  if ! hdiutil detach "$MOUNT_DIR" -quiet >/dev/null; then
    hdiutil detach "$MOUNT_DIR" -force -quiet >/dev/null || return 1
  fi
  hdiutil convert "$TMP_RW_DMG" -format UDZO -imagekey zlib-level=9 -o "$OUT_DMG" >/dev/null || return 1
  [[ -f "$OUT_DMG" ]] || return 1
}

if ! create_styled_dmg; then
  echo "warn: styled DMG layout failed; falling back to plain UDZO DMG" >&2
  if mount | grep -Fq " on $MOUNT_DIR "; then
    hdiutil detach "$MOUNT_DIR" -force -quiet >/dev/null 2>&1 || true
  fi
  rm -f "$TMP_RW_DMG" "$OUT_DMG"
  hdiutil create -volname "$VOL_NAME" -srcfolder "$STAGE_DIR" -ov -format UDZO "$OUT_DMG" >/dev/null
fi

if [[ -n "$OUT_ZIP" ]]; then
  mkdir -p "$(dirname "$OUT_ZIP")"
  rm -f "$OUT_ZIP"
  ditto -c -k --sequesterRsrc --keepParent "$APP_PATH" "$OUT_ZIP"
  echo "Created updater ZIP: $OUT_ZIP"
fi

echo "Created self-contained DMG: $OUT_DMG"
otool -L "$BIN" | grep -E 'libusb|Frameworks' || true
