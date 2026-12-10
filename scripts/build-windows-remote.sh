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

SSH_OPTS=(-o StrictHostKeyChecking=no -o BatchMode=yes)
ARCHIVE=/tmp/dm-src.zip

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
( cd "$REPO" && zip -q -r "$ARCHIVE" core apps/common apps/windows-host CMakeLists.txt \
    -x '*/build/*' -x '*.o' )

echo "==> Uploading to $HOST"
scp "${SSH_OPTS[@]}" "$ARCHIVE" "$HOST:C:/Users/Administrator/dm-src.zip"

# Ensure libwdi-1.5.1 source tree is staged on the Windows build machine.
LIBWDI_TARBALL="$REPO/build/windows-drivers/libwdi-1.5.1.tar.gz"
if ! ssh "${SSH_OPTS[@]}" "$HOST" "cmd /c \"if exist $LIBWDI\\libwdi\\libwdi.c (exit 0) else (exit 1)\""; then
  echo "==> Uploading libwdi-1.5.1 source to $HOST"
  scp "${SSH_OPTS[@]}" "$LIBWDI_TARBALL" "$HOST:C:/Users/Administrator/libwdi-1.5.1.tar.gz"
  ssh "${SSH_OPTS[@]}" "$HOST" \
    "cmd /c \"if not exist C:\\dm mkdir C:\\dm & tar -xzf C:\\Users\\Administrator\\libwdi-1.5.1.tar.gz -C C:\\dm\""
fi

echo "==> Rebuilding on Windows (full clean, ~30-60s)"
ssh "${SSH_OPTS[@]}" "$HOST" \
  "cmd /c \"rmdir /s /q $SRC 2>nul & mkdir $SRC & tar -xf $UPLOAD -C $SRC\" && powershell -NoProfile -ExecutionPolicy Bypass -Command \"\$out = & powershell -NoProfile -ExecutionPolicy Bypass -File '$SRC\\apps\\windows-host\\build-portable.ps1' -ToolchainDir '$TOOLCHAIN' -LibusbSource '$LIBUSB' -WorkDir '$WORKDIR' 2>&1; \$rc = \$LASTEXITCODE; \$out | Select-Object -Last 14; exit \$rc\""

echo "==> Building standalone LGPL-3.0 wdi-bind.exe on Windows"
ssh "${SSH_OPTS[@]}" "$HOST" \
  "powershell -NoProfile -ExecutionPolicy Bypass -Command \"\$out = & powershell -NoProfile -ExecutionPolicy Bypass -File '$SRC\\apps\\windows-host\\tools\\wdi-bind\\build-wdi-bind.ps1' -ToolchainDir '$TOOLCHAIN' -LibwdiSource '$LIBWDI' -OutputExe '$SRC\\dist\\windows\\drivers\\wdi-bind.exe' -WorkDir '$WORKDIR\\wdi-bind' 2>&1; \$rc = \$LASTEXITCODE; \$out | Select-Object -Last 14; exit \$rc\""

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

SETUP_NAME="DeskMate-v${VERSION}-windows-x64-setup.exe"
if [[ "$SKIP_INSTALLER" == "1" ]]; then
  echo "==> Skipping Inno Setup installer (--skip-installer)"
else
  ISCC_REMOTE=""
  if [[ -n "${DM_WIN_ISCC:-}" ]]; then
    ISCC_REMOTE="$(ssh "${SSH_OPTS[@]}" "$HOST" \
      "powershell -NoProfile -Command \"if (Test-Path '$DM_WIN_ISCC') { '$DM_WIN_ISCC' }\"" | tr -d '\r')"
  else
    ISCC_REMOTE="$(ssh "${SSH_OPTS[@]}" "$HOST" \
      'powershell -NoProfile -Command "$c = Get-Command ISCC.exe -ErrorAction SilentlyContinue; if ($c) { $c.Source } else { foreach ($p in @((Join-Path ${env:ProgramFiles(x86)} \"Inno Setup 6\ISCC.exe\"), (Join-Path $env:ProgramFiles \"Inno Setup 6\ISCC.exe\"), (Join-Path $env:LOCALAPPDATA \"Programs\Inno Setup 6\ISCC.exe\"))) { if ($p -and (Test-Path $p)) { $p; break } } }"' | tr -d '\r')"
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
    ssh "${SSH_OPTS[@]}" "$HOST" \
      "powershell -NoProfile -ExecutionPolicy Bypass -Command \"\$out = & powershell -NoProfile -ExecutionPolicy Bypass -File '$SRC\\apps\\windows-host\\installer\\build-installer.ps1' -Version '$VERSION' -SourceDir '$SRC\\dist\\windows' -OutputDir '$SRC\\dist\\windows' -IsccPath '$ISCC_REMOTE' 2>&1; \$rc = \$LASTEXITCODE; \$out | Select-Object -Last 14; exit \$rc\""

    echo "==> Fetching $SETUP_NAME"
    scp "${SSH_OPTS[@]}" "$HOST:${SRC_SCP}/dist/windows/$SETUP_NAME" "$DIST/$SETUP_NAME"
    chmod 755 "$DIST/$SETUP_NAME"
    ( cd "$DIST" && shasum -a 256 "$SETUP_NAME" > "$SETUP_NAME.sha256" )
    cat "$DIST/$SETUP_NAME.sha256"
  fi
fi

if [[ "$VERIFY" == "1" ]]; then
  echo "==> Verifying on Windows"
  ssh "${SSH_OPTS[@]}" "$HOST" \
    'powershell -NoProfile -ExecutionPolicy Bypass -File C:\Users\Administrator\verify-win.ps1'
fi

echo "==> Done: $DIST/$EXE_NAME"
echo "    Remember to refresh dist/release/SHA256SUMS if you are preparing a release."
