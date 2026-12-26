# Builds the production x64 GPUI host and its native Windows backend.
param(
    [Parameter(Mandatory = $true)][string]$LibusbSource,
    [string]$OutputDir = '',
    [string]$WorkDir = ''
)

$ErrorActionPreference = 'Stop'
$RepoRoot = (Resolve-Path (Join-Path $PSScriptRoot '../..')).Path
if (-not $OutputDir) { $OutputDir = Join-Path $RepoRoot 'dist/windows' }
if (-not $WorkDir) { $WorkDir = Join-Path $PSScriptRoot 'build/portable-work' }
$LibusbSource = (Resolve-Path -LiteralPath $LibusbSource).Path
$WorkDir = $ExecutionContext.SessionState.Path.GetUnresolvedProviderPathFromPSPath($WorkDir)
$OutputDir = $ExecutionContext.SessionState.Path.GetUnresolvedProviderPathFromPSPath($OutputDir)

$env:PATH = "$env:USERPROFILE/.cargo/bin;$env:PATH"
$vswhere = Join-Path ([Environment]::GetEnvironmentVariable('ProgramFiles(x86)')) 'Microsoft Visual Studio/Installer/vswhere.exe'
$vsPath = & $vswhere -latest -products '*' -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath
if (-not $vsPath) { throw 'Visual Studio Build Tools with the x64 MSVC toolchain are required' }
if ($env:VSCMD_ARG_TGT_ARCH -ne 'x64') {
    $devCmd = Join-Path $vsPath 'Common7/Tools/VsDevCmd.bat'
    $cmd = 'call "{0}" -arch=amd64 -host_arch=amd64 >nul && set' -f $devCmd
    $envLines = & cmd.exe /d /c $cmd
    if ($LASTEXITCODE -ne 0) { throw "Could not load the x64 MSVC environment ($LASTEXITCODE)" }
    foreach ($line in $envLines) {
        if ($line -match '^([^=]+)=(.*)$') {
            [Environment]::SetEnvironmentVariable($Matches[1], $Matches[2], 'Process')
        }
    }
}

$msbuild = Join-Path $vsPath 'MSBuild/Current/Bin/MSBuild.exe'
$libusbProject = Join-Path $LibusbSource 'msvc/libusb_static.vcxproj'
$libusbBuild = Join-Path $WorkDir 'libusb'
$libusbLib = Join-Path $libusbBuild 'lib'
$libusbInclude = Join-Path $libusbBuild 'include'
$libusbHeaderDir = Join-Path $libusbInclude 'libusb-1.0'
$shim = Join-Path $WorkDir 'shim'
New-Item -ItemType Directory -Force -Path $OutputDir, $libusbHeaderDir, $libusbLib | Out-Null

& $msbuild $libusbProject /nologo /m /v:minimal /p:Configuration=Release-MT /p:Platform=x64 /p:WholeProgramOptimization=false "/p:OutDir=$libusbLib/" "/p:IntDir=$libusbBuild/obj/"
if ($LASTEXITCODE -ne 0) { throw "MSVC libusb build failed ($LASTEXITCODE)" }
Copy-Item -LiteralPath (Join-Path $LibusbSource 'libusb/libusb.h') -Destination $libusbHeaderDir -Force

$cmakeArgs = @('-S', (Join-Path $RepoRoot 'desktop/native-shims/windows'), '-B', $shim, '-G', 'Ninja',
    '-DCMAKE_BUILD_TYPE=Release', '-DCMAKE_MSVC_RUNTIME_LIBRARY=MultiThreaded', '-DDESKMATE_WIN_SHIM_REAL_BACKEND=ON', '-DDESKMATE_SHIM_BUILD_TEST=OFF',
    "-DDESKMATE_LIBUSB_INCLUDE_DIR=$libusbInclude", "-DDESKMATE_LIBUSB_LIBRARY=$libusbLib/libusb-1.0.lib")
& cmake @cmakeArgs
if ($LASTEXITCODE -ne 0) { throw "Windows backend configuration failed ($LASTEXITCODE)" }
& cmake --build $shim
if ($LASTEXITCODE -ne 0) { throw "Windows backend build failed ($LASTEXITCODE)" }

$env:DESKMATE_NATIVE_LIB_DIR = $shim
$env:DESKMATE_LIBUSB_LIB_DIR = $libusbLib
$env:CARGO_TARGET_X86_64_PC_WINDOWS_MSVC_RUSTFLAGS = "-C target-feature=+crt-static $env:CARGO_TARGET_X86_64_PC_WINDOWS_MSVC_RUSTFLAGS".Trim()
$env:CARGO_TARGET_DIR = Join-Path $WorkDir 'cargo-target'
& cargo +stable-x86_64-pc-windows-msvc build --locked --release --target x86_64-pc-windows-msvc --manifest-path (Join-Path $RepoRoot 'desktop/Cargo.toml') -p deskmate-desktop --features real-backend
if ($LASTEXITCODE -ne 0) { throw "DeskMate GPUI build failed ($LASTEXITCODE)" }

$binary = Join-Path $env:CARGO_TARGET_DIR 'x86_64-pc-windows-msvc/release/deskmate-desktop.exe'
$exeName = ([string]([char]0x684C) + [char]0x4F34 + [char]0x526F + [char]0x5C4F + '.exe')
Copy-Item -LiteralPath $binary -Destination (Join-Path $OutputDir $exeName) -Force
