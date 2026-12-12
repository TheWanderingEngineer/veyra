<#
.SYNOPSIS
  Idle wakeups and idle CPU of a test build (PERF-014: <= 0.5 % CPU, <= 1 wakeup/s from Veyra code).
  Covers: PERF-014 (measurement only)

.DESCRIPTION
  Launches a fresh profile (test build: the test-only CDP port) on veyra://settings/, optionally turns the Agent
  Connector on through that page (-AgentOn, tests/perf/agent_on.mjs), lets it settle -SettleSec seconds, then counts
  for -SampleSec seconds:
    * context switches per thread of the browser process (Win32_PerfRawData_PerfProc_Thread, raw counter deltas):
      every wakeup of a thread is at least one switch, so the per-thread rate is an upper bound on its wakeups/s.
      Most threads are Chromium's own; a Veyra loop shows up as a thread with a steady rate (e.g. 2/s).
    * CPU time of the whole process tree (% of the machine and of one core).
  Repeats -Runs times and prints medians. Warm file cache, no OS input.

.EXAMPLE
  ./tests/perf/measure_wakeups.ps1 -ExePath E:\veyra_wt\perf\app\Release\veyra.exe -AgentOn -Runs 3
#>
[CmdletBinding()]
param(
  [string] $ExePath = '',
  [ValidateRange(1, 10)] [int] $Runs = 3,
  [int] $SettleSec = 45,
  [int] $SampleSec = 60,
  [switch] $AgentOn,
  # Open the new tab page instead of veyra://settings/ (PERF-010: 1 window + NTP); not with -AgentOn.
  [switch] $NewTabPage,
  [string] $OutFile = ''
)

$ErrorActionPreference = 'Stop'
Import-Module (Join-Path (Split-Path -Parent $PSScriptRoot) 'security\VeyraTestCommon.psm1') -Force
$exe = Resolve-VeyraExe $ExePath
$cores = [Environment]::ProcessorCount

function Get-Median([double[]] $v) {
  if (-not $v -or $v.Count -eq 0) { return $null }
  $s = @($v | Sort-Object); $n = $s.Count
  if ($n % 2) { return $s[[int][Math]::Floor($n / 2)] }
  return ($s[$n / 2 - 1] + $s[$n / 2]) / 2
}
function Get-ThreadSwitches([int] $processId) {
  $h = @{}
  foreach ($t in @(Get-CimInstance Win32_PerfRawData_PerfProc_Thread -Filter "IDProcess=$processId")) {
    $h[[int]$t.IDThread] = [int64]$t.ContextSwitchesPersec
  }
  return $h
}
function Get-FreePort {
  $l = [System.Net.Sockets.TcpListener]::new([System.Net.IPAddress]::Loopback, 0)
  $l.Start(); $p = $l.LocalEndpoint.Port; $l.Stop(); return $p
}

