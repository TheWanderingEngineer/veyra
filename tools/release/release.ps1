<#
.SYNOPSIS
  Scripted Windows release (UPD-009; docs/RELEASE.md): build -> unit tests -> self-test -> package + sign.
  OS signing / notarization are skipped while builds are unsigned (UPD-010). Publishing is a separate step
  (tools/release/publish.ps1) so the output can be inspected first.

.EXAMPLE
  ./tools/release/release.ps1 -SecretKey X:\veyra-keys\update-signing.key -Channel dev -NotesFile notes.txt
#>
param(
  [Parameter(Mandatory = $true)] [string] $SecretKey,
  [ValidateSet('stable', 'dev')] [string] $Channel = 'stable',
  [Parameter(Mandatory = $true)] [string] $NotesFile,
  [switch] $Critical,
  [string] $CefCacheDir = $env:VEYRA_CEF_CACHE_DIR,
  [string] $OutDir = ''
)

$ErrorActionPreference = 'Stop'
$root = Split-Path -Parent (Split-Path -Parent $PSScriptRoot)
if (-not $OutDir) { $OutDir = Join-Path $root 'dist' }
if (-not (Test-Path $SecretKey)) { throw "Signing key not found: $SecretKey" }
if ((Resolve-Path $SecretKey).Path.StartsWith($root, [StringComparison]::OrdinalIgnoreCase)) {
  throw 'The signing key must not live inside the repository checkout (docs/RELEASE.md, "Signing key").'
}

# 1. Build (UI bundle, browser, launcher, release tool) + unit tests. Release preset: no update test hooks.
$build = @('-NoProfile', '-ExecutionPolicy', 'Bypass', '-File', (Join-Path $root 'tools/build.ps1'), '-Preset', 'win-x64-release')
if ($CefCacheDir) { $build += @('-CefCacheDir', $CefCacheDir) }
& powershell @build
if ($LASTEXITCODE) { throw 'Build or unit tests failed' }
$buildDir = Join-Path $root 'out/win-x64-release/app/Release'
$info = & (Join-Path $buildDir 'veyra_release_tool.exe') build-info
if (($info -join ' ') -notmatch 'test_hooks=0') { throw 'The release build has update test hooks enabled.' }
if (($info -join ' ') -match 'embedded_keys=0') { throw 'The release build embeds the placeholder key: add the real public key first.' }

# 2. Self-test in a fresh temporary profile (never the real one).
$tmp = Join-Path ([IO.Path]::GetTempPath()) ("veyra-release-selftest-" + [guid]::NewGuid().ToString('N'))
New-Item -ItemType Directory $tmp | Out-Null
try {
  $p = Start-Process -FilePath (Join-Path $buildDir 'veyra.exe') -ArgumentList @('--veyra-self-test', "`"--veyra-user-data-dir=$tmp`"") -PassThru -Wait
  if ($p.ExitCode -ne 0) { throw "Self-test failed (exit $($p.ExitCode)); see $tmp\veyra_debug.log" }
} finally {
  Start-Sleep -Seconds 1
  Remove-Item -Recurse -Force $tmp -ErrorAction SilentlyContinue
}

# 3. Package, sign the manifest, build the installer.
$pkg = @{ BuildDir = $buildDir; OutDir = $OutDir; SecretKey = $SecretKey; Channel = $Channel; NotesFile = $NotesFile }
if ($Critical) { $pkg.Critical = $true }
& (Join-Path $PSScriptRoot 'package.ps1') @pkg
Write-Host "Release ready in $OutDir. Publish with tools/release/publish.ps1 -FeedDir $OutDir\feed -Target <host:path>."
