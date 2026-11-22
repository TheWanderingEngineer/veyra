<#
.SYNOPSIS
  New tab and tab switch latency (in-app measurement). Covers: PERF-004, PERF-005 (measurement; budgets
  80 ms omnibox focused / 150 ms NTP painted, 50 ms tab switch).

.DESCRIPTION
  Runs veyra.exe --veyra-perf-test=newtab and --veyra-perf-test=switch (app/core/perf_selftest.cc), each -Runs
  times with a fresh isolated profile, and collects the "PERFTEST" lines from <profile>\veyra_debug.log.
    newtab  20 x the "tab.new" command (what Ctrl+T runs): command -> first animation frame of the sidebar with
            the address field focused, and command -> the new tab page's first contentful paint.
    switch  10 loaded loopback fixture tabs, 50 x "tab.next" (Ctrl+Tab's command): command -> first animation
            frame of the target page after it became visible.
  Not included (honest scope): OS input dispatch (no keystrokes are injected: the user's desktop is never
  touched) and the compositor/DWM present after the renderer's frame; the requirement's procedure (input event
  -> first composited frame via tracing) is stricter by a few ms.
  Per run the script prints p50/p95/max; the summary pools all samples of all runs.

.EXAMPLE
  ./tests/perf/measure_latency.ps1 -ExePath out\win-x64-dev\app\Release\veyra.exe -WorkDir D:\VeyraCache\perf
#>
[CmdletBinding()]
param(
  [string] $ExePath = '',
  [string] $WorkDir = '',
  [string[]] $Modes = @('newtab', 'switch'),
  [ValidateRange(1, 20)] [int] $Runs = 3,
  [int] $TimeoutSec = 180,
  [string] $OutFile = '',
  # Measure even if another app covers the window (Chromium stops producing frames for occluded windows, which
  # turns rAF/paint timings into "until the user uncovered it"). Off: real occlusion behaviour.
  [switch] $AllowOcclusion
)

$ErrorActionPreference = 'Stop'
Import-Module (Join-Path (Split-Path -Parent $PSScriptRoot) 'security\VeyraTestCommon.psm1') -Force
$exe = Resolve-VeyraExe $ExePath
$occlusionArgs = if ($AllowOcclusion) { @() } else { @('--disable-backgrounding-occluded-windows') }

function Get-Pct([double[]] $values, [double] $p) {
  if (-not $values -or $values.Count -eq 0) { return $null }
  $s = @($values | Sort-Object)
  $idx = [int][Math]::Floor($p * ($s.Count - 1) + 0.5)
  return [Math]::Round($s[[Math]::Min($idx, $s.Count - 1)], 1)
}

$pooled = @{}
$runsOut = @()
foreach ($mode in $Modes) {
  for ($i = 1; $i -le $Runs; $i++) {
    if ($WorkDir) {
      $root = Join-Path $WorkDir ("perf-$mode-" + [guid]::NewGuid().ToString('N').Substring(0, 8))
      New-Item -ItemType Directory -Path $root -Force | Out-Null
    } else {
      $root = New-VeyraTempDir -Prefix "perf-$mode"
    }
    $launch = Start-VeyraIsolated -ExePath $exe -ProfileRoot $root -ExtraArgs (@("--veyra-perf-test=$mode") + $occlusionArgs)
    Assert-VeyraProfileIsolated -Launch $launch -ProfileRoot $root
    [void](Get-VeyraProcessTree -Launch $launch)
    if (-not $launch.Process.WaitForExit($TimeoutSec * 1000)) {
      Write-Warning "$mode run $i timed out; stopping the launched browser"
      [void](Stop-VeyraIsolated -Launch $launch)
    }
    $log = Join-Path $root 'veyra_debug.log'
    $lines = @(Select-String -LiteralPath $log -Pattern 'PERFTEST ' -ErrorAction SilentlyContinue | ForEach-Object {
        $_.Line.Substring($_.Line.IndexOf('PERFTEST '))
      })
    foreach ($l in $lines) {
      if ($l -match '^PERFTEST (\S+) raw (\S+) (.*)$') {
        $key = "$($Matches[1]) $($Matches[2])"
        if (-not $pooled.ContainsKey($key)) { $pooled[$key] = New-Object System.Collections.ArrayList }
        foreach ($v in ($Matches[3] -split ',')) { if ($v -ne '') { [void]$pooled[$key].Add([double]$v) } }
      } elseif ($l -notmatch ' raw ') {
        Write-Host "  [$mode run $i] $l"
      }
    }
    $runsOut += [pscustomobject]@{ Mode = $mode; Run = $i; Lines = $lines }
    [void](Stop-VeyraIsolated -Launch $launch)
    [void](Remove-VeyraTempDir $root)
  }
}

$budgets = @{ 'newtab omnibox_focused_ms' = 80; 'newtab ntp_first_paint_ms' = 150; 'switch content_frame_ms' = 50 }
$summary = foreach ($k in ($pooled.Keys | Sort-Object)) {
  $v = [double[]]$pooled[$k]
  [pscustomobject]@{
    Metric = $k; N = $v.Count; P50 = (Get-Pct $v 0.5); P95 = (Get-Pct $v 0.95); Max = (Get-Pct $v 1.0)
    Budget = $budgets[$k]; Pass = $(if ($budgets[$k]) { (Get-Pct $v 0.95) -le $budgets[$k] } else { $null })
  }
}
Write-Host ''
Write-Host "Pooled over $Runs run(s) per mode (ms; budget compared with p95):"
$summary | Format-Table -AutoSize | Out-String | Write-Host
if ($OutFile) {
  New-Item -ItemType Directory -Force -Path (Split-Path -Parent $OutFile) | Out-Null
  [pscustomobject]@{ Date = (Get-Date).ToString('s'); Exe = $exe; Summary = $summary; Raw = $pooled; Runs = $runsOut } |
    ConvertTo-Json -Depth 6 | Set-Content -LiteralPath $OutFile -Encoding UTF8
  Write-Host "Wrote $OutFile"
}
exit 0
