<#
.SYNOPSIS
  Live smoke check of Shields on real sites (manual: needs the internet; not part of the automated suite).
  Covers: SHLD-001, SHLD-006 (YouTube video ads, a heavy-ad news site, a recipe site).

.DESCRIPTION
  For each level (Off, then Standard) starts the build's veyra.exe on a fresh profile under the temp folder with
  the test-only CDP port (test builds), then tests/shields/live_smoke_cdp.mjs loads the pages, counts requests to
  well-known ad hosts, visible ad slots and the blocked counter, and plays -Videos YouTube videos (no sign-in,
  muted) noting whether an ad played. Screenshots go to -ShotsDir. The window appears on screen while it runs.

.EXAMPLE
  powershell -File tests/shields/live_smoke.ps1 -ExePath E:\veyra_wt\shields2\app\Release\veyra.exe -ShotsDir E:\veyra_wt\shields2_live -Videos 12
#>
[CmdletBinding()]
param(
  [string] $ExePath = '',
  [Parameter(Mandatory)] [string] $ShotsDir,
  [int] $Videos = 10,
  [string[]] $Levels = @('off', 'standard')
)

$ErrorActionPreference = 'Stop'
Import-Module (Join-Path $PSScriptRoot '..\security\VeyraTestCommon.psm1') -Force
$exe = Resolve-VeyraExe $ExePath
$major = [int]((& node --version).TrimStart('v').Split('.')[0])
$nodeArgs = @()
if ($major -lt 22) { $nodeArgs += '--experimental-websocket' }

foreach ($level in $Levels) {
  $l = [System.Net.Sockets.TcpListener]::new([System.Net.IPAddress]::Loopback, 0)
  $l.Start(); $port = $l.LocalEndpoint.Port; $l.Stop()
  $root = New-VeyraTempDir -Prefix "live-$level"
  $launch = Start-VeyraIsolated -ExePath $exe -ProfileRoot $root -ExtraArgs @(
    "--veyra-test-remote-debugging-port=$port", '--disable-backgrounding-occluded-windows',
    '--autoplay-policy=no-user-gesture-required')
  try {
    Assert-VeyraProfileIsolated -Launch $launch -ProfileRoot $root
    if (-not (Wait-VeyraWindow -Launch $launch -TimeoutSec 60)) { throw 'no window' }
    & node @nodeArgs --no-warnings (Join-Path $PSScriptRoot 'live_smoke_cdp.mjs') $port $ShotsDir $level $Videos
  } finally {
    [void](Stop-VeyraIsolated -Launch $launch)
    [void](Remove-VeyraTempDir $root)
  }
}
