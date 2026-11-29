<#
.SYNOPSIS
  End-to-end check that a keystore that refuses the sync keys is not treated as lost keys (KNOWN_GAPS #16), and
  that an install whose keys are really gone removes its old enrollment after signing in again.

.DESCRIPTION
  One veyra.exe (test build: win-x64-dev or *-debug) on a fresh profile under %TEMP%, driven over its test-only CDP
  port by tests/sync/sync_keystore_cdp.mjs (no desktop input), against a Veyra Sync server (-Server):
    1. register a veyratest-<random> account;
    2. restart with --veyra-keystore-locked-test and <user data>\keystore-locked.test (every keystore read is
       refused, as the macOS Keychain does after an update): sync shows the error and "Try again", keeps the
       enrollment, the keystore files are untouched, passwords are in the "keystore" state;
    3. delete the lock file, click "Try again": the same enrollment syncs again;
    4. restart after deleting the sync.* keystore files (keys really gone): signed out; sign in again: a new
       enrollment, and the old one is removed from the account automatically;
    5. delete the test account.
  Each restart is graceful (WM_CLOSE to Veyra's own window). The window is on screen for about two minutes.

.EXAMPLE
  powershell -File tests/sync/sync_keystore_e2e.ps1 -ExePath E:\veyra_wt\syncdev\app\Release\veyra.exe -Server http://100.74.232.97:8788/
#>
[CmdletBinding()]
param(
  [string] $ExePath = '',
  [Parameter(Mandatory)] [string] $Server
)

$ErrorActionPreference = 'Stop'
Import-Module (Join-Path $PSScriptRoot '..\security\VeyraTestCommon.psm1') -Force
$exe = Resolve-VeyraExe $ExePath

function Get-FreePort {
  $l = [System.Net.Sockets.TcpListener]::new([System.Net.IPAddress]::Loopback, 0)
  $l.Start(); $p = $l.LocalEndpoint.Port; $l.Stop(); return $p
}
$user = 'veyratest-' + -join ((1..8) | ForEach-Object { [char[]]'abcdefghijkmnpqrstuvwxyz23456789' | Get-Random })
$password = 'copper meadow 31 hums'
$root = New-VeyraTempDir -Prefix 'synckeys'
$major = [int]((& node --version).TrimStart('v').Split('.')[0])
$nodeArgs = @()
if ($major -lt 22) { $nodeArgs += '--experimental-websocket' }
$cdp = Join-Path $PSScriptRoot 'sync_keystore_cdp.mjs'
$script:failures = 0
$script:launch = $null

function Start-Run([string[]] $extra = @()) {
  $port = Get-FreePort
  $argv = @("--veyra-test-remote-debugging-port=$port", '--disable-backgrounding-occluded-windows', '--veyra-start-url=veyra://settings/') + $extra
  $script:launch = Start-VeyraIsolated -ExePath $exe -ProfileRoot $root -ExtraArgs $argv
  Assert-VeyraProfileIsolated -Launch $script:launch -ProfileRoot $root
  if (-not (Wait-VeyraWindow -Launch $script:launch -TimeoutSec 60)) { throw 'no window' }
  return $port
}
function Stop-Run {
  if ($script:launch) { Write-Host "   (stopped: $(Stop-VeyraIsolated -Launch $script:launch))" }
  $script:launch = $null
}
function Invoke-Phase([int] $port, [string] $phase, [string] $device = '') {
  Write-Host "== $phase"
  $out = & node @nodeArgs --no-warnings $cdp $port $phase $Server $user $password $device
  $out | ForEach-Object { Write-Host $_ }
  if ($LASTEXITCODE -ne 0) { $script:failures++ }
  $line = $out | Where-Object { $_ -like 'DEVICE *' } | Select-Object -Last 1
  if ($line) { return $line.Substring(7).Trim() }
  return ''
}
function Find-KeystoreDir {
  $d = Get-ChildItem -LiteralPath $root -Recurse -Directory -Filter 'Keystore' -ErrorAction SilentlyContinue |
    Where-Object { Test-Path (Join-Path $_.FullName 'item-sync.ark.dpapi') } | Select-Object -First 1
  if (-not $d) { throw "no Keystore folder with sync keys under $root" }
  return $d.FullName
}
function Get-KeystoreHashes([string] $dir) {
  return (Get-ChildItem -LiteralPath $dir -File | Sort-Object Name | ForEach-Object { "$($_.Name)=$((Get-FileHash -LiteralPath $_.FullName).Hash)" }) -join ';'
}
function Check([bool] $ok, [string] $what) {
  Write-Host ("{0}  {1}" -f ($(if ($ok) { 'PASS' } else { 'FAIL' })), $what)
  if (-not $ok) { $script:failures++ }
}

$registered = $false
try {
  Write-Host "Account $user on $Server"
  $port = Start-Run
  $device = Invoke-Phase $port 'register'
  $registered = $device -ne ''
  Check $registered 'registered, device id known'
  Stop-Run
  if (-not $registered) { throw 'registration failed' }

  $keystore = Find-KeystoreDir
  $lockFile = Join-Path (Split-Path -Parent $keystore) 'keystore-locked.test'
  $before = Get-KeystoreHashes $keystore
  New-Item -ItemType File -Path $lockFile -Force | Out-Null
  $port = Start-Run @('--veyra-keystore-locked-test')
  [void](Invoke-Phase $port 'locked' $device)
  Check ((Get-KeystoreHashes $keystore) -eq $before) 'keystore files untouched while refused'
  Remove-Item -LiteralPath $lockFile -Force
  [void](Invoke-Phase $port 'unlock' $device)
  Stop-Run

  Get-ChildItem -LiteralPath $keystore -File -Filter 'item-sync.*' | Remove-Item -Force
  $port = Start-Run
  $newDevice = Invoke-Phase $port 'missing' $device
  Check ($newDevice -ne '' -and $newDevice -ne $device) 'signed in again with a new enrollment'
  $failedBefore = $script:failures
  [void](Invoke-Phase $port 'cleanup')
  if ($script:failures -eq $failedBefore) { $registered = $false }
  Stop-Run
} catch {
  Write-Host "ERROR: $_"
  $script:failures++
} finally {
  Stop-Run
  [void](Remove-VeyraTempDir $root)
}
if ($registered) { Write-Host "The test account $user may be left on the server (veyra-sync admin delete-account $user)" }
Write-Host $(if ($script:failures) { "FAILED ($script:failures)" } else { 'ALL PASSED' })
exit $(if ($script:failures) { 1 } else { 0 })
