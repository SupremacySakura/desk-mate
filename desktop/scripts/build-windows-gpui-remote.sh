#!/usr/bin/env bash
# Builds and verifies the DeskMate GPUI desktop host (`deskmate-desktop.exe`)
# on the LAN Windows MSVC build machine over SSH.
#
# Development build with MSVC. For ZIP and Setup use scripts/build-windows-remote.sh.
#
# Usage:
#   bash desktop/scripts/build-windows-gpui-remote.sh                        # real backend + release build
#   bash desktop/scripts/build-windows-gpui-remote.sh --mode=lite            # lightweight Win32 shim
#   bash desktop/scripts/build-windows-gpui-remote.sh --skip-shim --smoke-test
#   bash desktop/scripts/build-windows-gpui-remote.sh --test --clippy --smoke-test --fetch
#
# Options:
#   --mode=real|lite   Backend mode (default: real -> HostController staticlib + real-backend feature)
#   --skip-shim        Sync only desktop/crates/ and reuse existing remote C++ static libraries
#   --debug            Build debug profile instead of release
#   --test             Run `cargo test` with the selected feature set before building
#   --clippy           Run `cargo clippy --all-targets -- -D warnings` before building
#   --smoke-test       Execute `--smoke-test` in interactive Session 2 via temporary schtasks
#   --fetch            Fetch built exe to dist/windows/DeskMate-GPUI-preview.exe
#   -h, --help         Show this help
#
# Overridable environment variables:
#   DM_WIN_HOST           Administrator@192.168.101.76
#   DM_WIN_SSH_KEY        ~/.ssh/windows_ed25519
#   DM_WIN_GPUI_SRC       C:\dm\poc-gpui-real
#   DM_WIN_GPUI_TARGET    C:\dm\buildwork\gpui-poc-target
#   DM_WIN_SHIM_REAL_DIR  C:\dm\buildwork\win-shim-real
#   DM_WIN_SHIM_LITE_DIR  C:\dm\buildwork\win-shim-lib
#   DM_WIN_LIBUSB_MSVC    C:\dm\deps\libusb-msvc
#   DM_WIN_UPLOAD         C:\dm\tmp\dm-gpui-real.zip
set -euo pipefail

REPO="$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd)"
DIST="$REPO/dist/windows"

HOST="${DM_WIN_HOST:-Administrator@192.168.101.76}"
REMOTE_SRC="${DM_WIN_GPUI_SRC:-C:\\dm\\poc-gpui-real}"
CARGO_TARGET="${DM_WIN_GPUI_TARGET:-C:\\dm\\buildwork\\gpui-poc-target}"
SHIM_REAL_DIR="${DM_WIN_SHIM_REAL_DIR:-C:\\dm\\buildwork\\win-shim-real}"
SHIM_LITE_DIR="${DM_WIN_SHIM_LITE_DIR:-C:\\dm\\buildwork\\win-shim-lib}"
LIBUSB_MSVC="${DM_WIN_LIBUSB_MSVC:-C:\\dm\\deps\\libusb-msvc}"
UPLOAD="${DM_WIN_UPLOAD:-C:\\dm\\tmp\\dm-gpui-real.zip}"

MODE="real"
SKIP_SHIM=0
PROFILE="release"
RUN_TEST=0
RUN_CLIPPY=0
RUN_SMOKE=0
DO_FETCH=0

for arg in "$@"; do
  case "$arg" in
    --mode=real) MODE="real" ;;
    --mode=lite) MODE="lite" ;;
    --mode=*)
      echo "error: invalid --mode value: ${arg#--mode=} (expected real or lite)" >&2
      exit 2
      ;;
    --skip-shim) SKIP_SHIM=1 ;;
    --debug) PROFILE="debug" ;;
    --release) PROFILE="release" ;;
    --test) RUN_TEST=1 ;;
    --clippy) RUN_CLIPPY=1 ;;
    --smoke-test) RUN_SMOKE=1 ;;
    --fetch) DO_FETCH=1 ;;
    -h|--help)
      sed -n '2,32p' "${BASH_SOURCE[0]}" | sed 's/^# \{0,1\}//'
      exit 0
      ;;
    *)
      echo "error: unknown argument: $arg" >&2
      exit 2
      ;;
  esac
