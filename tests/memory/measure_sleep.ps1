<#
.SYNOPSIS
  Measures what sleeping tabs saves (MEM-001, PERF-011 input): renderer memory with N loaded background tabs, with
  the same tabs frozen by Chromium (Page.setWebLifecycleState "frozen", the alternative to discarding), and after
  putting them to sleep. Results go to docs/PERF_REFERENCE.md.

.DESCRIPTION
  Runs veyra.exe --veyra-memory-test=<local server> --veyra-memory-measure=<N> on a fresh, isolated profile
  (app/core/memory_selftest.cc). The app logs "MEMTEST MEASURE loaded|frozen|slept" and holds each state ~15 s;
  this script samples the launched process tree 3 times per state (5 s apart) and reports the medians:
  renderer private working set (Win32_PerfFormattedData_PerfProc_Process.WorkingSetPrivate), renderer private bytes
  (commit) and the total private bytes of every process. Default pages are generated locally (tests/memory/
  memory_server.js /heavy/<i>: ~24 MB JS heap, 4000 DOM nodes, a drawn canvas); -Urls measures real pages instead
  (network access; use public pages only, no accounts).

.EXAMPLE
  ./tests/memory/measure_sleep.ps1 -ExePath out\win-x64-dev\app\Release\veyra.exe -Tabs 10 -WorkDir D:\VeyraCache\m
#>
[CmdletBinding()]
param(
  [string] $ExePath = '',
  [string] $WorkDir = '',
  [int] $Tabs = 10,
  [string[]] $Urls = @(),
  [int] $TimeoutSec = 240
)

$ErrorActionPreference = 'Stop'
Import-Module (Join-Path $PSScriptRoot '..\security\VeyraTestCommon.psm1') -Force

