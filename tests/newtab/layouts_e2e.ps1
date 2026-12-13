<#
.SYNOPSIS
  New tab layouts (NTP-008), clock faces (NTP-009) and favorites that last (NTP-010), end to end on a test build and a
  fresh temp profile.

.DESCRIPTION
  1. Makes the live backgrounds fixture (tests/newtab/livebg_fixture.mjs, needs ffmpeg) in -WorkDir unless
     -KeepFixture finds one there, and serves it with tests/newtab/livebg_server.js (a loopback stand-in for the feed).
  2. Starts the build's veyra.exe on a new temp profile (a 1600x900 window, the fixture catalog, the test-only CDP
     port) and runs tests/newtab/layouts_cdp.mjs "first": every layout over every background type in both themes,
     the layouts' behavior, the Customize pickers, every clock face (and its CPU at rest), then leaves a configuration
     and a favorite behind. Stops that instance (gracefully).
  3. Starts it again on the same profile and runs the driver "second": the configuration and the favorite survived.

  The owner's Veyra and profile are never touched; only the processes started here are stopped. Opens a browser window
  for about four minutes. Screenshots go to -ShotsDir when given. The macOS version is layouts_e2e_mac.sh.

.EXAMPLE
  ./tests/newtab/layouts_e2e.ps1 -ExePath E:\veyra_wt\newtab37\app\Release\veyra.exe -ShotsDir E:\veyra_wt\newtab37\shots
#>
[CmdletBinding()]
param(
  [string] $ExePath = '',
  [string] $ShotsDir = '',
  [string] $WorkDir = 'E:\veyra_wt\layouts-e2e',
  [int] $Port = 0,
  [switch] $KeepFixture
)

$ErrorActionPreference = 'Stop'
Import-Module (Join-Path $PSScriptRoot '..\security\VeyraTestCommon.psm1') -Force
$exe = Resolve-VeyraExe $ExePath

# 1. The fixture and its feed.
$catalog = Join-Path $WorkDir 'catalog.json'
if (-not ($KeepFixture -and (Test-Path $catalog))) {
  & node (Join-Path $PSScriptRoot 'livebg_fixture.mjs') $WorkDir
  if ($LASTEXITCODE) { throw 'livebg_fixture.mjs failed' }
}
$items = (Get-Content -Raw $catalog | ConvertFrom-Json).items
$clip = $items | Where-Object { $_.id -eq 'test-clip' }
$fav = ($items | Where-Object { $_.id -ne 'test-clip' -and $_.id -ne 'bad-clip' } | Select-Object -First 1).id
$wallpaper = Join-Path $WorkDir "feed\backgrounds\$($clip.poster)"
$log = Join-Path $WorkDir 'server.log'
$portFile = Join-Path $WorkDir 'port.txt'
Remove-Item -Force $portFile -ErrorAction SilentlyContinue
New-Item -ItemType File -Force $log | Out-Null
$server = Start-Process -FilePath 'node' -PassThru -WindowStyle Hidden -ArgumentList @(
  "`"$(Join-Path $PSScriptRoot 'livebg_server.js')`"", "`"$(Join-Path $WorkDir 'feed')`"", "`"$log`"", "`"$portFile`"", 64MB, 'none')
for ($i = 0; $i -lt 50 -and -not (Test-Path $portFile); $i++) { Start-Sleep -Milliseconds 100 }
if (-not (Test-Path $portFile)) { throw 'livebg_server.js did not start' }
$feedUrl = "http://127.0.0.1:$((Get-Content $portFile).Trim())/"

if (-not $Port) {
  $l = [System.Net.Sockets.TcpListener]::new([System.Net.IPAddress]::Loopback, 0)
  $l.Start(); $Port = $l.LocalEndpoint.Port; $l.Stop()
}
$root = New-VeyraTempDir -Prefix 'layouts'
# A 1600x900 window, the same on every run (screenshots).
$sqlite = 'E:\veyra_wt\tools\sqlite3.exe'
if (Test-Path $sqlite) {
  $dir = Join-Path $root 'Default\Veyra'
  New-Item -ItemType Directory -Path $dir -Force | Out-Null
  & $sqlite (Join-Path $dir 'prefs.db') ("CREATE TABLE prefs (key TEXT PRIMARY KEY NOT NULL, type INTEGER NOT NULL, value TEXT NOT NULL) WITHOUT ROWID; " +
    "PRAGMA user_version=1; INSERT INTO prefs VALUES('window.lastPlacement', 2, '0,0,1600,900,0');")
}
$major = [int]((& node --version).TrimStart('v').Split('.')[0])
$nodeArgs = @()
if ($major -lt 22) { $nodeArgs += '--experimental-websocket' }
$browserArgs = @("--veyra-test-remote-debugging-port=$Port", '--disable-features=CalculateNativeWinOcclusion',
  '--disable-backgrounding-occluded-windows', '--mute-audio', '--veyra-start-url=veyra://newtab/',
  "--veyra-livebg-base-test=$feedUrl", "--veyra-livebg-catalog-test=$catalog")

$code = 1
try {
  foreach ($phase in @('first', 'second')) {
    $run = Start-VeyraIsolated -ExePath $exe -ProfileRoot $root -ExtraArgs $browserArgs
    try {
      Assert-VeyraProfileIsolated -Launch $run -ProfileRoot $root
      if (-not (Wait-VeyraWindow -Launch $run -TimeoutSec 60)) { throw 'no window' }
      Write-Host "--- $phase run"
      & node @nodeArgs --no-warnings (Join-Path $PSScriptRoot 'layouts_cdp.mjs') $Port $ShotsDir $phase $wallpaper $clip.id $fav
      $code = $LASTEXITCODE
    } finally {
      [void](Stop-VeyraIsolated -Launch $run)
    }
    if ($code) { break }
  }
} finally {
  Stop-Process -Id $server.Id -Force -ErrorAction SilentlyContinue
  [void](Remove-VeyraTempDir $root)
}
if ($ShotsDir) { Write-Host "screenshots: $ShotsDir" }
exit $code
