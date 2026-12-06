<#
.SYNOPSIS
  End-to-end check of mirrored tab groups (SYNC-018) with two browsers.

.DESCRIPTION
  Starts the build's veyra.exe twice (A and B), each on a fresh profile under %TEMP% with
  --veyra-start-url=veyra://settings/ and its own test-only loopback CDP port (TST-003, test builds: win-x64-dev or
  *-debug); tests/sync/sharedgroups_cdp.mjs drives Settings -> Sync and the sidebar of both windows through the
  pages' own bridge (no desktop input): A registers, B signs in, A mirrors a group, it appears on B (tabs asleep,
  focus kept); open / close / move / navigate / rename on either side converge; "Stop mirroring" keeps the group on
  B as a normal group, or closes it there; then the account is deleted. Needs a reachable Veyra Sync server with
  registration open (-Server), e.g. a throwaway container (server/veyra-sync/README.md); the account is called
  veyratest-<random> (-User to choose) and is deleted at the end of a passing run. Two windows appear on screen for
  about two minutes. Screenshots of both sidebars (light and dark) go to -ShotsDir when given.

.EXAMPLE
  powershell -File tests/sync/sharedgroups_e2e.ps1 -ExePath E:\veyra_wt\sharedgroup\app\Release\veyra.exe -Server http://100.74.232.97:8791/ -ShotsDir E:\veyra_wt\sharedgroup_shots
#>
[CmdletBinding()]
param(
  [string] $ExePath = '',
  [Parameter(Mandatory)] [string] $Server,
  [string] $ShotsDir = '',
  [string] $User = '',
  [int] $PortA = 0,
  [int] $PortB = 0
)

$ErrorActionPreference = 'Stop'
Import-Module (Join-Path $PSScriptRoot '..\security\VeyraTestCommon.psm1') -Force
$exe = Resolve-VeyraExe $ExePath

function Get-FreePort {
  $l = [System.Net.Sockets.TcpListener]::new([System.Net.IPAddress]::Loopback, 0)
  $l.Start(); $p = $l.LocalEndpoint.Port; $l.Stop(); return $p
}
$portA = if ($PortA) { $PortA } else { Get-FreePort }
$portB = if ($PortB) { $PortB } else { Get-FreePort }
$user = if ($User) { $User } else { 'veyratest-' + -join ((1..8) | ForEach-Object { [char[]]'abcdefghijkmnpqrstuvwxyz23456789' | Get-Random }) }

$rootA = New-VeyraTempDir -Prefix 'sgA'
$rootB = New-VeyraTempDir -Prefix 'sgB'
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
  $major = [int]((& node --version).TrimStart('v').Split('.')[0])
  $nodeArgs = @()
  if ($major -lt 22) { $nodeArgs += '--experimental-websocket' }
  Write-Host "== mirrored groups: $user on $Server"
  & node @nodeArgs --no-warnings (Join-Path $PSScriptRoot 'sharedgroups_cdp.mjs') $portA $portB $Server $user $ShotsDir
  $code = $LASTEXITCODE
  if ($code -ne 0) { Write-Host "FAILED: the test account $user may be left on the server (veyra-sync admin delete-account $user)" }
} finally {
  if ($b) { [void](Stop-VeyraIsolated -Launch $b) }
  [void](Stop-VeyraIsolated -Launch $a)
  [void](Remove-VeyraTempDir $rootA)
  [void](Remove-VeyraTempDir $rootB)
}
exit $code
