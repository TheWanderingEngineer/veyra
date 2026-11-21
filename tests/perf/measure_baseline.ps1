<#
.SYNOPSIS
  Phase 1 performance baseline for a built veyra.exe (Windows).
  Covers (preliminary measurements, not budget gates yet): PERF-002 (warm start),
  PERF-010 (total memory, 1 window), PERF-012/013 (per-process breakdown), PERF-014 (idle CPU).

.DESCRIPTION
  (a) Launch -> main window visible, over -Runs runs (default 5). Each run uses a fresh
      isolated profile; Veyra is closed (gracefully, force-kill fallback) between runs.
      Interval = from immediately before Process.Start to the browser process owning a
      visible top-level window. Warm file cache (not a cold start, see PERF-001 method).
  (b) On the last run, after -IdleMemSec (default 30) s idle: private bytes and working set
      per process kind (browser, renderer, gpu-process, utility:network, ...) and the total.
      5 samples 1 s apart; the median is reported.
  (c) Then idle CPU of the whole tree over -CpuSec (default 60) s, from kernel+user CPU
      time deltas (Win32_Process), normalised to total machine CPU (all logical cores) as
      PERF-014 specifies; also shown as % of one core.
  Prints tables and writes a JSON file (default tests/perf/results/<date>-win/baseline-<time>.json).

.EXAMPLE
  ./tests/perf/measure_baseline.ps1 -ExePath D:\VeyraCache\test-build\veyra.exe
#>
[CmdletBinding()]
param(
  # Default: out\win-x64-release\app\Release\veyra.exe relative to the repo root.
  [string] $ExePath = '',
  [ValidateRange(1, 50)] [int] $Runs = 5,
  [int] $IdleMemSec = 30,
  [int] $CpuSec = 60,
  [string] $OutFile = '',
  [int] $WindowTimeoutSec = 60
)

$ErrorActionPreference = 'Stop'
Import-Module (Join-Path (Split-Path -Parent $PSScriptRoot) 'security\VeyraTestCommon.psm1') -Force

function Get-Median([double[]] $values) {
  if (-not $values -or $values.Count -eq 0) { return $null }
  $s = @($values | Sort-Object)
  $n = $s.Count
  if ($n % 2 -eq 1) { return [double]$s[[int][Math]::Floor($n / 2)] }
  return ([double]$s[$n / 2 - 1] + [double]$s[$n / 2]) / 2
}

function Get-KindGroup([string] $kind) {
  # Keep utility sub-types apart (network vs storage matter for budgets).
  return $kind
}

$exe = Resolve-VeyraExe $ExePath
$repoRoot = Split-Path -Parent (Split-Path -Parent $PSScriptRoot)
if (-not $OutFile) {
  $OutFile = Join-Path $repoRoot ("tests\perf\results\{0}-win\baseline-{1}.json" -f (Get-Date -Format 'yyyy-MM-dd'), (Get-Date -Format 'HHmmss'))
}
$cores = [Environment]::ProcessorCount
$cpuName = (Get-CimInstance Win32_Processor | Select-Object -First 1).Name.Trim()
$os = Get-CimInstance Win32_OperatingSystem
$commit = $null
try { $commit = (& git -C $repoRoot rev-parse --short HEAD 2>$null) } catch { }
$dll = Join-Path (Split-Path -Parent $exe) 'veyra.dll'

Write-Host "veyra.exe : $exe"
Write-Host "machine   : $cpuName, $cores logical cores, $($os.Caption) build $($os.BuildNumber)"
Write-Host "runs      : $Runs (launch), then ${IdleMemSec}s idle -> memory, ${CpuSec}s -> CPU"

$launchTimes = New-Object System.Collections.ArrayList
$shutdowns = New-Object System.Collections.ArrayList
$memory = $null
$cpu = $null
$exitCode = 1
$launch = $null
$profileRoot = $null

