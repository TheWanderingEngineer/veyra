# Builds a Veyra worktree into a folder on E: (C: is nearly full), on the locally built CEF with codecs.
# Usage: powershell -NoProfile -ExecutionPolicy Bypass -File E:\veyra_wt\wt_build.ps1 -Root <worktree> -Name <short-name> [-SkipUi] [-SkipTests]
# Output: E:\veyra_wt\<name>\app\Release\veyra.exe (win-x64-dev preset: test hooks on).
param(
  [Parameter(Mandatory)] [string] $Root,
  [Parameter(Mandatory)] [string] $Name,
  [switch] $SkipUi,
  [switch] $SkipTests
)
$ErrorActionPreference = 'Continue'
$main = 'C:\Users\HDtog\Desktop\Veyra Browser'
$cef = 'E:\cef\code\chromium\src\cef\binary_distrib\cef_binary_158.0.3+g8c29be2+chromium-158.0.8127.18_windows64'
$out = "E:\veyra_wt\$Name"
$vs = 'C:\Program Files (x86)\Microsoft Visual Studio\18\BuildTools'
if (-not (Get-Command cl.exe -ErrorAction SilentlyContinue)) {
  $vswhere = Join-Path ${env:ProgramFiles(x86)} 'Microsoft Visual Studio\Installer\vswhere.exe'
  $env:PATH = "$(Split-Path $vswhere);$env:PATH"
  Import-Module (Join-Path $vs 'Common7\Tools\Microsoft.VisualStudio.DevShell.dll')
  Enter-VsDevShell -VsInstallPath $vs -SkipAutomaticLocation -DevCmdArguments '-arch=x64 -host_arch=x64' | Out-Null
}
if (-not $SkipUi) {
  $nm = Join-Path $Root 'ui\node_modules'
  if (-not (Test-Path $nm)) { New-Item -ItemType Junction -Path $nm -Target (Join-Path $main 'ui\node_modules') | Out-Null }
  Push-Location (Join-Path $Root 'ui'); npm run build; $ui = $LASTEXITCODE; Pop-Location
  if ($ui) { Write-Host 'UI BUILD FAILED'; exit 1 }
}
Push-Location $Root
try {
  cmake --preset win-x64-dev -B $out "-DVEYRA_CEF_ROOT=$cef" "-DVEYRA_CEF_CACHE_DIR=$main\third_party\cef"
  if ($LASTEXITCODE) { Write-Host 'CONFIGURE FAILED'; exit 1 }
  cmake --build $out --config Release
  if ($LASTEXITCODE) { Write-Host 'BUILD FAILED'; exit 1 }
  if (-not $SkipTests) {
    ctest --test-dir $out --output-on-failure
    if ($LASTEXITCODE) { Write-Host 'UNIT TESTS FAILED'; exit 1 }
  }
  Write-Host "BUILT $out\app\Release\veyra.exe"
} finally { Pop-Location }
