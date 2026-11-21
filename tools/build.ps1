<#
.SYNOPSIS
  Builds Veyra on Windows: internal UI bundle, then the browser, then runs unit tests.

.EXAMPLE
  ./tools/build.ps1 -Config Release
  ./tools/build.ps1 -Config Debug -CefCacheDir D:\VeyraCache\cef -SkipUi
#>
param(
  [ValidateSet('Debug', 'Release')] [string] $Config = 'Release',
  # Preset override, e.g. win-x64-dev (separate output folder for development).
  [string] $Preset = "",
  [string] $CefCacheDir = $env:VEYRA_CEF_CACHE_DIR,
  [switch] $SkipUi,
  [switch] $SkipTests
)

# Native tools write warnings to stderr; failures are detected via $LASTEXITCODE.
$ErrorActionPreference = 'Continue'
$root = Split-Path -Parent $PSScriptRoot
$preset = if ($Preset) { $Preset } else { "win-x64-$($Config.ToLower())" }

function Import-VsDevEnvironment {
  if (Get-Command cl.exe -ErrorAction SilentlyContinue) { return }
  $vswhere = Join-Path ${env:ProgramFiles(x86)} 'Microsoft Visual Studio\Installer\vswhere.exe'
  if (-not (Test-Path $vswhere)) { throw 'vswhere.exe not found. Install Visual Studio Build Tools with the C++ workload.' }
  $vs = & $vswhere -latest -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath
  if (-not $vs) { throw 'No Visual Studio installation with the C++ x64 toolset found.' }
  # VsDevCmd itself calls vswhere; make sure it is on PATH.
  $env:PATH = "$(Split-Path $vswhere);$env:PATH"
  Import-Module (Join-Path $vs 'Common7\Tools\Microsoft.VisualStudio.DevShell.dll')
  Enter-VsDevShell -VsInstallPath $vs -SkipAutomaticLocation -DevCmdArguments '-arch=x64 -host_arch=x64' | Out-Null
}

Push-Location $root
try {
  if (-not $SkipUi -and (Test-Path 'ui/package.json')) {
    Push-Location ui
    try {
      if (-not (Test-Path 'node_modules')) { npm ci; if ($LASTEXITCODE) { throw 'npm ci failed' } }
      npm run build; if ($LASTEXITCODE) { throw 'UI build failed' }
    } finally { Pop-Location }
  }

  Import-VsDevEnvironment

  $configureArgs = @('--preset', $preset)
  if ($CefCacheDir) { $configureArgs += "-DVEYRA_CEF_CACHE_DIR=$CefCacheDir" }
  cmake @configureArgs; if ($LASTEXITCODE) { throw 'CMake configure failed' }
  cmake --build --preset $preset; if ($LASTEXITCODE) { throw 'Build failed' }

  if (-not $SkipTests) {
    ctest --test-dir "out/$preset" --output-on-failure; if ($LASTEXITCODE) { throw 'Unit tests failed' }
  }
  Write-Host "Built: out/$preset/app/$Config/veyra.exe"
} finally {
  Pop-Location
}
