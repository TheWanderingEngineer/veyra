<#
.SYNOPSIS
  Page basics end to end, fully offline. Covers: CTX-001 (link / image / thumbnail (link around an image) / video /
  link around a video / selection / editable / page context menus, where their "open ..." items go, the copy items'
  clipboard text, loop / controls / picture in picture / save video), DL-002 ("Save link / image / video as" asks
  where to save, answered by the test; a cancelled dialog leaves no download; an ordinary download does not ask), CTX-002 (OS spell checker suggestions, Google's spelling service off, no
  dictionary download), PRF-005 (open link in another profile), INC-001 (open link in private window), DND-001 /
  DND-002 (drops onto pages and the sidebar, uploads into a drop zone), UI-032 (tab-modal JavaScript dialogs,
  "Block dialogs from this page"), UI-030 (notification permission path only), TAB-007 (100 tabs).

.DESCRIPTION
  Starts tests/basics/basics_server.js (127.0.0.1 only) and runs veyra.exe --veyra-basics-test=<server> on a fresh,
  isolated profile with a second profile (app/core/basics_selftest.cc) and a NetLog. The app writes
  "BASICSTEST ... PASS|FAIL" lines and "BASICSTEST RESULT PASS|FAIL" to the debug log and exits with code 0 only on
  pass. Afterwards the NetLog must show no spell-check dictionary or spelling-service request. Needs node.js.
  Nothing is shown that needs a click: menus are picked through CEF, file and permission dialogs are answered by
  the test handlers, and no notification is ever displayed (the permission request is denied).

.EXAMPLE
  ./tests/basics/basics_e2e.ps1 -ExePath out\win-x64-dev\app\Release\veyra.exe -WorkDir D:\VeyraCache\basicstest
#>
[CmdletBinding()]
param(
  [string] $ExePath = '',
  [string] $WorkDir = '',
  [int] $TimeoutSec = 240,
  [switch] $KeepProfile
)

$ErrorActionPreference = 'Stop'
Import-Module (Join-Path $PSScriptRoot '..\security\VeyraTestCommon.psm1') -Force

$exe = Resolve-VeyraExe $ExePath
$id = [guid]::NewGuid().ToString('N').Substring(0, 8)
if ($WorkDir) {
  $root = Join-Path $WorkDir "basics-test-$id"
  New-Item -ItemType Directory -Path $root -Force | Out-Null
} else {
  $root = New-VeyraTempDir -Prefix 'basics'
}
$profileRoot = Join-Path $root 'profile'
New-Item -ItemType Directory -Path $profileRoot -Force | Out-Null
Write-Host "Profile: $profileRoot"

# The file dropped onto pages and the sidebar.
$dropFile = Join-Path $root 'dropped.html'
Set-Content -LiteralPath $dropFile -Value '<!doctype html><title>DroppedFile</title><h1>dropped</h1>' -Encoding ascii -NoNewline
$netLog = Join-Path $root 'netlog.json'

