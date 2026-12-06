<#
.SYNOPSIS
  Reading list and reader view end to end, offline. Covers: RL-001 (save from a tab, the shortcut command and a URL;
  the sidebar sheet: newest first, search, read / unread, remove), RL-003 (offline copy opens with the network
  blocked), PG-006 (reader view: English and Arabic fixtures, Light / Sepia / Dark / System, text settings, progress
  and read state, links, leaving the reader, no page scripts, strict CSP).

.DESCRIPTION
  Starts tests/readinglist/readinglist_server.mjs (article fixtures on 127.0.0.1) and the build's veyra.exe on a fresh
  profile with a test-only loopback CDP port (test builds: win-x64-dev or *-debug); tests/readinglist/readinglist_cdp.mjs
  drives the sidebar and the reader page through their own bridge (no desktop input).
  Phase 1 (online): pages are saved, read in the reader, progress and read state set. Then the browser is closed,
  the fixture server stopped, and the same profile started again with every request sent to a dead proxy
  (--proxy-server=127.0.0.1:9, loopback included): phase 2 checks the list survived and the saved article opens from
  its offline copy. Screenshots (sheet, reader in every theme, Arabic, offline) go to -ShotsDir when given.
  One window appears on screen for about a minute each phase. The profile is deleted at the end.

.EXAMPLE
  powershell -File tests/readinglist/readinglist_e2e.ps1 -ExePath E:\veyra_wt\readlist\app\Release\veyra.exe -ShotsDir E:\veyra_wt\readlist_shots
#>
[CmdletBinding()]
param(
  [string] $ExePath = '',
  [string] $ShotsDir = '',
  [int] $Port = 0
)

$ErrorActionPreference = 'Stop'
Import-Module (Join-Path $PSScriptRoot '..\security\VeyraTestCommon.psm1') -Force
$exe = Resolve-VeyraExe $ExePath

function Get-FreePort {
  $l = [System.Net.Sockets.TcpListener]::new([System.Net.IPAddress]::Loopback, 0)
  $l.Start(); $p = $l.LocalEndpoint.Port; $l.Stop(); return $p
}
$cdp = if ($Port) { $Port } else { Get-FreePort }
$root = New-VeyraTempDir -Prefix 'readlist'
$work = New-VeyraTempDir -Prefix 'readlist-work'
$log = Join-Path $work 'requests.jsonl'
$portFile = Join-Path $work 'port.txt'
$state = Join-Path $work 'state.json'
$major = [int]((& node --version).TrimStart('v').Split('.')[0])
$nodeArgs = @()
if ($major -lt 22) { $nodeArgs += '--experimental-websocket' }
$driver = Join-Path $PSScriptRoot 'readinglist_cdp.mjs'

$server = Start-Process -FilePath 'node' -ArgumentList @("`"$(Join-Path $PSScriptRoot 'readinglist_server.mjs')`"", '--log', "`"$log`"", '--port-file', "`"$portFile`"") -PassThru -WindowStyle Hidden
$v = $null
$code = 1
try {
  for ($i = 0; $i -lt 100 -and -not (Test-Path $portFile); $i++) { Start-Sleep -Milliseconds 100 }
  if (-not (Test-Path $portFile)) { throw 'fixture server did not start' }
  $base = "http://127.0.0.1:$((Get-Content $portFile -Raw).Trim())"
  $common = @('--disable-backgrounding-occluded-windows', "--veyra-test-remote-debugging-port=$cdp")

  Write-Host "== online phase (fixtures $base)"
  $v = Start-VeyraIsolated -ExePath $exe -ProfileRoot $root -ExtraArgs ($common + @("--veyra-start-url=$base/plain"))
  Assert-VeyraProfileIsolated -Launch $v -ProfileRoot $root
  if (-not (Wait-VeyraWindow -Launch $v -TimeoutSec 60)) { throw 'no window' }
  & node @nodeArgs --no-warnings $driver online $cdp $base $state $ShotsDir
  $code1 = $LASTEXITCODE
  [void](Stop-VeyraIsolated -Launch $v)
  $v = $null

  Write-Host '== offline phase (fixture server stopped, every request to a dead proxy)'
  Stop-Process -Id $server.Id -Force
  $server = $null
  if (-not (Test-Path $state)) { throw 'the online phase did not finish' }
  $offline = @('--proxy-server=http://127.0.0.1:9', '--proxy-bypass-list=<-loopback>', '--veyra-start-url=veyra://newtab/')
  $v = Start-VeyraIsolated -ExePath $exe -ProfileRoot $root -ExtraArgs ($common + $offline)
  Assert-VeyraProfileIsolated -Launch $v -ProfileRoot $root
  if (-not (Wait-VeyraWindow -Launch $v -TimeoutSec 60)) { throw 'no window (offline)' }
  & node @nodeArgs --no-warnings $driver offline $cdp $base $state $ShotsDir
  $code2 = $LASTEXITCODE
  $code = if ($code1 -eq 0 -and $code2 -eq 0) { 0 } else { 1 }
} finally {
  if ($v) { [void](Stop-VeyraIsolated -Launch $v) }
  if ($server) { Stop-Process -Id $server.Id -Force -ErrorAction SilentlyContinue }
  [void](Remove-VeyraTempDir $root)
  [void](Remove-VeyraTempDir $work)
}
Write-Host $(if ($code -eq 0) { 'RESULT PASS' } else { 'RESULT FAIL' })
exit $code
