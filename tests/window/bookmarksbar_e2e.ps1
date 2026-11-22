<#
.SYNOPSIS
  Bookmarks bar end-to-end check across two browser runs, fully offline. Covers: TB-004 (bookmarks bar toggle:
  Ctrl+Shift+B, the command palette's command, per-profile pref that persists), BMK-002 (bar contents from the
  "Bookmarks bar" folder, folders as menus, overflow chevron, open in current / background tab, right-click menu,
  delete; new bookmarks go to the bar while it is shown).

.DESCRIPTION
  Runs veyra.exe --veyra-bookmarksbar-test=<phase> twice on one fresh, isolated profile
  (app/core/bookmarks_bar_selftest.cc):
    setup    bookmarks added to the bar folder, the bar toggled on, items rendered, layout (the tab area shrinks
             by the bar height; the strip is still the caption, the bar is client area), clicks (plain, Ctrl,
             middle through a synthetic WM_MBUTTONUP sent to the browser's own window only), folder menu, context
             menu and Delete, overflow behind the chevron, Ctrl+Shift+B, default folder; quit with the bar on.
    verify   after the restart the bar is still shown with the same items; hides it; quit.
  Each phase writes "BARTEST ... PASS|FAIL" lines and "BARTEST RESULT PASS|FAIL" to the debug log and exits with
  code 0 only on pass. For screenshots, --veyra-bookmarksbar-test=demo-light (or demo-dark) leaves a posed window
  open.

.EXAMPLE
  ./tests/window/bookmarksbar_e2e.ps1 -ExePath out\win-x64-dev\app\Release\veyra.exe
#>
[CmdletBinding()]
param(
  [string] $ExePath = '',
  [string] $WorkDir = '',
  [int] $TimeoutSec = 90,
  [switch] $KeepProfile
)

$ErrorActionPreference = 'Stop'
Import-Module (Join-Path $PSScriptRoot '..\security\VeyraTestCommon.psm1') -Force

$exe = Resolve-VeyraExe $ExePath
if ($WorkDir) {
  $profileRoot = Join-Path $WorkDir ('bookmarksbar-test-' + [guid]::NewGuid().ToString('N').Substring(0, 8))
  New-Item -ItemType Directory -Path $profileRoot -Force | Out-Null
} else {
  $profileRoot = New-VeyraTempDir -Prefix 'bookmarksbar'
}
Write-Host "Profile: $profileRoot"

$log = Join-Path $profileRoot 'veyra_debug.log'
$allOk = $true
foreach ($phase in @('setup', 'verify')) {
  Remove-Item -LiteralPath $log -ErrorAction SilentlyContinue
  $launch = Start-VeyraIsolated -ExePath $exe -ProfileRoot $profileRoot -ExtraArgs @("--veyra-bookmarksbar-test=$phase")
  if ($phase -eq 'setup') { Assert-VeyraProfileIsolated -Launch $launch -ProfileRoot $profileRoot }
  $timedOut = -not $launch.Process.WaitForExit($TimeoutSec * 1000)
  if ($timedOut) {
    Write-Warning "Phase $phase timed out after $TimeoutSec s; stopping the launched browser"
    [void](Stop-VeyraIsolated -Launch $launch)
  }
  $exitCode = if ($timedOut) { -1 } else { $launch.Process.ExitCode }
  $lines = @()
  if (Test-Path -LiteralPath $log) {
    $lines = @(Get-Content -LiteralPath $log | Where-Object { $_ -match 'BARTEST ' } |
        ForEach-Object { $_.Substring($_.IndexOf('BARTEST ')) })
  }
  $lines | ForEach-Object { Write-Host "  $_" }
  $ok = (-not $timedOut) -and $exitCode -eq 0 -and [bool]($lines | Where-Object { $_ -eq 'BARTEST RESULT PASS' })
  Write-Host ("Phase {0}: {1} (exit code {2})" -f $phase, $(if ($ok) { 'PASS' } else { 'FAIL' }), $exitCode)
  if (-not $ok) {
    $allOk = $false
    break  # verify depends on setup's profile.
  }
}

if (-not $KeepProfile) { [void](Remove-VeyraTempDir $profileRoot) }
Write-Host ("Bookmarks bar end-to-end check: " + $(if ($allOk) { 'PASS' } else { 'FAIL' }))
exit $(if ($allOk) { 0 } else { 1 })
