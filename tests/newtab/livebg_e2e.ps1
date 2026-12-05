<#
.SYNOPSIS
  Live backgrounds end to end (NTP-003) on a test build and a fresh temp profile: test clips made with ffmpeg,
  served from a loopback stand-in for the feed, driven over the test-only CDP port.

.DESCRIPTION
  1. Makes two clips with tools/design/encode_background.ps1 (so the script is tested too): "Test clip"
     (ffmpeg testsrc2, 1080p, crossfaded loop) and "Test gradient" (a light 4K gradient, scaled to 1440p), plus
     "Bad clip": the test clip's bytes under a catalog entry with the wrong SHA-256.
  2. Serves them with tests/newtab/livebg_server.js at about -Rate bytes/s (so progress shows), cutting the first
     transfer of the test clip at 40 % (the browser must retry with a Range request).
  3. Runs tools/design/shots.ps1 -Script shots_livebg.mjs -Cpu with --veyra-livebg-catalog-test (the catalog of
     those three) and --veyra-livebg-base-test (the loopback server): checks, screenshots and CPU numbers.

  The owner's Veyra and profile are never touched; shots.ps1 starts its own isolated instance and stops only it.
  Needs a test-hooks build (VEYRA_TEST_HOOKS), node and ffmpeg. Opens a browser window for about a minute.

.EXAMPLE
  ./tests/newtab/livebg_e2e.ps1 -ExePath E:\veyra_wt\livebg\app\Release\veyra.exe
#>
param(
  [string] $ExePath = 'E:\veyra_wt\livebg\app\Release\veyra.exe',
  [string] $OutDir = 'E:\veyra_wt\redesign-shots\livebg',
  [string] $WorkDir = 'E:\veyra_wt\livebg-e2e',
  [int] $Rate = 1MB,
  [int] $Port = 9361
)

$ErrorActionPreference = 'Stop'
$repo = Split-Path -Parent (Split-Path -Parent $PSScriptRoot)
$encode = Join-Path $repo 'tools\design\encode_background.ps1'

if (Test-Path $WorkDir) { Remove-Item -Recurse -Force $WorkDir }
$feed = Join-Path $WorkDir 'feed\backgrounds'
New-Item -ItemType Directory -Force $feed | Out-Null

# 1. Clips.
& ffmpeg -hide_banner -loglevel error -y -f lavfi -i 'testsrc2=size=1920x1080:rate=30:duration=6' -c:v libx264 -preset veryfast -pix_fmt yuv420p (Join-Path $WorkDir 'src-clip.mp4')
if ($LASTEXITCODE) { throw 'ffmpeg (test clip source) failed' }
& ffmpeg -hide_banner -loglevel error -y -f lavfi -i 'gradients=size=3840x2160:rate=30:duration=4:speed=0.05:seed=7:c0=0xf4efe6:c1=0xd9e4f5:c2=0xf7e1d0:nb_colors=3' -c:v libx264 -preset veryfast -pix_fmt yuv420p (Join-Path $WorkDir 'src-gradient.mp4')
if ($LASTEXITCODE) { throw 'ffmpeg (gradient source) failed' }

function Read-Entry([string[]] $lines) {
  $json = $lines | Where-Object { "$_" -like '{"id":*' } | Select-Object -Last 1
  if (-not $json) { throw "encode_background.ps1 printed no catalog item:`n$($lines -join "`n")" }
  return $json | ConvertFrom-Json
}
$clip = Read-Entry (& $encode -Source (Join-Path $WorkDir 'src-clip.mp4') -Id 'test-clip' -Name 'Test clip' -Category nature -Crossfade 1 -OutDir $feed 6>&1)
$grad = Read-Entry (& $encode -Source (Join-Path $WorkDir 'src-gradient.mp4') -Id 'test-gradient' -Name 'Test gradient' -Category space -Crossfade 0.5 -Tone light -OutDir $feed 6>&1)
Copy-Item (Join-Path $feed $clip.file) (Join-Path $feed 'bad-clip-v1.webm')
Copy-Item (Join-Path $feed $clip.poster) (Join-Path $feed 'bad-clip-v1.webp')
$bad = [pscustomobject]@{
  id = 'bad-clip'; name = 'Bad clip'; category = 'nature'; file = 'bad-clip-v1.webm'; bytes = $clip.bytes
  sha256 = ('ab' * 32)   # not the file's hash: the browser must refuse it
  poster = 'bad-clip-v1.webp'; posterBytes = $clip.posterBytes; posterSha256 = $clip.posterSha256
  width = $clip.width; height = $clip.height; tone = 'dark'
}
$catalog = Join-Path $WorkDir 'catalog.json'
[System.IO.File]::WriteAllText($catalog, (@{ items = @($clip, $grad, $bad) } | ConvertTo-Json -Depth 4))
Write-Host ("clips: test-clip {0:N0} bytes, test-gradient {1:N0} bytes ({2}x{3}, tone {4}), bad-clip (wrong hash)" -f `
    $clip.bytes, $grad.bytes, $grad.width, $grad.height, $grad.tone)

# 2. Loopback feed.
$log = Join-Path $WorkDir 'server.log'
$portFile = Join-Path $WorkDir 'port.txt'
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
