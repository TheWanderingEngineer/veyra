<#
.SYNOPSIS
  Plain link clicks end to end, fully offline (TAB-015): by default a link opens in a new tab right after the current
  one and Veyra switches to it; "Open in the same tab" and "New tab only for other sites"; Ctrl/middle clicks,
  target=_blank, fragments, forms, script navigations, SPA links, javascript: links, Back unchanged; download and
  204 links leave no empty tab.

.DESCRIPTION
  Runs veyra.exe --veyra-linkopen-test --veyra-test-fixtures --veyra-download-dir=<temp> on a fresh, isolated profile
  (app/core/linkopen_selftest.cc). Pages come from the built-in loopback fixture server (/link/*); clicks and keys
  are DevTools Input events into the tab (not OS input). The test writes "LINKTEST ... PASS|FAIL" lines and
  "LINKTEST RESULT PASS|FAIL" to the debug log and exits with code 0 only on pass. The script also checks that the
  download link's file arrived in the download folder. Needs a test build (win-x64-dev).

.EXAMPLE
  ./tests/tabs/linkopen_e2e.ps1 -ExePath E:\veyra_wt\linktab\app\Release\veyra.exe
#>
[CmdletBinding()]
param(
  [string] $ExePath = '',
  [int] $TimeoutSec = 150,
  [switch] $AlloyTabs,
  [switch] $KeepProfile
)

$ErrorActionPreference = 'Stop'
Import-Module (Join-Path $PSScriptRoot '..\security\VeyraTestCommon.psm1') -Force

$exe = Resolve-VeyraExe $ExePath
$profileRoot = New-VeyraTempDir -Prefix 'linkopen'
$downloads = Join-Path $profileRoot 'downloads'
New-Item -ItemType Directory -Path $downloads -Force | Out-Null
Write-Host "Profile: $profileRoot"

$extra = @('--veyra-linkopen-test', '--veyra-test-fixtures', "--veyra-download-dir=$downloads",
  '--disable-backgrounding-occluded-windows')
if ($AlloyTabs) { $extra += '--veyra-alloy-tabs' }
$launch = Start-VeyraIsolated -ExePath $exe -ProfileRoot $profileRoot -ExtraArgs $extra
Assert-VeyraProfileIsolated -Launch $launch -ProfileRoot $profileRoot
$timedOut = -not $launch.Process.WaitForExit($TimeoutSec * 1000)
if ($timedOut) {
  Write-Warning "Timed out after $TimeoutSec s; stopping the launched browser"
  [void](Stop-VeyraIsolated -Launch $launch)
}
$exitCode = if ($timedOut) { -1 } else { $launch.Process.ExitCode }
$log = Join-Path $profileRoot 'veyra_debug.log'
$lines = @()
if (Test-Path -LiteralPath $log) {
  $lines = @(Get-Content -LiteralPath $log | Where-Object { $_ -match 'LINKTEST ' } |
      ForEach-Object { $_.Substring($_.IndexOf('LINKTEST ')) })
}
$lines | ForEach-Object { Write-Host "  $_" }
$ok = (-not $timedOut) -and $exitCode -eq 0 -and [bool]($lines | Where-Object { $_ -eq 'LINKTEST RESULT PASS' })

$file = Join-Path $downloads 'veyra-link-test.txt'
$downloaded = (Test-Path -LiteralPath $file) -and ((Get-Content -LiteralPath $file -Raw) -match 'Veyra link test download')
Write-Host ("  download-link-file-saved " + $(if ($downloaded) { 'PASS' } else { 'FAIL' }))
if (-not $downloaded) { $ok = $false }

if (-not $KeepProfile) { [void](Remove-VeyraTempDir $profileRoot) }
Write-Host ("Link click end-to-end check: {0} (exit code {1})" -f $(if ($ok) { 'PASS' } else { 'FAIL' }), $exitCode)
exit $(if ($ok) { 0 } else { 1 })
