<#
.SYNOPSIS
  Packages a Windows build of Veyra for release (UPD-002, UPD-007, UPD-009; docs/RELEASE.md):
  version folder -> signed update package + signed manifest (feed layout) + per-user installer.

.DESCRIPTION
  Output (under -OutDir):
    feed/windows-x64/veyra-<version>-windows-x64.zip   update package (zip of one app\<version>\ folder)
    feed/windows-x64/<channel>.json                    signed manifest (copy feed/ to the update server)
    veyra-setup-<version>.exe                          installer: launcher + package (per user, no admin)
  The version comes from the build (project(VERSION) in CMakeLists.txt). CEF/Chromium versions come from
  cmake/cef_version.cmake. The secret key file is only read, never copied.

.EXAMPLE
  ./tools/release/package.ps1 -SecretKey X:\veyra-keys\update-signing.key -Channel stable -NotesFile notes.txt

  Test-only options (refused unless the build has VEYRA_UPDATE_TEST_HOOKS, i.e. never for a release build):
  -VersionOverride 0.2.0 packages the same build as another version; -TestCrash makes that version exit at start.
#>
param(
  [string] $BuildDir = '',
  [string] $OutDir = '',
  [Parameter(Mandatory = $true)] [string] $SecretKey,
  [ValidateSet('stable', 'dev')] [string] $Channel = 'stable',
  [string] $NotesFile = '',
  [switch] $Critical,
  [string] $PublicKey = '',       # verify against this key file instead of the build's embedded key
  [string] $VersionOverride = '',
  [switch] $TestCrash,
  [switch] $NoInstaller
)

$ErrorActionPreference = 'Stop'
$root = Split-Path -Parent (Split-Path -Parent $PSScriptRoot)
if (-not $BuildDir) { $BuildDir = Join-Path $root 'out/win-x64-release/app/Release' }
if (-not $OutDir) { $OutDir = Join-Path $root 'dist' }
$BuildDir = (Resolve-Path $BuildDir).Path
$tool = Join-Path $BuildDir 'veyra_release_tool.exe'
$launcher = Join-Path $BuildDir 'veyra_launcher.exe'
foreach ($f in @($tool, $launcher, (Join-Path $BuildDir 'veyra.exe'), (Join-Path $BuildDir 'veyra.dll'),
    (Join-Path $BuildDir 'veyra-vpn.exe'))) {
  if (-not (Test-Path $f)) { throw "Missing $f - build Veyra first (tools/build.ps1)." }
}

function Invoke-Tool([string[]] $ToolArgs) {
  $out = & $tool @ToolArgs
  if ($LASTEXITCODE -ne 0) { throw "veyra_release_tool $($ToolArgs[0]) failed: $out" }
  return $out
}

# --- Build information --------------------------------------------------------
$info = @{}
foreach ($line in (Invoke-Tool @('build-info'))) {
  $k, $v = $line -split '=', 2
  $info[$k] = $v
}
$version = $info['version']
if ($VersionOverride -or $TestCrash) {
  if ($info['test_hooks'] -ne '1') { throw '-VersionOverride/-TestCrash need a build with VEYRA_UPDATE_TEST_HOOKS (dev/debug presets).' }
  if ($VersionOverride) { $version = $VersionOverride }
}
if ($version -notmatch '^(0|[1-9]\d{0,4})\.(0|[1-9]\d{0,4})\.(0|[1-9]\d{0,4})$') { throw "Bad version '$version'" }
if ($info['test_hooks'] -eq '1' -and -not ($VersionOverride -or $TestCrash)) {
  Write-Warning 'This build has update TEST HOOKS (dev/debug preset). Never publish it: use the win-x64-release preset.'
}
$cefLine = Select-String -Path (Join-Path $root 'cmake/cef_version.cmake') -Pattern 'set\(VEYRA_CEF_VERSION "([^"]+)"\)'
$cef = $cefLine.Matches[0].Groups[1].Value
$chromium = ($cef -split 'chromium-')[1]

