<#
.SYNOPSIS
  Closing the last tab closes the window, and closing the last window quits Veyra (TAB-001, WIN-001), like Chrome.

.DESCRIPTION
  Runs veyra.exe --veyra-lasttab-test=<phase> (app/core/lasttab_selftest.cc) on fresh, isolated profiles:
    close        one profile: startup mode "restore"; a second window closes with its last tab (Ctrl+W), the first
                 one stays; a third window closes when all of its tabs close together and is listed in recently
                 closed as a window; a private window closes with its only tab; the macOS-only "keep running"
                 setting is refused on Windows. Then the first window's tabs are closed one by one.
    restore      the same profile again: the window comes back with the tab it had when its last tab closed, the
                 tabs closed before are in recently closed, the closed windows and the private one do not come
                 back; with a pinned tab, closing the last unpinned tab closes the window and quits.
    pinned       startup mode "new tab page": the pinned tab is back; a second window closes when its last unpinned
                 tab closes (its pinned tab stays in the session); closing the new tab page quits.
    pinnedverify every pinned tab is back, the closed second window's one too; closing the new tab page quits.
    keeprunning  a profile of its own: on Windows the setting is refused and closing the last tab quits.
  Each phase must log "LASTTABTEST RESULT PASS" and then the browser process must exit by itself, with exit code 0,
  within -ExitSec seconds of the last tab being closed (the self-test never quits the app itself: closing the
  tab does). Prints the "LASTTABTEST" lines and how long the exit took. Exit code 0 = pass.

.EXAMPLE
  ./tests/window/lasttab_e2e.ps1 -ExePath out\win-x64-dev\app\Release\veyra.exe
#>
[CmdletBinding()]
param(
  [string] $ExePath = '',
  [int] $TimeoutSec = 120,
  [int] $ExitSec = 15,
  [switch] $KeepProfile
)

$ErrorActionPreference = 'Stop'
Import-Module (Join-Path $PSScriptRoot '..\security\VeyraTestCommon.psm1') -Force
$exe = Resolve-VeyraExe $ExePath

# Chromium log line time "[pid:tid:MMDD/HHMMSS.mmm:" as a DateTime today (local time).
function Get-LogTime([string] $line) {
  if ($line -match '\[\d+:\d+:(\d{4})/(\d{6}\.\d{3}):') {
    return [datetime]::ParseExact($Matches[2], 'HHmmss.fff', $null)
  }
  return $null
}

function Invoke-Phase([string] $phase, [string] $profileRoot) {
  $log = Join-Path $profileRoot 'veyra_debug.log'
  Remove-Item -LiteralPath $log -ErrorAction SilentlyContinue
  $launch = Start-VeyraIsolated -ExePath $exe -ProfileRoot $profileRoot -ExtraArgs @(
    "--veyra-lasttab-test=$phase", '--veyra-shields-no-update', '--disable-backgrounding-occluded-windows')
  Assert-VeyraProfileIsolated -Launch $launch -ProfileRoot $profileRoot
  $timedOut = -not $launch.Process.WaitForExit($TimeoutSec * 1000)
  if ($timedOut) {
    Write-Warning "Phase $phase did not exit within $TimeoutSec s; stopping the launched browser"
    [void](Get-VeyraProcessTree -Launch $launch)
    [void](Stop-VeyraIsolated -Launch $launch)
  }
  $exitCode = if ($timedOut) { -1 } else { $launch.Process.ExitCode }
  $lines = @()
  if (Test-Path -LiteralPath $log) {
    $lines = @(Get-Content -LiteralPath $log | Where-Object { $_ -match 'LASTTABTEST ' })
  }
  $lines | ForEach-Object { Write-Host ('  ' + $_.Substring($_.IndexOf('LASTTABTEST '))) }
  $pass = [bool]($lines | Where-Object { $_ -match 'LASTTABTEST RESULT PASS$' })
  # How long the app took to exit after the last tab was closed.
  $exitOk = $false
  $closing = $lines | Where-Object { $_ -match 'LASTTABTEST closing the last tab' } | Select-Object -Last 1
  if (-not $timedOut -and $closing) {
    $closedAt = Get-LogTime $closing
    $exitedAt = $launch.Process.ExitTime
    if ($closedAt) {
      $secs = ($exitedAt.TimeOfDay - $closedAt.TimeOfDay).TotalSeconds
      Write-Host ("  exited {0:N1} s after the last tab was closed" -f $secs)
      $exitOk = $secs -ge 0 -and $secs -le $ExitSec
    }
  }
  $ok = (-not $timedOut) -and $exitCode -eq 0 -and $pass -and $exitOk
  Write-Host ("Phase {0}: {1} (exit code {2})" -f $phase, $(if ($ok) { 'PASS' } else { 'FAIL' }), $exitCode)
  return $ok
}

$allOk = $true
$root = New-VeyraTempDir -Prefix 'lasttab'
Write-Host "Profile: $root"
foreach ($phase in @('close', 'restore', 'pinned', 'pinnedverify')) {
  if (-not (Invoke-Phase $phase $root)) { $allOk = $false; break }  # Each phase needs the previous one's session.
}
if (-not $KeepProfile) { [void](Remove-VeyraTempDir $root) }

$root2 = New-VeyraTempDir -Prefix 'lasttab-keep'
if (-not (Invoke-Phase 'keeprunning' $root2)) { $allOk = $false }
if (-not $KeepProfile) { [void](Remove-VeyraTempDir $root2) }

Write-Host ("Last tab end-to-end check: " + $(if ($allOk) { 'PASS' } else { 'FAIL' }))
exit $(if ($allOk) { 0 } else { 1 })
