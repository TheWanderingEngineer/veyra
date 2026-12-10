<#
.SYNOPSIS
  Tabs are never lost (Windows): quick restarts, kills within a second, a crash loop. Covers: SES-012 (a run that
  never wrote its session does not replace it), SES-007 (after three startup crashes the tabs come back asleep with a
  notice naming the page, "Load it anyway"), PIN-002 + WRK-001 (a pinned Kanban board survives all of it).

.DESCRIPTION
  One fresh profile, the test-only CDP port, never OS input (tests/session/keeptabs_cdp.mjs drives the sidebar):
    setup        pinned Kanban board, pages A, B, C (C in front); app.quit
    kill x2      started and killed after about a second (before the first save)
    check        everything came back
    quickquit x3 app.quit as soon as the window is up
    check        everything came back
    crash x3     everything came back, then reliability.crashTest 1.5 s later (startup crashes)
    afterloop    everything came back asleep, a new tab page in front, the notice; "Load it anyway" loads C
    final        everything came back, C in front
  No crash_reporter.cfg is added, so Crashpad writes no reports (none can reach the real profile).

.EXAMPLE
  ./tests/session/keeptabs_e2e.ps1 -ExePath E:\veyra_wt\stab\app\Release\veyra.exe -WorkDir E:\veyra_wt\tmp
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
  $profileRoot = Join-Path $WorkDir ('keeptabs-' + [guid]::NewGuid().ToString('N').Substring(0, 8))
  New-Item -ItemType Directory -Path $profileRoot -Force | Out-Null
} else {
  $profileRoot = New-VeyraTempDir -Prefix 'keeptabs'
}
$pagesPort = Get-FreePort
$stateFile = Join-Path $profileRoot 'keeptabs-state.json'
Write-Host "Profile: $profileRoot (pages port $pagesPort)"
$major = [int]((& node --version).TrimStart('v').Split('.')[0])
$nodeArgs = @()
if ($major -lt 22) { $nodeArgs += '--experimental-websocket' }
$cfg = Join-Path (Split-Path -Parent $exe) 'crash_reporter.cfg'
if (Test-Path -LiteralPath $cfg) { Write-Host "INFO  $cfg exists: crash reports of this test go to the test profile"; $env:BREAKPAD_DUMP_LOCATION = Join-Path $profileRoot 'Crashpad' }

$steps = @('setup', 'kill', 'kill', 'check', 'quickquit', 'quickquit', 'quickquit', 'check', 'crash', 'crash', 'crash', 'afterloop', 'final')
$failed = 0
try {
  $n = 0
  foreach ($phase in $steps) {
    $n++
    $port = Get-FreePort
    $extra = @("--veyra-test-remote-debugging-port=$port", '--disable-features=CalculateNativeWinOcclusion',
      '--disable-backgrounding-occluded-windows')
    Write-Host "--- $n/$($steps.Count) $phase (CDP port $port)"
    $launch = Start-VeyraIsolated -ExePath $exe -ProfileRoot $profileRoot -ExtraArgs $extra
    $code = 0
    try {
      if ($phase -eq 'setup') { Assert-VeyraProfileIsolated -Launch $launch -ProfileRoot $profileRoot }
      if ($phase -eq 'kill') {
        Start-Sleep -Milliseconds 900
        if ($launch.Process.HasExited) { Write-Host 'FAIL  the browser exited by itself'; $code = 1 }
        else { [void](Stop-VeyraIsolated -Launch $launch); Write-Host 'PASS  killed after about a second' }
      } else {
        & node @nodeArgs --no-warnings (Join-Path $PSScriptRoot 'keeptabs_cdp.mjs') $port win $phase $pagesPort $stateFile | ForEach-Object { Write-Host $_ }
        $code = $LASTEXITCODE
        $what = if ($phase -eq 'crash') { 'crash' } else { 'quit' }
        if (-not $launch.Process.WaitForExit(30000)) { Write-Host "FAIL  the browser did not $what"; $code = 1 }
      }
    } finally {
      [void](Stop-VeyraIsolated -Launch $launch)
    }
    if ($code -ne 0) { $failed++; break }
  }
} finally {
  Remove-Item Env:BREAKPAD_DUMP_LOCATION -ErrorAction SilentlyContinue
  if (-not $KeepProfile -and $failed -eq 0) { [void](Remove-VeyraTempDir $profileRoot) }
}
if ($failed -eq 0) { Write-Host 'Keep-tabs end-to-end check (Windows): PASS'; exit 0 }
Write-Host "Keep-tabs end-to-end check (Windows): FAIL (profile kept: $profileRoot)"
exit 1