# --- Stage the version folder -------------------------------------------------
$stageRoot = Join-Path $OutDir 'stage'
$stage = Join-Path $stageRoot $version
if (Test-Path $stage) { Remove-Item -Recurse -Force $stage }
New-Item -ItemType Directory -Force $stage | Out-Null
# Build-only files never ship; the launcher goes to the install root, not into the version folder.
# veyra_brand_paks.exe rewrites the locale packs at build time (tools/brand_paks.cc); nothing runs it after that
# (PERF-032: it shipped in every package up to 0.3.4, 0.35 MB).
$exclude = @('*.pdb', '*.lib', '*.exp', '*.ilk', '*.log', 'veyra_set_icon.exe', 'veyra_launcher.exe',
<<<<<<< HEAD
  'veyra_release_tool.exe', 'veyra_brand_paks.exe', 'veyra-version-override', 'veyra-test-crash-at-start')
=======
  'veyra_release_tool.exe', 'veyra-version-override', 'veyra-test-crash-at-start',
  'veyra-vpn-testpeer.exe')  # Test-only WireGuard peer (VEYRA_TEST_HOOKS builds; docs/bridge/vpn_engine.md).
>>>>>>> vpn-ui
Get-ChildItem -Path $BuildDir -Force | Where-Object {
  $name = $_.Name
  -not ($exclude | Where-Object { $name -like $_ })
} | ForEach-Object { Copy-Item -Recurse -Force $_.FullName $stage }
# License notices travel with the binaries (Monocypher BSD-2-Clause, miniz MIT, ...; LIC-001).
Copy-Item (Join-Path $root 'THIRD_PARTY_NOTICES.md') $stage
if ($VersionOverride) { [IO.File]::WriteAllText((Join-Path $stage 'veyra-version-override'), $version) }
if ($TestCrash) { [IO.File]::WriteAllText((Join-Path $stage 'veyra-test-crash-at-start'), 'test') }

# --- Release notes (UPD-007) --------------------------------------------------
$notes = Join-Path $stageRoot "notes-$version.txt"
$text = "Veyra $version`nCEF $cef`nChromium $chromium`n"
if ($NotesFile) { $text += "`n" + [IO.File]::ReadAllText((Resolve-Path $NotesFile).Path) }
[IO.File]::WriteAllText($notes, $text)

# --- Package, manifest, installer --------------------------------------------
$feed = Join-Path $OutDir 'feed/windows-x64'
New-Item -ItemType Directory -Force $feed | Out-Null
$zip = Join-Path $feed "veyra-$version-windows-x64.zip"
if (Test-Path $zip) { Remove-Item -Force $zip }
Invoke-Tool @('package', "--dir=$stage", "--out=$zip") | Write-Host
$manifest = Join-Path $feed "$Channel.json"
$margs = @('manifest', "--secret=$SecretKey", "--package=$zip", "--version=$version", "--channel=$Channel",
  '--platform=windows-x64', "--cef=$cef", "--chromium=$chromium", "--notes-file=$notes", "--out=$manifest")
if ($Critical) { $margs += '--critical' }
Invoke-Tool $margs | Write-Host
$vargs = @('verify', "--manifest=$manifest", "--package=$zip", "--channel=$Channel")
if ($PublicKey) { $vargs += "--public=$PublicKey" }
if ($PublicKey -or [int]$info['embedded_keys'] -gt 0) {
  Invoke-Tool $vargs | Write-Host
} else {
  Write-Warning 'The build embeds the placeholder key: installed copies of it cannot verify this package.'
}
if (-not $NoInstaller) {
  $setup = Join-Path $OutDir "veyra-setup-$version.exe"
  Invoke-Tool @('make-installer', "--launcher=$launcher", "--package=$zip", "--secret=$SecretKey",
    "--version=$version", "--out=$setup") | Write-Host
}
Remove-Item -Recurse -Force $stage
Write-Host "Packaged Veyra $version ($Channel) into $OutDir"
