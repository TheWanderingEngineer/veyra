<#
.SYNOPSIS
  End-to-end check of the screenshot tool. Covers: PG-007 (region, visible area, full page, element; the editor;
  Copy / Save as PNG and JPEG into the downloads folder and Veyra's downloads list; Esc; 50 opens without leaks).

.DESCRIPTION
  Starts the build's veyra.exe on a fresh profile under the temp folder with the test-only loopback CDP port,
  --veyra-screenshot-test (copies are recorded instead of touching the clipboard) and --veyra-download-dir (a temp
  folder), then tests/screenshot/screenshot_cdp.mjs drives the tool with CDP input events on its overlay page
  (nothing is sent to the desktop). A local fixture page is served on 127.0.0.1. The window appears on screen while
  it runs (about a minute).

.EXAMPLE
  powershell -File tests/screenshot/screenshot_e2e.ps1 -ExePath E:\veyra_wt\tools_out\app\Release\veyra.exe -ShotsDir E:\veyra_wt\tmp\shots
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

$root = New-VeyraTempDir -Prefix 'screenshot'
$downloads = Join-Path $root 'downloads'
New-Item -ItemType Directory -Force $downloads | Out-Null
$launch = Start-VeyraIsolated -ExePath $exe -ProfileRoot $root -ExtraArgs @(
  "--veyra-test-remote-debugging-port=$port", '--disable-backgrounding-occluded-windows', '--veyra-screenshot-test',
  "--veyra-download-dir=$downloads")
$code = 1
try {
  Assert-VeyraProfileIsolated -Launch $launch -ProfileRoot $root -TimeoutSec 40
  if (-not (Wait-VeyraWindow -Launch $launch -TimeoutSec 60)) { throw 'no window' }
  $major = [int]((& node --version).TrimStart('v').Split('.')[0])
  $nodeArgs = @()
  if ($major -lt 22) { $nodeArgs += '--experimental-websocket' }
  & node @nodeArgs --no-warnings (Join-Path $PSScriptRoot 'screenshot_cdp.mjs') $port win $downloads $launch.Pid $ShotsDir
  $code = $LASTEXITCODE
} finally {
  [void](Stop-VeyraIsolated -Launch $launch)
  [void](Remove-VeyraTempDir $root)
}
exit $code
