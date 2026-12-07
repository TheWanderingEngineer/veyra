<#
.SYNOPSIS
  End-to-end check of Shields v3. Covers: SEC-023 (pop-up, pop-under and click-hijack blocking), SHLD-002 (filter
  lists added by address), SHLD-007 (the "Hidden · Undo" placeholder after Hide element).

.DESCRIPTION
  Starts the build's veyra.exe on a fresh profile under the temp folder (or -TempRoot) with the test-only loopback
  CDP port (TST-003, test builds: win-x64-dev or *-debug), extra filter rules from tests/shields/fixtures/rules_v3.txt
  (--veyra-test-shields-rules), http:// list addresses allowed for the local list server
  (--veyra-test-shields-http-lists) and *.test mapped to 127.0.0.1 (--host-resolver-rules), then
  tests/shields/shields_v3_cdp.mjs serves the fixture pages and drives the tabs with CDP events (nothing is sent to
  the desktop). No network: every page and list is local. The window appears on screen while it runs (about 1 min).

.EXAMPLE
  powershell -File tests/shields/shields_v3_e2e.ps1 -ExePath E:\veyra_wt\shields3\app\Release\veyra.exe -ShotsDir E:\veyra_wt\shields3_shots
#>
[CmdletBinding()]
param(
  [string] $ExePath = '',
  [string] $ShotsDir = '',
  [string] $TempRoot = ''
)

$ErrorActionPreference = 'Stop'
Import-Module (Join-Path $PSScriptRoot '..\security\VeyraTestCommon.psm1') -Force
$exe = Resolve-VeyraExe $ExePath

function Get-FreePort {
  $l = [System.Net.Sockets.TcpListener]::new([System.Net.IPAddress]::Loopback, 0)
  $l.Start(); $p = $l.LocalEndpoint.Port; $l.Stop(); return $p
}
$cdpPort = Get-FreePort
$fixturePort = Get-FreePort
$rules = Join-Path $PSScriptRoot 'fixtures\rules_v3.txt'

if ($TempRoot) {
  $root = Join-Path $TempRoot ('veyra-test-shields3-' + [guid]::NewGuid().ToString('N').Substring(0, 12))
  New-Item -ItemType Directory -Force $root | Out-Null
} else {
  $root = New-VeyraTempDir -Prefix 'shields3'
}
$launch = Start-VeyraIsolated -ExePath $exe -ProfileRoot $root -ExtraArgs @(
  "--veyra-test-remote-debugging-port=$cdpPort", "--veyra-test-shields-rules=$rules", '--veyra-shields-no-update',
  '--veyra-test-shields-http-lists', '--host-resolver-rules=MAP *.test 127.0.0.1', '--disable-backgrounding-occluded-windows')
$code = 1
try {
  Assert-VeyraProfileIsolated -Launch $launch -ProfileRoot $root
  if (-not (Wait-VeyraWindow -Launch $launch -TimeoutSec 60)) { throw 'no window' }
  $major = [int]((& node --version).TrimStart('v').Split('.')[0])
  $nodeArgs = @()
  if ($major -lt 22) { $nodeArgs += '--experimental-websocket' }
  & node @nodeArgs --no-warnings (Join-Path $PSScriptRoot 'shields_v3_cdp.mjs') $cdpPort $fixturePort $ShotsDir
  $code = $LASTEXITCODE
} finally {
  [void](Stop-VeyraIsolated -Launch $launch)
  $log = Join-Path $root 'veyra_debug.log'
  if ($ShotsDir -and (Test-Path $log)) {
    New-Item -ItemType Directory -Force $ShotsDir | Out-Null
    Copy-Item $log (Join-Path $ShotsDir 'veyra_debug.log') -Force
  }
  [void](Remove-VeyraTempDir $root)
}
exit $code
