<#
.SYNOPSIS
  Runs the built-in self-tests with a NetLog and fails if any of them contacts an external host.
  Covers: TST-004 (test fixtures are local), PRIV-003 (evidence: no traffic of our own during tests),
  REL-007 (no URLs in the debug log at the default level).

.DESCRIPTION
  For each switch in -Tests (default: --veyra-self-test, --veyra-profile-test, --veyra-private-test,
  --veyra-palette-test) this script starts veyra.exe once with a fresh isolated profile and
      --log-net-log=<profile dir>.netlog.json --net-log-capture-mode=Default   (outside the profile)
  waits for it to exit (the tests quit on their own), then
    1. checks the test's own result in <profile>\veyra_debug.log:
         self-test     no "SELFTEST ... FAIL" line and the "SELFTEST closing window" line present
         profile-test  "PROFILETEST RESULT PASS"
         private-test  "PRIVATETEST RESULT PASS"
         palette-test  "PALETTETEST RESULT PASS"
    2. REL-007: the self and private tests get a unique token (--veyra-self-test=<token> puts it in the
       fixture page URL and a cookie name; --veyra-private-test=<token> in URLs, cookies and site data); no
       veyra_debug*.log of the run may contain it (URLs are redacted at the default log level).
    3. analyses the NetLog with tests/privacy/netlog_idle.ps1 -AnalyzeNetLog (same host rules as the idle
       privacy check: loopback, localhost and internal schemes are not external; tests/privacy/allowed_hosts.txt
       stays empty), and fails on any external host or address.
  The tests load their pages from the built-in loopback fixture server (app/core/test_fixtures.cc) or from
  data: URLs, so a pass also proves they run without network access.

  Safety: fresh --veyra-user-data-dir per run (aborts if the build ignores it), only the launched process tree
  is ever stopped, temp profiles are deleted unless -KeepProfiles.

.EXAMPLE
  ./tests/privacy/selftest_offline.ps1 -ExePath out\win-x64-dev\app\Release\veyra.exe -WorkDir D:\VeyraCache\t
#>
[CmdletBinding()]
param(
  [string] $ExePath = '',
  [string] $WorkDir = '',
  [string[]] $Tests = @('self', 'profile', 'private', 'palette'),
  [int] $TimeoutSec = 180,
  [switch] $KeepProfiles
)

$ErrorActionPreference = 'Stop'
Import-Module (Join-Path $PSScriptRoot '..\security\VeyraTestCommon.psm1') -Force

$exe = Resolve-VeyraExe $ExePath
$analyzer = Join-Path $PSScriptRoot 'netlog_idle.ps1'
$selfToken = 'vlt' + [guid]::NewGuid().ToString('N').Substring(0, 16)
$privateToken = 'vpt' + [guid]::NewGuid().ToString('N').Substring(0, 16)
$definitions = @{
  self    = @{ Switch = "--veyra-self-test=$selfToken"; Tag = 'SELFTEST'; Token = $selfToken }
  profile = @{ Switch = '--veyra-profile-test'; Tag = 'PROFILETEST'; Token = '' }
  private = @{ Switch = "--veyra-private-test=$privateToken"; Tag = 'PRIVATETEST'; Token = $privateToken }
  # Its page-first key checks need the window's pages visible: Chromium hides the pages of a covered window
  # (native occlusion) and then never hands unhandled keys back to the browser (the zoom checks' old flake).
  palette = @{ Switch = '--veyra-palette-test'; Tag = 'PALETTETEST'; Token = ''; Extra = @('--disable-backgrounding-occluded-windows') }
}

