<#
.SYNOPSIS
  Live backgrounds end to end (NTP-003, the library NTP-006, only the clip in use on disk NTP-007) on a test build
  and a fresh temp profile: 70 test clips made with ffmpeg, served from a loopback stand-in for the feed, driven over
  the test-only CDP port.

.DESCRIPTION
  1. Makes the fixture with tests/newtab/livebg_fixture.mjs: 70 clips over the 8 collections (posters, hover
     previews, videos), among them "Test clip" (a 720p loop of about 4 MB), "Test gradient" (a light 1440p
     gradient) and "Bad clip" (the test clip's bytes under the wrong SHA-256).
  2. Serves them with tests/newtab/livebg_server.js at about -Rate bytes/s (so progress shows), cutting the first
     transfer of the test clip at 40 % (the browser must retry with a Range request).
  3. Runs tools/design/shots.ps1 -Script shots_livebg.mjs -Cpu with --veyra-livebg-catalog-test (the fixture
     catalog) and --veyra-livebg-base-test (the loopback server): checks, screenshots and CPU numbers. The driver
     also looks at the profile's backgrounds folder (which files are on disk).

  The owner's Veyra and profile are never touched; shots.ps1 starts its own isolated instance and stops only it.
  Needs a test-hooks build (VEYRA_TEST_HOOKS), node and ffmpeg (libvpx-vp9, libwebp). Opens a browser window for
  about two minutes.

.EXAMPLE
  ./tests/newtab/livebg_e2e.ps1 -ExePath E:\veyra_wt\livelib\app\Release\veyra.exe
#>
param(
  [string] $ExePath = 'E:\veyra_wt\livelib\app\Release\veyra.exe',
  [string] $OutDir = 'E:\veyra_wt\redesign-shots\livebg',
  [string] $WorkDir = 'E:\veyra_wt\livebg-e2e',
  [int] $Rate = 1MB,
  [int] $Port = 9361,
  # Reuse the fixture already in -WorkDir (it takes about a minute to make).
  [switch] $KeepFixture
)

$ErrorActionPreference = 'Stop'
$repo = Split-Path -Parent (Split-Path -Parent $PSScriptRoot)

# 1. Clips.
$catalog = Join-Path $WorkDir 'catalog.json'
if (-not ($KeepFixture -and (Test-Path $catalog))) {
  & node (Join-Path $PSScriptRoot 'livebg_fixture.mjs') $WorkDir
  if ($LASTEXITCODE) { throw 'livebg_fixture.mjs failed' }
}
$items = (Get-Content -Raw $catalog | ConvertFrom-Json).items
$clip = $items | Where-Object { $_.id -eq 'test-clip' }

# 2. Loopback feed (a fresh log each run).
$log = Join-Path $WorkDir 'server.log'
$portFile = Join-Path $WorkDir 'port.txt'
Remove-Item -Force $portFile -ErrorAction SilentlyContinue
New-Item -ItemType File -Force $log | Out-Null
$server = Start-Process -FilePath 'node' -PassThru -WindowStyle Hidden -ArgumentList @(
  "`"$(Join-Path $PSScriptRoot 'livebg_server.js')`"", "`"$(Join-Path $WorkDir 'feed')`"", "`"$log`"", "`"$portFile`"", $Rate, $clip.file)
for ($i = 0; $i -lt 50 -and -not (Test-Path $portFile); $i++) { Start-Sleep -Milliseconds 100 }
if (-not (Test-Path $portFile)) { throw 'livebg_server.js did not start' }
$feedUrl = "http://127.0.0.1:$((Get-Content $portFile).Trim())/"

# 3. The browser run.
$code = 1
try {
  & (Join-Path $repo 'tools\design\shots.ps1') -ExePath $ExePath -OutDir $OutDir -Tag 'livebg' -Port $Port -Cpu `
    -Script 'shots_livebg.mjs' -Sets 'all' -ScriptArgs @($log, $catalog) `
    -ExtraArgs @("--veyra-livebg-base-test=$feedUrl", "--veyra-livebg-catalog-test=$catalog")
  $code = $LASTEXITCODE
} finally {
  Stop-Process -Id $server.Id -Force -ErrorAction SilentlyContinue
}
Write-Host "screenshots: $OutDir"
exit $code
