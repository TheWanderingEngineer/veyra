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
  with code 0 only on pass. Then, on a profile of its own, --veyra-fullscreen-test (app/core/fullscreen_selftest.cc,
  WIN-005): page (element) full screen on a loopback fixture page, left by the page, Esc, another tab, F11, inside
  F11's full screen, from a maximized window and in a private window (the window covers its monitor with the sidebar
  and strip hidden, and afterwards window, sidebar, tab container, the page's window and its innerWidth are exactly
  as before), and minimize / restore of a normal and a maximized window (the page is never resized) ("FSTEST" lines). -ScaleFactor runs every phase with --force-device-scale-factor (PLT-007: layout and hit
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

# Page (element) full screen and minimize / restore (app/core/fullscreen_selftest.cc), on a profile of its own.
if ($allOk) {
  $fsRoot = if ($WorkDir) { Join-Path $WorkDir ('fullscreen-test-' + [guid]::NewGuid().ToString('N').Substring(0, 8)) } else { New-VeyraTempDir -Prefix 'fullscreen' }
  New-Item -ItemType Directory -Path $fsRoot -Force | Out-Null
  $fsLog = Join-Path $fsRoot 'veyra_debug.log'
  $launch = Start-VeyraIsolated -ExePath $exe -ProfileRoot $fsRoot -ExtraArgs (@('--veyra-fullscreen-test') + $extra)
  Assert-VeyraProfileIsolated -Launch $launch -ProfileRoot $fsRoot
  $timedOut = -not $launch.Process.WaitForExit($TimeoutSec * 1000)
  if ($timedOut) {
    Write-Warning "Full screen check timed out after $TimeoutSec s; stopping the launched browser"
    [void](Stop-VeyraIsolated -Launch $launch)
  }
  $exitCode = if ($timedOut) { -1 } else { $launch.Process.ExitCode }
  $lines = @()
  if (Test-Path -LiteralPath $fsLog) {
    $lines = @(Get-Content -LiteralPath $fsLog | Where-Object { $_ -match 'FSTEST ' } |
        ForEach-Object { $_.Substring($_.IndexOf('FSTEST ')) })
  }
  $lines | ForEach-Object { Write-Host "  $_" }
  $ok = (-not $timedOut) -and $exitCode -eq 0 -and [bool]($lines | Where-Object { $_ -eq 'FSTEST RESULT PASS' })
  Write-Host ("Full screen: {0} (exit code {1})" -f $(if ($ok) { 'PASS' } else { 'FAIL' }), $exitCode)
  if (-not $ok) { $allOk = $false }
  if (-not $KeepProfile) { [void](Remove-VeyraTempDir $fsRoot) }
}
Write-Host ("Window chrome end-to-end check: " + $(if ($allOk) { 'PASS' } else { 'FAIL' }))
exit $(if ($allOk) { 0 } else { 1 })
