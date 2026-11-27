<#
.SYNOPSIS
  Extension action popups end to end, offline. Covers: EXT-001 (unpacked MV3 extension loads), EXT-003 (popup from
  the sidebar button), EXT-009 (popup sized to its content and placed next to its button).

.DESCRIPTION
  Starts veyra.exe once on a fresh, isolated profile with the fixture extension tests/fixtures/extensions/popup_size
  loaded unpacked (--load-extension, Chromium's developer-mode path) and --veyra-extpopup-test=<screenshot dir>
  (app/core/extension_popup_selftest.cc). For the light and the dark theme the test clicks the fixture's sidebar
  button through the page and checks that the popup window matches the page's preferred size (within 3 px, no
  scrollbars), follows the content when it grows, floats right of the sidebar top-aligned with the button, on screen,
  with the rounded/shadowed/bordered frame and the theme background, focused and opaque after its fade-in; then that
  Esc, its button (click while open, and a press that takes the focus followed by the click), and a click outside
  close it. Then, with the second fixture tests/fixtures/extensions/popup_plain (a light-only popup with no page
  background and no color-scheme, like Google Translate's): its popup must render on white (a pixel of the window as
  Windows composes it, read with PrintWindow so windows on top do not matter; a DevTools capture shows the page itself
  is not darkened; its body background stays transparent as authored), in the light theme and in the dark theme with
  every finish; the same page opened as a tab and a web page without a background must be white too, a page with a
  dark color-scheme and Veyra's own page follow the theme.
  Screenshots of the screen around the popup (button + popup, light and dark, before and after it grew) are
  converted to PNG in -ScreenshotDir. "EXTPOPUPTEST RESULT PASS" and exit code 0 mean pass.

  The popup windows appear on screen briefly (they must: the test checks what DWM shows). No input is sent to the
  desktop; the run only touches its own windows.

.EXAMPLE
  ./tests/extensions/extension_popup_e2e.ps1 -ExePath out\win-x64-dev\app\Release\veyra.exe
#>
[CmdletBinding()]
param(
  [string] $ExePath = '',
  [string] $ScreenshotDir = '',
  [int] $TimeoutSec = 150,
  # Diagnostics, e.g. --v=1 (verbose popup log).
  [string[]] $ExtraArgs = @(),
  # Run without --disable-backgrounding-occluded-windows (as users run Veyra); needs the test windows uncovered.
  [switch] $RealOcclusion,
  [switch] $KeepProfile
)

$ErrorActionPreference = 'Stop'
Import-Module (Join-Path $PSScriptRoot '..\security\VeyraTestCommon.psm1') -Force

$exe = Resolve-VeyraExe $ExePath
$fixture = (Resolve-Path -LiteralPath (Join-Path $PSScriptRoot '..\fixtures\extensions\popup_size')).ProviderPath
$plainFixture = (Resolve-Path -LiteralPath (Join-Path $PSScriptRoot '..\fixtures\extensions\popup_plain')).ProviderPath
$profileRoot = New-VeyraTempDir -Prefix 'extpopup'
if (-not $ScreenshotDir) { $ScreenshotDir = Join-Path $profileRoot 'screenshots' }
New-Item -ItemType Directory -Path $ScreenshotDir -Force | Out-Null
$ScreenshotDir = (Resolve-Path -LiteralPath $ScreenshotDir).ProviderPath
Write-Host "Profile: $profileRoot"

# A window covered by another app (the user keeps working while the test runs) is "hidden" for Chromium: its
# pages get no frames, so a popup page would not report its size. Same switch as tabs_e2e.ps1.
$launchArgs = @("--load-extension=$fixture,$plainFixture", "--veyra-extpopup-test=$ScreenshotDir")
if (-not $RealOcclusion) { $launchArgs += '--disable-backgrounding-occluded-windows' }
$launch = Start-VeyraIsolated -ExePath $exe -ProfileRoot $profileRoot -ExtraArgs ($launchArgs + $ExtraArgs)
Assert-VeyraProfileIsolated -Launch $launch -ProfileRoot $profileRoot
$timedOut = -not $launch.Process.WaitForExit($TimeoutSec * 1000)
if ($timedOut) {
  Write-Warning "Timed out after $TimeoutSec s; stopping the launched browser"
  [void](Stop-VeyraIsolated -Launch $launch)
} else {
  Start-Sleep -Milliseconds 500
  [void](Stop-VeyraTrackedProcesses -Launch $launch)
}
$exitCode = if ($timedOut) { -1 } else { $launch.Process.ExitCode }

$log = Join-Path $profileRoot 'veyra_debug.log'
$lines = @()
if (Test-Path -LiteralPath $log) {
  $lines = @(Get-Content -LiteralPath $log | Where-Object { $_ -match 'EXTPOPUPTEST |VEYRA_POPUP_TEST ' } |
      ForEach-Object { if ($_ -match 'EXTPOPUPTEST ') { $_.Substring($_.IndexOf('EXTPOPUPTEST ')) } else { $_.Substring($_.IndexOf('VEYRA_POPUP_TEST ')) } })
}
$lines | ForEach-Object { Write-Host "  $_" }

# Screenshots: BMP from the test, PNG for people.
Add-Type -AssemblyName System.Drawing
$pngs = @()
foreach ($bmp in @(Get-ChildItem -LiteralPath $ScreenshotDir -Filter 'extpopup-*.bmp' -ErrorAction SilentlyContinue)) {
  $png = [IO.Path]::ChangeExtension($bmp.FullName, '.png')
  $image = [System.Drawing.Image]::FromFile($bmp.FullName)
  try { $image.Save($png, [System.Drawing.Imaging.ImageFormat]::Png) } finally { $image.Dispose() }
  Remove-Item -LiteralPath $bmp.FullName
  $pngs += $png
}
$pngs | ForEach-Object { Write-Host "Screenshot: $_" }

$ok = (-not $timedOut) -and $exitCode -eq 0 -and [bool]($lines | Where-Object { $_ -eq 'EXTPOPUPTEST RESULT PASS' })
if (-not $KeepProfile) {
  # Keep the screenshots when they live in the profile.
  if ($ScreenshotDir.StartsWith($profileRoot)) { Write-Host "(profile kept for its screenshots)" } else { [void](Remove-VeyraTempDir $profileRoot) }
}
Write-Host ("Extension popup end-to-end check: " + $(if ($ok) { 'PASS' } else { 'FAIL' }) + " (exit code $exitCode)")
exit $(if ($ok) { 0 } else { 1 })