done

SSH_OPTS=(
  -o StrictHostKeyChecking=accept-new
  -o BatchMode=yes
  -o ConnectTimeout=10
  -o IdentityAgent=none
  -o ServerAliveInterval=15
  -o ServerAliveCountMax=30
)
SSH_KEY="${DM_WIN_SSH_KEY:-}"
if [[ -z "$SSH_KEY" && -f "$HOME/.ssh/windows_ed25519" ]]; then
  SSH_KEY="$HOME/.ssh/windows_ed25519"
fi
if [[ -n "$SSH_KEY" ]]; then
  SSH_OPTS+=(-i "$SSH_KEY" -o IdentitiesOnly=yes)
fi

ps_sq() {
  local val="$1"
  val="${val//\'/\'\'}"
  printf "'%s'" "$val"
}

run_remote_ps() {
  local script="${1:-}"
  if [[ -z "$script" ]]; then
    script="$(cat)"
  fi
  local preamble='[Console]::OutputEncoding = [System.Text.Encoding]::UTF8; $ProgressPreference = "SilentlyContinue"'
  local full_script="${preamble}"$'\n'"${script}"
  local b64
  b64="$(printf '%s' "$full_script" | python3 -c 'import base64, sys; print(base64.b64encode(sys.stdin.buffer.read().decode("utf-8").encode("utf-16le")).decode("ascii"))')"
  ssh -n "${SSH_OPTS[@]}" "$HOST" "powershell -NoProfile -OutputFormat Text -ExecutionPolicy Bypass -EncodedCommand $b64"
}

if [[ "$MODE" == "real" ]]; then
  SHIM_DIR="$SHIM_REAL_DIR"
  CMAKE_REAL_FLAG="-DDESKMATE_WIN_SHIM_REAL_BACKEND=ON"
  CARGO_FEATURES="deskmate-desktop/real-backend"
  CARGO_TEST_FEATURES="deskmate-desktop/real-backend,deskmate-platform/real-backend"
else
  SHIM_DIR="$SHIM_LITE_DIR"
  CMAKE_REAL_FLAG="-DDESKMATE_WIN_SHIM_REAL_BACKEND=OFF"
  CARGO_FEATURES="deskmate-desktop/native-shim"
  CARGO_TEST_FEATURES="deskmate-desktop/native-shim,deskmate-platform/native-shim"
fi

ARCHIVE_DIR="$(mktemp -d)"
ARCHIVE="$ARCHIVE_DIR/dm-gpui-real.zip"
trap 'rm -rf "$ARCHIVE_DIR"' EXIT

if [[ "$SKIP_SHIM" == "1" ]]; then
  echo "==> Packaging desktop/crates/ only (--skip-shim, mode=$MODE)"
  ( cd "$REPO" && zip -q -r "$ARCHIVE" desktop/crates desktop/Cargo.toml desktop/Cargo.lock \
      -x '*/target/*' -x '*/build/*' )
else
  echo "==> Packaging full sources for Windows GPUI (mode=$MODE)"
  ( cd "$REPO" && zip -q -r "$ARCHIVE" \
      apps/windows-host desktop-core desktop rust shared/icons \
      -x 'desktop/target/*' -x 'desktop-core/target/*' -x 'rust/target/*' \
      -x '*/build/*' -x '*.o' -x '*.obj' -x '*.a' -x '*.lib' )
fi

UPLOAD_SCP="${UPLOAD//\\//}"
UPLOAD_DIR_WIN="${UPLOAD%\\*}"

