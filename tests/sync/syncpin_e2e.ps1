<#
.SYNOPSIS
  End-to-end check of pinned tabs sync (SYNC-020) and ambient mixes sync (AMB-011) with two browsers.

.DESCRIPTION
  Starts the build's veyra.exe twice (A and B), each on a fresh profile under %TEMP% with
  --veyra-start-url=veyra://settings/ and its own test-only loopback CDP port (TST-003, test builds: win-x64-dev or
  *-debug); tests/sync/syncpin_cdp.mjs drives Settings -> Sync and the sidebar of both windows through the pages' own
  bridge (no desktop input). Phase "main": A registers, B signs in; a mix saved / renamed / deleted on one device and
  the default mix follow on the other; a tab pinned / reordered / navigated / unpinned / closed on A follows on B
  (asleep, focus kept), and B's pinned tab reaches A; with the switches off on B nothing arrives, on again it does.
  Then B is closed and started again on the same profile without a start URL (session restore), and phase
  "restart" checks that its pinned tabs and mixes are the same as A's, without duplicates; the account is deleted.
  Needs a reachable Veyra Sync server with registration open (-Server); the account is called veyratest-<random>
  and is deleted at the end of a passing run. -Youtube also adds a YouTube source (needs the network to reach
  YouTube from the test window). Two windows appear on screen for about two minutes.

.EXAMPLE
  powershell -File tests/sync/syncpin_e2e.ps1 -ExePath E:\veyra_wt\syncpin\app\Release\veyra.exe -Server http://100.74.232.97:8788/
#>
[CmdletBinding()]
param(
  [string] $ExePath = '',
  [Parameter(Mandatory)] [string] $Server,
  [string] $User = '',
  [switch] $Youtube,
  # Only delete the account -User (left by a failed run): one instance signs in and deletes it.
  [switch] $CleanupOnly,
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

$major = [int]((& node --version).TrimStart('v').Split('.')[0])
$nodeArgs = @()
if ($major -lt 22) { $nodeArgs += '--experimental-websocket' }
$driver = Join-Path $PSScriptRoot 'syncpin_cdp.mjs'

if ($CleanupOnly) {
  if (-not $User) { throw '-CleanupOnly needs -User' }
  $root = New-VeyraTempDir -Prefix 'spC'
  $c = Start-VeyraIsolated -ExePath $exe -ProfileRoot $root -ExtraArgs @("--veyra-test-remote-debugging-port=$portA", '--veyra-start-url=veyra://settings/')
  try {
    Assert-VeyraProfileIsolated -Launch $c -ProfileRoot $root
    if (-not (Wait-VeyraWindow -Launch $c -TimeoutSec 60)) { throw 'no window' }
    & node @nodeArgs --no-warnings $driver cleanup $portA $portB $Server $User
    $code = $LASTEXITCODE
  } finally {
    [void](Stop-VeyraIsolated -Launch $c)
    [void](Remove-VeyraTempDir $root)
  }
  exit $code
}

$rootA = New-VeyraTempDir -Prefix 'spA'
$rootB = New-VeyraTempDir -Prefix 'spB'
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
  Write-Host "== pinned tabs + ambient mixes: $user on $Server"
  $extra = if ($Youtube) { 'youtube' } else { '' }
  & node @nodeArgs --no-warnings $driver main $portA $portB $Server $user $extra
  $code = $LASTEXITCODE
  if ($code -eq 0) {
    Write-Host '== B restarts on the same profile (session restore)'
    $how = Stop-VeyraIsolated -Launch $b
    Write-Host "   B stopped: $how"
    $b = Start-VeyraIsolated -ExePath $exe -ProfileRoot $rootB -ExtraArgs @("--veyra-test-remote-debugging-port=$portB", '--disable-backgrounding-occluded-windows')
    if (-not (Wait-VeyraWindow -Launch $b -TimeoutSec 60)) { throw 'B: no window after the restart' }
    & node @nodeArgs --no-warnings $driver restart $portA $portB $Server $user
    $code = $LASTEXITCODE
  }
  if ($code -ne 0) {
    Write-Host "== cleanup: A deletes the test account $user"
    & node @nodeArgs --no-warnings $driver cleanup $portA $portB $Server $user
    if ($LASTEXITCODE -ne 0) { Write-Host "FAILED: the test account $user may be left on the server (veyra-sync admin delete-account $user)" }
  }
} finally {
  if ($b) { [void](Stop-VeyraIsolated -Launch $b) }
  [void](Stop-VeyraIsolated -Launch $a)
  [void](Remove-VeyraTempDir $rootA)
  [void](Remove-VeyraTempDir $rootB)
}
exit $code
