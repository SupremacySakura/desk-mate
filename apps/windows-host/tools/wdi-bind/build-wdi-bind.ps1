# Builds the standalone LGPL-3.0 wdi-bind.exe helper using portable llvm-mingw
# and an extracted libwdi-1.5.x source tree.
#
# Usage:
#   powershell -ExecutionPolicy Bypass -File build-wdi-bind.ps1 `
#     -ToolchainDir C:\dm\llvm-mingw-20261117-ucrt-x86_64 `
#     -LibwdiSource C:\dm\libwdi-1.5.1 `
#     -OutputExe    C:\dm\src\dist\windows\drivers\wdi-bind.exe
param(
    [Parameter(Mandatory = $true)][string]$ToolchainDir,
    [Parameter(Mandatory = $true)][string]$LibwdiSource,
    [Parameter(Mandatory = $true)][string]$OutputExe,
    [string]$WorkDir = ""
)

$ErrorActionPreference = "Stop"
$ToolRoot = $PSScriptRoot
if (-not $WorkDir) { $WorkDir = Join-Path ([IO.Path]::GetDirectoryName($OutputExe)) "wdi-bind-work" }
$Bin = Join-Path $ToolchainDir "bin"
$Clang = Join-Path $Bin "clang.exe"
$Ar = Join-Path $Bin "llvm-ar.exe"
foreach ($tool in @($Clang, $Ar)) {
    if (-not (Test-Path $tool)) { throw "missing toolchain binary: $tool" }
}
$LibwdiDir = Join-Path $LibwdiSource "libwdi"
if (-not (Test-Path (Join-Path $LibwdiDir "libwdi.c"))) {
    throw "LibwdiSource must point at an extracted libwdi source tree: $LibwdiSource"
}

$OutDir = [IO.Path]::GetDirectoryName($OutputExe)
New-Item -ItemType Directory -Force -Path $OutDir, $WorkDir | Out-Null

# Generate a minimal config.h for Windows 10/11 x64 WinUSB-only embedding
# (no legacy Win7/8 WDK co-installer redistributables required on Windows 10+).
$CfgDir = Join-Path $WorkDir "cfg"
New-Item -ItemType Directory -Force -Path $CfgDir | Out-Null
$InstallerDir = Join-Path $WorkDir "helper"
New-Item -ItemType Directory -Force -Path $InstallerDir | Out-Null
$InstallerDirEsc = $InstallerDir.Replace("\", "/")
$UserDir = Join-Path $WorkDir "userdir"
New-Item -ItemType Directory -Force -Path $UserDir | Out-Null
$UserDirEsc = $UserDir.Replace("\", "/")

@"
#ifndef DESKMATE_LIBWDI_CONFIG_H
#define DESKMATE_LIBWDI_CONFIG_H
#define OPT_M64
#define LIBWDI_EMBED_ONLY_WINUSB 1
#define SOLUTIONDIR "$InstallerDirEsc"
#define USER_DIR "$UserDirEsc"
#define WDF_VER 1011
#define ENABLE_DEBUG_LOGGING 0
#define INCLUDE_DEBUG_LOGGING 0
#endif
"@ | Set-Content -Path (Join-Path $CfgDir "config.h") -Encoding ASCII

$CommonFlags = @(
    "-std=gnu11", "-O2",
    "-DUNICODE", "-D_UNICODE", "-D_WIN32_WINNT=0x0A00", "-DWINVER=0x0A00",
    "-DHAVE_CONFIG_H",
    "-I", $CfgDir,
    "-I", $LibwdiDir
)

Write-Host "==> libwdi installer_x64.exe"
$InstallerExe = Join-Path $InstallerDir "installer_x64.exe"
& $Clang @CommonFlags -mwindows `
    (Join-Path $LibwdiDir "installer.c") `
    -o $InstallerExe `
    -lsetupapi -lnewdev -ladvapi32 -lshell32 -lole32 -luser32 -static
if ($LASTEXITCODE -ne 0) { throw "installer_x64 build failed" }

Write-Host "==> libwdi embedder.exe"
$EmbedderExe = Join-Path $WorkDir "embedder.exe"
& $Clang @CommonFlags `
    (Join-Path $LibwdiDir "embedder.c") `
    -o $EmbedderExe -static
if ($LASTEXITCODE -ne 0) { throw "embedder build failed" }

Write-Host "==> generating embedded.h"
$EmbeddedH = Join-Path $CfgDir "embedded.h"
Push-Location $LibwdiDir
try {
    & $EmbedderExe $EmbeddedH
    if ($LASTEXITCODE -ne 0) { throw "embedder execution failed" }
} finally {
    Pop-Location
}

Write-Host "==> libwdi static archive"
$WdiSources = @(
    "logging.c",
    "tokenizer.c",
    "vid_data.c",
    "pki.c",
    "libwdi_dlg.c",
    "libwdi.c"
)
$ObjDir = Join-Path $WorkDir "obj"
New-Item -ItemType Directory -Force -Path $ObjDir | Out-Null
$Objs = @()
foreach ($src in $WdiSources) {
    $obj = Join-Path $ObjDir ("{0}.o" -f [IO.Path]::GetFileNameWithoutExtension($src))
    & $Clang @CommonFlags -c (Join-Path $LibwdiDir $src) -o $obj
    if ($LASTEXITCODE -ne 0) { throw "libwdi compile failed: $src" }
    $Objs += $obj
}
$LibwdiA = Join-Path $WorkDir "libwdi.a"
& $Ar rcs $LibwdiA @Objs
if ($LASTEXITCODE -ne 0) { throw "llvm-ar failed for libwdi.a" }

Write-Host "==> wdi-bind.exe"
& $Clang @CommonFlags `
    (Join-Path $ToolRoot "wdi_bind.c") $LibwdiA `
    -o $OutputExe `
    -lsetupapi -lnewdev -ladvapi32 -lshell32 -lole32 -luser32 -lcrypt32 -lntdll -lwinmm -lshlwapi -static
if ($LASTEXITCODE -ne 0) { throw "wdi-bind link failed" }

$size = [math]::Round((Get-Item $OutputExe).Length / 1KB, 1)
Write-Host "wdi-bind.exe -> $OutputExe ($size KB)"
