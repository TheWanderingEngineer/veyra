<#
.SYNOPSIS
  Video playback smoothness (dropped frames, frame rates, decoder, GPU status, CPU and GPU use) of a test build, or
  of Chrome for comparison. Live pages (e.g. YouTube) need the network; -Local plays a recorded 1080p60 video from
  127.0.0.1 (tests/perf/video_server.js) and needs none. Results and method: docs/PERF_REFERENCE.md, video playback.

.DESCRIPTION
  Starts veyra.exe (test build: win-x64-dev, for the loopback CDP port TST-003) on a fresh profile under %TEMP% with
  --veyra-start-url=<Url>, or Chrome (-Chrome) with a temporary --user-data-dir, then tests/perf/video_cdp.mjs mutes
  and plays the page's video and measures for -Seconds: getVideoPlaybackQuality dropped/total frames,
  requestVideoFrameCallback rate, the page's requestAnimationFrame rate, the sidebar's running animations, the
  decoder (Media domain) and the GPU feature status. CPU time of each process type and the GPU process's GPU-engine
  use over the same seconds are added. -ExtraArgs are passed to the browser (A/B runs: e.g. '--disable-gpu'),
  -Prefs / -SeedSql seed the fresh profile. The window appears on screen; nothing is sent to the desktop; audio is
  muted (--mute-audio).

.EXAMPLE
  powershell -File tests/perf/measure_video.ps1 -ExePath E:\veyra_wt\winvid\app\Release\veyra.exe -Local -HangTab

.EXAMPLE
  powershell -File tests/perf/measure_video.ps1 -ExePath E:\veyra_wt\winvid\app\Release\veyra.exe -Url 'https://www.youtube.com/watch?v=LXb3EKWsInQ'
#>
[CmdletBinding()]
param(
  [string] $ExePath = '',
  [string] $Url = 'https://www.youtube.com/watch?v=LXb3EKWsInQ',
  [string] $Match = 'youtube.com/watch',
  [int] $Seconds = 20,
  [string] $Quality = 'hd1080',
  [ValidateSet('normal', 'fullscreen', 'theater')] [string] $Mode = 'normal',
  [string[]] $ExtraArgs = @(),
  # Prefs for the fresh Veyra profile, 'key|type|value' (type 0 bool, 1 int, 2 string), e.g.
  # 'window.lastPlacement|2|0,0,1320,860,1' (maximized), 'appearance.finish|2|aurora'.
  [string[]] $Prefs = @(),
  # Other profile databases to seed: '<file name>=<.sql file>' (written to <profile>\Default\Veyra\).
  [string[]] $SeedSql = @(),
  [switch] $Chrome,
  [string] $ChromePath = 'C:\Program Files\Google\Chrome\Application\chrome.exe',
  [string] $OutFile = '',
  # Local mode (no network): a recorded 1080p60 video served from 127.0.0.1 (tests/perf/video_server.js).
  [switch] $Local,
  [string] $VideoFile = 'E:\veyra_wt\video_media\local1080p60.mp4',
  # Local mode: a background tab that never finishes loading (its spinner keeps animating in the sidebar).
  [switch] $HangTab
)

$ErrorActionPreference = 'Stop'
Import-Module (Join-Path $PSScriptRoot '..\security\VeyraTestCommon.psm1') -Force

$l = [System.Net.Sockets.TcpListener]::new([System.Net.IPAddress]::Loopback, 0)
$l.Start(); $port = $l.LocalEndpoint.Port; $l.Stop()

