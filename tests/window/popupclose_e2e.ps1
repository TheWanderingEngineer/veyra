<#
.SYNOPSIS
  Closing a tab while its page's <datalist> / autofill popup is shown or fading out does not crash (Windows).

.DESCRIPTION
  Regression test for the 2026-11-26 crash (autofill::PopupBaseView::RemoveWidgetObservers on a freed tab widget,
  see app/platform/win/tab_close_guard_win.h). Runs veyra.exe --veyra-popupclose-test (app/core/
  popupclose_selftest.cc) on a fresh, isolated profile: six cycles open a page with a <datalist>, show its popup
  over the DevTools protocol (no OS input) and close the tab three ways (Ctrl+W path, after the page lost focus,
  a tab closed in the background while its popup still fades); a seventh closes the whole window while the popup fades. It must log "POPUPCLOSETEST RESULT PASS" and exit by
  itself with code 0. Opens one Veyra window for about 20 s.

  -Unguarded also runs the test's "unguarded" mode first: it closes the tab's browser at once, as Veyra did
  before the fix, and is expected to crash (no RESULT line, non-zero exit code). That proves the test reaches the
  bug on this machine; it is not part of the pass condition unless -RequireUnguardedCrash is given.

.EXAMPLE
  ./tests/window/popupclose_e2e.ps1 -ExePath E:\veyra_wt\crashfix\app\Release\veyra.exe
  ./tests/window/popupclose_e2e.ps1 -ExePath <exe> -Unguarded
#>
[CmdletBinding()]
param(
  [string] $ExePath = '',
  [int] $TimeoutSec = 90,
  [switch] $Unguarded,
  [switch] $RequireUnguardedCrash
)

$ErrorActionPreference = 'Stop'
Import-Module (Join-Path $PSScriptRoot '..\security\VeyraTestCommon.psm1') -Force
$exe = Resolve-VeyraExe $ExePath

function Invoke-Mode([string] $mode) {
  $root = New-VeyraTempDir -Prefix 'popupclose'
  $log = Join-Path $root 'veyra_debug.log'
  $switch = if ($mode -eq 'unguarded') { '--veyra-popupclose-test=unguarded' } else { '--veyra-popupclose-test' }
  $launch = Start-VeyraIsolated -ExePath $exe -ProfileRoot $root -ExtraArgs @(
    $switch, '--veyra-shields-no-update', '--disable-backgrounding-occluded-windows')
  Assert-VeyraProfileIsolated -Launch $launch -ProfileRoot $root
  $timedOut = -not $launch.Process.WaitForExit($TimeoutSec * 1000)
  if ($timedOut) {
    Write-Warning "Mode $mode did not exit within $TimeoutSec s; stopping the launched browser"
    [void](Get-VeyraProcessTree -Launch $launch)
    [void](Stop-VeyraIsolated -Launch $launch)
  }
  $exitCode = if ($timedOut) { -1 } else { $launch.Process.ExitCode }
  $lines = @()
  if (Test-Path -LiteralPath $log) {
    $lines = @(Get-Content -LiteralPath $log | Where-Object { $_ -match 'POPUPCLOSETEST ' })
  }
  $lines | ForEach-Object { Write-Host ('  ' + $_.Substring($_.IndexOf('POPUPCLOSETEST '))) }
  $pass = [bool]($lines | Where-Object { $_ -match 'POPUPCLOSETEST RESULT PASS' })
  [void](Remove-VeyraTempDir $root)
  return [pscustomobject]@{ TimedOut = $timedOut; ExitCode = $exitCode; Pass = $pass }
}

$allOk = $true
if ($Unguarded) {
  $r = Invoke-Mode 'unguarded'
  $crashed = (-not $r.TimedOut) -and $r.ExitCode -ne 0 -and -not $r.Pass
  Write-Host ("Unguarded (old behavior): {0} (exit code {1})" -f $(if ($crashed) { 'crashed as expected' } else { 'did NOT crash' }), $r.ExitCode)
  if ($RequireUnguardedCrash -and -not $crashed) { $allOk = $false }
}
$r = Invoke-Mode 'guarded'
$ok = (-not $r.TimedOut) -and $r.ExitCode -eq 0 -and $r.Pass
Write-Host ("Guarded (the fix): {0} (exit code {1})" -f $(if ($ok) { 'PASS' } else { 'FAIL' }), $r.ExitCode)
if (-not $ok) { $allOk = $false }
if ($allOk) { Write-Host 'popupclose_e2e: PASS'; exit 0 }
Write-Host 'popupclose_e2e: FAIL'
exit 1
