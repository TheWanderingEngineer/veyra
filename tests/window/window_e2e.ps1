<#
.SYNOPSIS
  Window chrome end-to-end check across three browser runs, fully offline. Covers: WIN-002 (custom title area:
  caption buttons, drag areas, double-click, close button), WIN-003 / OSW-002 (the maximize button answers
  HTMAXBUTTON, the Windows 11 Snap Layouts anchor; resize borders and the top resize band stay), WIN-004 (window
  bounds, maximized state and monitor saved with the session and restored; cascade for new windows; an off-screen
  window comes back onto a visible monitor; a new window opens where the last one closed), VT-002 (tab panel resize,
  collapse to the icon rail, peek over the page, all remembered per profile), PLT-007 (per-monitor DPI awareness v2).

.DESCRIPTION
  Runs veyra.exe --veyra-window-test=<phase> three times on one fresh, isolated profile
  (app/core/window_selftest.cc):
    setup    hit tests (WM_NCHITTEST sent to the browser's own windows, routed like a mouse message), synthetic
             clicks on the caption buttons and double-clicks on the strip (sent to the browser's own window only,
             never global input), tab panel resize/collapse/peek, three windows (known bounds, cascaded+maximized,
             off-screen), startup mode "restore", quit.
    restore  the windows come back where they were (the off-screen one on a monitor), the panel is still
             collapsed, one window closes through its close button, startup mode "new tab page", quit.
    last     the single new window opens where the last closed window was (maximized).
  Each phase writes "WINDOWTEST ... PASS|FAIL" lines and "WINDOWTEST RESULT PASS|FAIL" to the debug log and exits
  with code 0 only on pass. -ScaleFactor runs every phase with --force-device-scale-factor (PLT-007: layout and hit
  testing at 125 % / 150 % without changing the system's display settings).

.EXAMPLE
  ./tests/window/window_e2e.ps1 -ExePath out\win-x64-dev\app\Release\veyra.exe
  ./tests/window/window_e2e.ps1 -ExePath out\win-x64-dev\app\Release\veyra.exe -ScaleFactor 1.5
#>
[CmdletBinding()]
param(
  [string] $ExePath = '',
  [string] $WorkDir = '',
  [string] $ScaleFactor = '',
  [int] $TimeoutSec = 120,
  [switch] $KeepProfile
)

$ErrorActionPreference = 'Stop'
Import-Module (Join-Path $PSScriptRoot '..\security\VeyraTestCommon.psm1') -Force

$exe = Resolve-VeyraExe $ExePath
if ($WorkDir) {
  $profileRoot = Join-Path $WorkDir ('window-test-' + [guid]::NewGuid().ToString('N').Substring(0, 8))
  New-Item -ItemType Directory -Path $profileRoot -Force | Out-Null
} else {
  $profileRoot = New-VeyraTempDir -Prefix 'window'
}
Write-Host "Profile: $profileRoot"

$extra = @()
if ($ScaleFactor) { $extra += "--force-device-scale-factor=$ScaleFactor" }
$log = Join-Path $profileRoot 'veyra_debug.log'
$allOk = $true
foreach ($phase in @('setup', 'restore', 'last')) {
  Remove-Item -LiteralPath $log -ErrorAction SilentlyContinue
  $launch = Start-VeyraIsolated -ExePath $exe -ProfileRoot $profileRoot -ExtraArgs (@("--veyra-window-test=$phase") + $extra)
  if ($phase -eq 'setup') { Assert-VeyraProfileIsolated -Launch $launch -ProfileRoot $profileRoot }
  $timedOut = -not $launch.Process.WaitForExit($TimeoutSec * 1000)
  if ($timedOut) {
    Write-Warning "Phase $phase timed out after $TimeoutSec s; stopping the launched browser"
    [void](Stop-VeyraIsolated -Launch $launch)
  }
  $exitCode = if ($timedOut) { -1 } else { $launch.Process.ExitCode }
  $lines = @()
  if (Test-Path -LiteralPath $log) {
    $lines = @(Get-Content -LiteralPath $log | Where-Object { $_ -match 'WINDOWTEST ' } |
        ForEach-Object { $_.Substring($_.IndexOf('WINDOWTEST ')) })
  }
  $lines | ForEach-Object { Write-Host "  $_" }
  $ok = (-not $timedOut) -and $exitCode -eq 0 -and [bool]($lines | Where-Object { $_ -eq 'WINDOWTEST RESULT PASS' })
  Write-Host ("Phase {0}: {1} (exit code {2})" -f $phase, $(if ($ok) { 'PASS' } else { 'FAIL' }), $exitCode)
  if (-not $ok) {
    $allOk = $false
    break  # Later phases depend on this one's session.
  }
}

if (-not $KeepProfile) { [void](Remove-VeyraTempDir $profileRoot) }
Write-Host ("Window chrome end-to-end check: " + $(if ($allOk) { 'PASS' } else { 'FAIL' }))
exit $(if ($allOk) { 0 } else { 1 })
