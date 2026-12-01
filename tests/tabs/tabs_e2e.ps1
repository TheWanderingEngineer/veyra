<#
.SYNOPSIS
  Tab strip end-to-end check across three browser runs, fully offline. Covers: TAB-001 (reorder, duplicate),
  TAB-002 (move to a new window keeps the page: same browser, no reload), TAB-004/TAB-005 (favicon, mute, speaker),
  TAB-006 (close others keeps pinned, close duplicates), PIN-001, PIN-002 (pinned tabs come back also when the
  startup mode is "new tab page"), GRP-001..003 (group create/drag/collapse, restored with name, color and
  collapsed state), MEM-006 (session restore creates only each window's active tab), NTP-001 (a background new tab
  page is not loading 3 s later and loads when shown).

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
  with code 0 only on pass. Then, on a second fresh profile, the "ui" phase drives the real sidebar with
  synthetic DOM events (tab menu, group menu, drag and drop, Delete key) and checks the tab audio speaker (TAB-005):
  a page playing silent audio after a click (DevTools Input event into the tab, not OS input) shows it, clicking it
  mutes and unmutes without switching tabs (also as a pinned tile), and it goes 2 s after a pause and when the page is
  left. Test pages are data: URLs (no network); the audio is a generated silent WAV (nothing is heard).
  Last, on a third fresh profile, the "bgopen" phase opens links in the background (middle click, Ctrl+click, context
  menu, a synced tab's background open; pages from the loopback fixture server) and samples every ~5 ms that the new
  tab is never shown, activated or focused; target=_blank and Ctrl+Shift+click still switch to it. Then a new tab page
  opened in the background must not be loading 3 s later (it waits for its first activation), its sidebar row shows no
  spinner and does not look asleep, and it loads once activated.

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
  # Each phase reads only its own run's log.
  Remove-Item -LiteralPath $log -ErrorAction SilentlyContinue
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
    $lines = @(Get-Content -LiteralPath $log | Where-Object { $_ -match 'TABSTEST ' } |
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

if (-not $KeepProfile) { [void](Remove-VeyraTempDir $profileRoot) }

# The sidebar UI itself (own fresh profile): synthetic DOM events on the tab menu, the group menu, drag and drop
# and the Delete key; the native tab strip must follow.
if ($allOk) {
  $uiRoot = if ($WorkDir) { Join-Path $WorkDir ('tabs-ui-' + [guid]::NewGuid().ToString('N').Substring(0, 8)) } else { New-VeyraTempDir -Prefix 'tabsui' }
  New-Item -ItemType Directory -Path $uiRoot -Force | Out-Null
  # A window covered by another app (full screen) would pause the sidebar's animations and the test page's media.
  $launch = Start-VeyraIsolated -ExePath $exe -ProfileRoot $uiRoot -ExtraArgs @('--veyra-tabs-test=ui', '--disable-backgrounding-occluded-windows')
  $timedOut = -not $launch.Process.WaitForExit($TimeoutSec * 1000)
  if ($timedOut) { [void](Stop-VeyraIsolated -Launch $launch) }
  $uiLog = Join-Path $uiRoot 'veyra_debug.log'
  $lines = @()
  if (Test-Path -LiteralPath $uiLog) {
    $lines = @(Get-Content -LiteralPath $uiLog | Where-Object { $_ -match 'TABSTEST ' } |
        ForEach-Object { $_.Substring($_.IndexOf('TABSTEST ')) })
  }
  $lines | ForEach-Object { Write-Host "  $_" }
  $ok = (-not $timedOut) -and $launch.Process.ExitCode -eq 0 -and [bool]($lines | Where-Object { $_ -eq 'TABSTEST RESULT PASS' })
  Write-Host ("Phase ui: {0}" -f $(if ($ok) { 'PASS' } else { 'FAIL' }))
  if (-not $ok) { $allOk = $false }
  if (-not $KeepProfile) { [void](Remove-VeyraTempDir $uiRoot) }
}

# Background opens (own fresh profile, loopback fixture pages): middle click, Ctrl+click, the context menu's "Open link
# in new tab" and a synced tab's background open never show, activate or focus the new tab, not even for a moment
# (sampled every ~5 ms); target=_blank and Ctrl+Shift+click still switch to the new tab.
if ($allOk) {
  $bgRoot = if ($WorkDir) { Join-Path $WorkDir ('tabs-bg-' + [guid]::NewGuid().ToString('N').Substring(0, 8)) } else { New-VeyraTempDir -Prefix 'tabsbg' }
  New-Item -ItemType Directory -Path $bgRoot -Force | Out-Null
  $launch = Start-VeyraIsolated -ExePath $exe -ProfileRoot $bgRoot -ExtraArgs @('--veyra-tabs-test=bgopen', '--veyra-test-fixtures', '--disable-backgrounding-occluded-windows')
  $timedOut = -not $launch.Process.WaitForExit($TimeoutSec * 1000)
  if ($timedOut) { [void](Stop-VeyraIsolated -Launch $launch) }
  $bgLog = Join-Path $bgRoot 'veyra_debug.log'
  $lines = @()
  if (Test-Path -LiteralPath $bgLog) {
    $lines = @(Get-Content -LiteralPath $bgLog | Where-Object { $_ -match 'TABSTEST ' } |
        ForEach-Object { $_.Substring($_.IndexOf('TABSTEST ')) })
  }
  $lines | ForEach-Object { Write-Host "  $_" }
  $ok = (-not $timedOut) -and $launch.Process.ExitCode -eq 0 -and [bool]($lines | Where-Object { $_ -eq 'TABSTEST RESULT PASS' })
  Write-Host ("Phase bgopen: {0}" -f $(if ($ok) { 'PASS' } else { 'FAIL' }))
  if (-not $ok) { $allOk = $false }
  if (-not $KeepProfile) { [void](Remove-VeyraTempDir $bgRoot) }
}

Write-Host ("Tabs end-to-end check: " + $(if ($allOk) { 'PASS' } else { 'FAIL' }))
exit $(if ($allOk) { 0 } else { 1 })
