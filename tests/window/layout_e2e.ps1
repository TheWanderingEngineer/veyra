<#
.SYNOPSIS
  Page bounds next to the tab panel, end to end on a fresh, isolated profile, fully offline. Covers: VT-002 (rail,
  peek, expand on hover, expanding while peeking), WIN-005 (page full screen and back), WIN-007 (focus mode and its
  hover peek), and the owner's 0.2.9 report (a YouTube page cut under the hover-opened panel while the title strip
  moved): the page always fills exactly the area next to the panel, after every transition.

.DESCRIPTION
  Starts veyra.exe with the test-only CDP port and runs layout_cdp.mjs against the sidebar page (bridge commands and
  DevTools mouse events into the sidebar, never OS input; a YouTube-like single-page app from a loopback server the
  script starts). The test-only bridge command sidebar.layoutTest reports the native bounds of the panel, the title
  strip, the tab area and the active page's window. -ShotsDir saves whole-window pictures (PrintWindow).

.EXAMPLE
  ./tests/window/layout_e2e.ps1 -ExePath E:\veyra_wt\look\app\Release\veyra.exe -WorkDir E:\veyra_wt\tmp
#>
[CmdletBinding()]
param(
  [string] $ExePath = '',
  [string] $ShotsDir = '',
  [string] $WorkDir = '',
  [int] $Port = 0,
  [switch] $KeepProfile
)

$ErrorActionPreference = 'Stop'
Import-Module (Join-Path $PSScriptRoot '..\security\VeyraTestCommon.psm1') -Force

$exe = Resolve-VeyraExe $ExePath
if (-not $Port) {
  $l = [System.Net.Sockets.TcpListener]::new([System.Net.IPAddress]::Loopback, 0)
  $l.Start(); $Port = $l.LocalEndpoint.Port; $l.Stop()
}
if ($WorkDir) {
  $profileRoot = Join-Path $WorkDir ('layout-' + [guid]::NewGuid().ToString('N').Substring(0, 8))
  New-Item -ItemType Directory -Path $profileRoot -Force | Out-Null
} else {
  $profileRoot = New-VeyraTempDir -Prefix 'layout'
}
Write-Host "Profile: $profileRoot (CDP port $Port)"
$major = [int]((& node --version).TrimStart('v').Split('.')[0])
$nodeArgs = @()
if ($major -lt 22) { $nodeArgs += '--experimental-websocket' }

$extra = @("--veyra-test-remote-debugging-port=$Port", '--disable-features=CalculateNativeWinOcclusion')
$launch = Start-VeyraIsolated -ExePath $exe -ProfileRoot $profileRoot -ExtraArgs $extra
$code = 1
try {
  Assert-VeyraProfileIsolated -Launch $launch -ProfileRoot $profileRoot
  & node @nodeArgs --no-warnings (Join-Path $PSScriptRoot 'layout_cdp.mjs') $Port win $launch.Pid $ShotsDir
  $code = $LASTEXITCODE
} finally {
  [void](Stop-VeyraIsolated -Launch $launch)
  if (-not $KeepProfile) { [void](Remove-VeyraTempDir $profileRoot) }
}
Write-Host ("Layout end-to-end check: " + $(if ($code -eq 0) { 'PASS' } else { 'FAIL' }))
exit $code
