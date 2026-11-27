<#
.SYNOPSIS
  One command for the owner: build, sign, publish and check a Veyra release for Windows AND macOS
  (UPD-003, UPD-005, UPD-009; docs/RELEASE.md).
.DESCRIPTION
  Windows: tools/release/release.ps1 (build, checks, self-test, package, sign with the owner's key).
  macOS (at the same time, over ssh): tools/release/mac_release.sh on the Mac builds the committed sources of this
  checkout (a git bundle of HEAD) with the mac-arm64-release preset in ~/veyra-release, runs the unit tests,
  packages Veyra.app and refreshes the .dmg on the Mac's Desktop. The package comes back to dist\feed\macos-arm64\
  and is signed HERE (the key never leaves this PC); the Mac's release binary is checked for test code.
  Then tools/release/publish.ps1 copies dist\feed (both platforms; packages first, manifests last) to the mini PC
  and the feed is checked. Installed copies on both computers then offer "Restart to update".
  The version comes from CMakeLists.txt; the release notes from tools/release/notes/<version>.txt.

  -SkipMac      Windows only (also offered when the Mac cannot be reached or its part fails).
  -SkipWindows  macOS only (the Windows release tool of an earlier build signs; see -ToolDir).
  -DryRun       Everything but the real signing and publishing: signs with a throwaway key made in a temporary
                folder (D:\VeyraKeys is never read), writes the .dmg into dist\ instead of the Mac's Desktop and
                uploads nothing. Use it to try the flow; never publish its output.
.EXAMPLE
  & "C:\Users\HDtog\Desktop\Veyra Browser\tools\release\ship.ps1"
  & "...\ship.ps1" -Channel dev
  & "...\ship.ps1" -SkipMac
  & "...\ship.ps1" -DryRun -SkipWindows -ToolDir E:\veyra_wt\<name>\app\Release
#>
param(
  [ValidateSet('stable', 'dev')] [string] $Channel = 'stable',
  [string] $SecretKey = 'D:\VeyraKeys\update-signing.key',
  [string] $CefRoot = 'E:\cef\code\chromium\src\cef\binary_distrib\cef_binary_158.0.3+g8c29be2+chromium-158.0.8127.18_windows64',
  [string] $Target = 'root@192.168.100.98:/mnt/data/veyra-feed',
  [string] $FeedUrl = 'http://100.74.232.97:8787/',
  [string] $Mac = 'thelostengineer@100.111.185.32',
  [string] $ToolDir = '',
  [switch] $Critical,
  [switch] $SkipMac,
  [switch] $SkipWindows,
  [switch] $DryRun
)
$ErrorActionPreference = 'Stop'
$root = Split-Path -Parent (Split-Path -Parent $PSScriptRoot)
if (-not $ToolDir) { $ToolDir = Join-Path $root 'out/win-x64-release/app/Release' }
if ($SkipMac -and $SkipWindows) { throw 'Nothing to ship: -SkipMac and -SkipWindows.' }

function Ask([string] $question) {
  $answer = Read-Host "$question (y/n)"
  return $answer -match '^(y|yes|j|ja)$'
}

$line = Select-String -Path (Join-Path $root 'CMakeLists.txt') -Pattern 'project\(veyra VERSION (\d+\.\d+\.\d+)' | Select-Object -First 1
if (-not $line) { throw 'Version not found in CMakeLists.txt' }
$version = $line.Matches[0].Groups[1].Value
$notes = Join-Path $root "tools/release/notes/$version.txt"
if (-not (Test-Path $notes)) { throw "Release notes missing: $notes (write them before shipping $version)" }
if (-not $DryRun -and -not (Test-Path $SecretKey)) { throw "Signing key not found: $SecretKey (pass -SecretKey <path>)" }
if (-not $SkipWindows -and (Get-Process veyra -ErrorAction SilentlyContinue | Where-Object { $_.Path -like "$root\out\win-x64-release\*" })) {
  throw 'Close Veyra first (the release build replaces its files).'
}
$cefLine = Select-String -Path (Join-Path $root 'cmake/cef_version.cmake') -Pattern 'set\(VEYRA_CEF_VERSION "([^"]+)"\)'
$cef = $cefLine.Matches[0].Groups[1].Value
$chromium = ($cef -split 'chromium-')[1]

Write-Host "== Shipping Veyra $version ($Channel)$(if ($DryRun) { ' - DRY RUN: throwaway key, nothing published' })" -ForegroundColor Cyan
$out = Join-Path $root 'dist'
if (Test-Path $out) { Remove-Item $out -Recurse -Force }
New-Item -ItemType Directory -Force $out | Out-Null
$work = Join-Path ([IO.Path]::GetTempPath()) ("veyra-ship-" + [guid]::NewGuid().ToString('N'))
New-Item -ItemType Directory $work | Out-Null
$publicKey = ''
if ($DryRun) {
  # A throwaway key outside the checkout; the real key is not read at all.
  $tool = Join-Path $ToolDir 'veyra_release_tool.exe'
  if (-not (Test-Path $tool)) { throw "Dry run needs a built release tool: $tool (pass -ToolDir)" }
  $SecretKey = Join-Path $work 'dry-run.key'
  $publicKey = Join-Path $work 'dry-run.pub'
  & $tool keygen "--secret=$SecretKey" "--public=$publicKey" | Out-Null
  if ($LASTEXITCODE) { throw 'Cannot make the throwaway key' }
}

# --- macOS: start the Mac build now; it runs while Windows builds -------------------------------------------------
$macJob = $null
$macLog = Join-Path $out 'mac-release.log'
$macOut = "/tmp/veyra-release-$version"
if (-not $SkipMac) {
  & ssh -o BatchMode=yes -o ConnectTimeout=10 $Mac true
  if ($LASTEXITCODE) {
    Write-Host "The Mac ($Mac) cannot be reached over ssh." -ForegroundColor Yellow
    if (-not (Ask 'Continue with Windows only?')) { throw 'Stopped: the Mac is not reachable.' }
    $SkipMac = $true
  }
}
if (-not $SkipMac) {
  $dirty = & git -C $root status --porcelain --untracked-files=no
  if ($dirty) { throw "Commit your changes first: the Mac builds the committed sources.`n$($dirty -join "`n")" }
  $commit = (& git -C $root rev-parse HEAD).Trim()
  $bundle = Join-Path $work 'veyra-release.bundle'
  & git -C $root bundle create -q $bundle HEAD
  if ($LASTEXITCODE) { throw 'git bundle failed' }
  & scp -q $bundle "${Mac}:/tmp/veyra-release.bundle"
  if ($LASTEXITCODE) { throw 'Copying the sources to the Mac failed' }
  & scp -q (Join-Path $PSScriptRoot 'mac_release.sh') "${Mac}:/tmp/veyra-mac-release.sh"
  if ($LASTEXITCODE) { throw 'Copying mac_release.sh to the Mac failed' }
  $dmgDir = if ($DryRun) { $macOut + '-dmg' } else { '$HOME/Desktop' }
  $remote = "bash /tmp/veyra-mac-release.sh --bundle=/tmp/veyra-release.bundle --commit=$commit --version=$version --out=$macOut --dmg-dir=$dmgDir"
  Write-Host "== Mac build started (log: $macLog)" -ForegroundColor Cyan
  $macJob = Start-Job -ArgumentList $Mac, $remote, $macLog -ScriptBlock {
    param($mac, $remote, $log)
    & ssh -o BatchMode=yes $mac $remote *> $log
    return $LASTEXITCODE
  }
}

# --- Windows ---------------------------------------------------------------------------------------------------
$windowsOk = $false
if (-not $SkipWindows) {
  $releaseArgs = @{ SecretKey = $SecretKey; Channel = $Channel; NotesFile = $notes; CefRoot = $CefRoot; OutDir = $out }
  if ($Critical) { $releaseArgs.Critical = $true }
  if ($publicKey) { $releaseArgs.PublicKey = $publicKey }  # Dry run: verify against the throwaway key.
  try {
    & (Join-Path $PSScriptRoot 'release.ps1') @releaseArgs
    $windowsOk = $?
  } catch {
    Write-Host "Windows release failed: $_" -ForegroundColor Red
  }
  if (-not $windowsOk) {
    if ($macJob) { Stop-Job $macJob; Remove-Job $macJob -Force }
    throw 'Windows release failed; nothing was published.'
  }
}
$tool = Join-Path $ToolDir 'veyra_release_tool.exe'
if (-not (Test-Path $tool)) { throw "Release tool not found: $tool" }

# --- macOS: fetch, check, sign -----------------------------------------------------------------------------------
$macOk = $false
if ($macJob) {
  Write-Host "== Waiting for the Mac build" -ForegroundColor Cyan
  $code = Receive-Job (Wait-Job $macJob)
  Remove-Job $macJob -Force
  $log = if (Test-Path $macLog) { Get-Content $macLog } else { @() }
  $package = ($log | Where-Object { $_ -like 'PACKAGE=*' } | Select-Object -Last 1) -replace '^PACKAGE=', ''
  $binary = ($log | Where-Object { $_ -like 'BINARY=*' } | Select-Object -Last 1) -replace '^BINARY=', ''
  $dmg = ($log | Where-Object { $_ -like 'DMG=*' } | Select-Object -Last 1) -replace '^DMG=', ''
  try {
    if ($code -ne 0 -or -not $package) { throw "the Mac build failed (exit $code); last lines:`n$(($log | Select-Object -Last 15) -join "`n")" }
    $feedMac = Join-Path $out 'feed/macos-arm64'
    New-Item -ItemType Directory -Force $feedMac | Out-Null
    $zip = Join-Path $feedMac ([IO.Path]::GetFileName($package))
    & scp -q "${Mac}:$package" $zip
    if ($LASTEXITCODE) { throw 'copying the Mac package failed' }
    # No test code in the Mac release binary (the same check as for veyra.dll).
    $check = Join-Path $work 'mac-check/Veyra.app/Contents/MacOS'
    New-Item -ItemType Directory -Force $check | Out-Null
    & scp -q "${Mac}:$binary" (Join-Path $check 'Veyra')
    if ($LASTEXITCODE) { throw 'copying the Mac binary for the test-code check failed' }
    & powershell -NoProfile -ExecutionPolicy Bypass -File (Join-Path $root 'tests/security/check_test_code.ps1') -BinDir (Join-Path $work 'mac-check') -TestHooks Off
    if ($LASTEXITCODE) { throw 'the Mac release build contains test code (check_test_code.ps1)' }
    $macNotes = Join-Path $work "notes-mac-$version.txt"
    [IO.File]::WriteAllText($macNotes, "Veyra $version`nCEF $cef`nChromium $chromium`n`n" + [IO.File]::ReadAllText($notes))
    $manifest = Join-Path $feedMac "$Channel.json"
    $margs = @('manifest', "--secret=$SecretKey", "--package=$zip", "--version=$version", "--channel=$Channel",
      '--platform=macos-arm64', "--cef=$cef", "--chromium=$chromium", "--notes-file=$macNotes", "--out=$manifest")
    if ($Critical) { $margs += '--critical' }
    & $tool @margs
    if ($LASTEXITCODE) { throw 'signing the Mac manifest failed' }
    $vargs = @('verify', "--manifest=$manifest", "--package=$zip", "--channel=$Channel", '--platform=macos-arm64')
    if ($publicKey) { $vargs += "--public=$publicKey" }
    & $tool @vargs
    if ($LASTEXITCODE) { throw 'the Mac manifest does not verify' }
    $macOk = $true
  } catch {
    Write-Host "Mac part failed: $_" -ForegroundColor Red
    Remove-Item -Recurse -Force (Join-Path $out 'feed/macos-arm64') -ErrorAction SilentlyContinue
    if ($SkipWindows) { throw 'Mac release failed; nothing was published.' }
    if (-not (Ask 'Publish Windows only?')) { throw 'Stopped: nothing was published.' }
  }
}

# --- Publish -------------------------------------------------------------------------------------------------------
$platforms = @(Get-ChildItem (Join-Path $out 'feed') -Directory -ErrorAction SilentlyContinue | ForEach-Object Name)
if ($DryRun) {
  Write-Host "== Dry run: would publish to $Target" -ForegroundColor Cyan
  Get-ChildItem (Join-Path $out 'feed') -Recurse -File | ForEach-Object { Write-Host "   $($_.FullName.Substring($out.Length + 1)) ($($_.Length) bytes)" }
  Remove-Item -Recurse -Force $work -ErrorAction SilentlyContinue
  Write-Host "Dry run done (signed with a throwaway key: never publish dist\). Platforms: $($platforms -join ', ')" -ForegroundColor Green
  if ($macOk) { Write-Host "Mac disk image of the dry run: ${Mac}:$dmg" }
  return
}
Remove-Item -Recurse -Force $work -ErrorAction SilentlyContinue
Write-Host "== Publishing to the mini PC ($($platforms -join ', '))" -ForegroundColor Cyan
& (Join-Path $PSScriptRoot 'publish.ps1') -FeedDir (Join-Path $out 'feed') -Target $Target -BuildDir $ToolDir
if (-not $?) { throw 'Publishing failed.' }

Write-Host "== Checking the update server" -ForegroundColor Cyan
foreach ($platform in $platforms) {
  $manifestUrl = $FeedUrl.TrimEnd('/') + "/$platform/$Channel.json"
  $served = (Invoke-WebRequest -UseBasicParsing -TimeoutSec 15 $manifestUrl).Content
  if ($served -notmatch [regex]::Escape("`"$version`"")) { throw "The update server does not serve $version yet ($manifestUrl)." }
}

$installer = Get-ChildItem $out -Filter 'veyra-setup-*.exe' -Recurse | Select-Object -First 1
Write-Host ""
Write-Host "Done: Veyra $version is on the update server ($($platforms -join ', ')). Installed copies will offer 'Restart to update'." -ForegroundColor Green
if ($installer) { Write-Host "Windows installer (first install or another PC): $($installer.FullName)" }
if ($macOk) { Write-Host "Mac disk image (first install or another Mac): $dmg on the Mac" }
