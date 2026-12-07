<#
.SYNOPSIS
  End-to-end check of the new tab page's reading list and usage meters widgets (NTP-004, MEM-008).

.DESCRIPTION
  Starts the build's veyra.exe on a fresh profile with --veyra-start-url=veyra://newtab/ and a test-only loopback CDP
  port (test builds: win-x64-dev or *-debug); tests/newtab/widgets_cdp.mjs drives the page and the sidebar through
  their own bridge and DOM events (no desktop input) against a loopback HTTP server: the reading list widget (empty,
  newest unread items, progress, read state, "Show all", opening an item), the Customize switches, the meters' live
  values, network counting (a 24 MB fetch, a 6 MB upload) and the meters' own CPU cost (METERS_CPU line). One window
  appears on screen for about a minute. Screenshots go to -ShotsDir when given. The macOS version is
  widgets_e2e_mac.sh.

.EXAMPLE
  powershell -File tests/newtab/widgets_e2e.ps1 -ExePath E:/veyra_wt/syncsys/app/Release/veyra.exe
#>
[CmdletBinding()]
param(
  [string] $ExePath = '',
  [string] $ShotsDir = '',
  [int] $Port = 0
)

$ErrorActionPreference = 'Stop'
Import-Module (Join-Path $PSScriptRoot '..\security\VeyraTestCommon.psm1') -Force
$exe = Resolve-VeyraExe $ExePath

if (-not $Port) {
  $l = [System.Net.Sockets.TcpListener]::new([System.Net.IPAddress]::Loopback, 0)
  $l.Start(); $Port = $l.LocalEndpoint.Port; $l.Stop()
}
$root = New-VeyraTempDir -Prefix 'widgets'
$run = Start-VeyraIsolated -ExePath $exe -ProfileRoot $root -ExtraArgs @("--veyra-test-remote-debugging-port=$Port",
  '--disable-backgrounding-occluded-windows', '--veyra-start-url=veyra://newtab/')
$code = 1
try {
  Assert-VeyraProfileIsolated -Launch $run -ProfileRoot $root
  if (-not (Wait-VeyraWindow -Launch $run -TimeoutSec 60)) { throw 'no window' }
  $major = [int]((& node --version).TrimStart('v').Split('.')[0])
  $nodeArgs = @()
  if ($major -lt 22) { $nodeArgs += '--experimental-websocket' }
  & node @nodeArgs --no-warnings (Join-Path $PSScriptRoot 'widgets_cdp.mjs') $Port $ShotsDir
  $code = $LASTEXITCODE
} finally {
  [void](Stop-VeyraIsolated -Launch $run)
  [void](Remove-VeyraTempDir $root)
}
exit $code