$exe = Resolve-VeyraExe $ExePath
$root = if ($WorkDir) { Join-Path $WorkDir ('memory-measure-' + [guid]::NewGuid().ToString('N').Substring(0, 8)) } else { New-VeyraTempDir -Prefix 'memmeasure' }
$profileRoot = Join-Path $root 'profile'
New-Item -ItemType Directory -Path $profileRoot -Force | Out-Null
$portFile = Join-Path $root 'port.txt'
$server = Start-Process -FilePath 'node' -ArgumentList @("`"$(Join-Path $PSScriptRoot 'memory_server.js')`"", "`"$portFile`"") `
  -PassThru -WindowStyle Hidden

function Get-Sample($launch) {
  $tree = @(Get-VeyraProcessTree -Launch $launch)
  $perf = @{}
  foreach ($p in @(Get-CimInstance -ClassName Win32_PerfFormattedData_PerfProc_Process -ErrorAction SilentlyContinue)) {
    $perf[[int]$p.IDProcess] = [int64]$p.WorkingSetPrivate
  }
  $renderers = @($tree | Where-Object { $_.Kind -eq 'renderer' })
  [pscustomobject]@{
    Renderers      = $renderers.Count
    RendererPwsMB  = [math]::Round((($renderers | ForEach-Object { $perf[$_.Pid] } | Measure-Object -Sum).Sum) / 1MB, 1)
    RendererPrivMB = [math]::Round((($renderers | Measure-Object -Property PrivateBytes -Sum).Sum) / 1MB, 1)
    TotalPrivMB    = [math]::Round((($tree | Measure-Object -Property PrivateBytes -Sum).Sum) / 1MB, 1)
    Processes      = $tree.Count
  }
}

function Get-Median([double[]] $values) {
  $s = @($values | Sort-Object)
  return $s[[int][math]::Floor($s.Count / 2)]
}

$results = [ordered]@{}
try {
  for ($i = 0; $i -lt 50 -and -not (Test-Path $portFile); $i++) { Start-Sleep -Milliseconds 100 }
  $base = "http://127.0.0.1:$((Get-Content $portFile).Trim())/"
  $extra = @("--veyra-memory-test=$base", "--veyra-memory-measure=$Tabs")
  if ($Urls.Count) { $extra += "--veyra-memory-measure-urls=$($Urls -join '|')" }
  $launch = Start-VeyraIsolated -ExePath $exe -ProfileRoot $profileRoot -ExtraArgs $extra
  Assert-VeyraProfileIsolated -Launch $launch -ProfileRoot $profileRoot
  $log = Join-Path $profileRoot 'veyra_debug.log'
  $deadline = [DateTime]::UtcNow.AddSeconds($TimeoutSec)
  $pending = @('loaded', 'frozen', 'slept')
  while ($pending.Count -and [DateTime]::UtcNow -lt $deadline -and -not $launch.Process.HasExited) {
    Start-Sleep -Milliseconds 500
    if (-not (Test-Path $log)) { continue }
    $text = Get-Content -LiteralPath $log -Raw
    $state = $pending[0]
    if ($text -notmatch "MEMTEST MEASURE $state(?: (\d+))?") { continue }
    $count = $Matches[1]
    Start-Sleep -Seconds 1
    $samples = @(1..3 | ForEach-Object { $s = Get-Sample $launch; Start-Sleep -Seconds 4; $s })
    $results[$state] = [pscustomobject]@{
      State          = $state + $(if ($count) { " ($count)" } else { '' })
      Renderers      = Get-Median ($samples | ForEach-Object { $_.Renderers })
      RendererPwsMB  = Get-Median ($samples | ForEach-Object { $_.RendererPwsMB })
      RendererPrivMB = Get-Median ($samples | ForEach-Object { $_.RendererPrivMB })
      TotalPrivMB    = Get-Median ($samples | ForEach-Object { $_.TotalPrivMB })
      Processes      = Get-Median ($samples | ForEach-Object { $_.Processes })
    }
    $pending = @($pending | Select-Object -Skip 1)
  }
  if (-not $launch.Process.WaitForExit(60000)) { [void](Stop-VeyraIsolated -Launch $launch) }
} finally {
  New-Item -ItemType File -Path "$portFile.stop" -Force | Out-Null
  if (-not $server.WaitForExit(3000)) { Stop-Process -Id $server.Id -Force -ErrorAction SilentlyContinue }
}
$results.Values | Format-Table -AutoSize | Out-String | Write-Host
if ($results.Contains('loaded') -and $results.Contains('slept')) {
  $l = $results['loaded']; $f = $results['frozen']; $s = $results['slept']
  Write-Host ("Sleeping saved {0:N1} MB renderer private working set ({1:P0}), {2:N1} MB total private bytes" -f `
      ($l.RendererPwsMB - $s.RendererPwsMB), (($l.RendererPwsMB - $s.RendererPwsMB) / [math]::Max(1, $l.RendererPwsMB)), ($l.TotalPrivMB - $s.TotalPrivMB))
  if ($f) {
    Write-Host ("Freezing saved {0:N1} MB renderer private working set ({1:P0}), {2:N1} MB total private bytes" -f `
        ($l.RendererPwsMB - $f.RendererPwsMB), (($l.RendererPwsMB - $f.RendererPwsMB) / [math]::Max(1, $l.RendererPwsMB)), ($l.TotalPrivMB - $f.TotalPrivMB))
  }
}
# Why tabs stayed awake (outcome per tab, no URLs in the log).
$log = Join-Path $profileRoot 'veyra_debug.log'
if (Test-Path $log) {
  Select-String -LiteralPath $log -Pattern 'Tab \d+ sleep: (.+)$' | ForEach-Object { $_.Matches[0].Groups[1].Value } |
    Group-Object | ForEach-Object { Write-Host ("Sleep outcome {0}: {1}" -f $_.Name, $_.Count) }
  Select-String -LiteralPath $log -Pattern '(MEMTEST MEASURE tab .*|Tab \d+ page check: .*)$' |
    ForEach-Object { Write-Host "  $($_.Matches[0].Groups[1].Value)" }
}
[void](Remove-VeyraTempDir $root)
