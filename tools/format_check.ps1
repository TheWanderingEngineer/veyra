<#
.SYNOPSIS
  clang-format (and optionally clang-tidy) on the C/C++/Objective-C lines you changed. Covers: BLD-006.

.DESCRIPTION
  Compares the working tree (committed + uncommitted + untracked files) with -Base (default: the merge base
  with origin/main, else main) and checks only what changed, so the existing code never has to be
  mass-reformatted:
    * clang-format --dry-run --Werror with --lines=<start>:<end> for every changed line range of every changed
      .cc/.h/.mm/.m/.cpp file under app/, tests/ and tools/ (whole file for new files), using the committed
      .clang-format;
    * with -Tidy: clang-tidy (committed .clang-tidy, WarningsAsErrors) on the changed .cc/.mm files, with the
      compile database out/<-Preset>/compile_commands.json (configure that preset first).
  -Fix rewrites the changed line ranges in place instead of failing.

  Tools: clang-format / clang-tidy from PATH, C:\Program Files\LLVM\bin, or Visual Studio's bundled LLVM;
  -ClangFormat / -ClangTidy override. If clang-format is not installed the script says so and exits 2
  (GitHub's Windows images ship LLVM, so CI always has it).

.EXAMPLE
  ./tools/format_check.ps1                 # check changed lines against origin/main
  ./tools/format_check.ps1 -Base HEAD~1    # only the last commit + working tree
  ./tools/format_check.ps1 -Fix
  ./tools/format_check.ps1 -Tidy -Preset win-x64-dev
#>
[CmdletBinding()]
param(
  [string] $Base = '',
  [switch] $Fix,
  [switch] $Tidy,
  [string] $Preset = 'win-x64-dev',
  [string] $ClangFormat = '',
  [string] $ClangTidy = ''
)

# Native tools (git, clang-format) report through exit codes; stderr must not abort the script.
$ErrorActionPreference = 'Continue'
$root = Split-Path -Parent $PSScriptRoot
Push-Location $root
try {
  function Find-LlvmTool([string] $name, [string] $override) {
    if ($override) { return $override }
    $cmd = Get-Command "$name.exe" -ErrorAction SilentlyContinue
    if ($cmd) { return $cmd.Source }
    $candidates = @("$env:ProgramFiles\LLVM\bin\$name.exe")
    $vswhere = Join-Path ${env:ProgramFiles(x86)} 'Microsoft Visual Studio\Installer\vswhere.exe'
    if (Test-Path $vswhere) {
      $vs = & $vswhere -latest -products * -property installationPath
      if ($vs) { $candidates += @("$vs\VC\Tools\Llvm\x64\bin\$name.exe", "$vs\VC\Tools\Llvm\bin\$name.exe") }
    }
    foreach ($c in $candidates) { if (Test-Path -LiteralPath $c) { return $c } }
    return $null
  }

  if (-not $Base) {
    $Base = (& git merge-base HEAD origin/main 2>$null)
    if (-not $Base) { $Base = (& git merge-base HEAD main 2>$null) }
    if (-not $Base) { $Base = 'HEAD' }
  }
  $exts = @('.cc', '.cpp', '.cxx', '.c', '.h', '.hpp', '.mm', '.m')
  $dirs = '^(app|tests|tools)/'

  # Changed files (committed since base, staged, unstaged) and untracked ones.
  $changed = @(& git diff --name-only --diff-filter=ACMR $Base -- 2>$null) + @(& git ls-files --others --exclude-standard 2>$null)
  $files = @($changed | Sort-Object -Unique | Where-Object {
      $_ -match $dirs -and $exts -contains [System.IO.Path]::GetExtension($_).ToLower() -and (Test-Path -LiteralPath $_)
    })
  $untracked = @(& git ls-files --others --exclude-standard 2>$null)
  Write-Host "Base: $Base; changed C/C++ files: $($files.Count)"
  if ($files.Count -eq 0) { Write-Host 'RESULT: PASS (nothing to check)'; exit 0 }

  $cf = Find-LlvmTool 'clang-format' $ClangFormat
  if (-not $cf) {
    Write-Host 'clang-format not found (install LLVM, or pass -ClangFormat <path>). RESULT: SKIPPED' -ForegroundColor Yellow
    exit 2
  }
  Write-Host "clang-format: $cf ($(& $cf --version))"

  $failed = @()
  foreach ($f in $files) {
    $ranges = @()
    & git cat-file -e "${Base}:$f" 2>$null
    $inBase = ($LASTEXITCODE -eq 0)
    if ($untracked -contains $f -or -not $inBase) {
      $ranges = @('1:1000000')  # New file: all of it.
    } else {
      foreach ($line in (& git diff -U0 $Base -- $f)) {
        if ($line -match '^@@ -\d+(?:,\d+)? \+(\d+)(?:,(\d+))? @@') {
          $start = [int]$Matches[1]
          $count = if ($Matches[2]) { [int]$Matches[2] } else { 1 }
          if ($count -gt 0) { $ranges += "${start}:$($start + $count - 1)" }
        }
      }
    }
    if ($ranges.Count -eq 0) { continue }
    $lineArgs = @($ranges | ForEach-Object { "--lines=$_" })
    if ($Fix) {
      & $cf -i --style=file @lineArgs $f
      Write-Host "formatted $f ($($ranges.Count) range(s))"
    } else {
      $out = & $cf --dry-run --Werror --style=file @lineArgs $f 2>&1
      if ($LASTEXITCODE -ne 0) {
        $failed += $f
        $out | Select-Object -First 30 | ForEach-Object { Write-Host "  $_" }
      }
    }
  }

  $tidyFailed = @()
  if ($Tidy) {
    $ct = Find-LlvmTool 'clang-tidy' $ClangTidy
    $db = Join-Path $root "out\$Preset"
    if (-not $ct) { Write-Host 'clang-tidy not found; -Tidy skipped' -ForegroundColor Yellow }
    elseif (-not (Test-Path (Join-Path $db 'compile_commands.json'))) { Write-Host "no $db\compile_commands.json (configure $Preset first); -Tidy skipped" -ForegroundColor Yellow }
    else {
      foreach ($f in @($files | Where-Object { $_ -match '\.(cc|cpp|mm)$' -and $_ -match '^app/' })) {
        $out = & $ct -p $db --quiet $f 2>&1
        if ($LASTEXITCODE -ne 0) { $tidyFailed += $f; $out | Select-Object -First 40 | ForEach-Object { Write-Host "  $_" } }
      }
    }
  }

  if ($failed.Count -or $tidyFailed.Count) {
    if ($failed.Count) { Write-Host "clang-format: $($failed.Count) file(s) need formatting on changed lines: $($failed -join ', ') (run with -Fix)" -ForegroundColor Red }
    if ($tidyFailed.Count) { Write-Host "clang-tidy: findings in $($tidyFailed -join ', ')" -ForegroundColor Red }
    Write-Host 'RESULT: FAIL'
    exit 1
  }
  Write-Host "RESULT: PASS ($($files.Count) file(s))"
  exit 0
} finally {
  Pop-Location
}
