<#
.SYNOPSIS
  End-to-end check of "Tabs from other devices" (SYNC-011) and "Send tab to device" (SYNC-012) with two browsers.

.DESCRIPTION
  Starts the build's veyra.exe twice (A and B), each on a fresh profile under %TEMP% with
  --veyra-start-url=veyra://settings/ and its own test-only loopback CDP port (TST-003, test builds: win-x64-dev or
  *-debug); tests/sync/sync_tabs_cdp.mjs drives Settings -> Sync and the sidebar of both windows through the pages'
  own bridge (no desktop input): A registers and opens tabs (pinned, renamed, in a group), B signs in and sees them in
  the sidebar section under its own tabs and in the "Tabs from other devices" sheet, B sends a page to A, A shows the received-tab card and opening it deletes the
  message on the server, then the account is deleted. Needs a reachable Veyra Sync server 0.2.1 or newer with
  registration open (-Server): a throwaway container (see server/veyra-sync/README.md) or the live server; the
  account is called veyratest-<random> and is deleted at the end of a passing run. Two windows appear on screen for
  about a minute. Screenshots of the sidebar (light and dark) go to -ShotsDir when given.

.EXAMPLE
  powershell -File tests/sync/sync_tabs_e2e.ps1 -ExePath E:\veyra_wt\synctabs\app\Release\veyra.exe -Server http://100.74.232.97:8791/ -ShotsDir E:\veyra_wt\synctabs_shots
#>
[CmdletBinding()]
param(
  [string] $ExePath = '',
  [Parameter(Mandatory)] [string] $Server,
  [string] $ShotsDir = '',
  # Test-only CDP ports (0: any free port), e.g. when several test runs share the machine.
  [int] $PortA = 0,
  [int] $PortB = 0,
  # The test account name (default veyratest-<random>), e.g. veyratest-<helper>-<random> from run_all_win.ps1.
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
$user = if ($User) { $User } else { 'veyratest-' + -join ((1..8) | ForEach-Object { [char[]]'abcdefghijkmnpqrstuvwxyz23456789' | Get-Random }) }

$rootA = New-VeyraTempDir -Prefix 'tabsA'
$rootB = New-VeyraTempDir -Prefix 'tabsB'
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
  Write-Host "== tabs phase: $user on $Server"
  & node @nodeArgs --no-warnings (Join-Path $PSScriptRoot 'sync_tabs_cdp.mjs') $portA $portB $Server $user $ShotsDir
  $code = $LASTEXITCODE
  if ($code -ne 0) { Write-Host "FAILED: the test account $user may be left on the server (veyra-sync admin delete-account $user)" }
} finally {
  if ($b) { [void](Stop-VeyraIsolated -Launch $b) }
  [void](Stop-VeyraIsolated -Launch $a)
  [void](Remove-VeyraTempDir $rootA)
  [void](Remove-VeyraTempDir $rootB)
}
exit $code