$nodeArgs = @()
if ([int]((& node --version).TrimStart('v').Split('.')[0]) -lt 22) { $nodeArgs += '--experimental-websocket' }
$rows = @()
for ($r = 1; $r -le $Runs; $r++) {
  $root = New-VeyraTempDir -Prefix 'wakeups'
  $cdp = Get-FreePort
  $startArgs = if ($NewTabPage -and -not $AgentOn) { @() } else { @('--veyra-start-url=veyra://settings/') }
  $launch = Start-VeyraIsolated -ExePath $exe -ProfileRoot $root -ExtraArgs (@(
    "--veyra-test-remote-debugging-port=$cdp", '--veyra-shields-no-update') + $startArgs)
  try {
    Assert-VeyraProfileIsolated -Launch $launch -ProfileRoot $root
    $preAgent = @{}
    if ($AgentOn) {
      Start-Sleep -Seconds 5  # The settings page and its bridge are up.
      $preAgent = Get-ThreadSwitches $launch.Pid
      $mcp = Get-FreePort
      $out = & node @nodeArgs --no-warnings (Join-Path $PSScriptRoot 'agent_on.mjs') $cdp $mcp
      Write-Host "  $out"
    }
    Start-Sleep -Seconds $SettleSec
    $before = Get-ThreadSwitches $launch.Pid
    $cpu0 = @{}
    foreach ($p in @(Get-VeyraProcessTree -Launch $launch)) { $cpu0["$($p.Pid)"] = $p.CpuTime100ns }
    $sw = [System.Diagnostics.Stopwatch]::StartNew()
    Start-Sleep -Seconds $SampleSec
    $after = Get-ThreadSwitches $launch.Pid
    $tree = @(Get-VeyraProcessTree -Launch $launch)
    $secs = $sw.Elapsed.TotalSeconds
    $threads = @(foreach ($k in $after.Keys) {
        if ($before.ContainsKey($k)) { [pscustomobject]@{ Tid = $k; PerSec = ($after[$k] - $before[$k]) / $secs } }
      }) | Sort-Object PerSec -Descending
    # Threads that appeared when the connector was turned on and still run (its accept loop; connection threads end
    # after 30 s idle): their own rate.
    $agentThreads = @($threads | Where-Object { $AgentOn -and -not $preAgent.ContainsKey($_.Tid) })
    $cpu = [int64]0
    foreach ($p in $tree) { $cpu += $p.CpuTime100ns - $(if ($cpu0.ContainsKey("$($p.Pid)")) { $cpu0["$($p.Pid)"] } else { 0 }) }
    $row = [pscustomobject]@{
      run            = $r
      browserCsPerSec = [Math]::Round((($threads | Measure-Object PerSec -Sum).Sum), 2)
      threads        = $threads.Count
      top            = (($threads | Select-Object -First 8 | ForEach-Object { '{0}:{1:N2}' -f $_.Tid, $_.PerSec }) -join ' ')
      treeCpuPctMachine = [Math]::Round(100.0 * $cpu / ($secs * 1e7 * $cores), 3)
      treeCpuPctCore = [Math]::Round(100.0 * $cpu / ($secs * 1e7), 3)
      processes      = $tree.Count
      totalPrivateMB = [Math]::Round((($tree | Measure-Object PrivateBytes -Sum).Sum) / 1MB, 1)
      browserPrivateMB = [Math]::Round((($tree | Where-Object { $_.Kind -eq 'browser' } | Measure-Object PrivateBytes -Sum).Sum) / 1MB, 1)
      agentThreadsCsPerSec = [Math]::Round((($agentThreads | Measure-Object PerSec -Sum).Sum), 2)
      agentThreads   = (($agentThreads | ForEach-Object { '{0}:{1:N2}' -f $_.Tid, $_.PerSec }) -join ' ')
    }
    $rows += $row
    Write-Host ("  run {0}: browser process {1} switches/s over {2} threads; tree CPU {3} % of machine ({4} % of a core), {5} processes, {6} MB private (browser {7} MB)" -f $r, $row.browserCsPerSec, $row.threads, $row.treeCpuPctMachine, $row.treeCpuPctCore, $row.processes, $row.totalPrivateMB, $row.browserPrivateMB)
    Write-Host ("    busiest threads (tid:switches/s): {0}" -f $row.top)
    if ($AgentOn) { Write-Host ("    threads started with the connector: {0} switches/s ({1})" -f $row.agentThreadsCsPerSec, $row.agentThreads) }
  } finally {
    [void](Stop-VeyraIsolated -Launch $launch)
    [void](Remove-VeyraTempDir $root)
  }
}
Write-Host ''
Write-Host ("Median over {0} runs{1}: browser process {2} switches/s, tree CPU {3} % of machine ({4} % of one core), {5} MB private (browser {6} MB)" -f $Runs,
  $(if ($AgentOn) { ' (connector on)' } else { '' }),
  (Get-Median @($rows | ForEach-Object { $_.browserCsPerSec })), (Get-Median @($rows | ForEach-Object { $_.treeCpuPctMachine })),
  (Get-Median @($rows | ForEach-Object { $_.treeCpuPctCore })), (Get-Median @($rows | ForEach-Object { $_.totalPrivateMB })),
  (Get-Median @($rows | ForEach-Object { $_.browserPrivateMB })))
if ($AgentOn) { Write-Host ("Threads started with the connector: median {0} switches/s" -f (Get-Median @($rows | ForEach-Object { $_.agentThreadsCsPerSec }))) }
if ($OutFile) {
  [pscustomobject]@{ Date = (Get-Date).ToString('s'); Exe = $exe; AgentOn = [bool]$AgentOn; Runs = $rows } |
    ConvertTo-Json -Depth 4 | Set-Content -LiteralPath $OutFile -Encoding UTF8
}
exit 0
