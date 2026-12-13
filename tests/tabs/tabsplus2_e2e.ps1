<#
.SYNOPSIS
  Tabs pack 2 end to end on a fresh, isolated profile, fully offline. Covers: TAB-016 (undo close / close others /
  move / group / ungroup / delete group / pin / move to a new window, the one undo toast, the tab menu's "Undo …"),
  TAB-017 (ghost tabs: mark, hover card, no history, "send tab" refused, menu entries, expiry on the test-only clock,
  across a restart), TAB-018 (shorter titles in the row, the full one in the hover card, the setting), TAB-008 (the
  hover card picture is the page), Settings > Tabs.

.DESCRIPTION
  Two runs of veyra.exe with the test-only CDP port on one profile, driven by tabsplus2_cdp.mjs (bridge commands and
  DevTools Input events into the sidebar page, never OS input; pages from a loopback server the script starts):
    main     everything above; ends by making two ghost tabs (1 day, 1 month), setting the startup mode to
             "continue" and quitting.
    restart  started with --veyra-ghost-test-minutes=1500 (25 hours later for the ghost clocks, VEYRA_TEST_HOOKS):
             the 1-day ghost is dropped before it loads, the 1-month ghost comes back as a ghost.
  -WorkDir puts the profile there instead of %TEMP%.

  -ShotsDir saves a picture of the tab menu's "Close after" flyout (UI-052).

.EXAMPLE
  ./tests/tabs/tabsplus2_e2e.ps1 -ExePath E:\veyra_wt\tabs\app\Release\veyra.exe -WorkDir E:\veyra_wt\tmp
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
  $profileRoot = Join-Path $WorkDir ('tabsplus2-' + [guid]::NewGuid().ToString('N').Substring(0, 8))
  New-Item -ItemType Directory -Path $profileRoot -Force | Out-Null
} else {
  $profileRoot = New-VeyraTempDir -Prefix 'tabsplus2'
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
  if ($phase -eq 'restart') { $extra += '--veyra-ghost-test-minutes=1500' }
  Write-Host "--- phase $phase (CDP port $port)"
  $launch = Start-VeyraIsolated -ExePath $exe -ProfileRoot $profileRoot -ExtraArgs $extra
  $code = 1
  try {
    if ($phase -eq 'main') { Assert-VeyraProfileIsolated -Launch $launch -ProfileRoot $profileRoot }
    $env:VEYRA_SHOTS_DIR = $ShotsDir
    & node @nodeArgs --no-warnings (Join-Path $PSScriptRoot 'tabsplus2_cdp.mjs') $port win $phase $pagesPort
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
Write-Host ("Tabs pack 2 end-to-end check: " + $(if ($ok) { 'PASS' } else { 'FAIL' }))
exit $(if ($ok) { 0 } else { 1 })
