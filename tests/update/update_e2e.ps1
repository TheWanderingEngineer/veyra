<#
.SYNOPSIS
  End-to-end test of auto-update v1 on Windows against a local feed on 127.0.0.1.
  Covers: UPD-001 (background check, download, apply on restart, "Restart to update" relaunch), UPD-002
  (unsigned/tampered manifest and tampered package rejected), UPD-004 (crash loop rolls back, N-1 kept),
  UPD-005 (feed URL configurable; no requests without one), UPD-008 (versions), UPD-009 (packaging and
  installer scripts), PLT-006 / OSW-009 (per-user install without admin, Start-menu shortcut, uninstall entry,
  uninstall keeps user data), ARC-007 (requests go through Chromium; no cookies or credentials).

.DESCRIPTION
  Needs a build with VEYRA_UPDATE_TEST_HOOKS (win-x64-dev or win-x64-debug preset) and node.js.
  Everything happens under -WorkDir: a test signing key generated now, three packages of the same build
  (the build's version, 90.1.0 via a version override, 90.2.0 via an override plus a crash-at-start
  marker), a temp install root, temp user data, a temp shortcut folder and a test-named HKCU uninstall key
  (Software\VeyraTest\Uninstall\VeyraE2E, deleted at the end). Nothing touches the real install location, the
  real profile or the real uninstall entries. Browser windows appear briefly; no input is sent.

  Steps: install the build's version -> run without a feed (no requests at all) -> unsigned manifest rejected -> tampered
  manifest rejected -> tampered package rejected -> 90.2.0 (crash loop) staged, restart, 3 failed launches,
  rolled back and skipped -> 90.1.0 staged, restart, runs, healthy, N-1 kept -> uninstall (data kept).

.EXAMPLE
  powershell -File tests/update/update_e2e.ps1 -ExePath 'C:\...\out\win-x64-dev\app\Release\veyra.exe' -WorkDir $env:TEMP\veyra-update-e2e
#>
param(
  [Parameter(Mandatory = $true)] [string] $ExePath,
  [Parameter(Mandatory = $true)] [string] $WorkDir,
  [switch] $Keep
)

$ErrorActionPreference = 'Stop'
$repo = Split-Path -Parent (Split-Path -Parent $PSScriptRoot)
$build = Split-Path -Parent (Resolve-Path $ExePath).Path
$tool = Join-Path $build 'veyra_release_tool.exe'
$testKey = 'Software\VeyraTest\Uninstall\VeyraE2E'
$failures = New-Object System.Collections.Generic.List[string]
$script:run = 0

if (Test-Path $WorkDir) { Remove-Item -Recurse -Force $WorkDir }
New-Item -ItemType Directory -Force $WorkDir | Out-Null
$WorkDir = (Resolve-Path $WorkDir).Path
$keys = Join-Path $WorkDir 'keys'
$feed = Join-Path $WorkDir 'feed'
$feedWin = Join-Path $feed 'windows-x64'
$install = Join-Path $WorkDir 'install'
$data = Join-Path $WorkDir 'data'
$shortcuts = Join-Path $WorkDir 'shortcuts'
$logs = Join-Path $WorkDir 'logs'
foreach ($d in @($keys, $feedWin, $data, $shortcuts, $logs)) { New-Item -ItemType Directory -Force $d | Out-Null }
$secret = Join-Path $keys 'test-signing.key'
$public = Join-Path $keys 'test-signing.pub'

function Check([bool] $ok, [string] $what) {
  if ($ok) { Write-Host "PASS  $what" } else { Write-Host "FAIL  $what" -ForegroundColor Red; $failures.Add($what) }
}

function Get-InstallProcesses {
  Get-Process -ErrorAction SilentlyContinue | Where-Object {
    try { $_.Path -and $_.Path.StartsWith($WorkDir, [StringComparison]::OrdinalIgnoreCase) } catch { $false }
  }
}

# Waits until no process from the work dir runs (the browser and its children). Kills leftovers (only
# processes started from inside -WorkDir) after the timeout.
function Wait-Quiet([int] $TimeoutSec = 90) {
  $deadline = (Get-Date).AddSeconds($TimeoutSec)
  Start-Sleep -Milliseconds 500
  # Several empty polls in a row: a process that is just being created (the launcher starting the new
  # version) may not report its path yet.
  $empty = 0
  while ((Get-Date) -lt $deadline) {
    if (Get-InstallProcesses) { $empty = 0 } else { $empty++ }
    if ($empty -ge 6) { return $true }
    Start-Sleep -Milliseconds 500
  }
  Get-InstallProcesses | Stop-Process -Force -ErrorAction SilentlyContinue
  return $false
}

