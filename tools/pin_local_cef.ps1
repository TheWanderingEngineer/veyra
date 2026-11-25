<#
.SYNOPSIS
  Pins a locally built CEF distribution (ADR-0006, THREAT_MODEL R15): writes cmake/cef_local_build.cmake.

.DESCRIPTION
  Run after every engine rebuild, before configuring Veyra on it. Records the SHA-256 of every file under the
  distribution's Release/ and Resources/ folders, a digest of its build-time sources (include/, libcef_dll/,
  cmake/, tests/gtest/) and the GN args the engine was built with. cmake/FetchCEF.cmake then refuses a
  -DVEYRA_CEF_ROOT folder that does not match.

  The tool refuses to pin when the version is not the one in cmake/cef_version.cmake, when the GN args break the
  rules (official, non-debug, no DCHECKs, proprietary codecs; cmake/CefLocalPin.cmake), when args.gn is newer
  than libcef.dll, or when the build folder's libcef.dll / chrome_elf.dll differ from the distribution's.

  Afterwards: review `git diff cmake/cef_local_build.cmake` (args and hashes), reconfigure, run the tests,
  commit the manifest.

.EXAMPLE
  ./tools/pin_local_cef.ps1 -CefRoot 'E:\cef\code\chromium\src\cef\binary_distrib\cef_binary_158.0.3+g8c29be2+chromium-158.0.8127.18_windows64'
  ./tools/pin_local_cef.ps1 -CefRoot <distribution> -ArgsGn 'E:\cef\code\chromium\src\out\Release_GN_x64\args.gn'
#>
param(
  [Parameter(Mandatory)] [string] $CefRoot,
  # Default: <chromium src>/out/Release_GN_x64/args.gn found from the distribution's location.
  [string] $ArgsGn = '',
  # Default: cmake/cef_local_build.cmake of this repository.
  [string] $Out = ''
)

$ErrorActionPreference = 'Stop'
$root = Split-Path -Parent $PSScriptRoot

$cmake = (Get-Command cmake.exe -ErrorAction SilentlyContinue).Source
if (-not $cmake) {
  # The CMake bundled with Visual Studio (no developer shell needed for script mode).
  $vswhere = Join-Path ${env:ProgramFiles(x86)} 'Microsoft Visual Studio\Installer\vswhere.exe'
  if (Test-Path $vswhere) {
    foreach ($vs in @(& $vswhere -all -products * -property installationPath)) {
      $c = Join-Path $vs 'Common7\IDE\CommonExtensions\Microsoft\CMake\CMake\bin\cmake.exe'
      if (Test-Path $c) { $cmake = $c; break }
    }
  }
}
if (-not $cmake) { throw 'cmake.exe not found (install Visual Studio Build Tools with the C++ workload, or put CMake on PATH)' }

$cmakeArgs = @("-DCEF_ROOT=$((Resolve-Path -LiteralPath $CefRoot).ProviderPath)")
if ($ArgsGn) { $cmakeArgs += "-DARGS_GN=$((Resolve-Path -LiteralPath $ArgsGn).ProviderPath)" }
if ($Out) { $cmakeArgs += "-DOUT=$Out" }
$cmakeArgs += @('-P', (Join-Path $root 'tools\pin_local_cef.cmake'))
& $cmake @cmakeArgs
if ($LASTEXITCODE) { Write-Host 'PIN FAILED' -ForegroundColor Red; exit 1 }
Write-Host 'Pinned. Review: git diff cmake/cef_local_build.cmake'
