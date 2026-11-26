<#
.SYNOPSIS
  End-to-end check of key rotation (SYNC-027, docs/SYNC_PROTOCOL.md 3.6) with three browsers: A removes C with
  "Also lock the removed device out of future data", B follows the new key, C is removed, data and a saved password
  survive on A and B, veyra://sync-internals (SYNC-010) shows the new epoch and exports a redacted report.

.DESCRIPTION
  Starts the build's veyra.exe three times (A, B, C), each on a fresh profile under %TEMP% with
  --veyra-start-url=veyra://settings/ and its own test-only loopback CDP port (test builds: win-x64-dev or *-debug);
  tests/sync/sync_rotation_cdp.mjs drives them through the pages' bridge (no desktop input). Needs a Veyra Sync
  server 0.2.0 or newer with registration open (-Server), preferably a throwaway container. The account is called
  veyratest-<random> and is deleted at the end of a passing run. Three windows appear for about three minutes.

.EXAMPLE
  powershell -File tests/sync/sync_rotation_e2e.ps1 -ExePath E:\veyra_wt\syncgaps\app\Release\veyra.exe -Server http://100.74.232.97:8792/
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
$common = @('--disable-backgrounding-occluded-windows', '--veyra-start-url=veyra://settings/')
$launches = @()
$roots = @()
$ports = @()
$code = 1
try {
  foreach ($n in 'A', 'B', 'C') {
    $root = New-VeyraTempDir -Prefix "syncrot$n"
    $port = Get-FreePort
    $roots += $root
    $ports += $port
    $l = Start-VeyraIsolated -ExePath $exe -ProfileRoot $root -ExtraArgs (@("--veyra-test-remote-debugging-port=$port") + $common)
    $launches += $l
    Assert-VeyraProfileIsolated -Launch $l -ProfileRoot $root
    if (-not (Wait-VeyraWindow -Launch $l -TimeoutSec 60)) { throw "${n}: no window" }
  }
  $major = [int]((& node --version).TrimStart('v').Split('.')[0])
  $nodeArgs = @()
  if ($major -lt 22) { $nodeArgs += '--experimental-websocket' }
  Write-Host "== rotation: $user on $Server"
  & node @nodeArgs --no-warnings (Join-Path $PSScriptRoot 'sync_rotation_cdp.mjs') $ports[0] $ports[1] $ports[2] $Server $user
  $code = $LASTEXITCODE
  if ($code -ne 0) { Write-Host "FAILED: the test account $user may be left on the server (veyra-sync admin delete-account $user)" }
} finally {
  foreach ($l in $launches) { [void](Stop-VeyraIsolated -Launch $l) }
  foreach ($r in $roots) { [void](Remove-VeyraTempDir $r) }
}
exit $code
