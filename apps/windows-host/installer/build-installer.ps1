# Builds DeskMate-v<ver>-windows-x64-setup.exe with Inno Setup 6 (ISCC.exe)
# and emits its matching .sha256 sidecar.
#
# Usage:
#   powershell -ExecutionPolicy Bypass -File apps\windows-host\installer\build-installer.ps1 `
#     -Version 1.18.1 -SourceDir dist\windows -OutputDir dist\windows
param(
    [string]$Version = "",
    [string]$SourceDir = "",
    [string]$OutputDir = "",
    [string]$IsccPath = ""
)

$ErrorActionPreference = "Stop"

$RepoRoot = (Resolve-Path (Join-Path $PSScriptRoot "..\..\..")).Path
if (-not $Version) {
    $UpdaterHpp = Join-Path $RepoRoot "apps\windows-host\include\deskmate\windows\updater.hpp"
    if (-not (Test-Path $UpdaterHpp)) {
        throw "Cannot locate updater.hpp at $UpdaterHpp to determine version"
    }
    $Match = Select-String -Path $UpdaterHpp -Pattern 'kWindowsHostVersion\s*=\s*"([^"]+)"' | Select-Object -First 1
    if (-not $Match) {
        throw "Cannot parse kWindowsHostVersion from $UpdaterHpp"
    }
    $Version = $Match.Matches[0].Groups[1].Value
}

if (-not $SourceDir) { $SourceDir = Join-Path $RepoRoot "dist\windows" }
if (-not $OutputDir) { $OutputDir = Join-Path $RepoRoot "dist\windows" }
$SourceDir = (Resolve-Path $SourceDir).Path
New-Item -ItemType Directory -Force -Path $OutputDir | Out-Null
$OutputDir = (Resolve-Path $OutputDir).Path

if (-not $IsccPath) {
    $Cmd = Get-Command "ISCC.exe" -ErrorAction SilentlyContinue
    if ($Cmd) {
        $IsccPath = $Cmd.Source
    } else {
        $Candidates = @(
            (Join-Path ${env:ProgramFiles(x86)} "Inno Setup 6\ISCC.exe"),
            (Join-Path $env:ProgramFiles "Inno Setup 6\ISCC.exe"),
            (Join-Path $env:LOCALAPPDATA "Programs\Inno Setup 6\ISCC.exe")
        )
        foreach ($Cand in $Candidates) {
            if ($Cand -and (Test-Path $Cand)) {
                $IsccPath = $Cand
                break
            }
        }
    }
}
if (-not $IsccPath -or -not (Test-Path $IsccPath)) {
    throw "Inno Setup 6 (ISCC.exe) not found. Install Inno Setup 6 or pass -IsccPath."
}

$ExeName = ([string]([char]0x684C) + [char]0x4F34 + [char]0x526F + [char]0x5C4F + ".exe")
$RequiredFiles = @(
    $ExeName,
    "README.txt",
    "drivers\wdi-bind.exe",
    "drivers\zadig-2.9.exe",
    "drivers\UsbDk_1.0.22_x64.msi",
    "drivers\parsec-vdd-0.45.0.0-setup.exe",
    "drivers\GPL-3.0.txt",
    "drivers\THIRD_PARTY_LICENSES.txt"
)
foreach ($Rel in $RequiredFiles) {
    $Full = Join-Path $SourceDir $Rel
    if (-not (Test-Path $Full)) {
        throw "Missing required installer input: $Full"
    }
}

$IssPath = Join-Path $PSScriptRoot "DeskMate.iss"
if (-not (Test-Path $IssPath)) {
    throw "Missing Inno Setup script: $IssPath"
}

Write-Host "==> Building DeskMate installer v$Version using $IsccPath"
& $IsccPath "/DAppVersion=$Version" "/DSourceDir=$SourceDir" "/DOutputDir=$OutputDir" $IssPath
if ($LASTEXITCODE -ne 0) {
    throw "ISCC.exe failed with exit code $LASTEXITCODE"
}

$SetupName = "DeskMate-v$Version-windows-x64-setup.exe"
$SetupPath = Join-Path $OutputDir $SetupName
if (-not (Test-Path $SetupPath) -or (Get-Item $SetupPath).Length -le 0) {
    throw "Expected installer output missing or empty: $SetupPath"
}

$HashHex = (Get-FileHash -Path $SetupPath -Algorithm SHA256).Hash.ToLowerInvariant()
$ShaPath = "$SetupPath.sha256"
[System.IO.File]::WriteAllText($ShaPath, "$HashHex  $SetupName`n", [System.Text.UTF8Encoding]::new($false))

$SizeMB = [math]::Round((Get-Item $SetupPath).Length / 1MB, 2)
Write-Host "$SetupName -> $SetupPath ($SizeMB MB)"
Write-Host "SHA-256 -> $HashHex"
