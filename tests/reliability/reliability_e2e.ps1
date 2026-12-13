<#
.SYNOPSIS
  Reliability and diagnostics end-to-end check across three browser runs on one fresh, isolated profile, fully
  offline. Covers: REL-002 (integrity check; a damaged database is restored from the latest backup), REL-003 (daily
  backups, keep 7), REL-004/REL-005 (startup succeeds with a damaged database; the user is told calmly; a failing
  Shields list update keeps browsing working and shows no notice), REL-009 (disk full: notice once, no corruption,
  the write is retried), SES-004 (crashed page), SES-005 (GPU process crash recovery; three real GPU crashes ->
  "Turn off hardware acceleration" notice -> --disable-gpu at the next start -> turned back on in settings), SES-006
  (hung page: Wait / Close page), SES-010 (local crash reports, nothing uploaded).

.DESCRIPTION
  Runs veyra.exe --veyra-reliability-test=<phase> (app/core/reliability_selftest.cc):
    main      maintenance + backups + rotation, disk full in session.db, hung page, crashed page and crash report,
              three GPU process crashes (chrome://gpucrash) and the hardware acceleration offer, a Shields list
              update that fails (lists fetched from a 404 on the loopback fixture server). Recorded with a NetLog: no
              request may leave the machine.
    restored  after this script overwrote the header of bookmarks.db: the file was moved to Backups\Damaged and the
              latest backup restored (with the bookmark added in main); a restore of history.db is scheduled
              through the settings page's bridge command; started with --disable-gpu, hardware acceleration is
              turned back on through the bridge.
    applied   the scheduled restore was applied at startup; no --disable-gpu.
  "RELTEST ... PASS|FAIL" lines, "RELTEST RESULT PASS|FAIL" and exit code 0 only on pass.

  Crash reports: Crashpad starts before any Veyra code (inside chrome_elf.dll) and is only enabled by
  crash_reporter.cfg next to veyra.exe, which the development preset does not install (VEYRA_CRASH_REPORTS=OFF).
  -CrashReports copies resources\crash_reporter.cfg next to the given veyra.exe for this run (and removes it again
  if it was not there). The script always sets BREAKPAD_DUMP_LOCATION to <profile>\Crashpad, so reports never land
  in the real %LOCALAPPDATA%\Veyra\User Data; it fails if that folder appears during the run.

  -ScreenshotScript <capture.ps1> captures the browser window whenever the log says "RELTEST screenshot <name>"
  (hung-page notice, disk-full notice, restored notice, settings System section) into <WorkDir>\shots\<name>.png.

.EXAMPLE
  ./tests/reliability/reliability_e2e.ps1 -ExePath out\win-x64-dev\app\Release\veyra.exe -CrashReports
#>
[CmdletBinding()]
param(
  [string] $ExePath = '',
  [string] $WorkDir = '',
  [int] $TimeoutSec = 240,
  [switch] $CrashReports,
  [string] $ScreenshotScript = '',
  # Development: run single phases, e.g. -Phases hung or -Phases gpu.
  [string[]] $Phases = @('main', 'restored', 'applied'),
  [switch] $KeepProfile
)

$ErrorActionPreference = 'Stop'
Import-Module (Join-Path $PSScriptRoot '..\security\VeyraTestCommon.psm1') -Force

$exe = Resolve-VeyraExe $ExePath
if ($WorkDir) {
  $profileRoot = Join-Path $WorkDir ('reliability-test-' + [guid]::NewGuid().ToString('N').Substring(0, 8))
  New-Item -ItemType Directory -Path $profileRoot -Force | Out-Null
} else {
  $profileRoot = New-VeyraTempDir -Prefix 'reliability'
}
Write-Host "Profile: $profileRoot"
$shots = Join-Path $profileRoot 'shots'
if ($WorkDir) { $shots = Join-Path $WorkDir 'shots' }

# Crash reports stay inside the test profile (inherited by veyra.exe and its children).
$env:BREAKPAD_DUMP_LOCATION = Join-Path $profileRoot 'Crashpad'
$realCrashpad = Join-Path $env:LOCALAPPDATA 'Veyra\User Data\Crashpad'
$realCrashpadBefore = Test-Path -LiteralPath $realCrashpad
$cfg = Join-Path (Split-Path -Parent $exe) 'crash_reporter.cfg'
$addedCfg = $false
if ($CrashReports -and -not (Test-Path -LiteralPath $cfg)) {
  Copy-Item -LiteralPath (Join-Path $PSScriptRoot '..\..\resources\crash_reporter.cfg') -Destination $cfg
  $addedCfg = $true
}

$log = Join-Path $profileRoot 'veyra_debug.log'
$netlog = Join-Path $profileRoot 'netlog.json'
$allOk = $true
try {
  foreach ($phase in $Phases) {
    if ($phase -eq 'restored') {
      # Damage bookmarks.db the way a bad sector or a torn write would: the header is gone.
      $db = Join-Path $profileRoot 'Default\Veyra\bookmarks.db'
      $bytes = [byte[]](,0x58 * 4096)
      $fs = [System.IO.File]::Open($db, 'Open', 'Write')
      try { $fs.Write($bytes, 0, $bytes.Length) } finally { $fs.Close() }
      Remove-Item -LiteralPath "$db-wal", "$db-shm" -ErrorAction SilentlyContinue
      Write-Host "Damaged $db"
    }
    Remove-Item -LiteralPath $log -ErrorAction SilentlyContinue
    # The window may sit behind other windows while the test runs: Chromium would treat it as hidden (no
    # painting, no hang monitor), so occlusion tracking is off for these runs.
    $extra = @("--veyra-reliability-test=$phase", '--veyra-maintenance-delay-ms=1000', '--disable-backgrounding-occluded-windows')
    if ($phase -eq 'main') {
      # REL-004: Shields list updates go to the loopback fixture server (404), never to the internet.
      $extra += @("--log-net-log=$netlog", '--net-log-capture-mode=Default', '--veyra-test-fixtures',
        '--veyra-test-shields-list-url=fixtures')
    }
    $launch = Start-VeyraIsolated -ExePath $exe -ProfileRoot $profileRoot -ExtraArgs $extra
    if ($phase -eq 'main') { Assert-VeyraProfileIsolated -Launch $launch -ProfileRoot $profileRoot }
    $captured = @{}
    $deadline = (Get-Date).AddSeconds($TimeoutSec)
    while (-not $launch.Process.HasExited -and (Get-Date) -lt $deadline) {
      Start-Sleep -Milliseconds 500
      if ($ScreenshotScript -and (Test-Path -LiteralPath $log)) {
        $names = @(Get-Content -LiteralPath $log -ErrorAction SilentlyContinue |
            Where-Object { $_ -match 'RELTEST screenshot (\S+)' } | ForEach-Object { ($_ -split 'RELTEST screenshot ')[1].Trim() })
        foreach ($n in $names) {
          if ($captured.ContainsKey($n)) { continue }
          $captured[$n] = $true
          New-Item -ItemType Directory -Force -Path $shots | Out-Null
          Start-Sleep -Milliseconds 700  # Let the notice paint.
          & powershell -NoProfile -ExecutionPolicy Bypass -File $ScreenshotScript -ProcessId $launch.Pid -Out (Join-Path $shots "$n.png") | Out-Null
          Write-Host "  screenshot: $(Join-Path $shots "$n.png")"
        }
      }
    }
    $timedOut = -not $launch.Process.HasExited
    if ($timedOut) {
      Write-Warning "Phase $phase timed out after $TimeoutSec s; stopping the launched browser"
      [void](Stop-VeyraIsolated -Launch $launch)
    }
    $exitCode = if ($timedOut) { -1 } else { $launch.Process.ExitCode }
    $lines = @()
    if (Test-Path -LiteralPath $log) {
      $lines = @(Get-Content -LiteralPath $log | Where-Object { $_ -match 'RELTEST ' } |
          ForEach-Object { $_.Substring($_.IndexOf('RELTEST ')) })
    }
    $lines | ForEach-Object { Write-Host "  $_" }
    $ok = (-not $timedOut) -and $exitCode -eq 0 -and [bool]($lines | Where-Object { $_ -eq 'RELTEST RESULT PASS' })

    if ($phase -eq 'main') {
      # SES-010 / PRIV-001: nothing may leave the machine (no crash upload, nothing else either). Secure DNS to the default provider (Quad9, SEC-022) is the DNS setting.
      if (Test-Path -LiteralPath $netlog) {
        $text = Get-Content -LiteralPath $netlog -Raw
        $remote = @([regex]::Matches($text, '"url":"(https?|wss?)://([^/":]+)') | ForEach-Object { $_.Groups[2].Value } |
            Where-Object { $_ -notin @('127.0.0.1', 'localhost', '[::1]', 'dns.quad9.net') } | Sort-Object -Unique)
        $netOk = $remote.Count -eq 0
        Write-Host ("  netlog: {0}" -f $(if ($netOk) { 'no remote requests PASS' } else { 'remote hosts FAIL: ' + ($remote -join ', ') }))
        $ok = $ok -and $netOk
      } else {
        Write-Host '  netlog: missing FAIL'
        $ok = $false
      }
      $dumps = @(Get-ChildItem -LiteralPath $env:BREAKPAD_DUMP_LOCATION -Recurse -Filter '*.dmp' -ErrorAction SilentlyContinue)
      Write-Host "  crash reports in the test profile: $($dumps.Count)"
      if ($CrashReports -and $dumps.Count -eq 0) { Write-Host '  crash reports: none written FAIL'; $ok = $false }
      $backups = Join-Path $profileRoot 'Default\Veyra\Backups'
      $historyBackups = @(Get-ChildItem -LiteralPath $backups -Filter 'history-*.db' -ErrorAction SilentlyContinue)
      $bkOk = $historyBackups.Count -eq 7
      Write-Host ("  history backups on disk: {0} {1}" -f $historyBackups.Count, $(if ($bkOk) { 'PASS' } else { 'FAIL' }))
      $ok = $ok -and $bkOk
    }
    Write-Host ("Phase {0}: {1} (exit code {2})" -f $phase, $(if ($ok) { 'PASS' } else { 'FAIL' }), $exitCode)
    if (-not $ok) {
      $allOk = $false
      break  # Later phases depend on this one's files.
    }
  }
} finally {
  if ($addedCfg) { Remove-Item -LiteralPath $cfg -ErrorAction SilentlyContinue }
  Remove-Item Env:\BREAKPAD_DUMP_LOCATION -ErrorAction SilentlyContinue
}

if (-not $realCrashpadBefore -and (Test-Path -LiteralPath $realCrashpad)) {
  Write-Host "Crash reports reached $realCrashpad FAIL"
  $allOk = $false
}
if (-not $KeepProfile) { [void](Remove-VeyraTempDir $profileRoot) }
Write-Host ("Reliability end-to-end check: " + $(if ($allOk) { 'PASS' } else { 'FAIL' }))
exit $(if ($allOk) { 0 } else { 1 })
