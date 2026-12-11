<#
.SYNOPSIS
  Veyra Agent Connector end to end (AGT-001..AGT-014) with the official MCP TypeScript clients.

.DESCRIPTION
  Starts tests/agent/agent_server.mjs (fixture pages on 127.0.0.1) and the build's veyra.exe on a fresh profile
  with a test-only loopback CDP port and veyra://settings/ as its start page. tests/agent/agent_e2e.mjs turns the
  connector on through the Settings page's bridge, then drives Veyra as an MCP client: the HTTP gate (token,
  Origin, Host, sizes), the initialize-based SDK 1.x and the stateless 2026-07-28 SDK 2.x clients, page and tab
  tools on the fixtures, approvals (answered through Settings), both browsing modes, private-window invisibility,
  the stdio shim, Stop. Needs `npm ci` in tests/agent once (dev-only; never shipped).
  Two windows appear (the owner's test window and Claude's window) for about a minute. The profile is deleted.

.EXAMPLE
  powershell -File tests/agent/agent_e2e.ps1 -ExePath E:\veyra_wt\agent\app\Release\veyra.exe -ShotsDir E:\veyra_wt\agent_shots
#>
[CmdletBinding()]
param(
  [string] $ExePath = '',
  [string] $ShotsDir = ''
)

$ErrorActionPreference = 'Stop'
Import-Module (Join-Path $PSScriptRoot '..\security\VeyraTestCommon.psm1') -Force
$exe = Resolve-VeyraExe $ExePath
if (-not (Test-Path (Join-Path $PSScriptRoot 'node_modules\@modelcontextprotocol\sdk'))) {
  throw 'Run "npm ci" in tests/agent first (dev-only MCP clients).'
}

function Get-FreePort {
  $l = [System.Net.Sockets.TcpListener]::new([System.Net.IPAddress]::Loopback, 0)
  $l.Start(); $p = $l.LocalEndpoint.Port; $l.Stop(); return $p
}
$cdp = Get-FreePort
$mcp = Get-FreePort
$root = New-VeyraTempDir -Prefix 'agent'
$work = New-VeyraTempDir -Prefix 'agent-work'
$portFile = Join-Path $work 'port.txt'
$major = [int]((& node --version).TrimStart('v').Split('.')[0])
$nodeArgs = @()
if ($major -lt 22) { $nodeArgs += '--experimental-websocket' }

$server = Start-Process -FilePath 'node' -ArgumentList @("`"$(Join-Path $PSScriptRoot 'agent_server.mjs')`"", '--port-file', "`"$portFile`"") -PassThru -WindowStyle Hidden
$v = $null
$code = 1
try {
  for ($i = 0; $i -lt 100 -and -not (Test-Path $portFile); $i++) { Start-Sleep -Milliseconds 100 }
  if (-not (Test-Path $portFile)) { throw 'fixture server did not start' }
  $base = "http://127.0.0.1:$((Get-Content $portFile -Raw).Trim())"
  $v = Start-VeyraIsolated -ExePath $exe -ProfileRoot $root -ExtraArgs @(
    "--veyra-test-remote-debugging-port=$cdp", '--disable-backgrounding-occluded-windows', '--veyra-start-url=veyra://settings/')
  Assert-VeyraProfileIsolated -Launch $v -ProfileRoot $root
  if (-not (Wait-VeyraWindow -Launch $v -TimeoutSec 60)) { throw 'no window' }
  Push-Location $PSScriptRoot
  try {
    & node @nodeArgs --no-warnings (Join-Path $PSScriptRoot 'agent_e2e.mjs') $cdp $mcp $base $root $exe $ShotsDir
    $code = $LASTEXITCODE
  } finally { Pop-Location }
} finally {
  if ($v) { [void](Stop-VeyraIsolated -Launch $v) }
  if ($server) { Stop-Process -Id $server.Id -Force -ErrorAction SilentlyContinue }
  [void](Remove-VeyraTempDir $root)
  [void](Remove-VeyraTempDir $work)
}
Write-Host $(if ($code -eq 0) { 'RESULT PASS' } else { 'RESULT FAIL' })
exit $code
