<#
.SYNOPSIS
  Shields end-to-end check in a real tab, fully offline. Covers: SHLD-001 (network blocking, redirect resources,
  cosmetic filtering), SHLD-004 (per-tab counter), SHLD-005 (Standard: first-party requests not blocked),
  SHLD-011 (custom blocklist), PRIV-012 (tracking parameters stripped), PRIV-013 (Sec-GPC header, also on a
  cross-origin fetch without a CORS preflight, and navigator.globalPrivacyControl).

.DESCRIPTION
  Runs veyra.exe --veyra-shields-test with a fresh isolated profile. The shields feature
  (app/features/shields/shields_feature.cc) compiles the bundled lists plus four test rules, adds a test host to
  the custom blocklist (memory only), opens http://site.shields.test/?utm_source=veyra&keep=1&fbclid=abc, whose
  documents are served by the request handler itself (no DNS, no network), and checks what the page reports in
  its title plus the tab's blocked counter. Result: "SHIELDSTEST RESULT PASS|FAIL" in the debug log; the browser
  quits by itself. Add -Private to run the test page in a private window.

.EXAMPLE
  ./tests/shields/shields_e2e.ps1 -ExePath out\win-x64-dev\app\Release\veyra.exe
#>
[CmdletBinding()]
param(
  [string] $ExePath = '',
  [string] $WorkDir = '',
  [int] $TimeoutSec = 120,
  [switch] $Private,
  [switch] $KeepProfile
)

$ErrorActionPreference = 'Stop'
Import-Module (Join-Path $PSScriptRoot '..\security\VeyraTestCommon.psm1') -Force

$exe = Resolve-VeyraExe $ExePath
if ($WorkDir) {
  $profileRoot = Join-Path $WorkDir ('shields-test-' + [guid]::NewGuid().ToString('N').Substring(0, 8))
  New-Item -ItemType Directory -Path $profileRoot -Force | Out-Null
} else {
  $profileRoot = New-VeyraTempDir -Prefix 'shields'
}
Write-Host "Profile: $profileRoot"

$extra = @('--veyra-shields-test')
if ($Private) { $extra += '--veyra-private-window' }
$launch = Start-VeyraIsolated -ExePath $exe -ProfileRoot $profileRoot -ExtraArgs $extra
Assert-VeyraProfileIsolated -Launch $launch -ProfileRoot $profileRoot
if (-not $launch.Process.WaitForExit($TimeoutSec * 1000)) {
  Write-Warning "Timed out after $TimeoutSec s; stopping the launched browser"
  [void](Stop-VeyraIsolated -Launch $launch)
}

$log = Join-Path $profileRoot 'veyra_debug.log'
$lines = @()
if (Test-Path -LiteralPath $log) {
  $lines = @(Select-String -LiteralPath $log -Pattern 'SHIELDSTEST (?!io )|shields: ' | ForEach-Object {
      $line = $_.Line
      $at = $line.IndexOf('SHIELDSTEST')
      if ($at -lt 0) { $at = $line.IndexOf('shields: ') }
      $line.Substring($at)
    })
}
$lines | ForEach-Object { Write-Host $_ }
$ok = [bool]($lines | Where-Object { $_ -eq 'SHIELDSTEST RESULT PASS' })
Write-Host ("Shields end-to-end check: " + $(if ($ok) { 'PASS' } else { 'FAIL' }))
if (-not $KeepProfile) { [void](Remove-VeyraTempDir $profileRoot) }
exit $(if ($ok) { 0 } else { 1 })
