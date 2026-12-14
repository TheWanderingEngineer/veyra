<#
.SYNOPSIS
  Clipboard command warning end to end (SAFE-004, ADR-0018), fully offline.

.DESCRIPTION
  Starts veyra.exe on a fresh, isolated profile with the test-only CDP port and runs clipguard_cdp.mjs, which serves
  a fixture page from 127.0.0.1 (http://clip.localhost:<PagePort>/) whose buttons copy a hidden command (clipboard
  API and execCommand), an install command and harmless text. Clicks are DevTools mouse input into the page
  (trusted, never OS input); the sidebar's focus event is replayed by a test hook (window.focusTest). Checks: the right notice (red / amber) on the right tab, the
  clipboard emptied for hidden commands, "Put it back", "Clear clipboard", "Don't warn on this site" (allowed sites
  skip install commands, never hidden ones), no notice for harmless text, for a copy in the sidebar or with the
  setting off, page full screen left first and refused while the notice shows, "Leave this site".
  The test uses the real Windows clipboard (it is emptied at the end); every command in it points at 127.0.0.1 or
  a reserved .example name, and nothing is run.

.EXAMPLE
  ./tests/clipguard/clipguard_e2e.ps1 -ExePath E:\veyra_wt\clipguard\app\Release\veyra.exe
#>
[CmdletBinding()]
param(
  [string] $ExePath = '',
  [int] $Port = 9391,
  [int] $PagePort = 9392,
  [string[]] $ExtraArgs = @(),
  [switch] $KeepProfile
)

$ErrorActionPreference = 'Stop'
Import-Module (Join-Path $PSScriptRoot '..\security\VeyraTestCommon.psm1') -Force

$exe = Resolve-VeyraExe $ExePath
$major = [int]((& node --version).TrimStart('v').Split('.')[0])
$nodeArgs = @()
if ($major -lt 22) { $nodeArgs += '--experimental-websocket' }
$root = New-VeyraTempDir -Prefix 'clipguard'
$profileRoot = Join-Path $root 'profile'
New-Item -ItemType Directory -Path $profileRoot -Force | Out-Null
Write-Host "Run folder: $root"
$extra = @("--veyra-test-remote-debugging-port=$Port", '--veyra-shields-no-update',
  '--disable-features=CalculateNativeWinOcclusion') + $ExtraArgs
$launch = Start-VeyraIsolated -ExePath $exe -ProfileRoot $profileRoot -ExtraArgs $extra
$code = 1
try {
  Assert-VeyraProfileIsolated -Launch $launch -ProfileRoot $profileRoot
  & node @nodeArgs --no-warnings (Join-Path $PSScriptRoot 'clipguard_cdp.mjs') $Port $PagePort win
  $code = $LASTEXITCODE
} finally {
  [void](Stop-VeyraIsolated -Launch $launch)
  if (-not $KeepProfile) { [void](Remove-VeyraTempDir $root) }
}
Write-Host ("Clipboard command warning: {0}" -f $(if ($code -eq 0) { 'PASS' } else { 'FAIL' }))
exit $code
