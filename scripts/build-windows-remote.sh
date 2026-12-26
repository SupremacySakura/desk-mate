#!/usr/bin/env bash
# Builds dist/windows/DeskMateHost.exe and dist/windows/drivers/wdi-bind.exe
# on the LAN Windows machine over SSH.
#
# The Windows host is a dedicated build box that only needs SSH + the portable
# llvm-mingw toolchain; see docs/windows-remote-build.md for the environment
# contract and troubleshooting.
#
# Usage:
#   bash scripts/build-windows-remote.sh                    # build + fetch + package (+ setup.exe if ISCC.exe available)
#   bash scripts/build-windows-remote.sh --verify           # also run the smoke check
#   bash scripts/build-windows-remote.sh --skip-installer   # skip Inno Setup installer build
#
# Overridable via environment:
#   DM_WIN_HOST       Administrator@192.168.43.4
#   DM_WIN_TOOLCHAIN  C:\dm\llvm-mingw-20261117-ucrt-x86_64
#   DM_WIN_LIBUSB     C:\dm\libusb-1.0.30
#   DM_WIN_LIBWDI     C:\dm\libwdi-1.5.1
#   DM_WIN_WORKDIR    C:\dm\buildwork
#   DM_WIN_SRC        C:\dm\src
#   DM_WIN_UPLOAD     C:\Users\Administrator\dm-src.zip
#   DM_WIN_ISCC       Optional explicit path to Inno Setup 6 ISCC.exe
set -euo pipefail

REPO="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
DIST="$REPO/dist/windows"

HOST="${DM_WIN_HOST:-Administrator@192.168.43.4}"
TOOLCHAIN="${DM_WIN_TOOLCHAIN:-C:\\dm\\llvm-mingw-20261117-ucrt-x86_64}"
LIBUSB="${DM_WIN_LIBUSB:-C:\\dm\\libusb-1.0.30}"
LIBWDI="${DM_WIN_LIBWDI:-C:\\dm\\libwdi-1.5.1}"
WORKDIR="${DM_WIN_WORKDIR:-C:\\dm\\buildwork}"
SRC="${DM_WIN_SRC:-C:\\dm\\src}"
SRC_SCP="${SRC//\\//}"
UPLOAD="${DM_WIN_UPLOAD:-C:\\Users\\Administrator\\dm-src.zip}"

SSH_OPTS=(-o StrictHostKeyChecking=accept-new -o BatchMode=yes -o ConnectTimeout=10)
SSH_KEY="${DM_WIN_SSH_KEY:-}"
if [[ -z "$SSH_KEY" && -f "$HOME/.ssh/windows_ed25519" ]]; then
  SSH_KEY="$HOME/.ssh/windows_ed25519"
fi
if [[ -n "$SSH_KEY" ]]; then
  SSH_OPTS+=(-i "$SSH_KEY" -o IdentitiesOnly=yes)
fi
ARCHIVE_DIR="$(mktemp -d)"
ARCHIVE="$ARCHIVE_DIR/dm-src.zip"
trap 'rm -rf "$ARCHIVE_DIR"' EXIT

# Quote a string as a PowerShell single-quoted literal ('...').
ps_sq() {
  local val="$1"
  val="${val//\'/\'\'}"
  printf "'%s'" "$val"
}

# Run a PowerShell script on $HOST via UTF-16LE Base64 -EncodedCommand.
# Immune to outer shell quoting and premature $var expansion regardless of
# whether OpenSSH DefaultShell is cmd.exe, powershell.exe, or pwsh.exe.
run_remote_ps() {
  local script="${1:-}"
  if [[ -z "$script" ]]; then
    script="$(cat)"
  fi
  local preamble='[Console]::OutputEncoding = [System.Text.Encoding]::UTF8; $ProgressPreference = "SilentlyContinue"'
  local full_script="${preamble}"$'\n'"${script}"
  local b64
  b64="$(printf '%s' "$full_script" | python3 -c 'import base64, sys; print(base64.b64encode(sys.stdin.buffer.read().decode("utf-8").encode("utf-16le")).decode("ascii"))')"
  ssh "${SSH_OPTS[@]}" "$HOST" "powershell -NoProfile -OutputFormat Text -ExecutionPolicy Bypass -EncodedCommand $b64"
}

