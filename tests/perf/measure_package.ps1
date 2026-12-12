<#
.SYNOPSIS
  Update package / install size (PERF-032) and a check that build-only files stay out of the package.
  Covers: PERF-032

.DESCRIPTION
  Packages a build folder with tools/release/package.ps1 and a throwaway signing key made for this run (never the
  real key; -NoInstaller), then reads the zip: compressed size, unpacked size, file count, the biggest files and
  the size per group (locales, Shields lists, UI, Chromium binaries). Fails when a build-only file is in it
  (debug symbols, import libraries, the build tools veyra_brand_paks.exe / veyra_set_icon.exe /
  veyra_release_tool.exe, the launcher, the test markers).
  A dev build (win-x64-dev) packages the same files as a release build, plus the test code inside veyra.dll; the
  release package is what ship.ps1 publishes (tools/release/release.ps1).

.EXAMPLE
  ./tests/perf/measure_package.ps1 -BuildDir E:\veyra_wt\perf\app\Release
#>
[CmdletBinding()]
param(
  [Parameter(Mandatory)] [string] $BuildDir,
  [string] $WorkDir = '',
  # Another copy of package.ps1 (before/after comparisons); default: this checkout's.
  [string] $PackageScript = ''
)

$ErrorActionPreference = 'Stop'
$repo = Split-Path -Parent (Split-Path -Parent $PSScriptRoot)
if (-not $WorkDir) { $WorkDir = Join-Path ([IO.Path]::GetTempPath()) ("veyra-pkg-" + [guid]::NewGuid().ToString('N').Substring(0, 8)) }
New-Item -ItemType Directory -Force $WorkDir | Out-Null
$failed = 0
try {
  $tool = Join-Path $BuildDir 'veyra_release_tool.exe'
  $secret = Join-Path $WorkDir 'throwaway.key'; $public = Join-Path $WorkDir 'throwaway.pub'
  & $tool keygen "--secret=$secret" "--public=$public" | Out-Null
  if ($LASTEXITCODE) { throw 'keygen failed' }
  $out = Join-Path $WorkDir 'out'
  if (-not $PackageScript) { $PackageScript = Join-Path $repo 'tools\release\package.ps1' }
  & $PackageScript -BuildDir $BuildDir -OutDir $out -SecretKey $secret -PublicKey $public -NoInstaller 3>$null | Out-Null
  $zip = Get-ChildItem (Join-Path $out 'feed\windows-x64') -Filter '*.zip' | Select-Object -First 1
  if (-not $zip) { throw 'no package was written' }
  Add-Type -AssemblyName System.IO.Compression.FileSystem
  $z = [IO.Compression.ZipFile]::OpenRead($zip.FullName)
  try {
    $entries = @($z.Entries | Where-Object { $_.Name } | ForEach-Object {
        [pscustomobject]@{ Path = $_.FullName; Size = $_.Length; Packed = $_.CompressedLength } })
  } finally { $z.Dispose() }
  $unpacked = ($entries | Measure-Object Size -Sum).Sum
  Write-Host ("Package {0}: {1:N1} MB compressed, {2:N1} MB unpacked, {3} files" -f $zip.Name, ($zip.Length / 1MB), ($unpacked / 1MB), $entries.Count)
  $groups = $entries | Group-Object {
    if ($_.Path -like 'locales/*') { 'locales (Chromium UI strings, 110 languages)' }
    elseif ($_.Path -like 'resources/shields/*') { 'resources/shields (filter lists)' }
    elseif ($_.Path -like 'resources/ui/*') { 'resources/ui (Veyra pages)' }
    elseif ($_.Path -like '*.dll' -or $_.Path -like '*.exe') { 'binaries (*.dll, *.exe)' }
    else { 'other (paks, icudtl, snapshots, ...)' }
  }
  foreach ($g in ($groups | Sort-Object { ($_.Group | Measure-Object Size -Sum).Sum } -Descending)) {
    Write-Host ("  {0,-48} {1,8:N1} MB unpacked {2,8:N1} MB packed {3,5} files" -f $g.Name, (($g.Group | Measure-Object Size -Sum).Sum / 1MB),
      (($g.Group | Measure-Object Packed -Sum).Sum / 1MB), $g.Count)
  }
  Write-Host 'Biggest files (MB unpacked / packed):'
  $entries | Sort-Object Size -Descending | Select-Object -First 10 | ForEach-Object {
    Write-Host ("  {0,8:N2} {1,8:N2}  {2}" -f ($_.Size / 1MB), ($_.Packed / 1MB), $_.Path) }
  $buildOnly = @('*.pdb', '*.lib', '*.exp', '*.ilk', '*.log', 'veyra_set_icon.exe', 'veyra_launcher.exe', 'veyra_release_tool.exe',
    'veyra_brand_paks.exe', 'veyra-version-override', 'veyra-test-crash-at-start')
  $leaked = @($entries | Where-Object { $p = $_.Path; $buildOnly | Where-Object { ($p -split '/')[-1] -like $_ } })
  if ($leaked.Count) {
    $failed++
    Write-Host ("FAIL  build-only files in the package: {0}" -f (($leaked | ForEach-Object Path) -join ', '))
  } else {
    Write-Host 'PASS  no build-only files in the package'
  }
} finally {
  Remove-Item -Recurse -Force $WorkDir -ErrorAction SilentlyContinue
}
exit $failed
