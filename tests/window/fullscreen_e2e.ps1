<#
.SYNOPSIS
  A video's full screen inside a full screen window (WIN-005): leaving the video's full screen keeps the window in
  full screen (system full screen and F11), and a normal window goes back to normal. Driven by fullscreen_cdp.mjs over
  the test-only CDP port (bridge commands, page script with a user gesture; never OS input), one fresh isolated
  profile, a loopback page.

.EXAMPLE
  ./tests/window/fullscreen_e2e.ps1 -ExePath E:\veyra_wt\session\app\Release\veyra.exe -WorkDir E:\veyra_wt\tmp
#>
[CmdletBinding()]
param(
  [string] $ExePath = '',
  [string] $WorkDir = ''
)

$ErrorActionPreference = 'Stop'
Import-Module (Join-Path $PSScriptRoot '..\security\VeyraTestCommon.psm1') -Force

$exe = Resolve-VeyraExe $ExePath
$l = [System.Net.Sockets.TcpListener]::new([System.Net.IPAddress]::Loopback, 0)
$l.Start(); $port = $l.LocalEndpoint.Port; $l.Stop()
if ($WorkDir) {
  $profileRoot = Join-Path $WorkDir ('fullscreen-' + [guid]::NewGuid().ToString('N').Substring(0, 8))
  New-Item -ItemType Directory -Path $profileRoot -Force | Out-Null
} else {
  $profileRoot = New-VeyraTempDir -Prefix 'fullscreen'
}
$major = [int]((& node --version).TrimStart('v').Split('.')[0])
$nodeArgs = @()
if ($major -lt 22) { $nodeArgs += '--experimental-websocket' }

$launch = Start-VeyraIsolated -ExePath $exe -ProfileRoot $profileRoot -ExtraArgs @("--veyra-test-remote-debugging-port=$port",
  '--disable-features=CalculateNativeWinOcclusion', '--disable-backgrounding-occluded-windows')
$code = 1
try {
  Assert-VeyraProfileIsolated -Launch $launch -ProfileRoot $profileRoot
  & node @nodeArgs --no-warnings (Join-Path $PSScriptRoot 'fullscreen_cdp.mjs') $port win
  $code = $LASTEXITCODE
} finally {
  [void](Stop-VeyraIsolated -Launch $launch)
  [void](Remove-VeyraTempDir $profileRoot)
}
Write-Host ("Full screen (page inside a full screen window) end-to-end check: " + $(if ($code -eq 0) { 'PASS' } else { 'FAIL' }))
exit $code
