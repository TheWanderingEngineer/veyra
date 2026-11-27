<#
.SYNOPSIS
  Scripted Windows release (UPD-009; docs/RELEASE.md): build -> unit tests -> release checks + self-test ->
  package + sign.
  OS signing / notarization are skipped while builds are unsigned (UPD-010). Publishing is a separate step
  (tools/release/publish.ps1) so the output can be inspected first.

.EXAMPLE
  ./tools/release/release.ps1 -SecretKey X:\veyra-keys\update-signing.key -Channel dev -NotesFile notes.txt
  ./tools/release/release.ps1 ... -CefRoot <locally built CEF distribution, pinned in cmake/cef_local_build.cmake>
#>
param(
  [Parameter(Mandatory = $true)] [string] $SecretKey,
  [ValidateSet('stable', 'dev')] [string] $Channel = 'stable',
  [Parameter(Mandatory = $true)] [string] $NotesFile,
  [switch] $Critical,
  [string] $CefCacheDir = $env:VEYRA_CEF_CACHE_DIR,
  # Locally built CEF (ADR-0006). Explicit only: the release preset ignores the VEYRA_CEF_ROOT environment variable.
  [string] $CefRoot = '',
  [string] $OutDir = '',
  # ship.ps1 -DryRun: verify the package against this (throwaway) public key instead of the embedded one.
  [string] $PublicKey = ''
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
if ($CefRoot) { $build += @('-CefRoot', $CefRoot) }
& powershell @build
if ($LASTEXITCODE) { throw 'Build or unit tests failed' }
$buildDir = Join-Path $root 'out/win-x64-release/app/Release'
$info = & (Join-Path $buildDir 'veyra_release_tool.exe') build-info
if (($info -join ' ') -notmatch 'test_hooks=0') { throw 'The release build has update test hooks enabled.' }
if (($info -join ' ') -match 'embedded_keys=0') { throw 'The release build embeds the placeholder key: add the real public key first.' }

# 2. Checks. The release build has no self-tests (VEYRA_TEST_HOOKS off, audit F7): prove that, check that it
#    starts (fresh temporary profiles; remote debugging refused), then run the self-test on a win-x64-dev build of
#    the same sources and engine (same Release configuration plus the test code).
$tests = Join-Path $root 'tests/security'
& powershell -NoProfile -ExecutionPolicy Bypass -File (Join-Path $tests 'check_test_code.ps1') -BinDir $buildDir -TestHooks Off
if ($LASTEXITCODE) { throw 'The release build contains test code (check_test_code.ps1)' }
& powershell -NoProfile -ExecutionPolicy Bypass -File (Join-Path $tests 'check_remote_debugging.ps1') -ExePath (Join-Path $buildDir 'veyra.exe') -TestHooks Off
if ($LASTEXITCODE) { throw 'Release build start / remote-debugging check failed' }
$devBuild = @('-NoProfile', '-ExecutionPolicy', 'Bypass', '-File', (Join-Path $root 'tools/build.ps1'), '-Preset', 'win-x64-dev', '-SkipUi')
if ($CefCacheDir) { $devBuild += @('-CefCacheDir', $CefCacheDir) }
if ($CefRoot) { $devBuild += @('-CefRoot', $CefRoot) }
& powershell @devBuild
if ($LASTEXITCODE) { throw 'Test build (win-x64-dev) failed' }
$devDir = Join-Path $root 'out/win-x64-dev/app/Release'
$tmp = Join-Path ([IO.Path]::GetTempPath()) ("veyra-release-selftest-" + [guid]::NewGuid().ToString('N'))
New-Item -ItemType Directory $tmp | Out-Null
try {
  $p = Start-Process -FilePath (Join-Path $devDir 'veyra.exe') -ArgumentList @('--veyra-self-test', "`"--veyra-user-data-dir=$tmp`"") -PassThru -Wait
  if ($p.ExitCode -ne 0) { throw "Self-test failed (exit $($p.ExitCode)); see $tmp\veyra_debug.log" }
} finally {
  Start-Sleep -Seconds 1
  Remove-Item -Recurse -Force $tmp -ErrorAction SilentlyContinue
}

# 3. Package, sign the manifest, build the installer.
$pkg = @{ BuildDir = $buildDir; OutDir = $OutDir; SecretKey = $SecretKey; Channel = $Channel; NotesFile = $NotesFile }
if ($Critical) { $pkg.Critical = $true }
if ($PublicKey) { $pkg.PublicKey = $PublicKey }
& (Join-Path $PSScriptRoot 'package.ps1') @pkg
Write-Host "Release ready in $OutDir. Publish with tools/release/publish.ps1 -FeedDir $OutDir\feed -Target <host:path>."
