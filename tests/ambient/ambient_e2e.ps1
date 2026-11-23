<#
.SYNOPSIS
  Ambient sound player end-to-end check, fully offline and silent. Covers: AMB-001 (app-level player), AMB-004 (mixes,
  saved mixes), AMB-007 (fades, sleep timer), AMB-008 (ducking from a real tab's audible state), AMB-010 (audio thread
  and output only while playing, released after stop), AMB-012 (private windows write nothing).

.DESCRIPTION
  Runs veyra.exe --veyra-ambient-test on a fresh, isolated profile (app/features/ambient/ambient_selftest.cc). The
  player renders to a null sink: no audio device is opened and nothing is heard. The ducking step opens a data: page
  that plays a silent WAV (autoplay allowed by --autoplay-policy=no-user-gesture-required). The run writes
  "AMBTEST ... PASS|FAIL" lines and "AMBTEST RESULT PASS|FAIL" to the debug log and exits with code 0 only on pass.

  -Measure instead runs --veyra-ambient-test=measure: a 3-sound mix on the real default audio device fed only with
  silence (--veyra-ambient-silent-device), logging the audio thread's CPU and the process memory while idle, playing
  and after stopping ("AMBMEASURE" lines; AMB-010 budgets).

.EXAMPLE
  ./tests/ambient/ambient_e2e.ps1 -ExePath out\win-x64-dev\app\Release\veyra.exe
  ./tests/ambient/ambient_e2e.ps1 -ExePath out\win-x64-dev\app\Release\veyra.exe -Measure
#>
[CmdletBinding()]
param(
  [string] $ExePath = '',
  [int] $TimeoutSec = 120,
  [switch] $Measure,
  [switch] $KeepProfile
)

$ErrorActionPreference = 'Stop'
Import-Module (Join-Path $PSScriptRoot '..\security\VeyraTestCommon.psm1') -Force

$exe = Resolve-VeyraExe $ExePath
$profileRoot = New-VeyraTempDir -Prefix 'ambient'
Write-Host "Profile: $profileRoot"

$extra = if ($Measure) {
  @('--veyra-ambient-test=measure', '--veyra-ambient-silent-device')
} else {
  @('--veyra-ambient-test', '--veyra-ambient-null-sink', '--autoplay-policy=no-user-gesture-required',
    '--disable-backgrounding-occluded-windows')
}
$launch = Start-VeyraIsolated -ExePath $exe -ProfileRoot $profileRoot -ExtraArgs $extra
Assert-VeyraProfileIsolated -Launch $launch -ProfileRoot $profileRoot
$timedOut = -not $launch.Process.WaitForExit($TimeoutSec * 1000)
if ($timedOut) {
  Write-Warning "Timed out after $TimeoutSec s; stopping the launched browser"
  [void](Stop-VeyraIsolated -Launch $launch)
}
$exitCode = if ($timedOut) { -1 } else { $launch.Process.ExitCode }

$log = Join-Path $profileRoot 'veyra_debug.log'
$lines = @()
if (Test-Path -LiteralPath $log) {
  $lines = @(Get-Content -LiteralPath $log | Where-Object { $_ -match 'AMBTEST |AMBMEASURE ' } |
      ForEach-Object { $_.Substring([Math]::Max($_.IndexOf('AMBTEST '), $_.IndexOf('AMBMEASURE '))) })
}
$lines | ForEach-Object { Write-Host "  $_" }
$ok = (-not $timedOut) -and $exitCode -eq 0 -and [bool]($lines | Where-Object { $_ -eq 'AMBTEST RESULT PASS' })

if (-not $KeepProfile) { [void](Remove-VeyraTempDir $profileRoot) }
Write-Host ("Ambient end-to-end check{0}: {1} (exit code {2})" -f $(if ($Measure) { ' (measure)' } else { '' }),
  $(if ($ok) { 'PASS' } else { 'FAIL' }), $exitCode)
exit $(if ($ok) { 0 } else { 1 })