echo "==> Uploading source archive to $HOST:$UPLOAD"
run_remote_ps "New-Item -ItemType Directory -Force -Path $(ps_sq "$UPLOAD_DIR_WIN") | Out-Null"
scp "${SSH_OPTS[@]}" "$ARCHIVE" "$HOST:${UPLOAD_SCP}"

echo "==> Extracting sources into $REMOTE_SRC"
run_remote_ps "\$src = $(ps_sq "$REMOTE_SRC"); \$upload = $(ps_sq "$UPLOAD"); \$skipShim = $SKIP_SHIM"$'\n''
if ($skipShim -eq 1) {
  if (-not (Test-Path -LiteralPath $src)) {
    throw "Remote source dir $src does not exist yet; run once without --skip-shim."
  }
  $cratesDir = Join-Path $src "desktop\crates"
  if (Test-Path -LiteralPath $cratesDir) {
    & cmd.exe /c rmdir /s /q $cratesDir
    if ($LASTEXITCODE -ne 0) { exit $LASTEXITCODE }
  }
} else {
  if (Test-Path -LiteralPath $src) {
    & cmd.exe /c rmdir /s /q $src
    if ($LASTEXITCODE -ne 0) { exit $LASTEXITCODE }
  }
  New-Item -ItemType Directory -Force -Path $src | Out-Null
}
& tar.exe -xf $upload -C $src
exit $LASTEXITCODE
'

if [[ "$SKIP_SHIM" == "0" ]]; then
  echo "==> Building Windows native shim (mode=$MODE -> $SHIM_DIR)"
  run_remote_ps "\$src = $(ps_sq "$REMOTE_SRC"); \$shimDir = $(ps_sq "$SHIM_DIR"); \$realFlag = $(ps_sq "$CMAKE_REAL_FLAG"); \$libusb = $(ps_sq "$LIBUSB_MSVC")"$'\n''
$vswhere = "${env:ProgramFiles(x86)}\Microsoft Visual Studio\Installer\vswhere.exe"
$vsPath = & $vswhere -latest -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath
if (-not $vsPath) { throw "VS 2022 Build Tools with VCTools not found" }
$vcvars = Join-Path $vsPath "VC\Auxiliary\Build\vcvars64.bat"
if (Test-Path -LiteralPath $shimDir) {
  & cmd.exe /c rmdir /s /q $shimDir
  if ($LASTEXITCODE -ne 0) { exit $LASTEXITCODE }
}
$shimSrc = Join-Path $src "desktop\native-shims\windows"
$cmd = "call `"$vcvars`" >nul && cmake -S `"$shimSrc`" -B `"$shimDir`" -G Ninja -DCMAKE_BUILD_TYPE=Release $realFlag -DDESKMATE_SHIM_BUILD_TEST=OFF -DDESKMATE_LIBUSB_INCLUDE_DIR=`"$libusb\include`" -DDESKMATE_LIBUSB_LIBRARY=`"$libusb\lib\libusb-1.0.lib`" && cmake --build `"$shimDir`""
$sw = [System.Diagnostics.Stopwatch]::StartNew()
$out = & cmd.exe /d /c $cmd 2>&1
$rc = $LASTEXITCODE
$sw.Stop()
$warns = @($out | Where-Object { $_ -match "warning C\d+:|warning LNK\d+:" })
$out | Where-Object { $_ -match "error [A-Z]+[0-9]+:" }
$out | Where-Object { $_ -notmatch "^注意: 包含文件:" } | Select-Object -Last 30
Write-Output ("SHIM_BUILD_EXIT=$rc ELAPSED_SEC=" + [math]::Round($sw.Elapsed.TotalSeconds, 2) + " WARNING_COUNT=" + $warns.Count)
exit $rc
'
fi

