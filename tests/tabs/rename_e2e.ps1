<#
.SYNOPSIS
  Renaming a tab (TAB-014) by double-click (a loaded and a sleeping tab that are not active), the tab menu and the
  command palette, and the name surviving a reload and a navigation. Driven by rename_cdp.mjs over the test-only CDP
  port (DevTools input into the sidebar page; never OS input), one fresh isolated profile, a loopback page.

.EXAMPLE
  ./tests/tabs/rename_e2e.ps1 -ExePath E:\veyra_wt\session\app\Release\veyra.exe -WorkDir E:\veyra_wt\tmp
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
  $profileRoot = Join-Path $WorkDir ('rename-' + [guid]::NewGuid().ToString('N').Substring(0, 8))
  New-Item -ItemType Directory -Path $profileRoot -Force | Out-Null
} else {
  $profileRoot = New-VeyraTempDir -Prefix 'rename'
}
$major = [int]((& node --version).TrimStart('v').Split('.')[0])
$nodeArgs = @()
if ($major -lt 22) { $nodeArgs += '--experimental-websocket' }

$launch = Start-VeyraIsolated -ExePath $exe -ProfileRoot $profileRoot -ExtraArgs @("--veyra-test-remote-debugging-port=$port",
  '--veyra-shields-no-update', '--disable-features=CalculateNativeWinOcclusion', '--disable-backgrounding-occluded-windows')
$code = 1
try {
  Assert-VeyraProfileIsolated -Launch $launch -ProfileRoot $profileRoot
  & node @nodeArgs --no-warnings (Join-Path $PSScriptRoot 'rename_cdp.mjs') $port win
  $code = $LASTEXITCODE
} finally {
  [void](Stop-VeyraIsolated -Launch $launch)
  [void](Remove-VeyraTempDir $profileRoot)
}
Write-Host ("Tab rename end-to-end check: " + $(if ($code -eq 0) { 'PASS' } else { 'FAIL' }))
exit $code
