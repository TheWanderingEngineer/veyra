<#
.SYNOPSIS
  Phase 1 performance comparison (Windows): Veyra vs Google Chrome vs CEF cefsimple.
  Fills the comparison columns of docs/PERF_REFERENCE.md section 6 (PERF-002/010/012/014).

.DESCRIPTION
  For each browser and each run (fresh, isolated profile every time; browsers interleaved
  round-robin so drift in machine state hits all of them equally):

  Scenario "blank" (one tab, about:blank):
    (1) Process.Start -> browser process owns a visible top-level window (s).
    (2) After -IdleMemSec (30) s from window visible: private bytes + working set of the
        whole launched tree, per process group (browser / gpu / network / storage /
        renderers / other) and process count. 5 samples 1 s apart, median.
    (4) Idle CPU of the whole tree over -CpuSec (60) s (kernel+user CPU-time deltas),
        as % of machine (all logical cores) and % of one core.
  Scenario "site" (one tab, -SiteUrl): memory after -SiteSec (60) s from window visible.
  Scenario "chrome3" (Chrome only; it accepts several URLs on the command line): three tabs
        in one window (-ThreeUrls), memory after -SiteSec s.
  Scenario "corpus" (PERF-011; Veyra and Chrome): the local 20-tab corpus served by
        tests/perf/corpus_server.js on 127.0.0.1 (started by this script unless -CorpusBaseUrl
        is given), all 20 tabs in one window (first tab active), memory after -CorpusSec
        (default 600 s = the procedure's 10 min) from window visible. Veyra opens them with
        --veyra-start-url + --veyra-start-urls, Chrome with URL arguments.

  Isolation / safety:
    * Veyra: --veyra-user-data-dir=<fresh temp dir>; cefsimple: --user-data-dir=<fresh temp
      dir> (cefsimple ignores --root-cache-path); Chrome: --user-data-dir=<fresh temp dir>
      --no-first-run --no-default-browser-check (always a separate Chrome instance).
    * Only the process tree rooted at the PID this script started is inspected or killed
      (parent PID + creation time, see VeyraTestCommon.psm1). Nothing else is touched.
    * Profile isolation is verified (<profile>\Default must appear) before measuring.
    * No input is sent to any window; shutdown is WM_CLOSE via CloseMainWindow, then a
      force-kill of our own tree as fallback. Temp profiles are deleted.

  Writes a JSON file with all raw samples and the summary (default: %TEMP%).

.EXAMPLE
  ./tests/perf/compare_browsers.ps1 -OutFile $env:TEMP\compare.json
#>
[CmdletBinding()]
param(
  [string] $VeyraExe     = 'D:\VeyraCache\test-build\veyra.exe',
  [string] $CefSimpleExe = 'D:\VeyraCache\cef-ref-build\tests\cefsimple\Release\cefsimple.exe',
  [string] $ChromeExe    = 'C:\Program Files\Google\Chrome\Application\chrome.exe',
  [string[]] $Browsers   = @('veyra', 'cefsimple', 'chrome'),
  [string[]] $Scenarios  = @('blank', 'site', 'chrome3'),
  [ValidateRange(1, 20)] [int] $Runs = 3,
  [int] $IdleMemSec = 30,
  [int] $CpuSec = 60,
  [int] $SiteSec = 60,
  [int] $CorpusSec = 600,
  [string] $CorpusBaseUrl = '',
  [string] $SiteUrl = 'https://en.wikipedia.org/wiki/Chromium_(web_browser)',
  [string[]] $ThreeUrls = @('https://en.wikipedia.org/wiki/Chromium_(web_browser)', 'https://example.com/', 'https://developer.mozilla.org/en-US/'),
  [string] $OutFile = '',
  [int] $WindowTimeoutSec = 60
)

$ErrorActionPreference = 'Stop'
Import-Module (Join-Path (Split-Path -Parent $PSScriptRoot) 'security\VeyraTestCommon.psm1') -Force

function Get-Median([double[]] $values) {
  if ($null -eq $values -or $values.Count -eq 0) { return $null }
  $s = @($values | Sort-Object); $n = $s.Count
  if ($n % 2 -eq 1) { return [double]$s[[int][Math]::Floor($n / 2)] }
  return ([double]$s[$n / 2 - 1] + [double]$s[$n / 2]) / 2
}

function Get-Stat([double[]] $v, [int] $digits = 1) {
  if ($null -eq $v -or $v.Count -eq 0) { return $null }
  [pscustomobject]@{
    median = [Math]::Round((Get-Median $v), $digits)
    min    = [Math]::Round(($v | Measure-Object -Minimum).Minimum, $digits)
    max    = [Math]::Round(($v | Measure-Object -Maximum).Maximum, $digits)
    values = @($v | ForEach-Object { [Math]::Round($_, $digits) })
  }
}

$Groups = @('browser', 'gpu', 'network', 'storage', 'renderers', 'other')
function Get-Group($p) {
  switch ($p.Kind) {
    'browser'         { return 'browser' }
    'gpu-process'     { return 'gpu' }
    'utility:network' { return 'network' }
    'utility:storage' { return 'storage' }
    'renderer'        { return 'renderers' }
    default           { return 'other' }
  }
}

function Get-BrowserConfig([string] $name) {
  switch ($name) {
    'veyra'     { return [pscustomobject]@{ Name = 'veyra';     Exe = $VeyraExe;     ProfileArg = '--veyra-user-data-dir='; UrlArgs = { param($u) $a = @("--veyra-start-url=$(@($u)[0])"); if (@($u).Count -gt 1) { $a += '--veyra-start-urls=' + ((@($u) | Select-Object -Skip 1) -join '|') }; $a }; Fixed = @() } }
    'cefsimple' { return [pscustomobject]@{ Name = 'cefsimple'; Exe = $CefSimpleExe; ProfileArg = '--user-data-dir=';       UrlArgs = { param($u) @($u | ForEach-Object { "--url=$_" } | Select-Object -First 1) }; Fixed = @() } }
    'chrome'    { return [pscustomobject]@{ Name = 'chrome';    Exe = $ChromeExe;    ProfileArg = '--user-data-dir=';       UrlArgs = { param($u) @($u) }; Fixed = @('--no-first-run', '--no-default-browser-check') } }
    default     { throw "unknown browser $name" }
  }
}

function Join-Args([string[]] $Arguments) {   # same quoting as the (non-exported) module helper
  $parts = foreach ($a in $Arguments) { if ($a -match '[\s"]') { '"' + ($a -replace '"', '\"') + '"' } else { $a } }
  return ($parts -join ' ')
}

function Start-Isolated($cfg, [string] $profileRoot, [string[]] $urls) {
  $argList = @("$($cfg.ProfileArg)$profileRoot") + $cfg.Fixed + (& $cfg.UrlArgs $urls)
  $psi = New-Object System.Diagnostics.ProcessStartInfo
  $psi.FileName = $cfg.Exe
  $psi.Arguments = Join-Args $argList
  $psi.UseShellExecute = $false
  $psi.WorkingDirectory = Split-Path -Parent $cfg.Exe
  $sw = [System.Diagnostics.Stopwatch]::StartNew()
  $proc = [System.Diagnostics.Process]::Start($psi)
  return [pscustomobject]@{
    Process = $proc; Pid = $proc.Id; StartTime = $proc.StartTime; Stopwatch = $sw
    Arguments = $psi.Arguments; CommandLine = ('"{0}" {1}' -f $cfg.Exe, $psi.Arguments); Tracked = @{}
  }
}

function Measure-Memory($launch) {
  $samples = @()
  for ($s = 0; $s -lt 5; $s++) {
    $samples += , @(Get-VeyraProcessTree -Launch $launch)
    if ($s -lt 4) { Start-Sleep -Seconds 1 }
  }
  $per = [ordered]@{}
  foreach ($g in $Groups) {
    $priv = @(); $ws = @(); $cnt = @()
    foreach ($smp in $samples) {
      $sel = @($smp | Where-Object { (Get-Group $_) -eq $g })
      $priv += [double](($sel | Measure-Object PrivateBytes -Sum).Sum)
      $ws += [double](($sel | Measure-Object WorkingSet -Sum).Sum)
      $cnt += $sel.Count
    }
    $per[$g] = [pscustomobject]@{ count = [int](Get-Median $cnt); privateMB = [Math]::Round((Get-Median $priv) / 1MB, 1); workingSetMB = [Math]::Round((Get-Median $ws) / 1MB, 1) }
  }
  $tp = @(); $tw = @(); $tc = @()
  foreach ($smp in $samples) {
    $tp += [double](($smp | Measure-Object PrivateBytes -Sum).Sum)
    $tw += [double](($smp | Measure-Object WorkingSet -Sum).Sum)
    $tc += $smp.Count
  }
  $last = $samples[$samples.Count - 1]
  $procs = @($last | ForEach-Object {
    [pscustomobject]@{
      pid = $_.Pid; kind = $_.Kind; group = (Get-Group $_)
      extension = [bool]($_.CommandLine -match '--extension-process')
      privateMB = [Math]::Round($_.PrivateBytes / 1MB, 1); workingSetMB = [Math]::Round($_.WorkingSet / 1MB, 1)
    }
  })
  $ext = @($procs | Where-Object { $_.extension })
  [pscustomobject]@{
    processCount = [int](Get-Median $tc)
    extensionRendererCount = $ext.Count
    extensionRendererPrivateMB = [Math]::Round([double](($ext | Measure-Object privateMB -Sum).Sum), 1)
    totalPrivateMB = [Math]::Round((Get-Median $tp) / 1MB, 1)
    totalWorkingSetMB = [Math]::Round((Get-Median $tw) / 1MB, 1)
    perGroup = $per
    processes = $procs
  }
}

function Measure-Cpu($launch, [int] $seconds) {
  $cores = [Environment]::ProcessorCount
  $before = @{}
  foreach ($p in @(Get-VeyraProcessTree -Launch $launch)) { $before["$($p.Pid)|$($p.CreationDate.Ticks)"] = $p }
  $sw = [System.Diagnostics.Stopwatch]::StartNew()
  Start-Sleep -Seconds $seconds
  $after = @(Get-VeyraProcessTree -Launch $launch)
  $wall = $sw.Elapsed.Ticks
  $total = [int64]0; $perG = @{}; $new = 0
  foreach ($p in $after) {
    $key = "$($p.Pid)|$($p.CreationDate.Ticks)"
    if ($before.ContainsKey($key)) { $d = $p.CpuTime100ns - $before[$key].CpuTime100ns } else { $d = $p.CpuTime100ns; $new++ }
    $total += $d
    $g = Get-Group $p
    if ($perG.ContainsKey($g)) { $perG[$g] += $d } else { $perG[$g] = $d }
  }
  $seenKeys = @{}; foreach ($p in $after) { $seenKeys["$($p.Pid)|$($p.CreationDate.Ticks)"] = $true }
  $exited = @($before.Keys | Where-Object { -not $seenKeys.ContainsKey($_) }).Count
  [pscustomobject]@{
    seconds = [Math]::Round($wall / 1e7, 1)
    cpuSeconds = [Math]::Round($total / 1e7, 3)
    pctOfMachine = [Math]::Round(100.0 * $total / ($wall * $cores), 3)
    pctOfOneCore = [Math]::Round(100.0 * $total / $wall, 3)
    newProcesses = $new; exitedProcesses = $exited
    perGroupCpuSeconds = @($perG.Keys | Sort-Object | ForEach-Object { [pscustomobject]@{ group = $_; cpuSeconds = [Math]::Round($perG[$_] / 1e7, 3) } })
  }
}

function Invoke-Run([string] $browser, [string] $scenario, [int] $run) {
  $cfg = Get-BrowserConfig $browser
  $urls = switch ($scenario) { 'blank' { @('about:blank') } 'site' { @($SiteUrl) } 'chrome3' { $ThreeUrls } 'corpus' { @(1..20 | ForEach-Object { "$CorpusBaseUrl/c/$_" }) } }
  $profileRoot = New-VeyraTempDir "cmp-$browser-$scenario$run"
  $launch = $null
  $rec = [ordered]@{ browser = $browser; scenario = $scenario; run = $run; started = (Get-Date).ToString('s') }
  try {
    $launch = Start-Isolated $cfg $profileRoot $urls
    $rec.commandLine = $launch.CommandLine
    $t = Wait-VeyraWindow -Launch $launch -TimeoutSec $WindowTimeoutSec
    if ($null -eq $t) { throw "$browser/$scenario run ${run}: no visible main window within $WindowTimeoutSec s" }
    $rec.launchToWindowSec = [Math]::Round($t, 3)
    Assert-VeyraProfileIsolated -Launch $launch -ProfileRoot $profileRoot
    # Extra guard: every child must carry our temp profile path (Veyra passes its own switch).
    $tree = @(Get-VeyraProcessTree -Launch $launch)
    $rec.childrenWithProfilePath = @($tree | Where-Object { $_.Kind -ne 'browser' -and $_.CommandLine -and $_.CommandLine.Contains($profileRoot) }).Count
    $rec.children = @($tree | Where-Object { $_.Kind -ne 'browser' }).Count

    $memAt = if ($scenario -eq 'blank') { $IdleMemSec } elseif ($scenario -eq 'corpus') { $CorpusSec } else { $SiteSec }
    $wait = $memAt - ($launch.Stopwatch.Elapsed.TotalSeconds - $t)
    if ($wait -gt 0) { Start-Sleep -Milliseconds ([int]($wait * 1000)) }
    $rec.memory = Measure-Memory $launch
    if ($scenario -eq 'blank') { $rec.cpu = Measure-Cpu $launch $CpuSec }
    $line = "{0,-9} {1,-7} run {2}: window {3:N3} s | {4} procs, {5} MB private, {6} MB WS" -f $browser, $scenario, $run, $t, $rec.memory.processCount, $rec.memory.totalPrivateMB, $rec.memory.totalWorkingSetMB
    if ($rec.Contains('cpu')) { $line += (" | CPU {0}% machine / {1}% core" -f $rec.cpu.pctOfMachine, $rec.cpu.pctOfOneCore) }
    Write-Host $line
  } catch {
    $rec.error = $_.Exception.Message
    Write-Host "ERROR $browser/$scenario/${run}: $($_.Exception.Message)" -ForegroundColor Red
  } finally {
    if ($launch) { $rec.shutdown = Stop-VeyraIsolated -Launch $launch }
    $rec.profileRemoved = Remove-VeyraTempDir $profileRoot
  }
  return [pscustomobject]$rec
}

foreach ($b in $Browsers) { $c = Get-BrowserConfig $b; if (-not (Test-Path -LiteralPath $c.Exe)) { throw "$b not found: $($c.Exe)" } }
if (-not $OutFile) { $OutFile = Join-Path ([System.IO.Path]::GetTempPath()) ("veyra-compare-{0}.json" -f (Get-Date -Format 'yyyyMMdd-HHmmss')) }

$corpusServer = $null
if ($Scenarios -contains 'corpus' -and -not $CorpusBaseUrl) {
  $portFile = Join-Path ([System.IO.Path]::GetTempPath()) ('veyra-corpus-' + [guid]::NewGuid().ToString('N').Substring(0, 8) + '.port')
  $corpusServer = Start-Process -FilePath 'node' -ArgumentList @("`"$(Join-Path $PSScriptRoot 'corpus_server.js')`"", "`"$portFile`"") -PassThru -WindowStyle Hidden
  for ($i = 0; $i -lt 50 -and -not (Test-Path $portFile); $i++) { Start-Sleep -Milliseconds 100 }
  if (-not (Test-Path $portFile)) { throw 'corpus server did not start (node.js needed)' }
  $CorpusBaseUrl = "http://127.0.0.1:$((Get-Content $portFile).Trim())"
  Write-Host "Corpus: $CorpusBaseUrl/c/1..20"
}

$results = New-Object System.Collections.ArrayList
foreach ($scenario in $Scenarios) {
  for ($r = 1; $r -le $Runs; $r++) {
    foreach ($b in $Browsers) {
      if ($scenario -eq 'chrome3' -and $b -ne 'chrome') { continue }
      if ($scenario -eq 'corpus' -and $b -eq 'cefsimple') { continue }
      [void]$results.Add((Invoke-Run $b $scenario $r))
      Start-Sleep -Seconds 3
    }
  }
}

if ($corpusServer) {
  New-Item -ItemType File -Path "$portFile.stop" -Force | Out-Null
  if (-not $corpusServer.WaitForExit(3000)) { Stop-Process -Id $corpusServer.Id -Force -ErrorAction SilentlyContinue }
  Remove-Item -LiteralPath $portFile, "$portFile.stop" -Force -ErrorAction SilentlyContinue
}

# Summary: median/min/max across runs.
$summary = New-Object System.Collections.ArrayList
foreach ($scenario in $Scenarios) {
  foreach ($b in $Browsers) {
    $rs = @($results | Where-Object { $_.browser -eq $b -and $_.scenario -eq $scenario -and -not $_.PSObject.Properties['error'] -and $_.memory })
    if ($rs.Count -eq 0) { continue }
    $s = [ordered]@{ browser = $b; scenario = $scenario; runs = $rs.Count }
    $s.launchToWindowSec = Get-Stat ([double[]]@($rs | ForEach-Object { $_.launchToWindowSec })) 3
    $s.processCount = Get-Stat ([double[]]@($rs | ForEach-Object { $_.memory.processCount })) 0
    $s.totalPrivateMB = Get-Stat ([double[]]@($rs | ForEach-Object { $_.memory.totalPrivateMB }))
    $s.totalWorkingSetMB = Get-Stat ([double[]]@($rs | ForEach-Object { $_.memory.totalWorkingSetMB }))
    $pg = [ordered]@{}
    foreach ($g in $Groups) {
      $pg[$g] = [pscustomobject]@{
        count = Get-Stat ([double[]]@($rs | ForEach-Object { $_.memory.perGroup[$g].count })) 0
        privateMB = Get-Stat ([double[]]@($rs | ForEach-Object { $_.memory.perGroup[$g].privateMB }))
        workingSetMB = Get-Stat ([double[]]@($rs | ForEach-Object { $_.memory.perGroup[$g].workingSetMB }))
      }
    }
    $s.perGroup = $pg
    $s.extensionRendererCount = Get-Stat ([double[]]@($rs | ForEach-Object { $_.memory.extensionRendererCount })) 0
    $s.extensionRendererPrivateMB = Get-Stat ([double[]]@($rs | ForEach-Object { $_.memory.extensionRendererPrivateMB }))
    $cpuRs = @($rs | Where-Object { $_.PSObject.Properties['cpu'] })
    if ($cpuRs.Count) {
      $s.cpuPctOfMachine = Get-Stat ([double[]]@($cpuRs | ForEach-Object { $_.cpu.pctOfMachine })) 3
      $s.cpuPctOfOneCore = Get-Stat ([double[]]@($cpuRs | ForEach-Object { $_.cpu.pctOfOneCore })) 3
    }
    [void]$summary.Add([pscustomobject]$s)
  }
}

Write-Host ''
foreach ($s in $summary) {
  Write-Host ("{0,-9} {1,-7}: window {2} s [{3}-{4}] | procs {5} | private {6} MB [{7}-{8}] | WS {9} MB [{10}-{11}]" -f $s.browser, $s.scenario,
    $s.launchToWindowSec.median, $s.launchToWindowSec.min, $s.launchToWindowSec.max, $s.processCount.median,
    $s.totalPrivateMB.median, $s.totalPrivateMB.min, $s.totalPrivateMB.max, $s.totalWorkingSetMB.median, $s.totalWorkingSetMB.min, $s.totalWorkingSetMB.max)
  Write-Host ("          groups (median private MB / count): " + (($Groups | ForEach-Object { "{0} {1}/{2}" -f $_, $s.perGroup[$_].privateMB.median, $s.perGroup[$_].count.median }) -join ', '))
  Write-Host ("          extension renderers (subset of renderers, last sample): {0}, {1} MB private" -f $s.extensionRendererCount.median, $s.extensionRendererPrivateMB.median)
  if ($s.PSObject.Properties['cpuPctOfMachine']) { Write-Host ("          idle CPU {0}% machine [{1}-{2}] = {3}% one core" -f $s.cpuPctOfMachine.median, $s.cpuPctOfMachine.min, $s.cpuPctOfMachine.max, $s.cpuPctOfOneCore.median) }
}

$out = [ordered]@{
  date = (Get-Date).ToString('s')
  machine = [ordered]@{ cpu = (Get-CimInstance Win32_Processor | Select-Object -First 1).Name.Trim(); logicalCores = [Environment]::ProcessorCount; os = (Get-CimInstance Win32_OperatingSystem).Caption }
  versions = [ordered]@{ chrome = (Get-Item -LiteralPath $ChromeExe).VersionInfo.ProductVersion; libcefVeyra = (Get-Item -LiteralPath (Join-Path (Split-Path $VeyraExe) 'libcef.dll')).VersionInfo.ProductVersion; libcefCefsimple = (Get-Item -LiteralPath (Join-Path (Split-Path $CefSimpleExe) 'libcef.dll')).VersionInfo.ProductVersion }
  settings = [ordered]@{ runs = $Runs; idleMemSec = $IdleMemSec; cpuSec = $CpuSec; siteSec = $SiteSec; siteUrl = $SiteUrl; threeUrls = $ThreeUrls; corpusSec = $CorpusSec; corpusBaseUrl = $CorpusBaseUrl }
  summary = $summary
  runs = $results
}
($out | ConvertTo-Json -Depth 8) | Set-Content -LiteralPath $OutFile -Encoding UTF8
Write-Host "JSON: $OutFile"
