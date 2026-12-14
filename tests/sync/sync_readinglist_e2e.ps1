<#
.SYNOPSIS
  End-to-end check of reading list sync (RL-002) with two browsers.

.DESCRIPTION
  Starts the build's veyra.exe twice (A and B), each on a fresh profile with --veyra-start-url=veyra://settings/ and
  its own test-only loopback CDP port (test builds: win-x64-dev or *-debug); tests/sync/sync_readinglist_cdp.mjs
  drives Settings -> Sync and the sidebar of both windows through the pages' own bridge (no desktop input): A
  registers and saves pages, B signs in and gets them (no offline copy), read state and progress go both ways,
  concurrent edits converge, a removed page added again comes back, the per-type switch stops the sync, then the
  account is deleted. Needs a reachable Veyra Sync server with registration open (-Server), e.g. a throwaway
  container; the account is called veyratest-readlist-<random> and is deleted at the end of a passing run. Two
  windows appear on screen for about a minute. A screenshot of B's reading list goes to -ShotsDir when given.

.EXAMPLE
  powershell -File tests/sync/sync_readinglist_e2e.ps1 -ExePath E:/veyra_wt/readlist/app/Release/veyra.exe -Server http://100.74.232.97:8792/
#>
[CmdletBinding()]
param(
  [string] $ExePath = '',
  [Parameter(Mandatory)] [string] $Server,
  [string] $ShotsDir = '',
  # Test-only CDP ports (0: any free port), e.g. when several test runs share the machine.
  [int] $PortA = 0,
  [int] $PortB = 0,
  # The test account name (default veyratest-readlist-<random>).
  [string] $User = ''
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
$user = if ($User) { $User } else { 'veyratest-readlist-' + -join ((1..6) | ForEach-Object { [char[]]'abcdefghijkmnpqrstuvwxyz23456789' | Get-Random }) }

$rootA = New-VeyraTempDir -Prefix 'rlsyncA'
$rootB = New-VeyraTempDir -Prefix 'rlsyncB'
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
  Write-Host "== reading list phase: $user on $Server"
  & node @nodeArgs --no-warnings (Join-Path $PSScriptRoot 'sync_readinglist_cdp.mjs') $portA $portB $Server $user $ShotsDir
  $code = $LASTEXITCODE
  if ($code -ne 0) { Write-Host "FAILED: the test account $user may be left on the server (veyra-sync admin delete-account $user)" }
} finally {
  if ($b) { [void](Stop-VeyraIsolated -Launch $b) }
  [void](Stop-VeyraIsolated -Launch $a)
  [void](Remove-VeyraTempDir $rootA)
  [void](Remove-VeyraTempDir $rootB)
}
exit $code
