<#
.SYNOPSIS
  Static scan of Veyra sources and CMake files for security-weakening Chromium switches.
  Covers: SEC-001, SEC-002, SEC-003 (static half; runtime half is check_sandbox.ps1).

.DESCRIPTION
  Scans app/ (C/C++/ObjC sources, headers, plists, CMake) plus every CMakeLists.txt,
  *.cmake file and CMake preset file in the repo (excluding out/, build/, third_party/,
  node_modules/, .git/) for:
    --no-sandbox, --disable-web-security, --ignore-certificate-errors,
    --allow-running-insecure-content, --disable-site-isolation-trials,
    --remote-debugging-port, --single-process, --disable-gpu-sandbox
  (with or without the leading "--", since CEF's AppendSwitch takes bare names),
  "no_sandbox = true" / "no_sandbox = 1" (CefSettings), and USE_SANDBOX OFF in CMake.

  A hit is allowed only if the same line carries the marker
      veyra-allow-forbidden-switch: <reason>
  with a non-empty reason (e.g. in a test-only file). Allowed hits are listed but do not fail.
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
  'remote-debugging-port', 'single-process', 'disable-gpu-sandbox'
)
# Switch names must stand alone (not part of a longer identifier like --no-sandbox-foo).
$patterns = @()
foreach ($s in $switchNames) {
  $patterns += [pscustomobject]@{ Name = "--$s"; Regex = '(?<![\w-])(?:--)?' + [regex]::Escape($s) + '(?![\w-])' }
}
$patterns += [pscustomobject]@{ Name = 'no_sandbox = true'; Regex = '\bno_sandbox\s*=\s*(?:true|1)\b' }
$patterns += [pscustomobject]@{ Name = 'USE_SANDBOX OFF'; Regex = '\bUSE_SANDBOX\b[^\r\n]*\bOFF\b' }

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
  foreach ($line in [System.IO.File]::ReadAllLines($f)) {
    $lineNo++
    foreach ($p in $patterns) {
      if ($line -match $p.Regex) {
        [void]$hits.Add([pscustomobject]@{
          File    = $f.Substring($Root.Length).TrimStart('\')
          Line    = $lineNo
          Match   = $p.Name
          Allowed = [bool]($line -match $allowMarker)
          Text    = $line.Trim()
        })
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
