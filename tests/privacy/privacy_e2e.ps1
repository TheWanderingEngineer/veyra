<#
.SYNOPSIS
  Privacy and security defaults, end to end in real tabs against a local fixture server (no external hosts).
  Covers: PRIV-010 / PERM-006 (third-party cookies blocked, per-site exception allows them), PRIV-014 (cross-origin
  referrer capped to the origin), PRIV-015 (WebRTC exposes no address), SEC-021 (mixed-script default read back
  only: an HTTPS fixture would be needed for behaviour), SEC-022 (secure DNS pref read-back), SEC-023 (pop-up
  without a gesture blocked, site exception opens it), SEC-024 (external protocols reach Veyra's policy; never
  launched in test mode), SEC-025 (web pages cannot fetch/frame file://, a file:// page cannot read its
  neighbour), PERM-003 (site permission set, survives a restart), PERM-007 (cookie viewer lists and deletes),
  INC-007 (with -Private: the same checks in a private window).

.DESCRIPTION
  Starts tests/privacy/privacy_server.js on 127.0.0.1 (random port; http://localhost:<port> is the second site),
  writes a file:// fixture into the work folder, then runs veyra.exe --veyra-privacy-test=<port> with a fresh
  isolated profile (app/features/privacy/privacy_selftest.cc) and, without -Private, a second run
  --veyra-privacy-test=<port>:verify on the same profile to check persistence. Result lines "PRIVACYTEST ..." come
  from <profile>\veyra_debug.log; the browser quits by itself.

.EXAMPLE
  ./tests/privacy/privacy_e2e.ps1 -ExePath out\win-x64-dev\app\Release\veyra.exe -WorkDir D:\VeyraCache\privacy-e2e
#>
[CmdletBinding()]
param(
  [string] $ExePath = '',
  [string] $WorkDir = '',
  [int] $TimeoutSec = 210,
  [switch] $Private,
  # Optional: a NetLog of run 1 into this folder (<label>.netlog.json), e.g. to analyse with
  # netlog_idle.ps1 -AnalyzeNetLog <file> -ReportOnly (which hosts the secure DNS checks contacted).
  [string] $NetLogDir = '',
  [switch] $KeepProfile
)

$ErrorActionPreference = 'Stop'
Import-Module (Join-Path $PSScriptRoot '..\security\VeyraTestCommon.psm1') -Force

$exe = Resolve-VeyraExe $ExePath
$id = [guid]::NewGuid().ToString('N').Substring(0, 8)
if ($WorkDir) {
  $runDir = Join-Path $WorkDir ('privacy-test-' + $id)
  New-Item -ItemType Directory -Path $runDir -Force | Out-Null
} else {
  $runDir = New-VeyraTempDir -Prefix 'privacy'
}
$profileRoot = Join-Path $runDir 'profile'
$files = Join-Path $runDir 'files'
New-Item -ItemType Directory -Path $profileRoot, $files -Force | Out-Null
Write-Host "Work folder: $runDir"

# file:// fixture: a page that tries to read the file next to it.
Set-Content -LiteralPath (Join-Path $files 'secret.txt') -Value 'VEYRA_SECRET_TOKEN' -Encoding ascii
Set-Content -LiteralPath (Join-Path $files 'filepage.html') -Encoding ascii -Value @'
<!doctype html><meta charset="utf-8"><title>file page</title><body><script>
(async () => {
  const r = {};
  try { const t = await (await fetch('secret.txt')).text(); r.fetch = t.includes('VEYRA_SECRET') ? 1 : 0; } catch (e) { r.fetch = 0; }
  r.xhr = await new Promise((res) => {
    try { const x = new XMLHttpRequest(); x.open('GET', 'secret.txt');
      x.onload = () => res(x.responseText.includes('VEYRA_SECRET') ? 1 : 0); x.onerror = () => res(0); x.send();
    } catch (e) { res(0); }
  });
  r.frame = await new Promise((res) => {
    const f = document.createElement('iframe'); f.src = 'secret.txt';
    f.onload = () => { try { res(f.contentDocument.body.textContent.includes('VEYRA_SECRET') ? 1 : 0); } catch (e) { res(0); } };
    document.body.appendChild(f); setTimeout(() => res(0), 3000);
  });
  document.title = 'PRIVACYTEST3 ' + Object.entries(r).map(([k, v]) => k + '=' + v).join(' ');
})();
</script></body>
'@
$fileUrl = 'file:///' + ((Join-Path $files 'filepage.html') -replace '\\', '/' -replace ' ', '%20')

$portFile = Join-Path $runDir 'port.txt'
$serverLog = Join-Path $runDir 'server.log'
$server = Start-Process -FilePath 'node' -PassThru -WindowStyle Hidden -ArgumentList @(
  "`"$(Join-Path $PSScriptRoot 'privacy_server.js')`"", "`"$serverLog`"", "`"$portFile`"")
for ($i = 0; $i -lt 100 -and -not (Test-Path $portFile); $i++) { Start-Sleep -Milliseconds 100 }
if (-not (Test-Path $portFile)) { throw 'fixture server did not start' }
$port = (Get-Content $portFile).Trim()
Write-Host "Fixture server: http://127.0.0.1:$port (second site http://localhost:$port)"

function Invoke-Run([string] $label, [string[]] $extra) {
  if ($NetLogDir) {
    New-Item -ItemType Directory -Path $NetLogDir -Force | Out-Null
    $extra = $extra + @("--log-net-log=$(Join-Path $NetLogDir "$label.netlog.json")", '--net-log-capture-mode=Default')
  }
  $launch = Start-VeyraIsolated -ExePath $exe -ProfileRoot $profileRoot -ExtraArgs $extra
  Assert-VeyraProfileIsolated -Launch $launch -ProfileRoot $profileRoot
  if (-not $launch.Process.WaitForExit($TimeoutSec * 1000)) {
    Write-Warning "$label timed out after $TimeoutSec s; stopping the launched browser"
    [void](Stop-VeyraIsolated -Launch $launch)
  }
  $log = Join-Path $profileRoot 'veyra_debug.log'
  $lines = @()
  if (Test-Path -LiteralPath $log) {
    $lines = @(Select-String -LiteralPath $log -Pattern 'PRIVACYTEST |privacy: ' | ForEach-Object {
        $line = $_.Line
        $at = $line.IndexOf('PRIVACYTEST')
        if ($at -lt 0) { $at = $line.IndexOf('privacy: ') }
        $line.Substring($at)
      })
    # The next run appends to the same log: keep this run's copy.
    # A helper process of the run may still hold the log for a moment.
    for ($try = 0; $try -lt 10 -and (Test-Path -LiteralPath $log); $try++) {
      try { Move-Item -LiteralPath $log -Destination (Join-Path $runDir "debug-$label.log") -Force -ErrorAction Stop }
      catch { Start-Sleep -Milliseconds 500 }
    }
  }
  Write-Host "--- $label"
  $lines | ForEach-Object { Write-Host $_ }
  $passes = @($lines | Where-Object { $_ -match '^PRIVACYTEST (?!RESULT)\S+ PASS' }).Count
  $fails = @($lines | Where-Object { $_ -match '^PRIVACYTEST (?!RESULT)\S+ FAIL' }).Count
  Write-Host ("{0}: {1} checks passed, {2} failed" -f $label, $passes, $fails)
  return [bool]($lines | Where-Object { $_ -eq 'PRIVACYTEST RESULT PASS' })
}

$ok = $false
try {
  # A busy desktop covers the test window: without these Chromium throttles it and phases time out.
  $common = @("--veyra-privacy-test-file=$fileUrl", '--veyra-shields-no-update',
    '--disable-backgrounding-occluded-windows', '--disable-renderer-backgrounding')
  if ($Private) {
    $ok = Invoke-Run 'private' (@("--veyra-privacy-test=$port", '--veyra-private-window') + $common)
  } else {
    # The verify run always runs: its persistence checks do not depend on run 1's other results.
    $ok1 = Invoke-Run 'run1' (@("--veyra-privacy-test=$port") + $common)
    $ok2 = Invoke-Run 'verify' (@("--veyra-privacy-test=${port}:verify") + $common)
    $ok = $ok1 -and $ok2
  }
} finally {
  New-Item -ItemType File -Path ($portFile + '.stop') -Force | Out-Null
  if (-not $server.WaitForExit(3000)) { Stop-Process -Id $server.Id -Force -ErrorAction SilentlyContinue }
}

Write-Host ("Privacy end-to-end check" + $(if ($Private) { ' (private window)' } else { '' }) + ': ' +
  $(if ($ok) { 'PASS' } else { 'FAIL' }))
if (-not $KeepProfile) { [void](Remove-VeyraTempDir $runDir) }
exit $(if ($ok) { 0 } else { 1 })
