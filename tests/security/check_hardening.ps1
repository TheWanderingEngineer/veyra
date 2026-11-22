<#
.SYNOPSIS
  Checks that Veyra's Windows binaries carry the release hardening flags.
  Covers: BLD-007 (ASLR, DEP, Control Flow Guard, stack protection; CET as defense in depth).

.DESCRIPTION
  Reads the PE headers directly (a small PowerShell PE parser: no Visual Studio tools needed, so it runs on any
  CI runner) and checks, for every binary Veyra builds and ships:

    ASLR        IMAGE_DLLCHARACTERISTICS_DYNAMIC_BASE (/DYNAMICBASE)
    ASLR-64     IMAGE_DLLCHARACTERISTICS_HIGH_ENTROPY_VA (/HIGHENTROPYVA), 64-bit images only
    DEP         IMAGE_DLLCHARACTERISTICS_NX_COMPAT (/NXCOMPAT)
    CFG         IMAGE_DLLCHARACTERISTICS_GUARD_CF and load-config GuardFlags CF_INSTRUMENTED (/guard:cf)
    GS          load-config SecurityCookie present (/GS stack buffer checks)
    CET         IMAGE_DLLCHARACTERISTICS_EX_CET_COMPAT in the extended DLL characteristics debug entry (/CETCOMPAT)

  Default set (-BinDir, default out\win-x64-release\app\Release): veyra.exe (CEF's bootstrap, renamed),
  veyra.dll (all of Veyra's browser code), veyra_launcher.exe, veyra_release_tool.exe. A missing flag or a
  missing file fails the check (exit 1). -IncludeCef also lists the CEF/Chromium binaries next to them
  (informational: they are built by the CEF project, not by us).

  If dumpbin.exe is on PATH (VS developer shell) or -Dumpbin is given, -CrossCheck prints dumpbin's view of
  the same flags for comparison.

.EXAMPLE
  ./tests/security/check_hardening.ps1 -BinDir out\win-x64-release\app\Release
  ./tests/security/check_hardening.ps1 -BinDir out\win-x64-dev\app\Release -IncludeCef
#>
[CmdletBinding()]
param(
  [string] $BinDir = '',
  [string[]] $Files = @('veyra.exe', 'veyra.dll', 'veyra_launcher.exe', 'veyra_release_tool.exe'),
  [switch] $IncludeCef,
  [switch] $CrossCheck,
  [string] $Dumpbin = ''
)

$ErrorActionPreference = 'Stop'
if (-not $BinDir) {
  $BinDir = Join-Path (Split-Path -Parent (Split-Path -Parent $PSScriptRoot)) 'out\win-x64-release\app\Release'
}
$BinDir = (Resolve-Path -LiteralPath $BinDir).ProviderPath

function Read-PeHardening([string] $path) {
  $b = [System.IO.File]::ReadAllBytes($path)
  if ($b.Length -lt 0x40 -or $b[0] -ne 0x4D -or $b[1] -ne 0x5A) { throw "$path is not a PE file (no MZ header)" }
  $pe = [BitConverter]::ToInt32($b, 0x3C)
  if ([BitConverter]::ToUInt32($b, $pe) -ne 0x00004550) { throw "$path has no PE signature" }
  $coff = $pe + 4
  $numSections = [BitConverter]::ToUInt16($b, $coff + 2)
  $optSize = [BitConverter]::ToUInt16($b, $coff + 16)
  $opt = $coff + 20
  $magic = [BitConverter]::ToUInt16($b, $opt)
  $is64 = ($magic -eq 0x20B)
  if (-not $is64 -and $magic -ne 0x10B) { throw "$path has an unknown optional header magic 0x$('{0:X}' -f $magic)" }
  $dllChars = [BitConverter]::ToUInt16($b, $opt + 70)
  $dirBase = $opt + $(if ($is64) { 112 } else { 96 })
  $numDirs = [BitConverter]::ToUInt32($b, $dirBase - 4)
  $sections = @()
  $secBase = $opt + $optSize
  for ($i = 0; $i -lt $numSections; $i++) {
    $s = $secBase + 40 * $i
    $sections += [pscustomobject]@{
      VA = [BitConverter]::ToUInt32($b, $s + 12); VSize = [BitConverter]::ToUInt32($b, $s + 8)
      Raw = [BitConverter]::ToUInt32($b, $s + 20); RawSize = [BitConverter]::ToUInt32($b, $s + 16)
    }
  }
  $toOffset = {
    param([uint32] $rva)
    foreach ($s in $sections) {
      $size = [Math]::Max($s.VSize, $s.RawSize)
      if ($rva -ge $s.VA -and $rva -lt $s.VA + $size) { return [int64]($rva - $s.VA + $s.Raw) }
    }
    return [int64]-1
  }
  $dir = {
    param([int] $index)
    if ($index -ge $numDirs) { return @(0, 0) }
    return @([BitConverter]::ToUInt32($b, $dirBase + 8 * $index), [BitConverter]::ToUInt32($b, $dirBase + 8 * $index + 4))
  }

  # Load config (directory 10): security cookie and CFG flags.
  $cookie = 0; $guardFlags = 0
  $lc = & $dir 10
  if ($lc[0] -ne 0) {
    $off = & $toOffset $lc[0]
    if ($off -ge 0) {
      $lcSize = [BitConverter]::ToUInt32($b, $off)
      if ($is64) {
        if ($lcSize -ge 96) { $cookie = [BitConverter]::ToUInt64($b, $off + 88) }
        if ($lcSize -ge 148) { $guardFlags = [BitConverter]::ToUInt32($b, $off + 144) }
      } else {
        if ($lcSize -ge 64) { $cookie = [BitConverter]::ToUInt32($b, $off + 60) }
        if ($lcSize -ge 92) { $guardFlags = [BitConverter]::ToUInt32($b, $off + 88) }
      }
    }
  }

  # Debug directory (6): IMAGE_DEBUG_TYPE_EX_DLLCHARACTERISTICS (20) carries CET_COMPAT (0x1).
  $exChars = 0
  $dbg = & $dir 6
  if ($dbg[0] -ne 0) {
    $off = & $toOffset $dbg[0]
    if ($off -ge 0) {
      for ($e = 0; $e -lt [Math]::Floor($dbg[1] / 28); $e++) {
        $entry = $off + 28 * $e
        $type = [BitConverter]::ToUInt32($b, $entry + 12)
        $dataSize = [BitConverter]::ToUInt32($b, $entry + 16)
        $dataRaw = [BitConverter]::ToUInt32($b, $entry + 24)
        if ($type -eq 20 -and $dataSize -ge 4) { $exChars = [BitConverter]::ToUInt32($b, $dataRaw) }
      }
    }
  }

  [pscustomobject]@{
    File          = Split-Path -Leaf $path
    Is64          = $is64
    DynamicBase   = [bool]($dllChars -band 0x0040)
    HighEntropyVA = [bool]($dllChars -band 0x0020)
    NxCompat      = [bool]($dllChars -band 0x0100)
    GuardCF       = [bool]($dllChars -band 0x4000) -and [bool]($guardFlags -band 0x100)
    GS            = ($cookie -ne 0)
    CetCompat     = [bool]($exChars -band 0x1)
  }
}

$checks = @('DynamicBase', 'HighEntropyVA', 'NxCompat', 'GuardCF', 'GS', 'CetCompat')
$rows = @()
$failed = $false
foreach ($f in $Files) {
  $p = Join-Path $BinDir $f
  if (-not (Test-Path -LiteralPath $p)) {
    Write-Host "MISSING  $p" -ForegroundColor Red
    $failed = $true
    continue
  }
  $r = Read-PeHardening $p
  $missing = @($checks | Where-Object { -not $r.$_ -and -not ($_ -eq 'HighEntropyVA' -and -not $r.Is64) })
  $r | Add-Member -NotePropertyName Missing -NotePropertyValue ($missing -join ',')
  if ($missing.Count -gt 0) { $failed = $true }
  $rows += $r
}
Write-Host "Binaries in $BinDir"
$rows | Format-Table File, DynamicBase, HighEntropyVA, NxCompat, GuardCF, GS, CetCompat, Missing -AutoSize | Out-String -Width 200 | Write-Host

if ($IncludeCef) {
  $cef = @(Get-ChildItem -LiteralPath $BinDir -File | Where-Object { $_.Extension -in '.dll', '.exe' -and $Files -notcontains $_.Name })
  $cefRows = foreach ($c in $cef) { try { Read-PeHardening $c.FullName } catch { } }
  Write-Host 'Other binaries (CEF/Chromium and tools; informational):'
  $cefRows | Format-Table File, DynamicBase, HighEntropyVA, NxCompat, GuardCF, GS, CetCompat -AutoSize | Out-String -Width 200 | Write-Host
}

if ($CrossCheck) {
  if (-not $Dumpbin) { $cmd = Get-Command dumpbin.exe -ErrorAction SilentlyContinue; if ($cmd) { $Dumpbin = $cmd.Source } }
  if ($Dumpbin -and (Test-Path -LiteralPath $Dumpbin)) {
    foreach ($f in $Files) {
      $p = Join-Path $BinDir $f
      if (-not (Test-Path -LiteralPath $p)) { continue }
      Write-Host "dumpbin /headers /loadconfig $f :"
      & $Dumpbin /nologo /headers /loadconfig $p | Select-String -Pattern 'Dynamic base|NX compatible|High Entropy|Control Flow Guard|CET compatible|Security Cookie|Guard Flags' |
        ForEach-Object { Write-Host ('    ' + $_.Line.Trim()) }
    }
  } else {
    Write-Host 'dumpbin.exe not found; cross-check skipped.'
  }
}

if ($failed) {
  Write-Host 'RESULT: FAIL (missing hardening flags or binaries; see cmake/VeyraHardening.cmake)' -ForegroundColor Red
  exit 1
}
Write-Host "RESULT: PASS ($($rows.Count) binaries: ASLR, high-entropy ASLR, DEP, CFG, GS, CET)" -ForegroundColor Green
exit 0
