<#
.SYNOPSIS
  End-to-end check of the settings page. Covers: UI-020, UI-022 (veyra://settings/ navigation, deep links, search),
  A11Y-002 (keyboard navigation of the settings page), PERM-003 (the site settings route and back).

.DESCRIPTION
  Starts the build's veyra.exe on a fresh profile under %TEMP% with --veyra-start-url=veyra://settings/ and the
  test-only loopback CDP port (TST-003, test builds: win-x64-dev or *-debug), then tests/settings/settings_cdp.mjs
  drives the page with CDP input events (nothing is sent to the desktop):
    - every navigation entry opens its section, in the same page instance (regression: Chromium fires popstate for
      same-document hash navigations and the router remounted the page on every click), with the active entry
      marked (aria-current);
    - Back / Forward between sections; deep links to a row (#webrtc, #system-gpu) open its section at the row;
    - search shows only matching sections and rows, highlighted; Escape clears it;
    - arrow keys move along the navigation, Enter opens a section;
    - "All sites" opens veyra://settings/site/ (with the autoplay default) and its back button returns to Privacy;
    - at 600 px the navigation is a horizontal bar that still works;
    - no script errors.
  No network: the page and its data are local. The window appears on screen while it runs (about 30 s).

.EXAMPLE
  powershell -File tests/settings/settings_e2e.ps1 -ExePath out\win-x64-dev\app\Release\veyra.exe -ShotsDir D:\Temp\shots
#>
[CmdletBinding()]
param(
  [string] $ExePath = '',
  [string] $ShotsDir = ''
)

$ErrorActionPreference = 'Stop'
Import-Module (Join-Path $PSScriptRoot '..\security\VeyraTestCommon.psm1') -Force
$exe = Resolve-VeyraExe $ExePath

$l = [System.Net.Sockets.TcpListener]::new([System.Net.IPAddress]::Loopback, 0)
$l.Start(); $port = $l.LocalEndpoint.Port; $l.Stop()

$root = New-VeyraTempDir -Prefix 'settings'
$launch = Start-VeyraIsolated -ExePath $exe -ProfileRoot $root -ExtraArgs @(
  "--veyra-test-remote-debugging-port=$port", '--disable-backgrounding-occluded-windows', '--veyra-start-url=veyra://settings/')
$code = 1
try {
  Assert-VeyraProfileIsolated -Launch $launch -ProfileRoot $root
  if (-not (Wait-VeyraWindow -Launch $launch -TimeoutSec 60)) { throw 'no window' }
  $major = [int]((& node --version).TrimStart('v').Split('.')[0])
  $nodeArgs = @()
  if ($major -lt 22) { $nodeArgs += '--experimental-websocket' }
  & node @nodeArgs --no-warnings (Join-Path $PSScriptRoot 'settings_cdp.mjs') $port $ShotsDir
  $code = $LASTEXITCODE
} finally {
  [void](Stop-VeyraIsolated -Launch $launch)
  [void](Remove-VeyraTempDir $root)
}
exit $code
