<#
.SYNOPSIS
  Startup time to "window visible and interactive". Covers: PERF-001 (cold start, see limits), PERF-002 (warm
  start), PERF-003 (startup with 100 restored tabs).

.DESCRIPTION
  Launches veyra.exe with --veyra-perf-markers and reads the "PERFMARK <name> <epoch ms>" lines it writes to
  <profile>\veyra_debug.log (app/core/perf_markers.h). Every interval starts at the OS creation time of the
  launched browser process (Process.StartTime), i.e. before any Veyra code runs, and ends at:
    window_shown       first top-level window shown
    ui_first_paint     sidebar first contentful paint
    ntp_first_paint    new tab page first contentful paint
    omnibox_focusable  first frame with the address field focused  (the PERF-001/002/003 end point)

  -Scenario Startup (PERF-001/002): run 1 is the first launch of a fresh profile; runs 2..N relaunch the same
    profile within a few seconds of a clean quit (PERF-002 warm start; run 2 is reported but excluded from
    the warm median as the procedure discards the first warm run).
    PERF-001 needs a cold file cache (reboot, or RAMMap "empty standby list", which needs admin). This script
    cannot flush the cache, so run 1 is only a "first launch, warm binaries" number unless you run it right
    after a reboot (-Runs 1) - say which in the record.
    Leave -WorkDir empty (a folder under %TEMP%) or put it on the drive that holds the real profile
    (%LOCALAPPDATA%): a fresh profile creates about ten SQLite files, and on a hard disk that alone took ~1.6 s
    (2.2 s first launch on D:, a 5400 rpm HDD, vs 0.8 s on the NVMe system drive; round 7).
  -Scenario Restore100 (PERF-003): a setup run (--veyra-perf-test=restore-setup) creates 100 loopback fixture
    tabs in 3 windows and sets startup mode "restore" (the fixture server gets a fixed port, so the restored
    URLs stay valid); then N measured launches restore that session. Also reports the renderer process count
    5 s after omnibox_focusable (only the active tabs may load, MEM-006).

.EXAMPLE
  ./tests/perf/measure_startup.ps1 -ExePath out\win-x64-release\app\Release\veyra.exe -Runs 6
  ./tests/perf/measure_startup.ps1 -ExePath out\win-x64-dev\app\Release\veyra.exe -Scenario Restore100 -Runs 5
#>
[CmdletBinding()]
param(
  [string] $ExePath = '',
  [string] $WorkDir = '',
  [ValidateSet('Startup', 'Restore100')] [string] $Scenario = 'Startup',
  [ValidateRange(1, 30)] [int] $Runs = 6,
  [int] $TimeoutSec = 60,
  [string] $OutFile = '',
  # Measure even if another app covers the window (Chromium stops producing frames for occluded windows, which
  # turns rAF/paint timings into "until the user uncovered it"). Off: real occlusion behaviour.
  [switch] $AllowOcclusion
)

$ErrorActionPreference = 'Stop'
Import-Module (Join-Path (Split-Path -Parent $PSScriptRoot) 'security\VeyraTestCommon.psm1') -Force
$exe = Resolve-VeyraExe $ExePath
$occlusionArgs = if ($AllowOcclusion) { @() } else { @('--disable-backgrounding-occluded-windows') }
$markNames = @('main_entered', 'cef_initialized', 'prefs_loaded', 'startup_windows_created', 'window_shown', 'ui_ready', 'ui_first_paint', 'ntp_first_paint', 'omnibox_focusable')

function Read-SharedText([string] $path) {
  if (-not (Test-Path -LiteralPath $path)) { return '' }
  $fs = [System.IO.File]::Open($path, 'Open', 'Read', 'ReadWrite')
  try { return (New-Object System.IO.StreamReader($fs)).ReadToEnd() } finally { $fs.Dispose() }
}

function Get-Median([double[]] $v) {
  if (-not $v -or $v.Count -eq 0) { return $null }
  $s = @($v | Sort-Object); $n = $s.Count
  if ($n % 2) { return $s[[int][Math]::Floor($n / 2)] }
  return ($s[$n / 2 - 1] + $s[$n / 2]) / 2
}

function Invoke-Launch([string] $root, [string[]] $extra, [bool] $countRenderers) {
  $launch = Start-VeyraIsolated -ExePath $exe -ProfileRoot $root -ExtraArgs (@('--veyra-perf-markers') + $extra + $occlusionArgs)
  $startMs = ([DateTimeOffset]$launch.Process.StartTime).ToUnixTimeMilliseconds()
  $log = Join-Path $root 'veyra_debug.log'
  $marks = @{}
  try {
    Assert-VeyraProfileIsolated -Launch $launch -ProfileRoot $root
    $deadline = [DateTime]::UtcNow.AddSeconds($TimeoutSec)
    while ([DateTime]::UtcNow -lt $deadline -and -not $marks.ContainsKey('omnibox_focusable')) {
      Start-Sleep -Milliseconds 200
      foreach ($m in [regex]::Matches((Read-SharedText $log), 'PERFMARK (\S+) ([0-9.]+)')) {
        $marks[$m.Groups[1].Value] = [double]$m.Groups[2].Value
      }
    }
    Start-Sleep -Seconds 2  # Late paint marks.
    $text = Read-SharedText $log
    foreach ($m in [regex]::Matches($text, 'PERFMARK (\S+) ([0-9.]+)')) {
      $marks[$m.Groups[1].Value] = [double]$m.Groups[2].Value
    }
    # Feature start costs (app/features/feature.cc); the last line per feature is this run's.
    $steps = @{}
    foreach ($m in [regex]::Matches($text, 'PERFSTEP feature (\S+) ([0-9.]+)')) {
      $steps[$m.Groups[1].Value] = [double]$m.Groups[2].Value
    }
    $renderers = $null
    if ($countRenderers) {
      Start-Sleep -Seconds 3
      $renderers = @(Get-VeyraProcessTree -Launch $launch | Where-Object { $_.Kind -eq 'renderer' }).Count
    }
  } finally {
    [void](Stop-VeyraIsolated -Launch $launch)
  }
  $row = [ordered]@{}
  foreach ($n in $markNames) { $row[$n] = $(if ($marks.ContainsKey($n)) { [Math]::Round($marks[$n] - $startMs, 0) } else { $null }) }
  $row['renderers'] = $renderers
  $row['steps'] = $steps
  return [pscustomobject]$row
}

