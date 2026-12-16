<#
.SYNOPSIS
  Screenshots of every built-in theme (THM-007), light and dark, on the key surfaces: the sidebar with the tab menu and
  its submenu open, Settings > Appearance, the new tab page and the Quick Wheel.

.DESCRIPTION
  Starts veyra.exe (a test build) on a new temp profile with the test-only CDP port and --veyra-wheel-test, then runs
  shots_themes.mjs (local pages only, nothing from the network). The owner's Veyra and profile are never touched;
  only the process started here is stopped and the temp profile is deleted.

.EXAMPLE
  ./tools/design/shots_themes.ps1 -ExePath E:\veyra_wt\design\app\Release\veyra.exe -OutDir E:\veyra_wt\design_shots\win
  ./tools/design/shots_themes.ps1 ... -Themes 'fjord,onyx'
#>
[CmdletBinding()]
param(
  [Parameter(Mandatory)] [string] $ExePath,
  [Parameter(Mandatory)] [string] $OutDir,
  [string] $Themes = '',
  [int] $Port = 9357
)

$ErrorActionPreference = 'Stop'
$repo = Split-Path -Parent (Split-Path -Parent $PSScriptRoot)
Import-Module (Join-Path $repo 'tests\security\VeyraTestCommon.psm1') -Force

$exe = Resolve-VeyraExe $ExePath
$root = New-VeyraTempDir -Prefix 'shots-themes'
$launch = Start-VeyraIsolated -ExePath $exe -ProfileRoot $root -ExtraArgs @(
    "--veyra-test-remote-debugging-port=$Port", '--veyra-wheel-test', '--disable-features=CalculateNativeWinOcclusion',
    '--disable-backgrounding-occluded-windows', '--mute-audio')
$code = 1
try {
  Assert-VeyraProfileIsolated -Launch $launch -ProfileRoot $root
  $major = [int]((& node --version).TrimStart('v').Split('.')[0])
  $nodeArgs = @()
  if ($major -lt 22) { $nodeArgs += '--experimental-websocket' }
  $a = @((Join-Path $PSScriptRoot 'shots_themes.mjs'), $Port, $OutDir)
  if ($Themes) { $a += $Themes }
  & node @nodeArgs --no-warnings @a
  $code = $LASTEXITCODE
} finally {
  [void](Stop-VeyraIsolated -Launch $launch)
  [void](Remove-VeyraTempDir $root)
}
exit $code
