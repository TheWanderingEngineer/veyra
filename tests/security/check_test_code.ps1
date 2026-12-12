<#
.SYNOPSIS
  Test-only code stays out of release builds (SEC-003, THREAT_MODEL R16, audit 2026-11-25 F7).

.DESCRIPTION
  Self-tests, the loopback fixture server, synthetic input and the test switches that drive them are compiled only
  with VEYRA_TEST_HOOKS (the win-x64-dev / *-debug presets). This script proves it in two halves:

  1. Sources (always):
     - app/CMakeLists.txt adds *_selftest.cc/.h, core/test_fixtures.* and platform/*page_test* only inside
       "if(VEYRA_TEST_HOOKS)", and filters *_selftest.* out of the features/ glob;
     - in every other file under app/ (C/C++/ObjC; app/launcher excluded: the installer's switches are install
       options of a separate binary), each line naming a test switch ("veyra-...-test", "veyra-test-...",
       "veyra-...-demo" and the helpers listed in $helperSwitches) or including a test-only header sits inside an
       "#if VEYRA_TEST_HOOKS" block ("#if VEYRA_UPDATE_TEST_HOOKS" for the update test switches).
  2. Binary (with -BinDir): reads veyra.dll (macOS: Veyra.app/Contents/MacOS/Veyra, which holds the core) and looks
     for every test switch name found in the sources (NUL-terminated, as the compiler stores string literals). A
     build without test hooks must contain none; a build with them must contain the self-test switches (proves the
     scan finds them; on macOS also veyra-test-file-keystore, the test keystore that keeps test runs out of the login
     keychain). Whether the build has test hooks is read from <preset dir>\CMakeCache.txt (VEYRA_TEST_HOOKS);
     -TestHooks On|Off overrides that (needed for a Mac bundle copied without its build folder).
  Exit code: 0 = pass, 1 = fail.

.EXAMPLE
  ./tests/security/check_test_code.ps1                                            # sources only
  ./tests/security/check_test_code.ps1 -BinDir out\win-x64-release\app\Release    # + release binary: none
  ./tests/security/check_test_code.ps1 -BinDir out\win-x64-dev\app\Release        # + dev binary: present
  ./tests/security/check_test_code.ps1 -BinDir <copy of out/mac-arm64-release/app/Release> -TestHooks Off
#>
[CmdletBinding()]
param(
  [string] $Root = '',
  [string] $BinDir = '',
  [ValidateSet('Auto', 'On', 'Off')] [string] $TestHooks = 'Auto'
)

$ErrorActionPreference = 'Stop'
if (-not $Root) { $Root = Split-Path -Parent (Split-Path -Parent $PSScriptRoot) }
$Root = (Resolve-Path -LiteralPath $Root).ProviderPath
$appDir = Join-Path $Root 'app'
$failures = New-Object System.Collections.ArrayList
function Add-Failure([string] $text) { [void]$failures.Add($text); Write-Host "FAIL  $text" -ForegroundColor Red }

# Switches of test helpers whose names do not say "test" (keep in sync with docs/DIAGNOSTICS.md).
$helperSwitches = @(
  'veyra-download-dir', 'veyra-log-urls', 'veyra-alloy-tabs', 'veyra-open-palette', 'veyra-open-extension',
  'veyra-memory-measure', 'veyra-memory-measure-urls', 'veyra-memory-hold', 'veyra-basics-file',
  'veyra-ambient-null-sink', 'veyra-sounds-null-sink', 'veyra-sounds-silent-device', 'veyra-ambient-yt-test', 'veyra-ambient-silent-device', 'veyra-maintenance-delay-ms',
  'veyra-shields-no-update', 'veyra-shields-update-now', 'veyra-shell-root', 'veyra-shell-assoc-root',
  'veyra-defaultbrowser-dry-run', 'veyra-update-first-check', 'veyra-update-interval', 'veyra-update-health-delay'
)
$testNameRegex = '"(veyra-(?:[a-z0-9]+-)*(?:test|demo)(?:-[a-z0-9]+)*|veyra-test-[a-z0-9-]+)"'
$helperRegex = '"(' + (($helperSwitches | ForEach-Object { [regex]::Escape($_) }) -join '|') + ')"'
# Headers that exist only in test builds.
$testHeaderRegex = '^\s*#\s*include\s+"app/(?:core/test_fixtures\.h|platform/page_test\.h|[a-z0-9_/]+_selftest\.h)"'

function Test-TestOnlyFile([string] $name) {
  return $name -match '_selftest\.(cc|h|mm)$' -or $name -match '^test_fixtures\.(cc|h)$' -or $name -match '^page_test(_win|_mac)?\.(cc|h|mm)$'
}

# ---------------------------------------------------------------- 1a. CMake
$cmake = Join-Path $appDir 'CMakeLists.txt'
$depth = 0
$inHooks = 0
$sawFilter = $false
$n = 0
foreach ($line in [System.IO.File]::ReadAllLines($cmake)) {
  $n++
  $code = ($line -replace '#.*$', '').Trim()
  if ($code -match '^if\s*\(') {
    $depth++
    if ($code -match '^if\s*\(\s*VEYRA_TEST_HOOKS\s*\)') { $inHooks = $depth }
  } elseif ($code -match '^endif\s*\(') {
    if ($inHooks -eq $depth) { $inHooks = 0 }
    $depth--
  }
  if ($code -match 'list\s*\(\s*FILTER\s+VEYRA_FEATURE_SRCS\s+EXCLUDE\s+REGEX\s+"_selftest') { $sawFilter = $true; continue }
  if ($inHooks -eq 0 -and $code -match '_selftest|test_fixtures|page_test') {
    Add-Failure "app/CMakeLists.txt:${n}: test source outside if(VEYRA_TEST_HOOKS): $code"
  }
}
if (-not $sawFilter) { Add-Failure 'app/CMakeLists.txt: no list(FILTER VEYRA_FEATURE_SRCS EXCLUDE REGEX "_selftest...") for the features/ glob' }

# ---------------------------------------------------------------- 1b. Sources
$sourceExt = @('.cc', '.h', '.mm', '.cpp', '.hpp')
$files = Get-ChildItem -LiteralPath $appDir -Recurse -File |
  Where-Object { $sourceExt -contains $_.Extension.ToLower() } |
  Where-Object { $_.FullName -notmatch '[\\/]app[\\/]launcher[\\/]' }
$names = New-Object System.Collections.Generic.HashSet[string]
foreach ($h in $helperSwitches) { [void]$names.Add($h) }
$checkedLines = 0
foreach ($f in $files) {
  $rel = $f.FullName.Substring($Root.Length).TrimStart('\', '/')
  $testFile = Test-TestOnlyFile $f.Name
  # Preprocessor stack: 'test' / 'update' for a branch guarded by VEYRA_TEST_HOOKS / VEYRA_UPDATE_TEST_HOOKS.
  $stack = New-Object System.Collections.ArrayList
  $n = 0
  foreach ($line in [System.IO.File]::ReadAllLines($f.FullName)) {
    $n++
    $t = $line.Trim()
    if ($t -match '^#\s*if(n?def)?\b') {
      $kind = ''
      if ($t -match '^#\s*if\s+VEYRA_TEST_HOOKS\b|^#\s*ifdef\s+VEYRA_TEST_HOOKS\b') { $kind = 'test' }
      elseif ($t -match '^#\s*if\s+VEYRA_UPDATE_TEST_HOOKS\b') { $kind = 'update' }
      [void]$stack.Add($kind)
    } elseif ($t -match '^#\s*(else|elif)\b' -and $stack.Count -gt 0) {
      $stack[$stack.Count - 1] = ''
    } elseif ($t -match '^#\s*endif\b' -and $stack.Count -gt 0) {
      $stack.RemoveAt($stack.Count - 1)
    }
    if ($t.StartsWith('//')) { continue }
    $code = $line -replace '//.*$', ''
    foreach ($m in [regex]::Matches($code, $testNameRegex)) { [void]$names.Add($m.Groups[1].Value) }
    if ($testFile) { continue }
    $hit = ''
    $mt = [regex]::Match($code, $testNameRegex)
    $mh = [regex]::Match($code, $helperRegex)
    if ($mt.Success) { $hit = $mt.Groups[1].Value } elseif ($mh.Success) { $hit = $mh.Groups[1].Value }
    elseif ($code -match $testHeaderRegex) { $hit = $t }
    if (-not $hit) { continue }
    $checkedLines++
    $guard = if ($hit -like 'veyra-update-*' -or $hit -eq 'veyra-test-crash-at-start') { @('test', 'update') } else { @('test') }
    $ok = $false
    foreach ($s in $stack) { if ($guard -contains $s) { $ok = $true } }
    if (-not $ok) { Add-Failure "${rel}:${n}: '$hit' outside #if VEYRA_TEST_HOOKS: $t" }
  }
}
Write-Host ("Sources: {0} files, {1} test-switch / test-header lines checked, {2} test switch names known" -f @($files).Count, $checkedLines, $names.Count)

# ---------------------------------------------------------------- 2. Binary
if ($BinDir) {
  if (-not [System.IO.Path]::IsPathRooted($BinDir)) { $BinDir = Join-Path $Root $BinDir }
  $dll = Join-Path $BinDir 'veyra.dll'
  $mac = $false
  if (-not (Test-Path -LiteralPath $dll)) {
    $dll = Join-Path $BinDir 'Veyra.app/Contents/MacOS/Veyra'
    $mac = $true
  }
  if (-not (Test-Path -LiteralPath $dll)) { throw "veyra.dll (or Veyra.app/Contents/MacOS/Veyra) not found in $BinDir" }
  if ($TestHooks -eq 'Auto') {
    $cache = Join-Path (Split-Path -Parent (Split-Path -Parent (Resolve-Path -LiteralPath $BinDir).ProviderPath)) 'CMakeCache.txt'
    if (-not (Test-Path -LiteralPath $cache)) { throw "Cannot tell whether the build has test hooks ($cache missing); pass -TestHooks On|Off" }
    $TestHooks = if (Select-String -LiteralPath $cache -Pattern '^VEYRA_TEST_HOOKS:BOOL=(ON|TRUE|1)$' -Quiet) { 'On' } else { 'Off' }
  }
  Write-Host "Binary: $dll (test hooks: $TestHooks)"
  $text = [System.Text.Encoding]::GetEncoding(28591).GetString([System.IO.File]::ReadAllBytes($dll))
  $found = @()
  foreach ($name in ($names | Sort-Object)) {
    if ($text.Contains($name + [char]0)) { $found += $name }
  }
  if ($TestHooks -eq 'Off') {
    foreach ($name in $found) { Add-Failure "release veyra.dll contains the test switch '$name'" }
    if ($found.Count -eq 0) { Write-Host ("PASS  veyra.dll contains none of the {0} test switch names" -f $names.Count) }
  } else {
    # The core self-tests must be found, or the scan itself is broken.
    $required = @('veyra-self-test', 'veyra-private-test', 'veyra-test-fixtures', 'veyra-window-test', 'veyra-download-dir')
    if ($mac) { $required += 'veyra-test-file-keystore' }  # app/services/crypto/keystore_mac.mm
    foreach ($name in $required) {
      if ($found -notcontains $name) { Add-Failure "test build veyra.dll lacks '$name' (scan broken or test code missing)" }
    }
    Write-Host ("INFO  test build: {0} of {1} test switch names present" -f $found.Count, $names.Count)
  }

  # The VPN engine (app/vpn_engine, docs/bridge/vpn_engine.md): its test peer (a WireGuard server + benchmark) is
  # built only with VEYRA_TEST_HOOKS, as its own program that never goes into the bundle or a package.
  $vpnExe = if ($mac) { Join-Path $BinDir 'Veyra.app/Contents/MacOS/veyra-vpn' } else { Join-Path $BinDir 'veyra-vpn.exe' }
  $peerExe = if ($mac) { Join-Path $BinDir 'veyra-vpn-testpeer' } else { Join-Path $BinDir 'veyra-vpn-testpeer.exe' }
  $peerInBundle = $mac -and (Test-Path -LiteralPath (Join-Path $BinDir 'Veyra.app/Contents/MacOS/veyra-vpn-testpeer'))
  if ($peerInBundle) { Add-Failure "Veyra.app contains veyra-vpn-testpeer" }
  if (Test-Path -LiteralPath $vpnExe) {
    $vtext = [System.Text.Encoding]::GetEncoding(28591).GetString([System.IO.File]::ReadAllBytes($vpnExe))
    if ($TestHooks -eq 'Off') {
      $bad = $false
      if ($vtext.Contains('Veyra VPN test peer')) { Add-Failure "release veyra-vpn contains the test peer"; $bad = $true }
      if (Test-Path -LiteralPath $peerExe) { Add-Failure "release build contains veyra-vpn-testpeer"; $bad = $true }
      if (-not $bad) { Write-Host 'PASS  veyra-vpn has no test peer, and no test peer program is in the build' }
    } elseif (-not (Test-Path -LiteralPath $peerExe)) {
      Add-Failure "test build lacks veyra-vpn-testpeer next to veyra-vpn"
    } else {
      Write-Host 'INFO  test build: veyra-vpn + veyra-vpn-testpeer present'
    }
  } else {
    Write-Host "INFO  no VPN engine in $BinDir"
  }
}

if ($failures.Count -gt 0) {
  Write-Host ("RESULT: FAIL ({0})" -f $failures.Count) -ForegroundColor Red
  exit 1
}
Write-Host 'RESULT: PASS' -ForegroundColor Green
exit 0
