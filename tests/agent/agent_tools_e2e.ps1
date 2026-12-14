<#
.SYNOPSIS
  Agent Connector, Veyra-feature tools end to end (AGT-030..AGT-034) on a fresh, isolated profile.

.DESCRIPTION
  Starts veyra.exe with the test-only CDP port; tests/agent/agent_tools_cdp.mjs turns the connector on from the
  sidebar (agent.set, agent.token), then acts as an MCP client over HTTP and calls every tool group: favorites,
  history, downloads, reading list and reader view, workspace documents (and their pages), settings, Shields,
  sync, ambient sounds, the Quick Wheel, palette commands; approval cards are answered through agent.answer and
  their text is checked. Test pages come from a loopback server in the script (no internet).
  -Server: a THROWAWAY veyra-sync (never the live one) for the Vault / Stash / sync success paths; a veyratest-*
  account is created and deleted (-User names it; default veyratest-<random>). Without it, those tools must tell the
  user to sign in. A -Server that does not answer /healthz stops the run at once with a clear message (exit 2).

.EXAMPLE
  ./tests/agent/agent_tools_e2e.ps1 -ExePath E:\veyra_wt\agenttools\app\Release\veyra.exe -WorkDir E:\veyra_wt\tmp
#>
[CmdletBinding()]
param(
  [string] $ExePath = '',
  [string] $WorkDir = '',
  [string] $Server = '',
  [string] $User = '',
  [switch] $KeepProfile
)

$ErrorActionPreference = 'Stop'
Import-Module (Join-Path $PSScriptRoot '..\security\VeyraTestCommon.psm1') -Force

$exe = Resolve-VeyraExe $ExePath
if ($Server) {
  $up = $false
  try { $up = (Invoke-WebRequest -UseBasicParsing -TimeoutSec 5 -Uri ($Server.TrimEnd('/') + '/healthz')).StatusCode -eq 200 } catch { }
  if (-not $up) {
    Write-Host "FAIL  no sync server answers at $Server (/healthz). This run needs a THROWAWAY veyra-sync there:"
    Write-Host '      see docs/HANDBOOK.md section 4 "vault" (run_all_win.ps1 expects it on 100.74.232.97:8791).'
    exit 2
  }
}
function Get-FreePort {
  $l = [System.Net.Sockets.TcpListener]::new([System.Net.IPAddress]::Loopback, 0)
  $l.Start(); $p = $l.LocalEndpoint.Port; $l.Stop(); return $p
}
if ($WorkDir) {
  $profileRoot = Join-Path $WorkDir ('agenttools-' + [guid]::NewGuid().ToString('N').Substring(0, 8))
  New-Item -ItemType Directory -Path $profileRoot -Force | Out-Null
} else {
  $profileRoot = New-VeyraTempDir -Prefix 'agenttools'
}
Write-Host "Profile: $profileRoot"
$major = [int]((& node --version).TrimStart('v').Split('.')[0])
$nodeArgs = @()
if ($major -lt 22) { $nodeArgs += '--experimental-websocket' }

$port = Get-FreePort
$extra = @("--veyra-test-remote-debugging-port=$port", '--disable-features=CalculateNativeWinOcclusion',
           '--veyra-shields-no-update')
if ($Server) { $extra += '--veyra-start-url=veyra://settings/' }
$launch = Start-VeyraIsolated -ExePath $exe -ProfileRoot $profileRoot -ExtraArgs $extra
$code = 1
try {
  Assert-VeyraProfileIsolated -Launch $launch -ProfileRoot $profileRoot
  $scriptArgs = @($port, 'win')
  if ($Server) { $scriptArgs += $Server; if ($User) { $scriptArgs += $User } }
  & node @nodeArgs --no-warnings (Join-Path $PSScriptRoot 'agent_tools_cdp.mjs') @scriptArgs | ForEach-Object { Write-Host $_ }
  $code = $LASTEXITCODE
} finally {
  [void](Stop-VeyraIsolated -Launch $launch)
}
if (-not $KeepProfile) { [void](Remove-VeyraTempDir $profileRoot) }
Write-Host ("Agent tools end-to-end check: " + $(if ($code -eq 0) { 'PASS' } else { 'FAIL' }))
exit $code