$results = @()
foreach ($name in $Tests) {
  $def = $definitions[$name]
  if (-not $def) { throw "Unknown test '$name' (known: $($definitions.Keys -join ', '))" }
  if ($WorkDir) {
    $profileRoot = Join-Path $WorkDir ("offline-$name-" + [guid]::NewGuid().ToString('N').Substring(0, 8))
    New-Item -ItemType Directory -Path $profileRoot -Force | Out-Null
  } else {
    $profileRoot = New-VeyraTempDir -Prefix "offline-$name"
  }
  # Next to the profile, not inside it: the private test scans the profile for its token.
  $netlog = $profileRoot + '.netlog.json'
  Write-Host "== $name ($($def.Switch)) profile $profileRoot"
  $launch = Start-VeyraIsolated -ExePath $exe -ProfileRoot $profileRoot -ExtraArgs (@(
    $def.Switch, "--log-net-log=$netlog", '--net-log-capture-mode=Default') + @($def.Extra | Where-Object { $_ }))
  Assert-VeyraProfileIsolated -Launch $launch -ProfileRoot $profileRoot
  [void](Get-VeyraProcessTree -Launch $launch)
  $timedOut = -not $launch.Process.WaitForExit($TimeoutSec * 1000)
  if ($timedOut) {
    Write-Warning "$name timed out after $TimeoutSec s; stopping the launched browser"
    [void](Stop-VeyraIsolated -Launch $launch)
  } else {
    # Child processes finish writing (the NetLog is closed by the browser process at exit).
    Start-Sleep -Milliseconds 500
    [void](Stop-VeyraTrackedProcesses -Launch $launch)
  }

  $log = Join-Path $profileRoot 'veyra_debug.log'
  $lines = @()
  if (Test-Path -LiteralPath $log) {
    $lines = @(Select-String -LiteralPath $log -Pattern ($def.Tag + ' ') | ForEach-Object {
        $_.Line.Substring($_.Line.IndexOf($def.Tag))
      })
  }
  $fails = @($lines | Where-Object { $_ -match ' FAIL\b' })
  if ($name -eq 'self') {
    $testOk = ($fails.Count -eq 0) -and [bool]($lines | Where-Object { $_ -eq 'SELFTEST closing window' })
  } else {
    $testOk = [bool]($lines | Where-Object { $_ -eq "$($def.Tag) RESULT PASS" })
  }
  foreach ($f in $fails) { Write-Host "  $f" -ForegroundColor Red }
  $fixture = @(Select-String -LiteralPath $log -Pattern 'TESTFIXTURES listening' -ErrorAction SilentlyContinue)
  Write-Host ("  test result: " + $(if ($testOk) { 'PASS' } else { 'FAIL' }) + " ($($lines.Count) $($def.Tag) lines, fixture server: " +
    $(if ($fixture.Count) { 'started' } else { 'not started' }) + ')')

  # REL-007: the test's URLs (its token) appear in no log file at the default level.
  $logOk = $true
  if ($def.Token) {
    $logFiles = @(Get-ChildItem -LiteralPath $profileRoot -Filter 'veyra_debug*.log' -File -ErrorAction SilentlyContinue)
    $tokenHits = @($logFiles | Select-String -SimpleMatch -Pattern $def.Token -ErrorAction SilentlyContinue)
    $logOk = ($logFiles.Count -gt 0) -and ($tokenHits.Count -eq 0)
    foreach ($h in $tokenHits) { Write-Host "  token in log: $($h.Filename) line $($h.LineNumber)" -ForegroundColor Red }
    Write-Host ("  log redaction: " + $(if ($logOk) { "PASS (token not in $($logFiles.Count) log file(s))" } else { 'FAIL' }))
  }

  $netOk = $false
  if (Test-Path -LiteralPath $netlog) {
    # Only the verdict and the offending rows (-Verbose: the analyzer's full report).
    $report = @(& powershell -NoProfile -ExecutionPolicy Bypass -File $analyzer -AnalyzeNetLog $netlog 2>&1 | ForEach-Object { "$_" })
    $netOk = ($LASTEXITCODE -eq 0)
    foreach ($r in $report) {
      if ($VerbosePreference -ne 'SilentlyContinue' -or $r -match 'UNEXPECTED|RESULT|^s+(GET|POST|PUT|HEAD) ') { Write-Host "  $r" }
    }
  } else {
    Write-Host '  no NetLog written' -ForegroundColor Red
  }
  Write-Host ("  network: " + $(if ($netOk) { 'PASS (no external host)' } else { 'FAIL' }))
  $results += [pscustomobject]@{ Test = $name; TestResult = $testOk; LogRedacted = $logOk; Offline = $netOk; TimedOut = $timedOut }
  if (-not $KeepProfiles) {
    [void](Remove-VeyraTempDir $profileRoot)
    Remove-Item -LiteralPath $netlog -Force -ErrorAction SilentlyContinue
  }
}

$results | Format-Table -AutoSize | Out-String | Write-Host
$ok = -not ($results | Where-Object { -not $_.TestResult -or -not $_.Offline -or -not $_.LogRedacted })
Write-Host ("TST-004 offline self-tests: " + $(if ($ok) { 'PASS' } else { 'FAIL' }))
exit $(if ($ok) { 0 } else { 1 })
