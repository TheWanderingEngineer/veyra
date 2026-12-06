<#
.SYNOPSIS
  End-to-end check of Shields v2. Covers: SHLD-006 (scriptlets, procedural and generic cosmetic filters,
  $removeparam), SHLD-007 (element picker, custom rules, hidden elements and undo), SHLD-001 (network blocking).

.DESCRIPTION
  Starts the build's veyra.exe on a fresh profile under the temp folder with the test-only loopback CDP port
  (TST-003, test builds: win-x64-dev or *-debug), extra filter rules from tests/shields/fixtures/rules.txt
  (--veyra-test-shields-rules) and *.shields.test mapped to 127.0.0.1 (--host-resolver-rules), then
  tests/shields/shields_cdp.mjs serves the fixture page and drives the tabs with CDP events (nothing is sent to
  the desktop). No network: every page is local. The window appears on screen while it runs (about 40 s).

.EXAMPLE
  powershell -File tests/shields/shields_v2_e2e.ps1 -ExePath E:\veyra_wt\shields2\app\Release\veyra.exe -ShotsDir E:\veyra_wt\shields2_shots
#>
[CmdletBinding()]
param(
  [string] $ExePath = '',
  [string] $ShotsDir = ''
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
$rules = Join-Path $PSScriptRoot 'fixtures\rules.txt'

$root = New-VeyraTempDir -Prefix 'shields'
$launch = Start-VeyraIsolated -ExePath $exe -ProfileRoot $root -ExtraArgs @(
  "--veyra-test-remote-debugging-port=$cdpPort", "--veyra-test-shields-rules=$rules", '--veyra-shields-no-update',
  '--host-resolver-rules=MAP *.test 127.0.0.1', '--disable-backgrounding-occluded-windows')
$code = 1
try {
  Assert-VeyraProfileIsolated -Launch $launch -ProfileRoot $root
  if (-not (Wait-VeyraWindow -Launch $launch -TimeoutSec 60)) { throw 'no window' }
  $major = [int]((& node --version).TrimStart('v').Split('.')[0])
  $nodeArgs = @()
  if ($major -lt 22) { $nodeArgs += '--experimental-websocket' }
  & node @nodeArgs --no-warnings (Join-Path $PSScriptRoot 'shields_cdp.mjs') $cdpPort $fixturePort $ShotsDir
  $code = $LASTEXITCODE
} finally {
  [void](Stop-VeyraIsolated -Launch $launch)
  # Keep the browser log with the screenshots (SHIELDSTEST lines help when a check fails).
  $log = Join-Path $root 'veyra_debug.log'
  if ($ShotsDir -and (Test-Path $log)) {
    New-Item -ItemType Directory -Force $ShotsDir | Out-Null
    Copy-Item $log (Join-Path $ShotsDir 'veyra_debug.log') -Force
  }
  [void](Remove-VeyraTempDir $root)
}
exit $code