# Starts the installed launcher with test switches and waits for everything to exit. Returns the browser
# log of this run (moved to logs\run-N.log). CEF starts a new log file at every browser start, so after a
# "Restart to update" the log holds the new version's lines only: the launcher log covers the handover.
function Invoke-Run([string[]] $Extra, [int] $ExitAfter = 12, [int] $TimeoutSec = 90) {
  $script:run++
  $log = Join-Path $data 'veyra_debug.log'
  if (Test-Path $log) { Remove-Item -Force $log }
  $runArgs = @("--veyra-user-data-dir=$data", "--veyra-update-test-key=$public", '--veyra-update-first-check=1',
    '--veyra-update-interval=4', '--veyra-update-health-delay=4', "--veyra-update-test-exit-after=$ExitAfter",
    '--veyra-launcher-quiet', '--veyra-shields-no-update') + $Extra
  $p = Start-Process -FilePath (Join-Path $install 'veyra.exe') -ArgumentList ($runArgs | ForEach-Object { '"' + $_ + '"' }) -PassThru
  $p.WaitForExit()
  $quiet = Wait-Quiet $TimeoutSec
  Check $quiet "run $($script:run): Veyra exited on its own"
  $saved = Join-Path $logs "run-$($script:run).log"
  for ($i = 0; $i -lt 20 -and (Test-Path $log); $i++) {
    try { Move-Item -Force $log $saved -ErrorAction Stop } catch { Start-Sleep -Milliseconds 500 }
  }
  if (-not (Test-Path $saved)) { Set-Content -Path $saved -Value '' }
  return (Get-Content -Raw $saved)
}

function Get-FeedRequests {
  $f = Join-Path $WorkDir 'feed-requests.log'
  if (-not (Test-Path $f)) { return @() }
  return @(Get-Content $f | Where-Object { $_ } | ForEach-Object { $_ | ConvertFrom-Json })
}

function Get-State {
  $s = @{ skipped = @() }
  $file = Join-Path $install 'install.state'
  if (-not (Test-Path $file)) { return $s }
  foreach ($line in Get-Content $file) {
    $k, $v = $line -split "`t", 2
    if ($k -eq 'skipped') { $s.skipped += $v } else { $s[$k] = $v }
  }
  return $s
}

function Set-Feed([string] $From) {
  Get-ChildItem $feedWin -File | Remove-Item -Force
  Copy-Item (Join-Path $From 'feed\windows-x64\*') $feedWin
}

