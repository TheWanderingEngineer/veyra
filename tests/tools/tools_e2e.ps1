<#
.SYNOPSIS
  Tools of 0.2.9 end to end on Windows: the extension button's menu (EXT-011), Smart Downloads (DL-008, DL-009),
  intent search in Settings and the palette (UI-023) and the Update pill after the launch check (UPD-001).

.DESCRIPTION
  Run 1 (the build's veyra.exe, fresh profile, test-only CDP port): tests/fixtures/extensions/menu_options is loaded
  unpacked; tests/tools/tools_server.mjs serves a page and nine download fixtures on 127.0.0.1 (www.example.com is
  mapped to it for the site-access checks); downloads go to a temp folder. tests/tools/tools_cdp.mjs drives the
  sidebar, Settings, the palette and veyra://downloads/ through their own bridge. Chromium's own "Remove ...?" dialog is
  answered by tests/tools/confirm_dialog.ps1, which posts one key to that dialog window of this test browser.
  Run 2 (skip with -SkipUpdate; needs a build with update test hooks): like tests/update/update_e2e.ps1, a test key,
  packages of this build (as is and as 90.1.0), an install into a temp root and a local feed; the installed copy
  starts WITHOUT a first-check override, so the check a few seconds after launch is what stages 90.1.0 and shows the
  pill; a click on the pill restarts into 90.1.0 (launcher.log). A test-named HKCU uninstall key is written and
  removed again (as in update_e2e.ps1). Windows appear on screen; no desktop input. Temp folders are deleted.

  Temp folders come from TMP/TEMP; run 2 puts three packages of about 200 MB there: point both at a roomy drive.

.EXAMPLE
  $env:TMP = $env:TEMP = 'E:\veyra_wt\tmp'
  powershell -File tests/tools/tools_e2e.ps1 -ExePath E:\veyra_wt\tools_build\app\Release\veyra.exe -ShotsDir E:\veyra_wt\tools_shots
#>
[CmdletBinding()]
param(
  [string] $ExePath = '',
  [string] $ShotsDir = '-',
  [switch] $SkipUpdate,
  [string] $Phases = 'ext,intent,downloads'
)

$ErrorActionPreference = 'Stop'
Import-Module (Join-Path $PSScriptRoot '..\security\VeyraTestCommon.psm1') -Force
$exe = Resolve-VeyraExe $ExePath
$repo = Split-Path -Parent (Split-Path -Parent $PSScriptRoot)

function Get-FreePort {
  $l = [System.Net.Sockets.TcpListener]::new([System.Net.IPAddress]::Loopback, 0)
  $l.Start(); $p = $l.LocalEndpoint.Port; $l.Stop(); return $p
}
$major = [int]((& node --version).TrimStart('v').Split('.')[0])
$nodeArgs = @()
if ($major -lt 22) { $nodeArgs += '--experimental-websocket' }
$driver = Join-Path $PSScriptRoot 'tools_cdp.mjs'
$fixtureExt = Join-Path $repo 'tests\fixtures\extensions\menu_options'
$results = @()

$work = New-VeyraTempDir -Prefix 'tools-work'
$root = New-VeyraTempDir -Prefix 'tools'
$downloads = Join-Path $work 'downloads'
New-Item -ItemType Directory -Force $downloads | Out-Null
$portFile = Join-Path $work 'port.txt'
$server = Start-Process -FilePath 'node' -ArgumentList @("`"$(Join-Path $PSScriptRoot 'tools_server.mjs')`"", '--port-file', "`"$portFile`"") -PassThru -WindowStyle Hidden
$v = $null
try {
  for ($i = 0; $i -lt 100 -and -not (Test-Path $portFile); $i++) { Start-Sleep -Milliseconds 100 }
  if (-not (Test-Path $portFile)) { throw 'fixture server did not start' }
  $base = "http://127.0.0.1:$((Get-Content $portFile -Raw).Trim())"

  # --- Run 1: extension menu, intent search, Smart Downloads ---------------------------------------------------
  Write-Host "== run 1: $exe (fixtures $base)"
  $cdp = Get-FreePort
  $v = Start-VeyraIsolated -ExePath $exe -ProfileRoot $root -ExtraArgs @(
    '--disable-backgrounding-occluded-windows', "--veyra-test-remote-debugging-port=$cdp", "--load-extension=$fixtureExt",
    "--veyra-download-dir=$downloads", '--host-resolver-rules=MAP www.example.com 127.0.0.1', '--veyra-start-url=veyra://newtab/')
  Assert-VeyraProfileIsolated -Launch $v -ProfileRoot $root
  if (-not (Wait-VeyraWindow -Launch $v -TimeoutSec 60)) { throw 'no window' }
  & node @nodeArgs --no-warnings $driver $cdp $base $v.Pid $ShotsDir $Phases
  $results += $LASTEXITCODE
  if ($Phases -match 'downloads') {
    # DL-008: files are never moved or renamed: every fixture is in the download folder under its own name.
    $names = @(Get-ChildItem $downloads -File | ForEach-Object Name)
    # The Arabic name ("annual report") from code points: this file stays ASCII for Windows PowerShell 5.1.
    $arabic = (-join (@(0x62A, 0x642, 0x631, 0x64A, 0x631, 0x20, 0x633, 0x646, 0x648, 0x64A) | ForEach-Object { [char]$_ })) + '.docx'
    $want = @('report.pdf', $arabic,'notes.txt', 'photo.png', 'mystery.bin', 'song.mp3', 'clip.mp4', 'archive.zip', 'data.json')
    $missing = @($want | Where-Object { $names -notcontains $_ })
    if ($missing.Count -eq 0) { Write-Host 'PASS  the downloaded files stay where and as they were saved' }
    else { Write-Host "FAIL  files missing or renamed: $($missing -join ', ') (have: $($names -join ', '))"; $results += 1 }
  }
  [void](Stop-VeyraIsolated -Launch $v)
  $v = $null

  # --- Run 2: the update check at launch and the Update pill --------------------------------------------------
  if (-not $SkipUpdate) {
    Write-Host '== run 2: installed test copy, local feed, Update pill'
    $build = Split-Path -Parent $exe
    $tool = Join-Path $build 'veyra_release_tool.exe'
    $testKey = 'Software\VeyraTest\Uninstall\VeyraToolsE2E'
    $u = Join-Path $work 'update'
    $keys = Join-Path $u 'keys'; $feed = Join-Path $u 'feed'; $install = Join-Path $u 'install'; $data = Join-Path $u 'data'
    $shortcuts = Join-Path $u 'shortcuts'
    foreach ($d in @($keys, (Join-Path $feed 'windows-x64'), $data, $shortcuts)) { New-Item -ItemType Directory -Force $d | Out-Null }
    $secret = Join-Path $keys 'test-signing.key'; $public = Join-Path $keys 'test-signing.pub'
    $feedServer = $null
    try {
      & $tool keygen "--secret=$secret" "--public=$public" | Out-Null
      $package = Join-Path $repo 'tools\release\package.ps1'
      $out1 = Join-Path $u 'out1'; $out2 = Join-Path $u 'out2'
      & $package -BuildDir $build -OutDir $out1 -SecretKey $secret -PublicKey $public | Out-Null
      & $package -BuildDir $build -OutDir $out2 -SecretKey $secret -PublicKey $public -VersionOverride 90.1.0 -NoInstaller | Out-Null
      $setup = @(Get-ChildItem $out1 -Filter 'veyra-setup-*.exe')[0].FullName
      $p = Start-Process -FilePath $setup -PassThru -Wait -ArgumentList @('--quiet', "`"--veyra-install-root=$install`"",
        "`"--veyra-shortcut-dir=$shortcuts`"", "`"--veyra-uninstall-key=$testKey`"", '--veyra-no-launch', "`"--veyra-update-test-key=$public`"")
      if ($p.ExitCode -ne 0) { throw "installer failed ($($p.ExitCode))" }
      Copy-Item (Join-Path $out2 'feed\windows-x64\*') (Join-Path $feed 'windows-x64')
      $feedPortFile = Join-Path $u 'feed-port.txt'
      $feedServer = Start-Process -FilePath 'node' -ArgumentList @("`"$(Join-Path $repo 'tests\update\feed_server.js')`"", "`"$feed`"",
        "`"$(Join-Path $u 'feed-requests.log')`"", "`"$feedPortFile`"") -PassThru -WindowStyle Hidden
      for ($i = 0; $i -lt 50 -and -not (Test-Path $feedPortFile); $i++) { Start-Sleep -Milliseconds 100 }
      $feedUrl = "http://127.0.0.1:$((Get-Content $feedPortFile).Trim())/"
      $cdp2 = Get-FreePort
      # No --veyra-update-first-check: the default "a few seconds after launch" check is under test.
      $runArgs = @("--veyra-user-data-dir=$data", "--veyra-update-test-key=$public", "--veyra-update-feed=$feedUrl",
        "--veyra-test-remote-debugging-port=$cdp2", '--veyra-update-test-exit-after=150', '--veyra-launcher-quiet',
        '--veyra-shields-no-update', '--disable-backgrounding-occluded-windows')
      $launched = Get-Date
      $lp = Start-Process -FilePath (Join-Path $install 'veyra.exe') -ArgumentList ($runArgs | ForEach-Object { '"' + $_ + '"' }) -PassThru
      & node @nodeArgs --no-warnings $driver $cdp2 $base 0 $ShotsDir 'pill'
      $results += $LASTEXITCODE
      $reqs = @(Get-Content (Join-Path $u 'feed-requests.log') -ErrorAction SilentlyContinue | Where-Object { $_ } | ForEach-Object { $_ | ConvertFrom-Json })
      $first = @($reqs | Where-Object { $_.path -eq '/windows-x64/stable.json' })
      if ($first.Count -ge 1) { Write-Host 'PASS  the launch check asked the feed (no first-check override)' } else { Write-Host 'FAIL  no manifest request'; $results += 1 }
      # The relaunched 90.1.0 exits on its own (test exit-after); wait for the install's processes to end.
      $deadline = (Get-Date).AddSeconds(240)
      while ((Get-Date) -lt $deadline) {
        $left = @(Get-Process -ErrorAction SilentlyContinue | Where-Object { try { $_.Path -and $_.Path.StartsWith($u, [StringComparison]::OrdinalIgnoreCase) } catch { $false } })
        if ($left.Count -eq 0) { break }
        Start-Sleep -Seconds 1
      }
      $launcherLog = Get-Content -Raw (Join-Path $install 'launcher.log') -ErrorAction SilentlyContinue
      if ($launcherLog -match 'relaunch after browser \d+ exited[^\n]*\n[^\n]*applied 90\.1\.0') { Write-Host 'PASS  the pill restarted Veyra; the launcher applied 90.1.0' }
      else { Write-Host 'FAIL  no relaunch into 90.1.0 in launcher.log'; $results += 1 }
      Write-Host ("      (launch to end of run 2: {0:n0} s)" -f ((Get-Date) - $launched).TotalSeconds)
    } finally {
      if ($feedServer) {
        Set-Content -Path (Join-Path $feed 'feed-stop') -Value 'stop' -ErrorAction SilentlyContinue
        Start-Sleep -Milliseconds 600
        if (-not $feedServer.HasExited) { Stop-Process -Id $feedServer.Id -Force -ErrorAction SilentlyContinue }
      }
      Get-Process -ErrorAction SilentlyContinue | Where-Object { try { $_.Path -and $_.Path.StartsWith($u, [StringComparison]::OrdinalIgnoreCase) } catch { $false } } |
        Stop-Process -Force -ErrorAction SilentlyContinue
      if (Test-Path (Join-Path $install 'veyra.exe')) {
        $p = Start-Process -FilePath (Join-Path $install 'veyra.exe') -PassThru -Wait -ArgumentList @('--uninstall', '--quiet',
          "`"--veyra-shortcut-dir=$shortcuts`"", "`"--veyra-uninstall-key=$testKey`"")
        for ($i = 0; $i -lt 60 -and (Test-Path $install); $i++) { Start-Sleep -Milliseconds 500 }
      }
      if (Test-Path "HKCU:\$testKey") { Remove-Item -Recurse -Force "HKCU:\$testKey" }
      if ((Test-Path 'HKCU:\Software\VeyraTest\Uninstall') -and -not (Get-ChildItem 'HKCU:\Software\VeyraTest\Uninstall')) {
        Remove-Item -Recurse -Force 'HKCU:\Software\VeyraTest'
      }
    }
  }
} finally {
  if ($v) { [void](Stop-VeyraIsolated -Launch $v) }
  if ($server -and -not $server.HasExited) { Stop-Process -Id $server.Id -Force -ErrorAction SilentlyContinue }
  Start-Sleep -Seconds 1
  [void](Remove-VeyraTempDir $root)
  [void](Remove-VeyraTempDir $work)
}
$code = if (@($results | Where-Object { $_ -ne 0 }).Count -eq 0 -and $results.Count -gt 0) { 0 } else { 1 }
Write-Host $(if ($code -eq 0) { 'RESULT PASS' } else { 'RESULT FAIL' })
exit $code