if ($WorkDir) {
  $root = Join-Path $WorkDir ("startup-" + [guid]::NewGuid().ToString('N').Substring(0, 8))
  New-Item -ItemType Directory -Path $root -Force | Out-Null
} else {
  $root = New-VeyraTempDir -Prefix 'startup'
}
Write-Host "Profile: $root"
$extra = @()
$rows = @()
try {
  if ($Scenario -eq 'Restore100') {
    $l = [System.Net.Sockets.TcpListener]::new([System.Net.IPAddress]::Loopback, 0)
    $l.Start(); $port = $l.LocalEndpoint.Port; $l.Stop()
    $extra = @("--veyra-test-fixtures=$port")
    Write-Host "Setup: 100 tabs in 3 windows (fixture port $port)"
    $setup = Start-VeyraIsolated -ExePath $exe -ProfileRoot $root -ExtraArgs @('--veyra-perf-test=restore-setup', "--veyra-test-fixtures=$port")
    Assert-VeyraProfileIsolated -Launch $setup -ProfileRoot $root
    [void](Get-VeyraProcessTree -Launch $setup)
    if (-not $setup.Process.WaitForExit(240 * 1000)) { Write-Warning 'setup timed out' }
    [void](Stop-VeyraIsolated -Launch $setup)
    $setupLine = [regex]::Match((Read-SharedText (Join-Path $root 'veyra_debug.log')), 'PERFTEST restore-setup tabs=\d+').Value
    Write-Host "  $setupLine"
  }
  for ($i = 1; $i -le $Runs; $i++) {
    $r = Invoke-Launch $root $extra ($Scenario -eq 'Restore100')
    $r | Add-Member -NotePropertyName run -NotePropertyValue $i -PassThru | Out-Null
    $rows += $r
    Write-Host ("  run {0}: window_shown {1} ms, omnibox_focusable {2} ms, ntp_first_paint {3} ms{4}" -f $i, $r.window_shown, $r.omnibox_focusable, $r.ntp_first_paint,
      $(if ($null -ne $r.renderers) { ", renderers $($r.renderers)" } else { '' }))
    Start-Sleep -Seconds 2
  }
} finally {
  [void](Remove-VeyraTempDir $root)
}

Write-Host ''
$rows | Format-Table run, main_entered, cef_initialized, prefs_loaded, startup_windows_created, window_shown, ui_ready, ui_first_paint, ntp_first_paint, omnibox_focusable, renderers -AutoSize | Out-String -Width 220 | Write-Host
$focus = @($rows | Where-Object { $null -ne $_.omnibox_focusable })
if ($Scenario -eq 'Startup') {
  $first = $rows[0].omnibox_focusable
  $warmRows = @($focus | Where-Object { $_.run -ge 3 })
  $warm = @($warmRows | ForEach-Object { [double]$_.omnibox_focusable })
  Write-Host ("First launch (fresh profile; PERF-001 only if the file cache was cold): {0} ms (budget 1000)" -f $first)
  if ($warm.Count) {
    $afterMain = @($warmRows | Where-Object { $null -ne $_.main_entered } | ForEach-Object { [double]$_.omnibox_focusable - [double]$_.main_entered })
    Write-Host ("Warm relaunch (PERF-002, runs 3..{0}): median {1} ms, max {2} ms (budget 500); median {3} ms after main_entered" -f $Runs, (Get-Median $warm), ($warm | Measure-Object -Maximum).Maximum, (Get-Median $afterMain))
    # Feature start costs over the warm runs, slowest first (PERFSTEP lines).
    $names = @($warmRows | ForEach-Object { $_.steps.Keys } | Sort-Object -Unique)
    $med = @($names | ForEach-Object { $n = $_; [pscustomobject]@{ feature = $n; ms = (Get-Median @($warmRows | Where-Object { $_.steps.ContainsKey($n) } | ForEach-Object { $_.steps[$n] })) } } | Sort-Object ms -Descending)
    if ($med.Count) {
      Write-Host ("Feature start, median over the warm runs (sum {0:N1} ms):" -f (($med | Measure-Object ms -Sum).Sum))
      $med | Select-Object -First 12 | ForEach-Object { Write-Host ("  {0,-14} {1,7:N2}" -f $_.feature, $_.ms) }
    }
  }
} else {
  $v = @($focus | ForEach-Object { [double]$_.omnibox_focusable })
  if ($v.Count) {
    Write-Host ("100 restored tabs (PERF-003): median {0} ms, max {1} ms (budget 2000); renderers after: {2}" -f (Get-Median $v), ($v | Measure-Object -Maximum).Maximum,
      (($rows | ForEach-Object { $_.renderers }) -join ','))
  }
}
if ($OutFile) {
  New-Item -ItemType Directory -Force -Path (Split-Path -Parent $OutFile) | Out-Null
  [pscustomobject]@{ Date = (Get-Date).ToString('s'); Exe = $exe; Scenario = $Scenario; Runs = $rows } |
    ConvertTo-Json -Depth 4 | Set-Content -LiteralPath $OutFile -Encoding UTF8
}
exit 0
