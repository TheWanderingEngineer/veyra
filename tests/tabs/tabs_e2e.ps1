<#
.SYNOPSIS
  Tab strip end-to-end check across three browser runs, fully offline. Covers: TAB-001 (reorder, duplicate),
  TAB-002 (move to a new window keeps the page: same browser, no reload), TAB-004/TAB-005 (favicon, mute),
  TAB-006 (close others keeps pinned, close duplicates), PIN-001, PIN-002 (pinned tabs come back also when the
  startup mode is "new tab page"), GRP-001..003 (group create/drag/collapse, restored with name, color and
  collapsed state), MEM-006 (session restore creates only each window's active tab).

.DESCRIPTION
  Runs veyra.exe --veyra-tabs-test=<phase> three times on one fresh, isolated profile
  (app/core/tabs_selftest.cc):
    setup    pins, groups, reorders, duplicates, mutes, moves a tab to a new window, closes others there, sets the
             startup mode to "restore" and quits.
    restore  checks the restored windows (pinned tabs, the collapsed group, the moved tab's window, lazy tabs),
             activates a placeholder tab, sets the startup mode to "new tab page" and quits.
    pinned   checks that only the pinned tabs of both windows came back, in the first window, before an active
             new tab page.
  Each phase writes "TABSTEST ... PASS|FAIL" lines and "TABSTEST RESULT PASS|FAIL" to the debug log and exits
  with code 0 only on pass. Test pages are data: URLs (no network).

.EXAMPLE
  ./tests/tabs/tabs_e2e.ps1 -ExePath out\win-x64-dev\app\Release\veyra.exe
#>
[CmdletBinding()]
param(
  [string] $ExePath = '',
  [string] $WorkDir = '',
  [int] $TimeoutSec = 120,
  [switch] $KeepProfile
)

$ErrorActionPreference = 'Stop'
Import-Module (Join-Path $PSScriptRoot '..\security\VeyraTestCommon.psm1') -Force

$exe = Resolve-VeyraExe $ExePath
if ($WorkDir) {
  $profileRoot = Join-Path $WorkDir ('tabs-test-' + [guid]::NewGuid().ToString('N').Substring(0, 8))
  New-Item -ItemType Directory -Path $profileRoot -Force | Out-Null
} else {
  $profileRoot = New-VeyraTempDir -Prefix 'tabs'
}
Write-Host "Profile: $profileRoot"

$log = Join-Path $profileRoot 'veyra_debug.log'
$allOk = $true
foreach ($phase in @('setup', 'restore', 'pinned')) {
  # Each run appends to the same debug log: remember where this phase starts.
  $skip = if (Test-Path -LiteralPath $log) { @(Get-Content -LiteralPath $log).Count } else { 0 }
  $launch = Start-VeyraIsolated -ExePath $exe -ProfileRoot $profileRoot -ExtraArgs @("--veyra-tabs-test=$phase")
  if ($phase -eq 'setup') { Assert-VeyraProfileIsolated -Launch $launch -ProfileRoot $profileRoot }
  $timedOut = -not $launch.Process.WaitForExit($TimeoutSec * 1000)
  if ($timedOut) {
    Write-Warning "Phase $phase timed out after $TimeoutSec s; stopping the launched browser"
    [void](Stop-VeyraIsolated -Launch $launch)
  }
  $exitCode = if ($timedOut) { -1 } else { $launch.Process.ExitCode }
  $lines = @()
  if (Test-Path -LiteralPath $log) {
    $lines = @(Get-Content -LiteralPath $log | Select-Object -Skip $skip | Where-Object { $_ -match 'TABSTEST ' } |
        ForEach-Object { $_.Substring($_.IndexOf('TABSTEST ')) })
  }
  $lines | ForEach-Object { Write-Host "  $_" }
  $ok = (-not $timedOut) -and $exitCode -eq 0 -and [bool]($lines | Where-Object { $_ -eq 'TABSTEST RESULT PASS' })
  Write-Host ("Phase {0}: {1} (exit code {2})" -f $phase, $(if ($ok) { 'PASS' } else { 'FAIL' }), $exitCode)
  if (-not $ok) {
    $allOk = $false
    break  # Later phases depend on this one's session.
  }
}

Write-Host ("Tabs end-to-end check: " + $(if ($allOk) { 'PASS' } else { 'FAIL' }))
if (-not $KeepProfile) { [void](Remove-VeyraTempDir $profileRoot) }
exit $(if ($allOk) { 0 } else { 1 })
