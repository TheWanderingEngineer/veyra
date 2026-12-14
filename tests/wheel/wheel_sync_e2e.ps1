<#
.SYNOPSIS
  Quick Wheel settings sync (UI-060) with two browsers: changes on one device reach the other; with the device's
  "Sync Quick Wheel settings" switch off nothing crosses either way; on again, the account's values arrive.

.DESCRIPTION
  Starts the build's veyra.exe twice on fresh profiles with --veyra-start-url=veyra://settings/ and their own
  test-only CDP ports; tests/wheel/wheel_sync_cdp.mjs drives both settings pages through their bridge. Needs a Veyra
  Sync server with registration open (-Server); the account veyratest-<random> is deleted at the end (also after a
  failure).

.EXAMPLE
  powershell -File tests/wheel/wheel_sync_e2e.ps1 -ExePath E:\veyra_wt\wheel\app\Release\veyra.exe -Server http://100.74.232.97:8788/
#>
[CmdletBinding()]
param(
  [string] $ExePath = '',
  [Parameter(Mandatory)] [string] $Server,
  [string] $WorkDir = '',
  # The test account name (default veyratest-<random>).
  [string] $User = ''
)

$ErrorActionPreference = 'Stop'
Import-Module (Join-Path $PSScriptRoot '..\security\VeyraTestCommon.psm1') -Force
$exe = Resolve-VeyraExe $ExePath
function Get-FreePort {
  $l = [System.Net.Sockets.TcpListener]::new([System.Net.IPAddress]::Loopback, 0)
  $l.Start(); $p = $l.LocalEndpoint.Port; $l.Stop(); return $p
}
function New-Root([string] $prefix) {
  if (-not $WorkDir) { return New-VeyraTempDir -Prefix $prefix }
  $r = Join-Path $WorkDir ($prefix + '-' + [guid]::NewGuid().ToString('N').Substring(0, 8))
  New-Item -ItemType Directory -Path $r -Force | Out-Null
  return $r
}
$portA = Get-FreePort
$portB = Get-FreePort
$user = if ($User) { $User } else { 'veyratest-' + -join ((1..8) | ForEach-Object { [char[]]'abcdefghijkmnpqrstuvwxyz23456789' | Get-Random }) }
$major = [int]((& node --version).TrimStart('v').Split('.')[0])
$nodeArgs = @()
if ($major -lt 22) { $nodeArgs += '--experimental-websocket' }
$driver = Join-Path $PSScriptRoot 'wheel_sync_cdp.mjs'

$rootA = New-Root 'wsA'
$rootB = New-Root 'wsB'
$common = @('--disable-backgrounding-occluded-windows', '--veyra-start-url=veyra://settings/')
$a = Start-VeyraIsolated -ExePath $exe -ProfileRoot $rootA -ExtraArgs (@("--veyra-test-remote-debugging-port=$portA") + $common)
$b = $null
$code = 1
try {
  Assert-VeyraProfileIsolated -Launch $a -ProfileRoot $rootA
  $b = Start-VeyraIsolated -ExePath $exe -ProfileRoot $rootB -ExtraArgs (@("--veyra-test-remote-debugging-port=$portB") + $common)
  Assert-VeyraProfileIsolated -Launch $b -ProfileRoot $rootB
  if (-not (Wait-VeyraWindow -Launch $a -TimeoutSec 60)) { throw 'A: no window' }
  if (-not (Wait-VeyraWindow -Launch $b -TimeoutSec 60)) { throw 'B: no window' }
  Write-Host "== Quick Wheel settings sync: $user on $Server"
  $lines = & node @nodeArgs --no-warnings $driver main $portA $portB $Server $user
  $code = $LASTEXITCODE
  $lines | ForEach-Object { Write-Host $_ }
  if (-not ($lines -contains 'ACCOUNT_DELETED')) {
    Write-Host "== cleanup: A deletes the test account $user"
    & node @nodeArgs --no-warnings $driver cleanup $portA $portB $Server $user
    if ($LASTEXITCODE -ne 0) { Write-Host "FAILED: the test account $user may be left on the server" }
  }
} finally {
  if ($b) { [void](Stop-VeyraIsolated -Launch $b) }
  [void](Stop-VeyraIsolated -Launch $a)
  [void](Remove-VeyraTempDir $rootA)
  [void](Remove-VeyraTempDir $rootB)
}
Write-Host ("Quick Wheel sync check: " + $(if ($code -eq 0) { 'PASS' } else { 'FAIL' }))
exit $code
