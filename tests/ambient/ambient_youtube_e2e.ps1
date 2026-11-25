<#
.SYNOPSIS
  End-to-end check of the ambient player's YouTube sources. Covers: AMB-006 (a custom source from a YouTube link:
  added through the player itself, played in a hidden browser that is no tab, heard again after every way of pausing
  and resuming, looped A-B, muted / solo, restored by a saved mix, deleted), AMB-007 (sleep timer fade and pause),
  AMB-008 (ducking), AMB-012 (nothing private is written).

.DESCRIPTION
  Runs veyra.exe --veyra-ambient-yt-test on a fresh, isolated profile (app/features/ambient/
  ambient_youtube_selftest.cc). NEEDS THE NETWORK: it plays a real, short video (the first one ever uploaded, 19 s)
  in YouTube's embedded player for about a minute. Sound: the test sets the master volume to 15 %, which makes the
  player's volume 1 % (the quietest it has: a whisper; turn the speakers down to hear nothing at all); the
  generated sounds render to the null sink. A browser window appears on screen while it runs (about 70 s); nothing
  is sent to the desktop. The test build's DevTools port is a free one (-DebugPort to choose it).

  Without a connection to YouTube the run logs "AMBYTTEST SKIP" and this script ends with exit code 0 and the word
  SKIPPED: an offline machine does not fail the build. -RequireNetwork turns a skip into a failure.

  The run writes "AMBYTTEST ... PASS|FAIL", "AMBYTTEST hosts ..." (every host the hidden browser talked to) and
  "AMBYTTEST RESULT PASS|FAIL|SKIP" to the debug log.

.EXAMPLE
  ./tests/ambient/ambient_youtube_e2e.ps1 -ExePath out\win-x64-dev\app\Release\veyra.exe
  ./tests/ambient/ambient_youtube_e2e.ps1 -ExePath ... -Url https://youtu.be/jNQXAC9IVRw -RequireNetwork
#>
[CmdletBinding()]
param(
  [string] $ExePath = '',
  # Another (short, embeddable) video to test with.
  [string] $Url = '',
  [int] $TimeoutSec = 180,
  [switch] $RequireNetwork,
  [switch] $KeepProfile,
  # The test build's DevTools port (--veyra-test-remote-debugging-port): a free one by default, so the run never
  # shares a port with another browser.
  [int] $DebugPort = 0
)

$ErrorActionPreference = 'Stop'
Import-Module (Join-Path $PSScriptRoot '..\security\VeyraTestCommon.psm1') -Force

$exe = Resolve-VeyraExe $ExePath
$profileRoot = New-VeyraTempDir -Prefix 'ambient-yt'
Write-Host "Profile: $profileRoot"
if (-not $DebugPort) {
  $l = [System.Net.Sockets.TcpListener]::new([System.Net.IPAddress]::Loopback, 0)
  $l.Start(); $DebugPort = $l.LocalEndpoint.Port; $l.Stop()
}

$switch = if ($Url) { "--veyra-ambient-yt-test=$Url" } else { '--veyra-ambient-yt-test' }
$launch = Start-VeyraIsolated -ExePath $exe -ProfileRoot $profileRoot -ExtraArgs @($switch, '--veyra-ambient-null-sink',
  "--veyra-test-remote-debugging-port=$DebugPort")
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
  $lines = @(Get-Content -LiteralPath $log | Where-Object { $_ -match 'AMBYTTEST ' } |
      ForEach-Object { $_.Substring($_.IndexOf('AMBYTTEST ')) })
}
$lines | ForEach-Object { Write-Host "  $_" }
$skipped = [bool]($lines | Where-Object { $_ -eq 'AMBYTTEST RESULT SKIP' })
$passed = [bool]($lines | Where-Object { $_ -eq 'AMBYTTEST RESULT PASS' })
$ok = (-not $timedOut) -and $exitCode -eq 0 -and ($passed -or ($skipped -and -not $RequireNetwork))
if (-not $ok -and (Test-Path -LiteralPath $log)) {
  # What the hidden browser did last (the test's verbose lines; no URLs of the user: the profile is new).
  Write-Host '  Last player events:'
  Get-Content -LiteralPath $log | Where-Object { $_ -match 'AMBYT (host|browser|page ready|awake|channels|Close|DoClose|OnBeforeClose|load)|ambient: ' } |
    Select-Object -Last 30 | ForEach-Object { '    ' + ($_ -replace '^\[[^\]]*\] ', '').Substring(0, [Math]::Min(160, ($_ -replace '^\[[^\]]*\] ', '').Length)) } |
    ForEach-Object { Write-Host $_ }
}

if (-not $KeepProfile) { [void](Remove-VeyraTempDir $profileRoot) }
$word = if (-not $ok) { 'FAIL' } elseif ($skipped) { 'SKIPPED (YouTube not reachable)' } else { 'PASS' }
Write-Host ("Ambient YouTube end-to-end check: {0} (exit code {1})" -f $word, $exitCode)
exit $(if ($ok) { 0 } else { 1 })