$server = $null
if ($Local) {
  # No network: tests/perf/video_server.js serves a 1080p60 video from -VideoFile (recorded once in Veyra itself).
  $portFile = Join-Path ([System.IO.Path]::GetTempPath()) ("veyra-video-port-{0}.txt" -f [guid]::NewGuid().ToString('N').Substring(0, 8))
  New-Item -ItemType Directory -Path (Split-Path -Parent $VideoFile) -Force | Out-Null
  $server = Start-Process -FilePath 'node' -PassThru -WindowStyle Hidden -ArgumentList @(
      "`"$(Join-Path $PSScriptRoot 'video_server.js')`"", "`"$portFile`"", "`"$VideoFile`"")
  for ($i = 0; $i -lt 50 -and -not (Test-Path $portFile); $i++) { Start-Sleep -Milliseconds 100 }
  $base = "http://127.0.0.1:$((Get-Content $portFile).Trim())/"
  if (-not (Test-Path $VideoFile) -and -not $Chrome) {
    Write-Host "Recording the local test video into $VideoFile (about 50 s)"
    $mk = New-VeyraTempDir -Prefix 'video-make'
    $mkLaunch = Start-VeyraIsolated -ExePath (Resolve-VeyraExe $ExePath) -ProfileRoot $mk -ExtraArgs @(
        '--disable-backgrounding-occluded-windows', '--mute-audio', "--veyra-start-url=${base}make")
    for ($i = 0; $i -lt 180 -and -not (Test-Path "$VideoFile.type"); $i++) { Start-Sleep -Milliseconds 500 }
    [void](Stop-VeyraIsolated -Launch $mkLaunch); [void](Remove-VeyraTempDir $mk)
    if (-not (Test-Path $VideoFile)) {
      Stop-Process -Id $server.Id -Force -ErrorAction SilentlyContinue
      Remove-Item -LiteralPath $portFile -Force -ErrorAction SilentlyContinue
      throw 'recording the local test video failed'
    }
  }
  $Url = "${base}play"
  $Match = '/play'
  if ($HangTab) { $ExtraArgs += "--veyra-start-urls=${base}hang" }
}
$root = New-VeyraTempDir -Prefix 'video'

if ($Chrome) {
  $psi = New-Object System.Diagnostics.ProcessStartInfo
  $psi.FileName = $ChromePath
  $psi.Arguments = ((@("--user-data-dir=$root", "--remote-debugging-port=$port", '--no-first-run',
      '--no-default-browser-check', '--disable-backgrounding-occluded-windows', '--start-maximized', '--mute-audio') + $ExtraArgs + @($Url)) |
      ForEach-Object { if ($_ -match '\s') { '"' + $_ + '"' } else { $_ } }) -join ' '
  $psi.UseShellExecute = $false
  $proc = [System.Diagnostics.Process]::Start($psi)
  $launch = [pscustomobject]@{ Process = $proc; Pid = $proc.Id; StartTime = $proc.StartTime; Tracked = @{} }
} else {
  $exe = Resolve-VeyraExe $ExePath
  if ($Prefs.Count -gt 0) {
    # Seed the fresh profile's prefs.db (app/services/prefs: key, type 0 bool / 1 int / 2 string, value).
    $sqlite = 'E:\veyra_wt\tools\sqlite3.exe'
    $dir = Join-Path $root 'Default\Veyra'
    New-Item -ItemType Directory -Path $dir -Force | Out-Null
    $sql = 'CREATE TABLE prefs (key TEXT PRIMARY KEY NOT NULL, type INTEGER NOT NULL, value TEXT NOT NULL) WITHOUT ROWID; PRAGMA user_version=1;'
    foreach ($p in $Prefs) {
      $k, $t, $v = $p.Split('|', 3)
      $sql += " INSERT INTO prefs VALUES('$($k -replace "'", "''")', $([int]$t), '$($v -replace "'", "''")');"
    }
    & $sqlite (Join-Path $dir 'prefs.db') $sql
  }
  foreach ($seed in $SeedSql) {
    # '<db file name>=<.sql file>', e.g. 'newtab.db=D:\x\newtab.sql' (schema + rows + PRAGMA user_version).
    $name, $file = $seed.Split('=', 2)
    $dir = Join-Path $root 'Default\Veyra'
    New-Item -ItemType Directory -Path $dir -Force | Out-Null
    & 'E:\veyra_wt\tools\sqlite3.exe' (Join-Path $dir $name) ".read '$($file -replace '\\', '/')'"
  }
  $launch = Start-VeyraIsolated -ExePath $exe -ProfileRoot $root -ExtraArgs (@(
      "--veyra-test-remote-debugging-port=$port", '--disable-backgrounding-occluded-windows', '--mute-audio',
      "--veyra-start-url=$Url") + $ExtraArgs)
}

function Get-CpuByKind($launch) {
  $map = @{}
  foreach ($p in @(Get-VeyraProcessTree -Launch $launch)) {
    $cpu = $p.CpuTime100ns / 1e7
    $kind = $p.Kind
    if (-not $map.ContainsKey($kind)) { $map[$kind] = 0.0 }
    $map[$kind] += $cpu
  }
  return $map
}