echo "==> Running Cargo pipeline on Windows (profile=$PROFILE, mode=$MODE)"
run_remote_ps "\$src = $(ps_sq "$REMOTE_SRC"); \$target = $(ps_sq "$CARGO_TARGET"); \$shimDir = $(ps_sq "$SHIM_DIR"); \$libusbLib = $(ps_sq "$LIBUSB_MSVC\\lib"); \$profile = $(ps_sq "$PROFILE"); \$features = $(ps_sq "$CARGO_FEATURES"); \$testFeatures = $(ps_sq "$CARGO_TEST_FEATURES"); \$runTest = $RUN_TEST; \$runClippy = $RUN_CLIPPY"$'\n''
$env:PATH = "$env:USERPROFILE\.cargo\bin;$env:PATH"
$env:CARGO_TARGET_DIR = $target
$env:DESKMATE_NATIVE_LIB_DIR = $shimDir
$env:DESKMATE_LIBUSB_LIB_DIR = $libusbLib

$vswhere = "${env:ProgramFiles(x86)}\Microsoft Visual Studio\Installer\vswhere.exe"
$vsPath = & $vswhere -latest -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath
if (-not $vsPath) { throw "VS 2022 Build Tools with VCTools not found" }
$vcvars = Join-Path $vsPath "VC\Auxiliary\Build\vcvars64.bat"
$manifest = Join-Path $src "desktop\Cargo.toml"

if (-not (Test-Path -LiteralPath (Join-Path $shimDir "deskmate_windows_shim.lib"))) {
  throw "Missing deskmate_windows_shim.lib in $shimDir (re-run without --skip-shim)"
}

if ($runTest -eq 1) {
  Write-Output "--- cargo test ($testFeatures) ---"
  $sw = [System.Diagnostics.Stopwatch]::StartNew()
  & cmd.exe /d /c "call `"$vcvars`" >nul && cargo +stable-x86_64-pc-windows-msvc test --manifest-path `"$manifest`" --features $testFeatures" 2>&1
  $rc = $LASTEXITCODE
  $sw.Stop()
  Write-Output ("TEST_EXIT=$rc ELAPSED_SEC=" + [math]::Round($sw.Elapsed.TotalSeconds, 2))
  if ($rc -ne 0) { exit $rc }
}

if ($runClippy -eq 1) {
  Write-Output "--- cargo clippy --all-targets ($testFeatures) ---"
  $sw = [System.Diagnostics.Stopwatch]::StartNew()
  & cmd.exe /d /c "call `"$vcvars`" >nul && cargo +stable-x86_64-pc-windows-msvc clippy --manifest-path `"$manifest`" --all-targets --features $testFeatures -- -D warnings" 2>&1
  $rc = $LASTEXITCODE
  $sw.Stop()
  Write-Output ("CLIPPY_EXIT=$rc ELAPSED_SEC=" + [math]::Round($sw.Elapsed.TotalSeconds, 2))
  if ($rc -ne 0) { exit $rc }
}

$profileFlag = if ($profile -eq "release") { "--release" } else { "" }
Write-Output "--- cargo build $profileFlag ($features) ---"
$sw = [System.Diagnostics.Stopwatch]::StartNew()
& cmd.exe /d /c "call `"$vcvars`" >nul && cargo +stable-x86_64-pc-windows-msvc build $profileFlag --manifest-path `"$manifest`" --features $features" 2>&1
$rc = $LASTEXITCODE
$sw.Stop()
Write-Output ("BUILD_EXIT=$rc ELAPSED_SEC=" + [math]::Round($sw.Elapsed.TotalSeconds, 2))
if ($rc -ne 0) { exit $rc }

$exe = Join-Path $target "$profile\deskmate-desktop.exe"
if (-not (Test-Path -LiteralPath $exe)) { throw "Built exe not found: $exe" }
$fi = Get-Item -LiteralPath $exe
Write-Output ("EXE_PATH=" + $fi.FullName)
Write-Output ("EXE_BYTES=" + $fi.Length)
Write-Output ("EXE_MB=" + [math]::Round($fi.Length / 1MB, 2))
'

