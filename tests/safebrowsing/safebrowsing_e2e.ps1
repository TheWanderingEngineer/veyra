<#
.SYNOPSIS
  Dangerous-site warnings end to end (SAFE-001..003, ADR-0016), fully offline.

.DESCRIPTION
  Starts veyra.exe on a fresh, isolated profile with the test-only CDP port and
  --veyra-safebrowsing-lists-test pointing at a loopback server that safebrowsing_cdp.mjs runs (test lists and
  *.localhost test sites). Checks: lists download on request only, a listed site shows the warning and is never
  contacted, Go back, Continue anyway (remembered per host for the session, normal and private windows apart),
  address entries, redirects, frames, the setting, a list update, a bad download keeping the last good copy,
  the settings row, and that a listed http:// site shows this warning even with HTTPS-only on (*.example hosts
  mapped to 127.0.0.1). No OS input.

.EXAMPLE
  ./tests/safebrowsing/safebrowsing_e2e.ps1 -ExePath E:\veyra_wt\safeb37\app\Release\veyra.exe
#>
[CmdletBinding()]
param(
  [string] $ExePath = '',
  [int] $Port = 9381,
  [int] $ListPort = 9382,
  [string[]] $ExtraArgs = @(),
  [switch] $KeepProfile
)

$ErrorActionPreference = 'Stop'
Import-Module (Join-Path $PSScriptRoot '..\security\VeyraTestCommon.psm1') -Force

$exe = Resolve-VeyraExe $ExePath
$major = [int]((& node --version).TrimStart('v').Split('.')[0])
$nodeArgs = @()
if ($major -lt 22) { $nodeArgs += '--experimental-websocket' }
$root = New-VeyraTempDir -Prefix 'safebrowsing'
$profileRoot = Join-Path $root 'profile'
New-Item -ItemType Directory -Path $profileRoot -Force | Out-Null
Write-Host "Run folder: $root"
$extra = @("--veyra-test-remote-debugging-port=$Port", "--veyra-safebrowsing-lists-test=http://127.0.0.1:$ListPort/lists/",
  '--veyra-shields-no-update', '--host-resolver-rules=MAP *.example 127.0.0.1',
  '--disable-features=CalculateNativeWinOcclusion') + $ExtraArgs
$launch = Start-VeyraIsolated -ExePath $exe -ProfileRoot $profileRoot -ExtraArgs $extra
$code = 1
try {
  Assert-VeyraProfileIsolated -Launch $launch -ProfileRoot $profileRoot
  & node @nodeArgs --no-warnings (Join-Path $PSScriptRoot 'safebrowsing_cdp.mjs') $Port $ListPort
  $code = $LASTEXITCODE
} finally {
  [void](Stop-VeyraIsolated -Launch $launch)
  # The lists are stored next to the profiles (<user data root>/DangerousSites): inside the run folder.
  $lists = Join-Path $profileRoot 'DangerousSites'
  if (Test-Path -LiteralPath (Join-Path $lists 'phishing.txt')) { Write-Host "PASS  lists stored in the run's user data folder" }
  else { Write-Host "FAIL  no stored list under $lists"; $code = 1 }
  if (-not $KeepProfile) { [void](Remove-VeyraTempDir $root) }
}
Write-Host ("Dangerous sites: {0}" -f $(if ($code -eq 0) { 'PASS' } else { 'FAIL' }))
exit $code
