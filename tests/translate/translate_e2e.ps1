<#
.SYNOPSIS
  Veyra Translation end to end (TRN-001..TRN-011) on a test build and a fresh temp profile: downloads the ar<->en
  language files from the update feed, tests the selection bubble and page translation on loopback fixture pages,
  then the AI provider against loopback mocks. Driven over the test-only CDP port (translate_e2e.mjs).

.DESCRIPTION
  Starts tests/translate/translate_server.mjs (fixtures + Anthropic / OpenAI-compatible mocks) and veyra.exe with
  --veyra-update-feed (the real feed: the files are those users get), --veyra-translate-anthropic-url-test (the
  Anthropic mock) and --veyra-translate-verbose-test (TRNTIME timing lines in veyra_debug.log, printed at the end).
  The owner's Veyra and profile are never touched; only the processes started here are stopped, and the temp
  profile (under -TempRoot) is deleted afterwards. Opens a browser window for about a minute.

.EXAMPLE
  ./tests/translate/translate_e2e.ps1 -ExePath E:\veyra_wt\translate\app\Release\veyra.exe
#>
param(
  [string] $ExePath = 'E:\veyra_wt\translate\app\Release\veyra.exe',
  [string] $Feed = 'http://100.74.232.97:8787/',
  [string] $OutDir = 'E:\veyra_wt\translate-shots',
  [string] $TempRoot = 'E:\veyra_wt\tmp',
  [int] $Port = 0
)

$ErrorActionPreference = 'Stop'
$repo = Split-Path -Parent (Split-Path -Parent $PSScriptRoot)
Import-Module (Join-Path $repo 'tests\security\VeyraTestCommon.psm1') -Force
# Temp profiles on E: (C: is nearly full).
New-Item -ItemType Directory -Force $TempRoot | Out-Null
$env:TMP = $TempRoot
$env:TEMP = $TempRoot

$exe = Resolve-VeyraExe $ExePath
if (-not $Port) {
  $l = [System.Net.Sockets.TcpListener]::new([System.Net.IPAddress]::Loopback, 0); $l.Start()
  $Port = $l.LocalEndpoint.Port; $l.Stop()
}
$root = New-VeyraTempDir -Prefix 'translate'
$work = Join-Path $root 'server'
New-Item -ItemType Directory -Force $work | Out-Null
$log = Join-Path $work 'server.log'
$portFile = Join-Path $work 'port.txt'
New-Item -ItemType File -Force $log | Out-Null
$server = Start-Process -FilePath 'node' -PassThru -WindowStyle Hidden -ArgumentList @(
  "`"$(Join-Path $PSScriptRoot 'translate_server.mjs')`"", "`"$(Join-Path $PSScriptRoot 'fixtures')`"", "`"$log`"", "`"$portFile`"")
for ($i = 0; $i -lt 50 -and -not (Test-Path $portFile); $i++) { Start-Sleep -Milliseconds 100 }
if (-not (Test-Path $portFile)) { throw 'translate_server.mjs did not start' }
$base = "http://127.0.0.1:$((Get-Content $portFile).Trim())/"

$profileRoot = Join-Path $root 'profile'
$launch = Start-VeyraIsolated -ExePath $exe -ProfileRoot $profileRoot -ExtraArgs @(
  "--veyra-test-remote-debugging-port=$Port", "--veyra-update-feed=$Feed",
  "--veyra-translate-anthropic-url-test=${base}anthropic/v1/messages", '--veyra-translate-verbose-test',
  '--disable-features=CalculateNativeWinOcclusion', '--disable-backgrounding-occluded-windows', '--mute-audio',
  '--veyra-sounds-null-sink', '--veyra-ambient-null-sink')
$code = 1
try {
  Assert-VeyraProfileIsolated -Launch $launch -ProfileRoot $profileRoot
  $major = [int]((& node --version).TrimStart('v').Split('.')[0])
  $nodeArgs = @()
  if ($major -lt 22) { $nodeArgs += '--experimental-websocket' }
  & node @nodeArgs --no-warnings (Join-Path $PSScriptRoot 'translate_e2e.mjs') $Port $base $log $OutDir
  $code = $LASTEXITCODE
  $debug = Join-Path $profileRoot 'veyra_debug.log'
  if (Test-Path $debug) {
    New-Item -ItemType Directory -Force $OutDir | Out-Null
    Copy-Item $debug (Join-Path $OutDir 'veyra_debug.log') -Force
    Write-Host "`nEngine timings (veyra_debug.log):"
    Select-String -Path $debug -Pattern 'TRNTIME|TRNENGINE.*(ready|loaded|error)' | ForEach-Object { '  ' + ($_.Line -replace '^.*?(TRN)', '$1') } | Select-Object -First 60
  }
} finally {
  [void](Stop-VeyraIsolated -Launch $launch)
  Stop-Process -Id $server.Id -Force -ErrorAction SilentlyContinue
  [void](Remove-VeyraTempDir $root)
}
Write-Host "screenshots: $OutDir"
exit $code
