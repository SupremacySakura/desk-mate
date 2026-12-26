# Verify the production PE metadata and smoke-test it in the logged-in desktop.
param([Parameter(Mandatory = $true)][string]$Version)
$ErrorActionPreference = 'Stop'
$repoRoot = (Resolve-Path (Join-Path $PSScriptRoot '../..')).Path
$exeName = ([string]([char]0x684C) + [char]0x4F34 + [char]0x526F + [char]0x5C4F + '.exe')
$exe = Get-Item -LiteralPath (Join-Path $repoRoot "dist/windows/$exeName")
$bytes = [IO.File]::ReadAllBytes($exe.FullName)
$pe = [BitConverter]::ToInt32($bytes, 0x3C)
if ([BitConverter]::ToUInt32($bytes, $pe) -ne 0x4550 -or
    [BitConverter]::ToUInt16($bytes, $pe + 4) -ne 0x8664 -or
    [BitConverter]::ToUInt16($bytes, $pe + 24) -ne 0x20B -or
    [BitConverter]::ToUInt16($bytes, $pe + 92) -ne 2 -or
    $exe.VersionInfo.FileVersion -ne "$Version.0") {
    throw "Expected an x64 Windows GUI executable with file version $Version.0"
}
Write-Output "pe_machine=0x8664 pe_subsystem=2 file_version=$Version.0"

$task = 'DeskMateGpuiSmoke-' + [Guid]::NewGuid().ToString('N')
$work = Join-Path $env:TEMP $task
New-Item -ItemType Directory -Path $work | Out-Null
try {
    $helpLog = Join-Path $work 'help.out'
    $help = Start-Process -FilePath $exe.FullName -ArgumentList '--help' -Wait -PassThru -RedirectStandardOutput $helpLog
    if ($help.ExitCode -ne 0 -or (Get-Content -LiteralPath $helpLog -Raw) -notmatch 'DeskMate GPUI Windows Host') {
        throw 'The GPUI host did not print its command-line usage'
    }
    $runner = Join-Path $work 'smoke.ps1'
    # Bind the Unicode application path without relying on the cmd.exe code page.
    $envPath = $exe.FullName.Replace("'", "''")
    @"
`$p = Start-Process -FilePath '$envPath' -ArgumentList '--smoke-test' -Wait -PassThru -RedirectStandardOutput (Join-Path `$PSScriptRoot 'smoke.out') -RedirectStandardError (Join-Path `$PSScriptRoot 'smoke.err')
Set-Content -LiteralPath (Join-Path `$PSScriptRoot 'smoke.rc') -Value `$p.ExitCode -Encoding ASCII
"@ | Set-Content -LiteralPath $runner -Encoding UTF8
    $action = New-ScheduledTaskAction -Execute 'powershell.exe' -Argument ('-NoProfile -ExecutionPolicy Bypass -File "{0}"' -f $runner)
    $user = [Security.Principal.WindowsIdentity]::GetCurrent().Name
    $principal = New-ScheduledTaskPrincipal -UserId $user -LogonType Interactive -RunLevel Highest
    $settings = New-ScheduledTaskSettingsSet -ExecutionTimeLimit (New-TimeSpan -Minutes 1)
    Register-ScheduledTask -TaskName $task -Action $action -Principal $principal -Settings $settings | Out-Null
    Start-ScheduledTask -TaskName $task
    $result = Join-Path $work 'smoke.rc'
    for ($i = 0; $i -lt 60 -and -not (Test-Path -LiteralPath $result); $i++) { Start-Sleep -Milliseconds 500 }
    if (-not (Test-Path -LiteralPath $result)) { throw 'GPUI smoke test timed out in the interactive desktop' }
    $out = Get-Content -LiteralPath (Join-Path $work 'smoke.out') -Raw
    Write-Output $out
    Get-Content -LiteralPath (Join-Path $work 'smoke.err')
    if ((Get-Content -LiteralPath $result) -ne '0' -or
        $out -notmatch 'status=SMOKE_TEST_OK' -or $out -notmatch 'real_snap=true' -or
        $out -notmatch 'active_windows=2' -or $out -notmatch 'pin_topmost=true') {
        throw 'GPUI smoke test did not complete with a real host snapshot'
    }
} finally {
    Stop-ScheduledTask -TaskName $task -ErrorAction SilentlyContinue
    Unregister-ScheduledTask -TaskName $task -Confirm:$false -ErrorAction SilentlyContinue
    Remove-Item -Recurse -Force -LiteralPath $work -ErrorAction SilentlyContinue
}
