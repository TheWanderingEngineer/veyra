<#
.SYNOPSIS
  Static scan of Veyra sources and CMake files for security-weakening Chromium switches.
  Covers: SEC-001, SEC-002, SEC-003 (static half; runtime half is check_sandbox.ps1), ARC-022 (os_crypt kept).

.DESCRIPTION
  Scans app/ (C/C++/ObjC sources, headers, plists, CMake) plus every CMakeLists.txt,
  *.cmake file and CMake preset file in the repo (excluding out/, build/, third_party/,
  node_modules/, .git/) for:
    --no-sandbox, --disable-web-security, --ignore-certificate-errors,
    --allow-running-insecure-content, --disable-site-isolation-trials,
    --remote-debugging-port, --single-process, --disable-gpu-sandbox,
    --password-store, --use-mock-keychain (ARC-022: secrets would leave the OS keystore)
  (with or without the leading "--", since CEF's AppendSwitch takes bare names),
  "no_sandbox = true" / "no_sandbox = 1" (CefSettings), and USE_SANDBOX OFF in CMake.

  A hit is allowed only if the same line carries the marker
      veyra-allow-forbidden-switch: <reason>
  with a non-empty reason (e.g. in a test-only file). Allowed hits are listed but do not fail.

  Remote debugging (TST-003, SEC-003) is stricter: --remote-debugging-port may appear only in
  app/core/test_hooks.cc (with the marker), and a line that appends it must sit inside an
  "#if VEYRA_TEST_HOOKS" block. The CefSettings field remote_debugging_port is never allowed.
  CMakePresets.json: a configure preset whose name contains "release" must not turn
  VEYRA_TEST_HOOKS or VEYRA_UPDATE_TEST_HOOKS on.
  Exit code: 0 = clean, 1 = hits found.

.EXAMPLE
  ./tests/security/scan_forbidden_switches.ps1
#>
[CmdletBinding()]
param(
  # Repo root to scan. Default: two levels above this script.
  [string] $Root = ''
)

$ErrorActionPreference = 'Stop'
if (-not $Root) { $Root = Split-Path -Parent (Split-Path -Parent $PSScriptRoot) }
$Root = (Resolve-Path -LiteralPath $Root).ProviderPath

$switchNames = @(
  'no-sandbox', 'disable-web-security', 'ignore-certificate-errors',
  'allow-running-insecure-content', 'disable-site-isolation-trials',
  'remote-debugging-port', 'single-process', 'disable-gpu-sandbox',
  # ARC-022: keep Chromium's OS-keystore encryption of cookies and passwords (os_crypt: DPAPI on
  # Windows, Keychain on macOS). These store secrets with a fixed or no key.
  'password-store', 'use-mock-keychain'
)
# Switch names must stand alone (not part of a longer identifier like --no-sandbox-foo).
$patterns = @()
foreach ($s in $switchNames) {
  $patterns += [pscustomobject]@{ Name = "--$s"; Regex = '(?<![\w-])(?:--)?' + [regex]::Escape($s) + '(?![\w-])' }
}
$patterns += [pscustomobject]@{ Name = 'no_sandbox = true'; Regex = '\bno_sandbox\s*=\s*(?:true|1)\b' }
$patterns += [pscustomobject]@{ Name = 'USE_SANDBOX OFF'; Regex = '\bUSE_SANDBOX\b[^\r\n]*\bOFF\b' }
$patterns += [pscustomobject]@{ Name = 'remote_debugging_port (CefSettings)'; Regex = '\bremote_debugging_port\b' }
# The only file allowed to name the remote-debugging switch (TST-003).
$remoteDebugFile = 'app\core\test_hooks.cc'

$allowMarker = 'veyra-allow-forbidden-switch:\s*\S'
$excludeDirs = @('out', 'build', 'third_party', 'node_modules', '.git', 'dist')
$sourceExt = @('.cc', '.cpp', '.cxx', '.c', '.h', '.hpp', '.mm', '.m', '.plist', '.in', '.cmake', '.txt', '.json', '.manifest', '.rc')

function Test-Excluded([string] $fullPath) {
  $rel = $fullPath.Substring($Root.Length).TrimStart('\', '/')
  foreach ($seg in ($rel -split '[\\/]')) { if ($excludeDirs -contains $seg) { return $true } }
  return $false
}

$files = New-Object System.Collections.Generic.List[string]
$appDir = Join-Path $Root 'app'
if (Test-Path $appDir) {
  Get-ChildItem -LiteralPath $appDir -Recurse -File | Where-Object { $sourceExt -contains $_.Extension.ToLower() } |
    ForEach-Object { $files.Add($_.FullName) }
}
# CMake files anywhere in the repo (top-level, cmake/, tests/, ...).
# (Filter by name in Where-Object: -Include is ignored together with -LiteralPath in PS 5.1.)
$cmakeNames = @('cmakelists.txt', 'cmakepresets.json', 'cmakeuserpresets.json')
Get-ChildItem -LiteralPath $Root -Recurse -File -ErrorAction SilentlyContinue |
  Where-Object { ($cmakeNames -contains $_.Name.ToLower() -or $_.Extension -ieq '.cmake') -and -not (Test-Excluded $_.FullName) } |
  ForEach-Object { $files.Add($_.FullName) }
$files = @($files | Sort-Object -Unique)

$hits = New-Object System.Collections.ArrayList
foreach ($f in $files) {
  $lineNo = 0
  $rel = $f.Substring($Root.Length).TrimStart('\')
  # Preprocessor stack: $true for a branch guarded by VEYRA_TEST_HOOKS (not its #else).
  $ppStack = New-Object System.Collections.ArrayList
  foreach ($line in [System.IO.File]::ReadAllLines($f)) {
    $lineNo++
    $trim = $line.Trim()
    if ($trim -match '^#\s*if(n?def)?\b') {
      [void]$ppStack.Add([bool]($trim -match '^#\s*if\s+VEYRA_TEST_HOOKS\b|^#\s*ifdef\s+VEYRA_TEST_HOOKS\b'))
    } elseif ($trim -match '^#\s*(else|elif)\b' -and $ppStack.Count -gt 0) {
      $ppStack[$ppStack.Count - 1] = $false
    } elseif ($trim -match '^#\s*endif\b' -and $ppStack.Count -gt 0) {
      $ppStack.RemoveAt($ppStack.Count - 1)
    }
    $inTestHooks = $ppStack -contains $true
    foreach ($p in $patterns) {
      if ($line -match $p.Regex) {
        $allowed = [bool]($line -match $allowMarker)
        $why = ''
        if ($p.Name -eq '--remote-debugging-port') {
          if ($rel -ne $remoteDebugFile) { $allowed = $false; $why = " (only allowed in $remoteDebugFile)" }
          elseif ($line -match 'Append' -and -not $inTestHooks) { $allowed = $false; $why = ' (must be inside #if VEYRA_TEST_HOOKS)' }
        }
        if ($p.Name -like 'remote_debugging_port*') { $allowed = $false }
        [void]$hits.Add([pscustomobject]@{
          File    = $rel
          Line    = $lineNo
          Match   = $p.Name + $why
          Allowed = $allowed
          Text    = $line.Trim()
        })
      }
    }
  }
}

# Release presets must not enable test hooks (TST-003; update test hooks).
foreach ($presetFile in @('CMakePresets.json', 'CMakeUserPresets.json')) {
  $pf = Join-Path $Root $presetFile
  if (-not (Test-Path -LiteralPath $pf)) { continue }
  $json = Get-Content -LiteralPath $pf -Raw | ConvertFrom-Json
  foreach ($cp in @($json.configurePresets)) {
    if (-not $cp -or $cp.name -notmatch 'release' -or -not $cp.cacheVariables) { continue }
    foreach ($var in @('VEYRA_TEST_HOOKS', 'VEYRA_UPDATE_TEST_HOOKS')) {
      $v = $cp.cacheVariables.$var
      if ($v -and "$v" -match '^(ON|TRUE|1|YES)$') {
        [void]$hits.Add([pscustomobject]@{ File = $presetFile; Line = 0; Match = "$var ON in release preset"; Allowed = $false; Text = $cp.name })
      }
    }
  }
}

Write-Host ("Scanned {0} files under {1}" -f $files.Count, $Root)
$bad = @($hits | Where-Object { -not $_.Allowed })
$ok = @($hits | Where-Object { $_.Allowed })
foreach ($h in $ok) { Write-Host ("ALLOWED  {0}:{1}  [{2}]  {3}" -f $h.File, $h.Line, $h.Match, $h.Text) -ForegroundColor Yellow }
foreach ($h in $bad) { Write-Host ("FORBIDDEN {0}:{1}  [{2}]  {3}" -f $h.File, $h.Line, $h.Match, $h.Text) -ForegroundColor Red }
if ($bad.Count -gt 0) {
  Write-Host ("RESULT: FAIL ({0} forbidden hit(s); add 'veyra-allow-forbidden-switch: <reason>' on the line only for test-only code)" -f $bad.Count) -ForegroundColor Red
  exit 1
}
Write-Host ("RESULT: PASS (0 forbidden hits, {0} allow-listed)" -f $ok.Count) -ForegroundColor Green
exit 0