VERIFY=0
SKIP_INSTALLER=0
for arg in "$@"; do
  case "$arg" in
    --verify) VERIFY=1 ;;
    --skip-installer) SKIP_INSTALLER=1 ;;
    -h|--help)
      sed -n '2,23p' "${BASH_SOURCE[0]}" | sed 's/^# \{0,1\}//'
      exit 0
      ;;
    *)
      echo "unknown argument: $arg" >&2
      exit 2
      ;;
  esac
done

VERSION="$(sed -n 's/.*kWindowsHostVersion = "\([^"]*\)".*/\1/p' \
  "$REPO/apps/windows-host/include/deskmate/windows/updater.hpp" | head -1)"
if [[ -z "$VERSION" ]]; then
  echo "cannot read kWindowsHostVersion from updater.hpp" >&2
  exit 1
fi
echo "==> Windows host version: $VERSION"

echo "==> Staging bundled drivers (Parsec VDD + Zadig + libwdi source)"
bash "$REPO/scripts/fetch-windows-drivers.sh" "$DIST/drivers"

echo "==> Packaging sources"
rm -f "$ARCHIVE"
( cd "$REPO" && zip -q -r "$ARCHIVE" core desktop-core apps/common apps/windows-host CMakeLists.txt \
    -x '*/build/*' -x '*.o' -x 'desktop-core/target/*' )

echo "==> Uploading to $HOST"
UPLOAD_SCP="${UPLOAD//\\//}"
UPLOAD_DIR_WIN="${UPLOAD%\\*}"
LIBWDI_PARENT_WIN="${LIBWDI%\\*}"
LIBWDI_TAR_REMOTE_WIN="${UPLOAD_DIR_WIN}\\libwdi-1.5.1.tar.gz"
LIBWDI_TAR_REMOTE_SCP="${LIBWDI_TAR_REMOTE_WIN//\\//}"
scp "${SSH_OPTS[@]}" "$ARCHIVE" "$HOST:${UPLOAD_SCP}"

# Ensure libwdi-1.5.1 source tree is staged on the Windows build machine.
LIBWDI_TARBALL="$REPO/build/windows-drivers/libwdi-1.5.1.tar.gz"
LIBWDI_SHA256="a695e93db0977dfdc5c6a99a4ea91b22f9027547d0177b2a0f3075078643c929"
LIBWDI_URL="https://github.com/pbatard/libwdi/archive/refs/tags/v1.5.1.tar.gz"
if ! run_remote_ps "if (Test-Path -LiteralPath $(ps_sq "$LIBWDI\\libwdi\\libwdi.c")) { exit 0 } else { exit 1 }"; then
  mkdir -p "$(dirname "$LIBWDI_TARBALL")"
  if [[ -f "$LIBWDI_TARBALL" ]]; then
    if command -v shasum >/dev/null 2>&1; then
      actual_sha="$(shasum -a 256 "$LIBWDI_TARBALL" | awk '{print $1}')"
    else
      actual_sha="$(sha256sum "$LIBWDI_TARBALL" | awk '{print $1}')"
    fi
    if [[ "$actual_sha" != "$LIBWDI_SHA256" ]]; then
      echo "==> Cached libwdi-1.5.1.tar.gz checksum mismatch, re-downloading"
      rm -f "$LIBWDI_TARBALL"
    fi
  fi
  if [[ ! -f "$LIBWDI_TARBALL" ]]; then
    echo "==> Downloading libwdi-1.5.1.tar.gz"
    tmp_libwdi="${LIBWDI_TARBALL}.tmp.$$"
    curl -fsSL --retry 3 --retry-delay 2 -o "$tmp_libwdi" "$LIBWDI_URL"
    if command -v shasum >/dev/null 2>&1; then
      actual_sha="$(shasum -a 256 "$tmp_libwdi" | awk '{print $1}')"
    else
      actual_sha="$(sha256sum "$tmp_libwdi" | awk '{print $1}')"
    fi
    if [[ "$actual_sha" != "$LIBWDI_SHA256" ]]; then
      rm -f "$tmp_libwdi"
      echo "error: SHA-256 mismatch for libwdi-1.5.1.tar.gz (expected $LIBWDI_SHA256, got $actual_sha)" >&2
      exit 1
    fi
    mv "$tmp_libwdi" "$LIBWDI_TARBALL"
  fi
  echo "==> Uploading libwdi-1.5.1 source to $HOST"
  scp "${SSH_OPTS[@]}" "$LIBWDI_TARBALL" "$HOST:${LIBWDI_TAR_REMOTE_SCP}"
  run_remote_ps "\$parent = $(ps_sq "$LIBWDI_PARENT_WIN"); \$tarball = $(ps_sq "$LIBWDI_TAR_REMOTE_WIN")"$'\n''
New-Item -ItemType Directory -Force -Path $parent | Out-Null
& tar -xzf $tarball -C $parent
exit $LASTEXITCODE
'
fi

echo "==> Rebuilding on Windows (full clean, ~30-60s)"
run_remote_ps "\$src = $(ps_sq "$SRC"); \$upload = $(ps_sq "$UPLOAD"); \$toolchain = $(ps_sq "$TOOLCHAIN"); \$libusb = $(ps_sq "$LIBUSB"); \$workdir = $(ps_sq "$WORKDIR")"$'\n''
if (Test-Path -LiteralPath $src) {
  & cmd /c rmdir /s /q $src
  if ($LASTEXITCODE -ne 0) { exit $LASTEXITCODE }
}
New-Item -ItemType Directory -Force -Path $src | Out-Null
& tar -xf $upload -C $src
if ($LASTEXITCODE -ne 0) { exit $LASTEXITCODE }
$out = & powershell -NoProfile -OutputFormat Text -ExecutionPolicy Bypass -File "$src\apps\windows-host\build-portable.ps1" -ToolchainDir $toolchain -LibusbSource $libusb -WorkDir $workdir 2>&1
$rc = $LASTEXITCODE
$out | Select-Object -Last 14
exit $rc
'

echo "==> Building standalone LGPL-3.0 wdi-bind.exe on Windows"
run_remote_ps "\$src = $(ps_sq "$SRC"); \$toolchain = $(ps_sq "$TOOLCHAIN"); \$libwdi = $(ps_sq "$LIBWDI"); \$workdir = $(ps_sq "$WORKDIR")"$'\n''
$out = & powershell -NoProfile -OutputFormat Text -ExecutionPolicy Bypass -File "$src\apps\windows-host\tools\wdi-bind\build-wdi-bind.ps1" -ToolchainDir $toolchain -LibwdiSource $libwdi -OutputExe "$src\dist\windows\drivers\wdi-bind.exe" -WorkDir "$workdir\wdi-bind" 2>&1
$rc = $LASTEXITCODE
$out | Select-Object -Last 14
exit $rc
'

EXE_NAME="桌伴副屏.exe"

echo "==> Fetching $EXE_NAME and drivers/wdi-bind.exe"
mkdir -p "$DIST/drivers"
rm -f "$DIST/DeskMateHost.exe" "$DIST/DeskMateHost.exe.sha256"
scp "${SSH_OPTS[@]}" "$HOST:${SRC_SCP}/dist/windows/$EXE_NAME" "$DIST/$EXE_NAME"
scp "${SSH_OPTS[@]}" "$HOST:${SRC_SCP}/dist/windows/drivers/wdi-bind.exe" "$DIST/drivers/wdi-bind.exe"
chmod 755 "$DIST/$EXE_NAME" "$DIST/drivers/wdi-bind.exe"

cat > "$DIST/README.txt" <<EOF
桌伴副屏（DeskMate）Windows Host ${VERSION}
========================================

单文件 GUI 程序，静态链接，无需安装运行库或 VC++ 可再发行组件。
压缩包已内置 drivers\\ 驱动工具目录，首次使用无需再去外部单独下载。

快速开始
--------
1. 双击 桌伴副屏.exe 打开工作台窗口
2. 首次使用建议按需完成以下配置（可直接在工作台内一键触发）：
   - WinUSB 驱动一键绑定（内置 drivers\\wdi-bind.exe）：
     连接手机并允许 USB 配件授权后，若工作台提示「需要绑定 WinUSB 驱动」，
     点击「一键绑定 WinUSB」并确认管理员授权即可自动完成（仅作用于
     18D1:2D00..2D05 配件接口；高级手动兜底仍保留 drivers\\zadig-2.9.exe）
   - 虚拟扩展屏驱动（内置 drivers\\parsec-vdd-0.45.0.0-setup.exe）：
     安装 Parsec VDD 虚拟扩展屏驱动（微软 WHQL 签名，可自动创建独立副屏）
   - USB 端口冲突检测：
     若后台运行着 adb.exe / hdc.exe / 华为手机助手占用端口，工作台会自动
     指明进程名并提供「一键关闭」按钮
3. 手机/平板端打开 桌伴副屏，工作台自动握手并开启扩展屏与反向触控

常用参数
--------
  --width N --height N --fps N   期望分辨率与刷新率
  --codec hevc|h264              首选编码格式（默认 h264）
  --no-auto-match                按请求尺寸采集，而非显示器原生模式
  --list-monitors                列出可采集显示器后退出
  --headless                     不创建窗口
  --help                         打印用法

说明
----
- 程序会自动把处于 MTP/ADB/HDC 模式的兼容 Android / HarmonyOS 设备切换到
  AOA 配件模式（18d1:2d00..2d05）并持续扫描连接。
- 多台设备可同时连接，每台设备有独立的 Session、视频与输入队列。
- 视频分片固定 12 KiB 载荷，与 macOS Host / 移动端客户端线缆协议一致。
- 第三方驱动工具许可证与源码说明见 drivers\\THIRD_PARTY_LICENSES.txt。
EOF

echo "==> Repackaging zip + checksums"
( cd "$DIST" && rm -f "DeskMate-v${VERSION}-windows-x64.zip" \
  && python3 -c '
import os, sys, zipfile
out_zip, exe_name = sys.argv[1], sys.argv[2]
with zipfile.ZipFile(out_zip, "w", compression=zipfile.ZIP_DEFLATED, compresslevel=9) as zf:
    for item in [exe_name, "README.txt"]:
        zf.write(item, item)
    for root, _, files in os.walk("drivers"):
        for f in sorted(files):
            p = os.path.join(root, f)
            zf.write(p, p)
' "DeskMate-v${VERSION}-windows-x64.zip" "$EXE_NAME" \
  && shasum -a 256 "$EXE_NAME" > "$EXE_NAME.sha256" \
  && shasum -a 256 "DeskMate-v${VERSION}-windows-x64.zip" > "DeskMate-v${VERSION}-windows-x64.zip.sha256" )

cat "$DIST/$EXE_NAME.sha256" "$DIST/DeskMate-v${VERSION}-windows-x64.zip.sha256"

if [[ "$VERIFY" == "1" ]]; then
  # Run verify-win.ps1 before building the installer (and keep installer output
  # in a separate directory) so Get-ChildItem *.exe in dist\windows always picks
  # the 64-bit 桌伴副屏.exe rather than the 32-bit Inno Setup bootstrapper.
  echo "==> Verifying on Windows"
  VERIFY_OUT="$(run_remote_ps '& powershell -NoProfile -OutputFormat Text -ExecutionPolicy Bypass -File "C:\Users\Administrator\verify-win.ps1"; exit $LASTEXITCODE' | LC_ALL=C tr -d '\r')"
  printf '%s\n' "$VERIFY_OUT"
  if ! grep -qx 'pe_machine=0x8664' <<< "$VERIFY_OUT" || ! grep -qx 'launch=running_after_8s' <<< "$VERIFY_OUT"; then
    echo "error: verify-win.ps1 did not report pe_machine=0x8664 and launch=running_after_8s" >&2
    exit 1
  fi
fi

SETUP_NAME="DeskMate-v${VERSION}-windows-x64-setup.exe"
if [[ "$SKIP_INSTALLER" == "1" ]]; then
  echo "==> Skipping Inno Setup installer (--skip-installer)"
else
  ISCC_REMOTE=""
  if [[ -n "${DM_WIN_ISCC:-}" ]]; then
    ISCC_REMOTE="$(run_remote_ps "\$p = $(ps_sq "$DM_WIN_ISCC")"$'\n''if (Test-Path -LiteralPath $p) { Write-Output $p }' | LC_ALL=C tr -d '\r')"
  else
    ISCC_REMOTE="$(run_remote_ps '
$c = Get-Command ISCC.exe -ErrorAction SilentlyContinue
if ($c) {
  $c.Source
} else {
  foreach ($base in @(${env:ProgramFiles(x86)}, $env:ProgramFiles, $env:LOCALAPPDATA)) {
    if ($base) {
      $p = Join-Path $base "Inno Setup 6\ISCC.exe"
      if (Test-Path -LiteralPath $p) {
        $p
        break
      }
    }
  }
}
' | LC_ALL=C tr -d '\r')"
  fi

  if [[ -z "$ISCC_REMOTE" ]]; then
    echo "==> Inno Setup 6 (ISCC.exe) not found on $HOST; skipping $SETUP_NAME (continuing with .zip)"
  else
    echo "==> Staging README.txt & bundled drivers on $HOST for installer build"
    scp "${SSH_OPTS[@]}" "$DIST/README.txt" "$HOST:${SRC_SCP}/dist/windows/README.txt"
    scp "${SSH_OPTS[@]}" \
      "$DIST/drivers/parsec-vdd-0.45.0.0-setup.exe" \
      "$DIST/drivers/zadig-2.9.exe" \
      "$DIST/drivers/UsbDk_1.0.22_x64.msi" \
      "$DIST/drivers/GPL-3.0.txt" \
      "$DIST/drivers/THIRD_PARTY_LICENSES.txt" \
      "$HOST:${SRC_SCP}/dist/windows/drivers/"

    echo "==> Building Inno Setup installer on Windows ($ISCC_REMOTE)"
    run_remote_ps "\$src = $(ps_sq "$SRC"); \$version = $(ps_sq "$VERSION"); \$iscc = $(ps_sq "$ISCC_REMOTE")"$'\n''
$out = & powershell -NoProfile -OutputFormat Text -ExecutionPolicy Bypass -File "$src\apps\windows-host\installer\build-installer.ps1" -Version $version -SourceDir "$src\dist\windows" -OutputDir "$src\dist\installer" -IsccPath $iscc 2>&1
$rc = $LASTEXITCODE
$out | Select-Object -Last 14
exit $rc
'

    echo "==> Fetching $SETUP_NAME"
    scp "${SSH_OPTS[@]}" "$HOST:${SRC_SCP}/dist/installer/$SETUP_NAME" "$DIST/$SETUP_NAME"
    chmod 755 "$DIST/$SETUP_NAME"
    ( cd "$DIST" && shasum -a 256 "$SETUP_NAME" > "$SETUP_NAME.sha256" )
    cat "$DIST/$SETUP_NAME.sha256"
  fi
fi

echo "==> Done: $DIST/$EXE_NAME"
echo "    Remember to refresh dist/release/SHA256SUMS if you are preparing a release."
