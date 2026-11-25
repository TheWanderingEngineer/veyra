<#
.SYNOPSIS
  One command for the owner: build, sign, publish and check a Veyra release (UPD-005, UPD-009; docs/RELEASE.md).
.DESCRIPTION
  Wraps tools/release/release.ps1 (build, checks, self-test, package, sign with the owner's key) and
  tools/release/publish.ps1 (copy to the mini PC update feed), then checks that the feed serves the new manifest.
  The version comes from CMakeLists.txt; the release notes from tools/release/notes/<version>.txt (written before
  each release). The signing key never leaves this PC.
.EXAMPLE
  & "C:\Users\HDtog\Desktop\Veyra Browser\tools\release\ship.ps1"
  & "...\ship.ps1" -Channel dev
#>
param(
  [ValidateSet('stable', 'dev')] [string] $Channel = 'stable',
  [string] $SecretKey = 'D:\VeyraKeys\update-signing.key',
  [string] $CefRoot = 'E:\cef\code\chromium\src\cef\binary_distrib\cef_binary_158.0.3+g8c29be2+chromium-158.0.8127.18_windows64',
  [string] $Target = 'root@192.168.100.98:/mnt/data/veyra-feed',
  [string] $FeedUrl = 'http://100.74.232.97:8787/',
  [switch] $Critical
)
$ErrorActionPreference = 'Stop'
$root = Split-Path -Parent (Split-Path -Parent $PSScriptRoot)

$line = Select-String -Path (Join-Path $root 'CMakeLists.txt') -Pattern 'project\(veyra VERSION (\d+\.\d+\.\d+)' | Select-Object -First 1
if (-not $line) { throw 'Version not found in CMakeLists.txt' }
$version = $line.Matches[0].Groups[1].Value
$notes = Join-Path $root "tools/release/notes/$version.txt"
if (-not (Test-Path $notes)) { throw "Release notes missing: $notes (write them before shipping $version)" }
if (-not (Test-Path $SecretKey)) { throw "Signing key not found: $SecretKey (pass -SecretKey <path>)" }
if (Get-Process veyra -ErrorAction SilentlyContinue | Where-Object { $_.Path -like "$root\out\win-x64-release\*" }) {
  throw 'Close Veyra first (the release build replaces its files).'
}

Write-Host "== Shipping Veyra $version ($Channel)" -ForegroundColor Cyan
$out = Join-Path $root 'dist'
if (Test-Path $out) { Remove-Item $out -Recurse -Force }

$releaseArgs = @{ SecretKey = $SecretKey; Channel = $Channel; NotesFile = $notes; CefRoot = $CefRoot; OutDir = $out }
if ($Critical) { $releaseArgs.Critical = $true }
& (Join-Path $PSScriptRoot 'release.ps1') @releaseArgs
if (-not $?) { throw 'Release failed; nothing was published.' }

Write-Host "== Publishing to the mini PC" -ForegroundColor Cyan
& (Join-Path $PSScriptRoot 'publish.ps1') -FeedDir (Join-Path $out 'feed') -Target $Target
if (-not $?) { throw 'Publishing failed.' }

Write-Host "== Checking the update server" -ForegroundColor Cyan
$manifestUrl = $FeedUrl.TrimEnd('/') + "/windows-x64/$Channel.json"
$served = (Invoke-WebRequest -UseBasicParsing -TimeoutSec 15 $manifestUrl).Content
if ($served -notmatch [regex]::Escape("`"$version`"")) { throw "The update server does not serve $version yet ($manifestUrl)." }

$installer = Get-ChildItem $out -Filter 'veyra-setup-*.exe' -Recurse | Select-Object -First 1
Write-Host ""
Write-Host "Done: Veyra $version is on the update server. Installed copies will offer 'Restart to update'." -ForegroundColor Green
if ($installer) { Write-Host "Installer (first install or another PC): $($installer.FullName)" }