$server = $null
try {
  Write-Host "== Build: $build"
  $info = & $tool build-info
  Check (($info -join ' ') -match 'test_hooks=1') 'the build has update test hooks (dev/debug preset)'
  $baseVersion = (($info | Where-Object { $_ -like 'version=*' }) -split '=', 2)[1]

  # --- Keys and packages (UPD-009) ---------------------------------------------------------------
  & $tool keygen "--secret=$secret" "--public=$public" | Out-Null
  Check ($LASTEXITCODE -eq 0 -and (Test-Path $public)) 'test signing key generated'
  $package = Join-Path $repo 'tools\release\package.ps1'
  $out1 = Join-Path $WorkDir 'out1'; $out2 = Join-Path $WorkDir 'out2'; $out3 = Join-Path $WorkDir 'out3'
  & $package -BuildDir $build -OutDir $out1 -SecretKey $secret -PublicKey $public | Out-Null
  & $package -BuildDir $build -OutDir $out2 -SecretKey $secret -PublicKey $public -VersionOverride 90.1.0 -NoInstaller | Out-Null
  & $package -BuildDir $build -OutDir $out3 -SecretKey $secret -PublicKey $public -VersionOverride 90.2.0 -TestCrash -NoInstaller -Critical | Out-Null
  $setup = Join-Path $out1 "veyra-setup-$baseVersion.exe"
  Check (Test-Path $setup) "installer veyra-setup-$baseVersion.exe built"
  Check (Test-Path (Join-Path $out2 'feed\windows-x64\veyra-90.1.0-windows-x64.zip')) 'package 90.1.0 built'
  & $tool verify "--manifest=$(Join-Path $out2 'feed\windows-x64\stable.json')" "--package=$(Join-Path $out2 'feed\windows-x64\veyra-90.1.0-windows-x64.zip')" "--public=$public" | Out-Null
  Check ($LASTEXITCODE -eq 0) 'release tool verifies manifest + package 90.1.0'

  # --- Install (PLT-006, OSW-009) ---------------------------------------------------------------
  $p = Start-Process -FilePath $setup -PassThru -Wait -ArgumentList @('--quiet', "`"--veyra-install-root=$install`"",
    "`"--veyra-shortcut-dir=$shortcuts`"", "`"--veyra-uninstall-key=$testKey`"", '--veyra-no-launch',
    "`"--veyra-update-test-key=$public`"")
  Check ($p.ExitCode -eq 0) "installer exit code 0 (got $($p.ExitCode))"
  Check (Test-Path (Join-Path $install 'veyra.exe')) 'launcher installed as <root>\veyra.exe'
  Check (Test-Path (Join-Path $install "app\$baseVersion\veyra.dll")) "version folder app\$baseVersion"
  Check ((Get-State).current -eq $baseVersion) "install.state current = $baseVersion"
  Check (Test-Path (Join-Path $shortcuts 'Veyra.lnk')) 'Start-menu shortcut (test folder)'
  $reg = Get-ItemProperty -Path "HKCU:\$testKey" -ErrorAction SilentlyContinue
  Check ($reg -and $reg.DisplayVersion -eq $baseVersion -and $reg.UninstallString -like '*--uninstall*') 'HKCU uninstall entry (test key)'
  # A tampered installer is refused before anything is written.
  $bad = Join-Path $WorkDir 'tampered-setup.exe'
  $bytes = [IO.File]::ReadAllBytes($setup); $bytes[[int]($bytes.Length / 2)] = $bytes[[int]($bytes.Length / 2)] -bxor 0xFF
  [IO.File]::WriteAllBytes($bad, $bytes); $bytes = $null
  $p = Start-Process -FilePath $bad -PassThru -Wait -ArgumentList @('--quiet', "`"--veyra-install-root=$(Join-Path $WorkDir 'install-bad')`"",
    "`"--veyra-shortcut-dir=$shortcuts`"", "`"--veyra-uninstall-key=$testKey-bad`"", '--veyra-no-launch', "`"--veyra-update-test-key=$public`"")
  Check ($p.ExitCode -ne 0 -and -not (Test-Path (Join-Path $WorkDir 'install-bad\veyra.exe'))) 'tampered installer refused'
  Remove-Item -Force $bad

  # --- Feed server ---------------------------------------------------------------------------------
  $portFile = Join-Path $WorkDir 'feed-port.txt'
  $server = Start-Process -FilePath 'node' -ArgumentList @("`"$(Join-Path $PSScriptRoot 'feed_server.js')`"", "`"$feed`"",
    "`"$(Join-Path $WorkDir 'feed-requests.log')`"", "`"$portFile`"") -PassThru -WindowStyle Hidden
  for ($i = 0; $i -lt 50 -and -not (Test-Path $portFile); $i++) { Start-Sleep -Milliseconds 100 }
  $port = (Get-Content $portFile).Trim()
  $feedUrl = "http://127.0.0.1:$port/"
  Write-Host "== Feed: $feedUrl"

  # --- 1. No feed configured: updates off, no requests at all (UPD-005, privacy) -----------------------
  $netlog = Join-Path $logs 'netlog-nofeed.json'
  $log = Invoke-Run @("--log-net-log=$netlog", '--net-log-capture-mode=Default')
  Check ($log -match 'update: running .* from an installed layout; updates off: Update server not configured') 'no feed: "Update server not configured"'
  Check ((Get-FeedRequests).Count -eq 0) 'no feed: the feed server saw no request'
  $nl = if (Test-Path $netlog) { [IO.File]::ReadAllText($netlog) } else { '' }
  # Except Chromium's component-updater checks, which go to the refused port 9 on loopback (no socket; ADR-0017), and
  # Chromium's secure DNS queries to the default provider, Quad9 (SEC-022).
  Check ($nl.Length -gt 0 -and -not ($nl -match '"url":"https?://(?!127\.0\.0\.1:9/|dns\.quad9\.net/)')) 'no feed: NetLog has no http(s) request at all (besides the refused component-updater checks and secure DNS)'
  Check (Test-Path (Join-Path $install "health\$baseVersion")) "$baseVersion marked healthy (clean exit)"

  # --- 2. Unsigned manifest --------------------------------------------------------------------------
  Set-Feed $out2
  $signed = Join-Path $feedWin 'stable.json'
  $lines = Get-Content -Raw $signed
  [IO.File]::WriteAllText($signed, $lines.Substring($lines.IndexOf("`n") + 1))
  $log = Invoke-Run @("--veyra-update-feed=$feedUrl")
  Check ($log -match 'manifest rejected: manifest is not signed') 'unsigned manifest rejected'
  Check (-not (Test-Path (Join-Path $install 'pending'))) 'unsigned manifest: nothing staged'

  # --- 3. Tampered manifest (version changed after signing) -------------------------------------------
  [IO.File]::WriteAllText($signed, $lines.Replace('"version": "90.1.0"', '"version": "90.1.1"'))
  $log = Invoke-Run @("--veyra-update-feed=$feedUrl")
  Check ($log -match 'manifest rejected: manifest signature is invalid') 'tampered manifest rejected'
  Check (-not (Test-Path (Join-Path $install 'pending'))) 'tampered manifest: nothing staged'
  $reqs = Get-FeedRequests
  Check ((@($reqs | Where-Object { $_.path -like '*.zip' })).Count -eq 0) 'rejected manifests: no package download'

  # --- 4. Tampered package (one byte flipped) -------------------------------------------------------
  Set-Feed $out2
  $zip = Join-Path $feedWin 'veyra-90.1.0-windows-x64.zip'
  $fs = [IO.File]::Open($zip, 'Open', 'ReadWrite'); $fs.Position = [int64]($fs.Length / 2); $b = $fs.ReadByte()
  $fs.Position = [int64]($fs.Length / 2); $fs.WriteByte($b -bxor 0xFF); $fs.Close()
  $log = Invoke-Run @("--veyra-update-feed=$feedUrl") -ExitAfter 20
  Check ($log -match 'package rejected: package hash does not match the manifest') 'tampered package rejected'
  Check (-not (Test-Path (Join-Path $install 'pending')) -and -not (Test-Path (Join-Path $install 'app\90.1.0'))) 'tampered package: nothing staged'

  # --- 5. Crash-looping version rolls back (UPD-004) --------------------------------------------------
  Set-Feed $out3
  [void](Invoke-Run @("--veyra-update-feed=$feedUrl", '--veyra-update-test-restart') -ExitAfter 30)
  $launcherLog = Get-Content -Raw (Join-Path $install 'launcher.log')
  Check ($launcherLog -match 'relaunch after browser \d+ exited[^\n]*\n[^\n]*applied 90\.2\.0') '90.2.0 staged; "Restart to update" relaunched through the launcher, which applied it'
  $st = Get-State
  Check ($st.current -eq '90.2.0' -and $st.previous -eq $baseVersion -and $st.trial -eq '90.2.0') 'launcher applied 90.2.0 (trial, previous kept)'
  for ($i = 2; $i -le 3; $i++) { [void](Invoke-Run @()) }
  Check ((Get-State).trial_launches -eq '3') '90.2.0 launched 3 times without a healthy start'
  $log = Invoke-Run @()
  $st = Get-State
  Check ($st.current -eq $baseVersion -and ($st.skipped -contains '90.2.0')) "rolled back to $baseVersion; 90.2.0 skipped"
  Check ($log -match "update: running $([regex]::Escape($baseVersion)) from an installed layout") "$baseVersion runs again"
  Check (-not (Test-Path (Join-Path $install 'app\90.2.0'))) 'bad version folder removed'
  $launcherLog = Get-Content -Raw (Join-Path $install 'launcher.log')
  Check ($launcherLog -match 'rolled back 90.2.0 to') 'launcher.log records the rollback'
  # The feed still offers 90.2.0: it is never installed again.
  $log = Invoke-Run @("--veyra-update-feed=$feedUrl")
  Check ($log -match '90.2.0 was rolled back before; skipped' -and -not (Test-Path (Join-Path $install 'pending'))) 'skipped version not staged again'

  # --- 6. Good update: download -> verify -> staged -> restart -> new version (UPD-001) ------------------
  Set-Feed $out2
  $before = (Get-FeedRequests).Count
  $log = Invoke-Run @("--veyra-update-feed=$feedUrl", '--veyra-update-test-restart') -ExitAfter 25 -TimeoutSec 120
  $launcherLog = Get-Content -Raw (Join-Path $install 'launcher.log')
  Check ($launcherLog -match 'relaunch after browser \d+ exited[^\n]*\n[^\n]*applied 90\.1\.0') '90.1.0 staged; restart relaunched through the launcher, which applied it'
  Check ($log -match 'update: running 90.1.0 from an installed layout; updates on') 'the relaunched browser is 90.1.0 (same user data, feed kept)'
  $st = Get-State
  Check ($st.current -eq '90.1.0' -and $st.previous -eq $baseVersion) "launcher applied 90.1.0 (previous $baseVersion)"
  Check (Test-Path (Join-Path $install 'health\90.1.0')) '90.1.0 ran and reported healthy'
  $reqs = @(Get-FeedRequests | Select-Object -Skip $before)
  Check ((@($reqs | Where-Object { $_.path -eq '/windows-x64/stable.json' })).Count -ge 1) 'manifest fetched from <feed>/windows-x64/stable.json'
  Check ((@($reqs | Where-Object { $_.path -eq '/windows-x64/veyra-90.1.0-windows-x64.zip' -and $_.status -eq 200 })).Count -eq 1) 'package downloaded once'
  Check ((@(Get-FeedRequests | Where-Object { $_.cookie -or $_.authorization })).Count -eq 0) 'no Cookie or Authorization header ever sent'
  $log = Invoke-Run @()
  Check ($log -match 'update: running 90.1.0 from an installed layout') '90.1.0 runs after restart'
  Check ((Get-Content -Raw (Join-Path $install 'launcher.log')) -match '90.1.0 reported healthy') 'probation of 90.1.0 ended (healthy mark)'
  $dirs = @(Get-ChildItem (Join-Path $install 'app') -Directory | ForEach-Object Name | Sort-Object)
  Check (($dirs -join ",") -eq ((@($baseVersion, "90.1.0") | Sort-Object) -join ",")) "app\ keeps current and N-1 only ($($dirs -join ', '))"

  # --- 7. Uninstall keeps user data (OSW-009) ---------------------------------------------------------
  $p = Start-Process -FilePath (Join-Path $install 'veyra.exe') -PassThru -Wait -ArgumentList @('--uninstall', '--quiet',
    "`"--veyra-shortcut-dir=$shortcuts`"", "`"--veyra-uninstall-key=$testKey`"")
  Check ($p.ExitCode -eq 0) 'uninstaller started'
  for ($i = 0; $i -lt 60 -and (Test-Path $install); $i++) { Start-Sleep -Milliseconds 500 }
  Check (-not (Test-Path $install)) 'install root removed'
  Check (-not (Test-Path "HKCU:\$testKey")) 'uninstall entry removed'
  Check (-not (Test-Path (Join-Path $shortcuts 'Veyra.lnk'))) 'shortcut removed'
  Check (Test-Path (Join-Path $data 'Default')) 'user data kept'
} catch {
  Check $false "unexpected error: $_"
} finally {
  if ($server) {
    Set-Content -Path (Join-Path $WorkDir 'feed-stop') -Value 'stop'
    Start-Sleep -Milliseconds 600
    if (-not $server.HasExited) { Stop-Process -Id $server.Id -Force -ErrorAction SilentlyContinue }
  }
  Get-InstallProcesses | Stop-Process -Force -ErrorAction SilentlyContinue
  foreach ($k in @("HKCU:\$testKey", "HKCU:\$testKey-bad")) {
    if (Test-Path $k) { Remove-Item -Recurse -Force $k }
  }
  if (Test-Path 'HKCU:\Software\VeyraTest\Uninstall') {
    if (-not (Get-ChildItem 'HKCU:\Software\VeyraTest\Uninstall')) { Remove-Item -Recurse -Force 'HKCU:\Software\VeyraTest' }
  }
  if (-not $Keep) {
    Start-Sleep -Seconds 1
    Remove-Item -Recurse -Force $WorkDir -ErrorAction SilentlyContinue
  }
}

if ($failures.Count -gt 0) {
  Write-Host "update_e2e: $($failures.Count) FAILED" -ForegroundColor Red
  exit 1
}
Write-Host 'update_e2e: all checks passed'
exit 0
