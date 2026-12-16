<#
.SYNOPSIS
  Task manager (veyra://task-manager) end to end on a fresh, isolated profile, fully offline (local fixture pages).
  Covers: MEM-007 (the rows and their kinds, memory and CPU against Windows' own numbers, sorting and keys, ending a
  tab's renderer and the crashed page, refusals, no work while hidden or closed, open / close 20 times).

.DESCRIPTION
  Starts veyra.exe with the test-only CDP port and runs taskmanager_cdp.mjs (bridge commands from the sidebar and the
  task manager page; no OS input). Prints the numbers Veyra shows next to Get-Process and the private working set
  counter (what Task Manager's "Memory" column shows) as INFO lines.

.EXAMPLE
  ./tests/taskmanager/taskmanager_e2e.ps1 -ExePath E:\veyra_wt\macnative\app\Release\veyra.exe -WorkDir E:\veyra_wt\tmp
#>
[CmdletBinding()]
param(
  [string] $ExePath = '',
  [string] $WorkDir = '',
  [int] $Port = 0,
  [switch] $KeepProfile
)

$ErrorActionPreference = 'Stop'
Import-Module (Join-Path $PSScriptRoot '..\security\VeyraTestCommon.psm1') -Force

$exe = Resolve-VeyraExe $ExePath
if (-not $Port) {
  $l = [System.Net.Sockets.TcpListener]::new([System.Net.IPAddress]::Loopback, 0)
  $l.Start(); $Port = $l.LocalEndpoint.Port; $l.Stop()
}
if ($WorkDir) {
  $profileRoot = Join-Path $WorkDir ('taskmanager-' + [guid]::NewGuid().ToString('N').Substring(0, 8))
  New-Item -ItemType Directory -Path $profileRoot -Force | Out-Null
} else {
  $profileRoot = New-VeyraTempDir -Prefix 'taskmanager'
}
Write-Host "Profile: $profileRoot (CDP port $Port)"
$major = [int]((& node --version).TrimStart('v').Split('.')[0])
$nodeArgs = @()
if ($major -lt 22) { $nodeArgs += '--experimental-websocket' }

$extra = @("--veyra-test-remote-debugging-port=$Port", '--disable-features=CalculateNativeWinOcclusion')
$code = 1
try {
  $launch = Start-VeyraIsolated -ExePath $exe -ProfileRoot $profileRoot -ExtraArgs $extra
  try {
    Assert-VeyraProfileIsolated -Launch $launch -ProfileRoot $profileRoot
    & node @nodeArgs --no-warnings (Join-Path $PSScriptRoot 'taskmanager_cdp.mjs') $Port win
    $code = $LASTEXITCODE
  } finally {
    [void](Stop-VeyraIsolated -Launch $launch)
  }
} finally {
  if (-not $KeepProfile) { [void](Remove-VeyraTempDir $profileRoot) }
}
Write-Host ("Task manager end-to-end check: " + $(if ($code -eq 0) { 'PASS' } else { 'FAIL' }))
exit $code
