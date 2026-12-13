<#
.SYNOPSIS
  Workspace tabs end to end on a fresh, isolated profile, fully offline: WRK-001 (the sidebar's right-click "new"
  menu, every kind opens a new document in a tab, Customize, the workspace.* commands, the tabs behave like tabs:
  rename, pin, history, sleep and wake, move to a new window, reopen closed, session restore) and WRK-006 (the
  Pomodoro page, when the build has it: runs, rings on time in the background, timeline, resumes).

.DESCRIPTION
  Two runs of veyra.exe with the test-only CDP port on one profile, driven by workspace_cdp.mjs (bridge commands and
  DevTools Input events into the sidebar and the pages, never OS input):
    main     everything above; ends by setting the startup mode to "continue" and quitting.
    restart  the documents' tabs come back (pinned, names) with their data.
  -WorkDir puts the profile there instead of %TEMP%. -ShotsDir saves pictures of the sidebar's submenu flyouts.

.EXAMPLE
  ./tests/workspace/workspace_e2e.ps1 -ExePath E:\veyra_wt\wscore\app\Release\veyra.exe -WorkDir E:\veyra_wt\tmp
#>
[CmdletBinding()]
param(
  [string] $ExePath = '',
  [string] $WorkDir = '',
  [string] $ShotsDir = '',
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
  $profileRoot = Join-Path $WorkDir ('workspace-' + [guid]::NewGuid().ToString('N').Substring(0, 8))
  New-Item -ItemType Directory -Path $profileRoot -Force | Out-Null
} else {
  $profileRoot = New-VeyraTempDir -Prefix 'workspace'
}
Write-Host "Profile: $profileRoot"
$major = [int]((& node --version).TrimStart('v').Split('.')[0])
$nodeArgs = @()
if ($major -lt 22) { $nodeArgs += '--experimental-websocket' }

$codes = @()
$ids = '{}'
foreach ($phase in @('main', 'restart')) {
  $port = Get-FreePort
  $extra = @("--veyra-test-remote-debugging-port=$port", '--disable-features=CalculateNativeWinOcclusion')
  Write-Host "--- phase $phase (CDP port $port)"
  $launch = Start-VeyraIsolated -ExePath $exe -ProfileRoot $profileRoot -ExtraArgs $extra
  $code = 1
  try {
    if ($phase -eq 'main') { Assert-VeyraProfileIsolated -Launch $launch -ProfileRoot $profileRoot }
    $env:VEYRA_WS_IDS = $ids
    $env:VEYRA_SHOTS_DIR = $ShotsDir
    & node @nodeArgs --no-warnings (Join-Path $PSScriptRoot 'workspace_cdp.mjs') $port win $phase | ForEach-Object {
      Write-Host $_
      if ($_ -match '^IDS (.*)$') { $script:ids = $Matches[1] }
    }
    $code = $LASTEXITCODE
    if (-not (Test-Path -LiteralPath (Join-Path $profileRoot 'User Data\Default\workspace.db')) -and
        -not (Get-ChildItem -LiteralPath $profileRoot -Recurse -Filter 'workspace.db' -ErrorAction SilentlyContinue)) {
      Write-Host 'FAIL  workspace.db is in the profile'; $code = 1
    }
    if ($phase -eq 'main') {
      if (-not $launch.Process.WaitForExit(30000)) { Write-Host 'FAIL  the browser did not quit'; $code = 1 }
    }
  } finally {
    [void](Stop-VeyraIsolated -Launch $launch)
  }
  $codes += $code
  if ($code -ne 0) { break }
}
Remove-Item Env:VEYRA_WS_IDS -ErrorAction SilentlyContinue
Remove-Item Env:VEYRA_SHOTS_DIR -ErrorAction SilentlyContinue
if (-not $KeepProfile) { [void](Remove-VeyraTempDir $profileRoot) }
$ok = ($codes.Count -eq 2) -and -not ($codes | Where-Object { $_ -ne 0 })
Write-Host ("Workspace tabs end-to-end check: " + $(if ($ok) { 'PASS' } else { 'FAIL' }))
exit $(if ($ok) { 0 } else { 1 })
