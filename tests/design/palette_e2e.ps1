<#
.SYNOPSIS
  Color palettes end to end on a fresh, isolated profile, fully offline. Covers: THM-014 (presets, a custom accent, a
  custom gradient, a pale accent moved for contrast, across the light / dark theme and every finish; the sidebar
  follows live; a page's first frame is already in the palette; forged palette strings are refused).

.DESCRIPTION
  Starts veyra.exe with the test-only CDP port and runs palette_cdp.mjs against the sidebar page (bridge commands,
  never OS input). The palette strings come from the settings page's own code (ui/src/lib/palette.ts, transpiled by
  the script with ui/node_modules/typescript). -ShotsDir saves every preset in both themes (settings page) and two
  whole-window pictures (PrintWindow).

.EXAMPLE
  ./tests/design/palette_e2e.ps1 -ExePath E:\veyra_wt\look\app\Release\veyra.exe -WorkDir E:\veyra_wt\tmp
#>
[CmdletBinding()]
param(
  [string] $ExePath = '',
  [string] $ShotsDir = '',
  [string] $WorkDir = '',
  [int] $Port = 0,
  [switch] $KeepProfile
)

$ErrorActionPreference = 'Stop'
Import-Module (Join-Path $PSScriptRoot '..\security\VeyraTestCommon.psm1') -Force

$exe = Resolve-VeyraExe $ExePath
if (-not $Port) {
  $l = [System.Net.Sockets.TcpListener]::new([System.Net.IPAddress]::Loopback, 0)
  $l.Start(); $Port = $l.LocalEndpoint.Port; $l.Stop()
}
if ($WorkDir) {
  $profileRoot = Join-Path $WorkDir ('palette-' + [guid]::NewGuid().ToString('N').Substring(0, 8))
  New-Item -ItemType Directory -Path $profileRoot -Force | Out-Null
} else {
  $profileRoot = New-VeyraTempDir -Prefix 'palette'
}
Write-Host "Profile: $profileRoot (CDP port $Port)"
$major = [int]((& node --version).TrimStart('v').Split('.')[0])
$nodeArgs = @()
if ($major -lt 22) { $nodeArgs += '--experimental-websocket' }

$extra = @("--veyra-test-remote-debugging-port=$Port", '--disable-features=CalculateNativeWinOcclusion')
$launch = Start-VeyraIsolated -ExePath $exe -ProfileRoot $profileRoot -ExtraArgs $extra
$code = 1
try {
  Assert-VeyraProfileIsolated -Launch $launch -ProfileRoot $profileRoot
  & node @nodeArgs --no-warnings (Join-Path $PSScriptRoot 'palette_cdp.mjs') $Port win $launch.Pid $ShotsDir
  $code = $LASTEXITCODE
} finally {
  [void](Stop-VeyraIsolated -Launch $launch)
  if (-not $KeepProfile) { [void](Remove-VeyraTempDir $profileRoot) }
}
Write-Host ("Palette end-to-end check: " + $(if ($code -eq 0) { 'PASS' } else { 'FAIL' }))
exit $code
