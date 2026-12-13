<#
.SYNOPSIS
  Risky downloads end to end (DL-010, security audit 2026-12-12 S7), fully offline.

.DESCRIPTION
  Starts veyra.exe on a fresh, isolated profile with the test-only CDP port and a run-own download folder
  (--veyra-download-dir) and runs dlrisk_cdp.mjs, which serves the pages and files from 127.0.0.1 and starts
  downloads either by a click (DevTools input into the tab) or by the page's script alone. No OS input.
  -Phase probe only reports facts (saved? Mark-of-the-Web? list state) for every file type; -Phase e2e checks
  (click-started installer saved with Mark-of-the-Web, script-started program held, .library-ms held, Keep,
  Discard leaves nothing, the multiple-downloads prompt). -Phase eicar: the EICAR test file shows as blocked by
  the antivirus; give it a -DownloadDir Defender scans (on the owner's PC not %TEMP%, e.g. E:\veyra_wt\dlrisk_av).

.EXAMPLE
  ./tests/downloads/dlrisk_e2e.ps1 -ExePath E:\veyra_wt\dlrisk\app\Release\veyra.exe
  ./tests/downloads/dlrisk_e2e.ps1 -ExePath E:\veyra_wt\dlrisk\app\Release\veyra.exe -Phase eicar -DownloadDir E:\veyra_wt\dlrisk_av
#>
[CmdletBinding()]
param(
  [string] $ExePath = '',
  [string] $Phase = 'e2e',
  [int] $Port = 9371,
  [string[]] $ExtraArgs = @(),
  # Download folder (default: inside the run folder under %TEMP%). E.g. a folder on E: to see whether the anti-virus
  # scans there (some setups exclude %TEMP%).
  [string] $DownloadDir = '',
  [switch] $KeepProfile
)

$ErrorActionPreference = 'Stop'
Import-Module (Join-Path $PSScriptRoot '..\security\VeyraTestCommon.psm1') -Force

$exe = Resolve-VeyraExe $ExePath
$major = [int]((& node --version).TrimStart('v').Split('.')[0])
$nodeArgs = @()
if ($major -lt 22) { $nodeArgs += '--experimental-websocket' }
$root = New-VeyraTempDir -Prefix 'dlrisk'
$profileRoot = Join-Path $root 'profile'
$downloads = if ($DownloadDir) { $DownloadDir } else { Join-Path $root 'downloads' }
New-Item -ItemType Directory -Path $profileRoot, $downloads -Force | Out-Null
Write-Host "Run folder: $root"
$extra = @("--veyra-test-remote-debugging-port=$Port", "--veyra-download-dir=$downloads",
  '--disable-features=CalculateNativeWinOcclusion') + $ExtraArgs
$launch = Start-VeyraIsolated -ExePath $exe -ProfileRoot $profileRoot -ExtraArgs $extra
$code = 1
try {
  Assert-VeyraProfileIsolated -Launch $launch -ProfileRoot $profileRoot
  & node @nodeArgs --no-warnings (Join-Path $PSScriptRoot 'dlrisk_cdp.mjs') $Port win $Phase $downloads
  $code = $LASTEXITCODE
} finally {
  # e2e and heldquit end with app.quit: let Veyra finish quitting on its own first.
  if ($Phase -in @('e2e', 'heldquit')) { [void]$launch.Process.WaitForExit(20000) }
  $stopped = Stop-VeyraIsolated -Launch $launch
  if ($Phase -in @('e2e', 'heldquit')) {
    # A download still held at the quit is cancelled: Chromium deletes its temporary file.
    Start-Sleep -Milliseconds 500
    $left = @(Get-ChildItem -LiteralPath $downloads -Filter *.tmp -ErrorAction SilentlyContinue)
    if ($left.Count -eq 0) { Write-Host "PASS  held-at-quit: no temporary file left after the quit ($stopped)" }
    else { Write-Host "FAIL  held-at-quit: temporary file left after the quit: $($left.Name -join ', ') ($stopped)"; $code = 1 }
  }
  if (-not $KeepProfile) { [void](Remove-VeyraTempDir $root) }
}
Write-Host ("Risky downloads ({0}): {1}" -f $Phase, $(if ($code -eq 0) { 'PASS' } else { 'FAIL' }))
exit $code
