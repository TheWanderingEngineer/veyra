<#
.SYNOPSIS
  Spaces (WS-002) and tab tidying (TAB-013) end to end on a fresh, isolated profile, fully offline.

.DESCRIPTION
  Two runs of veyra.exe with the test-only CDP port on one profile, driven by spaces_cdp.mjs (bridge commands,
  window commands and DevTools Input events into the sidebar page, never OS input; pages from a loopback server the
  script starts):
    main     one space at first (nothing changes); a new space; switching (buttons, commands, swipe); moving tabs
             (bridge, tab menu, drag onto a space button, a group, a pinned tab, several); undo across spaces;
             editing and deleting spaces; sort; the cleanup sheet; the automatic cleanup; private windows; then the
             startup mode "continue" and quit.
    restart  the spaces, their tabs, the shown space and the last-used times come back.
  -WorkDir puts the profile there instead of %TEMP%.

.EXAMPLE
  ./tests/spaces/spaces_e2e.ps1 -ExePath E:\veyra_wt\spaces\app\Release\veyra.exe -WorkDir E:\veyra_wt\tmp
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
  $profileRoot = Join-Path $WorkDir ('spaces-' + [guid]::NewGuid().ToString('N').Substring(0, 8))
  New-Item -ItemType Directory -Path $profileRoot -Force | Out-Null
} else {
  $profileRoot = New-VeyraTempDir -Prefix 'spaces'
}
$pagesPort = Get-FreePort  # The same page addresses in both runs (the session restores them).
Write-Host "Profile: $profileRoot (pages port $pagesPort)"
$major = [int]((& node --version).TrimStart('v').Split('.')[0])
$nodeArgs = @()
if ($major -lt 22) { $nodeArgs += '--experimental-websocket' }

$codes = @()
foreach ($phase in @('main', 'restart')) {
  $port = Get-FreePort
  $extra = @("--veyra-test-remote-debugging-port=$port", '--disable-features=CalculateNativeWinOcclusion')
  Write-Host "--- phase $phase (CDP port $port)"
  $launch = Start-VeyraIsolated -ExePath $exe -ProfileRoot $profileRoot -ExtraArgs $extra
  $code = 1
  try {
    if ($phase -eq 'main') { Assert-VeyraProfileIsolated -Launch $launch -ProfileRoot $profileRoot }
    & node @nodeArgs --no-warnings (Join-Path $PSScriptRoot 'spaces_cdp.mjs') $port win $phase $pagesPort
    $code = $LASTEXITCODE
    if ($phase -eq 'main') {
      # The script quit the browser (app.quit): the session is saved for the restart.
      if (-not $launch.Process.WaitForExit(30000)) { Write-Host 'FAIL  the browser did not quit'; $code = 1 }
    }
  } finally {
    [void](Stop-VeyraIsolated -Launch $launch)
  }
  $codes += $code
  if ($code -ne 0) { break }
}
if (-not $KeepProfile) { [void](Remove-VeyraTempDir $profileRoot) }
$ok = ($codes.Count -eq 2) -and -not ($codes | Where-Object { $_ -ne 0 })
Write-Host ("Spaces end-to-end check: " + $(if ($ok) { 'PASS' } else { 'FAIL' }))
exit $(if ($ok) { 0 } else { 1 })