$code = 1
try {
  if (-not $Chrome) { Assert-VeyraProfileIsolated -Launch $launch -ProfileRoot $root }
  $major = [int]((& node --version).TrimStart('v').Split('.')[0])
  $nodeArgs = @()
  if ($major -lt 22) { $nodeArgs += '--experimental-websocket' }
  $json = Join-Path $root 'video.json'
  # The node script waits for playback first; CPU is sampled around the measured part by timing: start the
  # sampler after the script says it started measuring (approximated: sample at +start and +Seconds).
  $job = Start-Job -ScriptBlock {
    param($nodeArgs, $script, $port, $match, $sec, $quality, $json, $mode)
    & node @nodeArgs --no-warnings $script $port $match $sec $quality $json $mode 2>&1
  } -ArgumentList $nodeArgs, (Join-Path $PSScriptRoot 'video_cdp.mjs'), $port, $Match, $Seconds, $Quality, $json, $Mode
  # CPU time per process type and the GPU process's GPU engine use over the measured window (video_cdp.mjs writes
  # <json>.start when it starts measuring).
  $cpu0 = $null; $t0 = $null; $cpu1 = $null; $t1 = $null; $gpuUse = $null
  $deadline = [DateTime]::UtcNow.AddSeconds(150 + $Seconds)
  while ($job.State -eq 'Running' -and [DateTime]::UtcNow -lt $deadline -and -not $cpu1) {
    Start-Sleep -Milliseconds 200
    if (-not (Test-Path "$json.start")) { continue }
    $tree = @(Get-VeyraProcessTree -Launch $launch)
    $cpu0 = Get-CpuByKind $launch; $t0 = Get-Date
    $gpuPids = @($tree | Where-Object { $_.Kind -eq 'gpu-process' } | ForEach-Object { $_.Pid })
    try {
      # Windows' per-process GPU counters: the sum over the GPU process's engines, averaged over the samples.
      $samples = Get-Counter -Counter '\GPU Engine(*)\Utilization Percentage' -SampleInterval 1 `
          -MaxSamples ([Math]::Max(2, $Seconds - 2)) -ErrorAction Stop
      $per = foreach ($s in $samples) {
        ($s.CounterSamples | Where-Object { $i = $_.InstanceName; @($gpuPids | Where-Object { $i -like "pid_$($_)_*" }).Count -gt 0 } |
            Measure-Object -Property CookedValue -Sum).Sum
      }
      $gpuUse = ($per | Measure-Object -Average).Average
    } catch {
      Start-Sleep -Seconds ([Math]::Max(1, $Seconds - 2))
    }
    $cpu1 = Get-CpuByKind $launch; $t1 = Get-Date
  }
  $output = Receive-Job $job -Wait
  Remove-Job $job -Force
  $output | ForEach-Object { Write-Host $_ }
  if ($cpu0 -and $cpu1) {
    $span = ($t1 - $t0).TotalSeconds
    Write-Host ("CPU over {0:N1} s (% of one core), approximate window:" -f $span)
    foreach ($k in ($cpu1.Keys | Sort-Object)) {
      $before = if ($cpu0.ContainsKey($k)) { $cpu0[$k] } else { 0 }
      Write-Host ("  {0,-22} {1,6:N1}" -f $k, (100 * ($cpu1[$k] - $before) / $span))
    }
  }
  if ($null -ne $gpuUse) { Write-Host ("GPU engine use of the GPU process (sum of engines, %): {0:N1}" -f $gpuUse) }
  if ($OutFile -and (Test-Path $json)) { Copy-Item $json $OutFile -Force }
  $code = if (Test-Path $json) { 0 } else { 1 }
} finally {
  if ($Chrome) {
    try { [void](Get-VeyraProcessTree -Launch $launch) } catch { }
    try { $launch.Process.CloseMainWindow() | Out-Null; [void]$launch.Process.WaitForExit(5000) } catch { }
    Stop-VeyraTrackedProcesses -Launch $launch
  } else {
    [void](Stop-VeyraIsolated -Launch $launch)
  }
  [void](Remove-VeyraTempDir $root)
  if ($server) {
    New-Item -ItemType File -Path "$portFile.stop" -Force | Out-Null
    if (-not $server.WaitForExit(3000)) { Stop-Process -Id $server.Id -Force -ErrorAction SilentlyContinue }
    Remove-Item -LiteralPath $portFile, "$portFile.stop" -Force -ErrorAction SilentlyContinue
  }
}
exit $code
