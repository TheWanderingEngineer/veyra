<#
.SYNOPSIS
  Re-authentication before a saved password is shown or changed (OSM-004) on a fresh, isolated profile. Covers:
  OSM-004 (which commands ask, the reason text, cancel / fail, the grace period and its 1 / 5 / 15 minute setting, a
  screen lock ending the grace).

.DESCRIPTION
  Starts veyra.exe with --veyra-reauth-test (the Windows Hello / password prompt is replaced by a stand-in whose answer
  the test sets; the real prompt is never shown) and the test-only CDP port, and runs reauth_cdp.mjs.

.EXAMPLE
  ./tests/passwords/reauth_e2e.ps1 -ExePath E:\veyra_wt\macnative\app\Release\veyra.exe -WorkDir E:\veyra_wt\tmp
#>
[CmdletBinding()]
param(
  [string] $ExePath = '',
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
  $profileRoot = Join-Path $WorkDir ('reauth-' + [guid]::NewGuid().ToString('N').Substring(0, 8))
  New-Item -ItemType Directory -Path $profileRoot -Force | Out-Null
} else {
  $profileRoot = New-VeyraTempDir -Prefix 'reauth'
}
Write-Host "Profile: $profileRoot (CDP port $Port)"
$major = [int]((& node --version).TrimStart('v').Split('.')[0])
$nodeArgs = @()
if ($major -lt 22) { $nodeArgs += '--experimental-websocket' }

$extra = @("--veyra-test-remote-debugging-port=$Port", '--veyra-reauth-test', '--disable-features=CalculateNativeWinOcclusion')
$code = 1
try {
  $launch = Start-VeyraIsolated -ExePath $exe -ProfileRoot $profileRoot -ExtraArgs $extra
  try {
    Assert-VeyraProfileIsolated -Launch $launch -ProfileRoot $profileRoot
    & node @nodeArgs --no-warnings (Join-Path $PSScriptRoot 'reauth_cdp.mjs') $Port win
    $code = $LASTEXITCODE
  } finally {
    [void](Stop-VeyraIsolated -Launch $launch)
  }
} finally {
  if (-not $KeepProfile) { [void](Remove-VeyraTempDir $profileRoot) }
}
Write-Host ("Password re-authentication check: " + $(if ($code -eq 0) { 'PASS' } else { 'FAIL' }))
exit $code