if [[ "$RUN_SMOKE" == "1" ]]; then
  echo "==> Running interactive Session 2 --smoke-test via temporary schtasks"
  run_remote_ps "\$target = $(ps_sq "$CARGO_TARGET"); \$profile = $(ps_sq "$PROFILE")"$'\n''
$exe = Join-Path $target "$profile\deskmate-desktop.exe"
$work = Join-Path (Split-Path -Parent $target) "gpui-smoke"
New-Item -ItemType Directory -Force -Path $work | Out-Null
$outLog = Join-Path $work "smoke.out"
$errLog = Join-Path $work "smoke.err"
$rcFile = Join-Path $work "smoke.rc"
$runner = Join-Path $work "run-smoke.cmd"
Remove-Item -Force $outLog,$errLog,$rcFile,$runner -ErrorAction SilentlyContinue

@"
@echo off
start "" /wait "$exe" --smoke-test > "$outLog" 2> "$errLog"
echo %ERRORLEVEL% > "$rcFile"
"@ | Set-Content -Path $runner -Encoding ASCII

$taskName = "DeskMateGpuiRemoteSmokeS2"
& schtasks.exe /Delete /TN $taskName /F 2>$null | Out-Null
& schtasks.exe /Create /TN $taskName /TR "cmd.exe /d /c `"$runner`"" /SC ONCE /ST 23:59 /RL HIGHEST /IT /F 2>&1 | Out-Null
if ($LASTEXITCODE -ne 0) {
  Write-Error "Failed to create interactive scheduled task $taskName"
  exit 1
}
& schtasks.exe /Run /TN $taskName 2>&1 | Out-Null
for ($i = 0; $i -lt 40; $i++) {
  Start-Sleep -Milliseconds 500
  if (Test-Path -LiteralPath $rcFile) { break }
}
& schtasks.exe /Delete /TN $taskName /F 2>$null | Out-Null

if (-not (Test-Path -LiteralPath $rcFile)) {
  Write-Output "SMOKE_EXIT=TIMEOUT"
  exit 1
}
$rc = (Get-Content -LiteralPath $rcFile -Raw).Trim()
Write-Output "SMOKE_EXIT=$rc"
Write-Output "--- smoke.out ---"
if (Test-Path -LiteralPath $outLog) { [System.IO.File]::ReadAllText($outLog, [System.Text.Encoding]::UTF8) }
Write-Output "--- smoke.err ---"
if (Test-Path -LiteralPath $errLog) { [System.IO.File]::ReadAllText($errLog, [System.Text.Encoding]::UTF8) }
exit ([int]$rc)
'
fi

if [[ "$DO_FETCH" == "1" ]]; then
  echo "==> Fetching preview binary to $DIST/DeskMate-GPUI-preview.exe"
  mkdir -p "$DIST"
  TARGET_SCP="${CARGO_TARGET//\\//}"
  FETCHED_EXE="$DIST/DeskMate-GPUI-preview.exe"
  scp "${SSH_OPTS[@]}" "$HOST:${TARGET_SCP}/${PROFILE}/deskmate-desktop.exe" \
    "$FETCHED_EXE"
  chmod 755 "$FETCHED_EXE"
  if [[ ! -s "$FETCHED_EXE" ]]; then
    echo "error: fetched binary is missing or empty: $FETCHED_EXE" >&2
    exit 1
  fi
  FETCHED_BYTES="$(stat -f%z "$FETCHED_EXE" 2>/dev/null || stat -c%s "$FETCHED_EXE")"
  FETCHED_MB="$(python3 -c 'import sys; print(f"{int(sys.argv[1]) / (1024 * 1024):.2f}")' "$FETCHED_BYTES")"
  shasum -a 256 "$FETCHED_EXE" > "$FETCHED_EXE.sha256"
  echo "    size: ${FETCHED_BYTES} bytes (${FETCHED_MB} MB)"
  cat "$FETCHED_EXE.sha256"
fi

echo "==> Done (mode=$MODE, profile=$PROFILE)."