try {
  for ($i = 1; $i -le $Runs; $i++) {
    $profileRoot = New-VeyraTempDir "perf$i"
    $launch = Start-VeyraIsolated -ExePath $exe -ProfileRoot $profileRoot
    $t = Wait-VeyraWindow -Launch $launch -TimeoutSec $WindowTimeoutSec
    if ($null -eq $t) { throw "Run ${i}: main window did not appear within $WindowTimeoutSec s." }
    Assert-VeyraProfileIsolated -Launch $launch -ProfileRoot $profileRoot
    [void]$launchTimes.Add([Math]::Round($t, 3))
    Write-Host ("run {0}/{1} : window visible after {2:N3} s" -f $i, $Runs, $t)

    if ($i -eq $Runs) {
      # (b) memory after idle
      $elapsed = $launch.Stopwatch.Elapsed.TotalSeconds
      $wait = [Math]::Max(0, $IdleMemSec - ($elapsed - $t))
      Write-Host ("idle      : {0:N0} s before memory sampling ..." -f $wait)
      Start-Sleep -Seconds ([int][Math]::Ceiling($wait))
      $samples = @()
      for ($s = 0; $s -lt 5; $s++) {
        $samples += , @(Get-VeyraProcessTree -Launch $launch)
        if ($s -lt 4) { Start-Sleep -Seconds 1 }
      }
      $kinds = @($samples | ForEach-Object { $_ } | ForEach-Object { Get-KindGroup $_.Kind } | Sort-Object -Unique)
      $memRows = foreach ($k in $kinds) {
        $priv = @(); $ws = @(); $cnt = @()
        foreach ($smp in $samples) {
          $sel = @($smp | Where-Object { (Get-KindGroup $_.Kind) -eq $k })
          $priv += [double](($sel | Measure-Object PrivateBytes -Sum).Sum)
          $ws += [double](($sel | Measure-Object WorkingSet -Sum).Sum)
          $cnt += $sel.Count
        }
        [pscustomobject]@{
          Kind         = $k
          Count        = [int](Get-Median $cnt)
          PrivateMB    = [Math]::Round((Get-Median $priv) / 1MB, 1)
          WorkingSetMB = [Math]::Round((Get-Median $ws) / 1MB, 1)
        }
      }
      $totPriv = @(); $totWs = @(); $totCnt = @()
      foreach ($smp in $samples) {
        $totPriv += [double](($smp | Measure-Object PrivateBytes -Sum).Sum)
        $totWs += [double](($smp | Measure-Object WorkingSet -Sum).Sum)
        $totCnt += $smp.Count
      }
      $memory = [pscustomobject]@{
        idleSeconds  = $IdleMemSec
        samples      = $samples.Count
        processCount = [int](Get-Median $totCnt)
        totalPrivateMB    = [Math]::Round((Get-Median $totPriv) / 1MB, 1)
        totalWorkingSetMB = [Math]::Round((Get-Median $totWs) / 1MB, 1)
        perKind      = @($memRows | Sort-Object PrivateMB -Descending)
      }

      # (c) idle CPU
      Write-Host ("cpu       : sampling {0} s ..." -f $CpuSec)
      $before = @{}
      foreach ($p in @(Get-VeyraProcessTree -Launch $launch)) { $before["$($p.Pid)|$($p.CreationDate.Ticks)"] = $p }
      $sw = [System.Diagnostics.Stopwatch]::StartNew()
      Start-Sleep -Seconds $CpuSec
      $after = @(Get-VeyraProcessTree -Launch $launch)
      $wall100ns = $sw.Elapsed.Ticks   # TimeSpan ticks are 100 ns
      $perKindCpu = @{}
      $total = [int64]0
      $seen = @{}
      foreach ($p in $after) {
        $key = "$($p.Pid)|$($p.CreationDate.Ticks)"
        $seen[$key] = $true
        $d = if ($before.ContainsKey($key)) { $p.CpuTime100ns - $before[$key].CpuTime100ns } else { $p.CpuTime100ns }
        $total += $d
        $g = Get-KindGroup $p.Kind
        if ($perKindCpu.ContainsKey($g)) { $perKindCpu[$g] += $d } else { $perKindCpu[$g] = $d }
      }
      $exited = @($before.Keys | Where-Object { -not $seen.ContainsKey($_) }).Count
      $cpuRows = foreach ($k in ($perKindCpu.Keys | Sort-Object)) {
        [pscustomobject]@{
          Kind          = $k
          CpuSeconds    = [Math]::Round($perKindCpu[$k] / 1e7, 3)
          PctOfMachine  = [Math]::Round(100.0 * $perKindCpu[$k] / ($wall100ns * $cores), 3)
          PctOfOneCore  = [Math]::Round(100.0 * $perKindCpu[$k] / $wall100ns, 3)
        }
      }
      $cpu = [pscustomobject]@{
        seconds             = [Math]::Round($wall100ns / 1e7, 1)
        logicalCores        = $cores
        totalCpuSeconds     = [Math]::Round($total / 1e7, 3)
        avgPctOfMachine     = [Math]::Round(100.0 * $total / ($wall100ns * $cores), 3)
        avgPctOfOneCore     = [Math]::Round(100.0 * $total / $wall100ns, 3)
        processesExitedDuringSample = $exited
        perKind             = @($cpuRows | Sort-Object CpuSeconds -Descending)
      }
    }

    $how = Stop-VeyraIsolated -Launch $launch
    [void]$shutdowns.Add($how)
    $launch = $null
    [void](Remove-VeyraTempDir $profileRoot)
    $profileRoot = $null
  }

  $lt = [double[]]$launchTimes.ToArray()
  $result = [ordered]@{
    date        = (Get-Date).ToString('s')
    commit      = $commit
    exe         = $exe
    veyraDllTimestamp = if (Test-Path $dll) { (Get-Item $dll).LastWriteTime.ToString('s') } else { $null }
    machine     = [ordered]@{ cpu = $cpuName; logicalCores = $cores; os = $os.Caption; build = $os.BuildNumber; memoryGB = [Math]::Round($os.TotalVisibleMemorySize / 1MB, 1) }
    launchToWindow = [ordered]@{
      runs = $Runs; secondsEach = $lt
      median = [Math]::Round((Get-Median $lt), 3); max = [Math]::Round((($lt | Measure-Object -Maximum).Maximum), 3)
      note = 'Process.Start -> visible main window; warm file cache; fresh profile per run'
    }
    memoryAfterIdle = $memory
    idleCpu     = $cpu
    shutdowns   = @($shutdowns)
  }

  Write-Host ''
  Write-Host ("Launch -> window visible (s): {0}   median {1:N3}  max {2:N3}" -f (($lt | ForEach-Object { $_.ToString('N3') }) -join ', '), $result.launchToWindow.median, $result.launchToWindow.max)
  Write-Host ''
  Write-Host ("Memory after {0} s idle (median of {1} samples): {2} processes, total private {3} MB, total working set {4} MB" -f $IdleMemSec, $memory.samples, $memory.processCount, $memory.totalPrivateMB, $memory.totalWorkingSetMB)
  $memory.perKind | Format-Table -AutoSize | Out-String -Width 200 | Write-Host
  Write-Host ("Idle CPU over {0} s: {1}% of machine ({2} logical cores) = {3}% of one core; {4} CPU-s total" -f $cpu.seconds, $cpu.avgPctOfMachine, $cores, $cpu.avgPctOfOneCore, $cpu.totalCpuSeconds)
  $cpu.perKind | Format-Table -AutoSize | Out-String -Width 200 | Write-Host
  Write-Host ("Shutdowns: {0}" -f (($shutdowns) -join ', '))

  $outDir = Split-Path -Parent $OutFile
  if (-not (Test-Path $outDir)) { New-Item -ItemType Directory -Path $outDir -Force | Out-Null }
  ($result | ConvertTo-Json -Depth 6) | Set-Content -LiteralPath $OutFile -Encoding UTF8
  Write-Host "JSON      : $OutFile"
  $exitCode = 0
} catch {
  Write-Host "ERROR: $($_.Exception.Message)" -ForegroundColor Red
  $exitCode = 1
} finally {
  if ($launch) { [void](Stop-VeyraIsolated -Launch $launch) }
  if ($profileRoot) { [void](Remove-VeyraTempDir $profileRoot) }
}
exit $exitCode