$portFile = Join-Path $root 'port.txt'
$server = Start-Process -FilePath 'node' -ArgumentList @("`"$(Join-Path $PSScriptRoot 'basics_server.js')`"", "`"$portFile`"") `
  -PassThru -WindowStyle Hidden
$ok = $false
try {
  for ($i = 0; $i -lt 50 -and -not (Test-Path $portFile); $i++) { Start-Sleep -Milliseconds 100 }
  if (-not (Test-Path $portFile)) { throw 'test server did not start' }
  $port = (Get-Content $portFile).Trim()
  $base = "http://127.0.0.1:$port/"
  Write-Host "Test pages: $base"

  $launch = Start-VeyraIsolated -ExePath $exe -ProfileRoot $profileRoot -ExtraArgs @(
    "--veyra-basics-test=$base",
    "--veyra-basics-file=$dropFile",
    # Downloads and "Save ... as" answers go to the run's own folder (never the user's Downloads).
    "--veyra-download-dir=$(Join-Path $root 'downloads')",
    '--veyra-create-profile=BasicsOther',
    # The window may sit behind other windows while the test runs: without this, Chromium treats a covered window
    # as hidden (no context menus, no animation frames) and the result depends on the desktop.
    '--disable-features=CalculateNativeWinOcclusion',
    "--log-net-log=$netLog")
  Assert-VeyraProfileIsolated -Launch $launch -ProfileRoot $profileRoot
  $timedOut = -not $launch.Process.WaitForExit($TimeoutSec * 1000)
  if ($timedOut) {
    Write-Warning "Timed out after $TimeoutSec s; stopping the launched browser"
    [void](Stop-VeyraIsolated -Launch $launch)
  }
  $exitCode = if ($timedOut) { -1 } else { $launch.Process.ExitCode }

  $log = Join-Path $profileRoot 'veyra_debug.log'
  $lines = @()
  if (Test-Path -LiteralPath $log) {
    $lines = @(Get-Content -LiteralPath $log | Where-Object { $_ -match 'BASICSTEST ' } |
        ForEach-Object { $_.Substring($_.IndexOf('BASICSTEST ')) })
  }
  $lines | ForEach-Object { Write-Host "  $_" }
  $passed = @($lines | Where-Object { $_ -match ' PASS( |$)' -and $_ -notmatch '^BASICSTEST RESULT' }).Count
  $failed = @($lines | Where-Object { $_ -match ' FAIL( |$)' -and $_ -notmatch '^BASICSTEST RESULT' }).Count
  Write-Host ("In-app checks: {0} passed, {1} failed" -f $passed, $failed)
  $inApp = (-not $timedOut) -and $exitCode -eq 0 -and [bool]($lines | Where-Object { $_ -eq 'BASICSTEST RESULT PASS' })

  # CTX-002: no dictionary download and no Google spelling service (the OS checker works offline).
  $spellingHits = @()
  $hosts = @()
  if (Test-Path -LiteralPath $netLog) {
    $text = Get-Content -LiteralPath $netLog -Raw
    $urls = @([regex]::Matches($text, '"url":"(https?://[^"]+)"') | ForEach-Object { $_.Groups[1].Value } | Sort-Object -Unique)
    $spellingHits = @($urls | Where-Object { $_ -match '\.bdic|/dict/|spelling|spellcheck|redirector\.gvt1\.com' })
    $hosts = @($urls | ForEach-Object { ([uri]$_).Host } | Where-Object { $_ -ne '127.0.0.1' } | Sort-Object -Unique)
  } else {
    Write-Warning 'NetLog missing'
  }
  # PRIV-004: pages with forms must not send autofill predictions to Google, and translate stays off.
  $googleHits = @()
  if ($urls) { $googleHits = @($urls | Where-Object { $_ -match 'content-autofill\.googleapis\.com|/translate/|translate\.googleapis\.com|translate-pa\.googleapis\.com' }) }
  foreach ($h in $googleHits) { Write-Host "Autofill/translate request: $h" }
  Write-Host ("Autofill/translate network requests: {0}" -f $googleHits.Count)
  foreach ($h in $spellingHits) { Write-Host "Spell-check request: $h" }
  Write-Host ("Spell-check network requests: {0}" -f $spellingHits.Count)
  # Informational: other hosts Chromium contacted during the run (not this test's subject).
  if ($hosts.Count -gt 0) { Write-Host ("Other hosts in the NetLog (info): {0}" -f ($hosts -join ', ')) }

  $ok = $inApp -and $spellingHits.Count -eq 0 -and $googleHits.Count -eq 0 -and (Test-Path -LiteralPath $netLog)
  Write-Host ("Page basics end-to-end check: {0} (exit code {1})" -f $(if ($ok) { 'PASS' } else { 'FAIL' }), $exitCode)
} finally {
  New-Item -ItemType File -Path "$portFile.stop" -Force | Out-Null
  if (-not $server.WaitForExit(3000)) { Stop-Process -Id $server.Id -Force -ErrorAction SilentlyContinue }
  if (-not $KeepProfile) { [void](Remove-VeyraTempDir $root) }
}
exit $(if ($ok) { 0 } else { 1 })
