<#
.SYNOPSIS
  Sidebar menus, Back / Forward history menus and recently-closed removal end to end, across two browser runs,
  fully offline. Covers: UI-050 and every sidebar popover (a press in the page, Esc in the page and moving the window
  close an open menu; the press still reaches the page), PG-001 (right-click history list on Back / Forward, jump
  several steps in one go, keyboard), NTP-004 (recently closed: the X on hover / focus removes an entry from the page
  and the saved list, Undo, still removed after a restart).

.DESCRIPTION
  Runs veyra.exe --veyra-sidebarnav-test=<phase> twice on one fresh, isolated profile
  (app/core/sidebarnav_selftest.cc):
    setup    four local pages in one tab; the Back menu lists them (focus on the first), a left press posted to the
             page's own window closes it (the browser process sends sidebar.dismiss) and reaches the page; "Nav A"
             jumps three steps back; the Forward menu lists B, C, D and Esc closes it; the main menu closes on a page
             press, on Esc in the page and when the window moves; two tabs closed, one removed with its X on the new
             tab page, Undo, removed again.
    verify   after the restart the saved recently-closed list has the kept tab and not the removed one.
  Each phase writes "NAVTEST ... PASS|FAIL" lines and "NAVTEST RESULT PASS|FAIL" to the debug log and exits with
  code 0 only on pass. Input is posted to the browser's own windows or sent as DOM events, never global input.

.EXAMPLE
  ./tests/window/sidebarnav_e2e.ps1 -ExePath out\win-x64-dev\app\Release\veyra.exe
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
  $profileRoot = Join-Path $WorkDir ('sidebarnav-test-' + [guid]::NewGuid().ToString('N').Substring(0, 8))
  New-Item -ItemType Directory -Path $profileRoot -Force | Out-Null
} else {
  $profileRoot = New-VeyraTempDir -Prefix 'sidebarnav'
}
Write-Host "Profile: $profileRoot"

$log = Join-Path $profileRoot 'veyra_debug.log'
$allOk = $true
foreach ($phase in @('setup', 'verify')) {
  Remove-Item -LiteralPath $log -ErrorAction SilentlyContinue
  # A window behind others must still count as visible (animation frames, focus), whatever the desktop shows.
  $launch = Start-VeyraIsolated -ExePath $exe -ProfileRoot $profileRoot -ExtraArgs @(
    "--veyra-sidebarnav-test=$phase", '--disable-features=CalculateNativeWinOcclusion')
  if ($phase -eq 'setup') { Assert-VeyraProfileIsolated -Launch $launch -ProfileRoot $profileRoot }
  $timedOut = -not $launch.Process.WaitForExit($TimeoutSec * 1000)
  if ($timedOut) {
    Write-Warning "Phase $phase timed out after $TimeoutSec s; stopping the launched browser"
    [void](Stop-VeyraIsolated -Launch $launch)
  }
  $exitCode = if ($timedOut) { -1 } else { $launch.Process.ExitCode }
  $lines = @()
  if (Test-Path -LiteralPath $log) {
    $lines = @(Get-Content -LiteralPath $log | Where-Object { $_ -match 'NAVTEST ' } |
        ForEach-Object { $_.Substring($_.IndexOf('NAVTEST ')) })
  }
  $lines | ForEach-Object { Write-Host "  $_" }
  $ok = (-not $timedOut) -and $exitCode -eq 0 -and [bool]($lines | Where-Object { $_ -eq 'NAVTEST RESULT PASS' })
  Write-Host ("Phase {0}: {1} (exit code {2})" -f $phase, $(if ($ok) { 'PASS' } else { 'FAIL' }), $exitCode)
  if (-not $ok) {
    $allOk = $false
    break  # verify depends on setup's profile.
  }
}

if (-not $KeepProfile) { [void](Remove-VeyraTempDir $profileRoot) }
Write-Host ("Sidebar menus / history / recently closed end-to-end check: " + $(if ($allOk) { 'PASS' } else { 'FAIL' }))
exit $(if ($allOk) { 0 } else { 1 })
