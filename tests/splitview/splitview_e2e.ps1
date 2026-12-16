<#
.SYNOPSIS
  Split view and the link preview (WS-001) end to end on a fresh, isolated profile, fully offline. Covers: split view
  (open, both panes side by side, the joined tab list rows, focus, the divider, swap, top and bottom, a tab dragged
  onto the page area, separate, closing one tab, a page's full screen, restore after a restart), the link preview
  (Shift+click, the card and its page, Esc, Open as tab, Open in split view, pop-ups as tabs, the setting off and
  "alt") and its leak loop (50 previews; browsers, processes, memory, handles and threads).

.DESCRIPTION
  Two runs of veyra.exe with the test-only CDP port on one profile, driven by splitview_cdp.mjs (bridge commands into
  the sidebar, DevTools Input events into the pages, the test hooks' input posted to Veyra's own windows; never OS
  input; pages from a loopback server the script starts):
    main     everything above; ends with A | B at 40 %, startup "continue", and quits.
    restart  the pair comes back with its divider.
  -WorkDir puts the profile there instead of %TEMP%.

.EXAMPLE
  ./tests/splitview/splitview_e2e.ps1 -ExePath E:\veyra_wt\splitview\app\Release\veyra.exe -WorkDir E:\veyra_wt\tmp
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
  $profileRoot = Join-Path $WorkDir ('splitview-' + [guid]::NewGuid().ToString('N').Substring(0, 8))
  New-Item -ItemType Directory -Path $profileRoot -Force | Out-Null
} else {
  $profileRoot = New-VeyraTempDir -Prefix 'splitview'
}
$pagesPort = Get-FreePort  # The same page addresses in both runs (the session restores them).
Write-Host "Profile: $profileRoot (pages port $pagesPort)"
$major = [int]((& node --version).TrimStart('v').Split('.')[0])
$nodeArgs = @()
if ($major -lt 22) { $nodeArgs += '--experimental-websocket' }
$env:VEYRA_PROFILE_DIR = $profileRoot

$codes = @()
foreach ($phase in @('main', 'restart')) {
  $port = Get-FreePort
  $extra = @("--veyra-test-remote-debugging-port=$port", '--disable-features=CalculateNativeWinOcclusion')
  Write-Host "--- phase $phase (CDP port $port)"
  $launch = Start-VeyraIsolated -ExePath $exe -ProfileRoot $profileRoot -ExtraArgs $extra
  $code = 1
  try {
    if ($phase -eq 'main') { Assert-VeyraProfileIsolated -Launch $launch -ProfileRoot $profileRoot }
    & node @nodeArgs --no-warnings (Join-Path $PSScriptRoot 'splitview_cdp.mjs') $port win $phase $pagesPort $launch.Process.Id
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
Write-Host ("Split view end-to-end check: " + $(if ($ok) { 'PASS' } else { 'FAIL' }))
exit $(if ($ok) { 0 } else { 1 })
