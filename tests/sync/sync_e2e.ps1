<#
.SYNOPSIS
  End-to-end check of Veyra Sync accounts with two browsers. Covers: SYNC-022, SYNC-025, SYNC-026, SYNC-027,
  SYNC-029 and the round-11 account flows (docs/SYNC_ACCOUNTS_SPEC.md): register with recovery kit, weak password
  refused, sign in (wrong password refused), device list with verified certificates, sign out, pairing with a code
  and the 6-digit comparison, change password, forgot password with the recovery key, delete account, removed device.

.DESCRIPTION
  Starts the build's veyra.exe twice (A and B), each on a fresh profile under %TEMP% with
  --veyra-start-url=veyra://settings/ and its own test-only loopback CDP port (TST-003, test builds: win-x64-dev or
  *-debug); tests/sync/sync_cdp.mjs drives Settings -> Sync in both pages (no desktop input). Needs a reachable Veyra
  Sync server 0.2.0 or newer with registration open (-Server): the live server on the mini PC (inside the tailnet) or
  a throwaway container. The account is called veyratest-<random> and is deleted at the end of a passing run.
  Two windows appear on screen for about two minutes (Argon2id runs several times).

.EXAMPLE
  powershell -File tests/sync/sync_e2e.ps1 -ExePath E:\veyra_wt\syncengine\app\Release\veyra.exe -Server http://100.74.232.97:8788/
#>
[CmdletBinding()]
param(
  [string] $ExePath = '',
  [Parameter(Mandatory)] [string] $Server,
  [string] $ShotsDir = '',
  # accounts: the account flows through the UI; data: bookmarks, history, settings and a second profile between
  # the two devices; all: both (two test accounts).
  [ValidateSet('all', 'accounts', 'data')] [string] $Phase = 'all'
)

$ErrorActionPreference = 'Stop'
Import-Module (Join-Path $PSScriptRoot '..\security\VeyraTestCommon.psm1') -Force
$exe = Resolve-VeyraExe $ExePath

function Get-FreePort {
  $l = [System.Net.Sockets.TcpListener]::new([System.Net.IPAddress]::Loopback, 0)
  $l.Start(); $p = $l.LocalEndpoint.Port; $l.Stop(); return $p
}
$portA = Get-FreePort
$portB = Get-FreePort
$user = 'veyratest-' + -join ((1..8) | ForEach-Object { [char[]]'abcdefghijkmnpqrstuvwxyz23456789' | Get-Random })

$rootA = New-VeyraTempDir -Prefix 'syncA'
$rootB = New-VeyraTempDir -Prefix 'syncB'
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
  $code = 0
  if ($Phase -in 'all', 'accounts') {
    Write-Host "== accounts phase: $user on $Server"
    & node @nodeArgs --no-warnings (Join-Path $PSScriptRoot 'sync_cdp.mjs') $portA $portB $Server $user $ShotsDir
    if ($LASTEXITCODE -ne 0) { $code = 1; Write-Host "FAILED: the test account $user may be left on the server (veyra-sync admin delete-account $user)" }
  }
  if ($Phase -in 'all', 'data') {
    $user2 = $user + 'd'
    Write-Host "== data phase: $user2 on $Server"
    & node @nodeArgs --no-warnings (Join-Path $PSScriptRoot 'sync_data_cdp.mjs') $portA $portB $Server $user2
    if ($LASTEXITCODE -ne 0) { $code = 1; Write-Host "FAILED: the test account $user2 may be left on the server (veyra-sync admin delete-account $user2)" }
  }
} finally {
  if ($b) { [void](Stop-VeyraIsolated -Launch $b) }
  [void](Stop-VeyraIsolated -Launch $a)
  [void](Remove-VeyraTempDir $rootA)
  [void](Remove-VeyraTempDir $rootB)
}
exit $code
