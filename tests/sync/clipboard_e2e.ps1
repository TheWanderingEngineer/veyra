<#
.SYNOPSIS
  End-to-end check of the universal clipboard (SYNC-019) with two browsers.

.DESCRIPTION
  Starts the build's veyra.exe twice (A and B), each on a fresh profile with --veyra-start-url=veyra://settings/, its
  own test-only loopback CDP port and its own in-memory clipboard (--veyra-clipboard-test: the two instances never
  touch the real clipboard or each other's), with the item lifetime shortened to -LifetimeSec
  (--veyra-clipboard-lifetime-test). tests/sync/clipboard_cdp.mjs drives Settings -> Sync of both windows through the
  page's own bridge (no desktop input): A registers, B signs in; text, a link and images go both ways (latency
  printed as LATENCY lines); copies from private windows, the password manager, concealed copies and other apps (the
  option off) are not shared; a newer local copy wins; an expired item is not applied; the per-type switch; then the
  account is deleted. Needs test builds (win-x64-dev or *-debug) and a reachable Veyra Sync server with registration
  open (-Server), e.g. a throwaway container; the account is called veyratest-clip-<random> and is deleted at the end
  of a passing run. Two windows appear on screen for about two minutes.

.EXAMPLE
  powershell -File tests/sync/clipboard_e2e.ps1 -ExePath E:/veyra_wt/syncsys/app/Release/veyra.exe -Server http://100.74.232.97:8793/
#>
[CmdletBinding()]
param(
  [string] $ExePath = '',
  [Parameter(Mandatory)] [string] $Server,
  [string] $User = '',
  [int] $LifetimeSec = 20,
  # Test-only CDP ports (0: any free port), e.g. when several test runs share the machine.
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
$user = if ($User) { $User } else { 'veyratest-clip-' + -join ((1..6) | ForEach-Object { [char[]]'abcdefghijkmnpqrstuvwxyz23456789' | Get-Random }) }

$rootA = New-VeyraTempDir -Prefix 'clipA'
$rootB = New-VeyraTempDir -Prefix 'clipB'
$common = @('--disable-backgrounding-occluded-windows', '--veyra-start-url=veyra://settings/', '--veyra-clipboard-test',
  "--veyra-clipboard-lifetime-test=$($LifetimeSec * 1000)")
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
  Write-Host "== universal clipboard: $user on $Server"
  & node @nodeArgs --no-warnings (Join-Path $PSScriptRoot 'clipboard_cdp.mjs') $portA $portB $Server $user ($LifetimeSec * 1000)
  $code = $LASTEXITCODE
  if ($code -ne 0) { Write-Host "FAILED: the test account $user may be left on the server (veyra-sync admin delete-account $user)" }
} finally {
  if ($b) { [void](Stop-VeyraIsolated -Launch $b) }
  [void](Stop-VeyraIsolated -Launch $a)
  [void](Remove-VeyraTempDir $rootA)
  [void](Remove-VeyraTempDir $rootB)
}
exit $code
