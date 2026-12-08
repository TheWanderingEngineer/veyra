<#
.SYNOPSIS
  The Mind map page (WRK-004) end to end on a fresh, isolated profile, fully offline: a new map, Tab / Enter add
  topics, both sides used, Space folds, a mouse drag re-parents, undo / redo, arrows, Delete, the note, wheel zoom
  and fit, PNG and SVG export (files in a test download folder), saved and kept across a reload, two tabs of one
  map in step, bad stored data, and the map back after a restart.

.DESCRIPTION
  Two runs of veyra.exe with the test-only CDP port on one profile, driven by mindmap_cdp.mjs (bridge commands and
  DevTools Input events into the page, never OS input). Downloads go to a folder in the run's profile root
  (--veyra-download-dir, test builds only).
    main     everything above; ends by setting the startup mode to "continue" and quitting.
    restart  the map's tab comes back with its topics.
  -WorkDir puts the profile there instead of %TEMP%.

.EXAMPLE
  ./tests/workspace/mindmap_e2e.ps1 -ExePath E:\veyra_wt\kanban\app\Release\veyra.exe -WorkDir E:\veyra_wt\tmp
#>
[CmdletBinding()]
param(
  [string] $ExePath = '',
  [string] $WorkDir = '',
  [switch] $KeepProfile
)

$ErrorActionPreference = 'Stop'
Import-Module (Join-Path $PSScriptRoot '..\security\VeyraTestCommon.psm1') -Force

$exe = Resolve-VeyraExe $ExePath
function Get-FreePort {
  $l = [System.Net.Sockets.TcpListener]::new([System.Net.IPAddress]::Loopback, 0)
  $l.Start(); $p = $l.LocalEndpoint.Port; $l.Stop(); return $p
}
if ($WorkDir) {
  $profileRoot = Join-Path $WorkDir ('mindmap-' + [guid]::NewGuid().ToString('N').Substring(0, 8))
  New-Item -ItemType Directory -Path $profileRoot -Force | Out-Null
} else {
  $profileRoot = New-VeyraTempDir -Prefix 'mindmap'
}
$dlDir = Join-Path $profileRoot 'downloads'
New-Item -ItemType Directory -Path $dlDir -Force | Out-Null
Write-Host "Profile: $profileRoot"
$major = [int]((& node --version).TrimStart('v').Split('.')[0])
$nodeArgs = @()
if ($major -lt 22) { $nodeArgs += '--experimental-websocket' }

$codes = @()
$ids = '{}'
foreach ($phase in @('main', 'restart')) {
  $port = Get-FreePort
  $extra = @("--veyra-test-remote-debugging-port=$port", '--disable-features=CalculateNativeWinOcclusion', '--veyra-shields-no-update',
    "--veyra-download-dir=$dlDir")
  Write-Host "--- phase $phase (CDP port $port)"
  $launch = Start-VeyraIsolated -ExePath $exe -ProfileRoot $profileRoot -ExtraArgs $extra
  $code = 1
  try {
    if ($phase -eq 'main') { Assert-VeyraProfileIsolated -Launch $launch -ProfileRoot $profileRoot }
    $env:VEYRA_MM_IDS = $ids
    & node @nodeArgs --no-warnings (Join-Path $PSScriptRoot 'mindmap_cdp.mjs') $port win $phase $dlDir | ForEach-Object {
      Write-Host $_
      if ($_ -match '^IDS (.*)$') { $script:ids = $Matches[1] }
    }
    $code = $LASTEXITCODE
    if ($phase -eq 'main') {
      if (-not $launch.Process.WaitForExit(30000)) { Write-Host 'FAIL  the browser did not quit'; $code = 1 }
    }
  } finally {
    [void](Stop-VeyraIsolated -Launch $launch)
  }
  $codes += $code
  if ($code -ne 0) { break }
}
Remove-Item Env:VEYRA_MM_IDS -ErrorAction SilentlyContinue
if (-not $KeepProfile) { [void](Remove-VeyraTempDir $profileRoot) }
$ok = ($codes.Count -eq 2) -and -not ($codes | Where-Object { $_ -ne 0 })
Write-Host ("Mind map end-to-end check: " + $(if ($ok) { 'PASS' } else { 'FAIL' }))
exit $(if ($ok) { 0 } else { 1 })
