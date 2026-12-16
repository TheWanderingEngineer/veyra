<#
.SYNOPSIS
  UI frame times during animations (PERF-006): runs frame_times.mjs against a test build on a fresh temp profile.

.EXAMPLE
  ./tests/perf/frame_times.ps1 -ExePath E:\veyra_wt\design\app\Release\veyra.exe -Out E:\veyra_wt\design_perf\after.json
#>
[CmdletBinding()]
param(
  [Parameter(Mandatory)] [string] $ExePath,
  [string] $Out = '',
  [int] $Rounds = 5,
  [int] $Port = 9358
)
$ErrorActionPreference = 'Stop'
Import-Module (Join-Path $PSScriptRoot '..\security\VeyraTestCommon.psm1') -Force
$exe = Resolve-VeyraExe $ExePath
$root = New-VeyraTempDir -Prefix 'frames'
$launch = Start-VeyraIsolated -ExePath $exe -ProfileRoot $root -ExtraArgs @(
    "--veyra-test-remote-debugging-port=$Port", '--veyra-wheel-test', '--disable-features=CalculateNativeWinOcclusion',
    '--disable-backgrounding-occluded-windows', '--mute-audio')
$code = 1
try {
  Assert-VeyraProfileIsolated -Launch $launch -ProfileRoot $root
  $major = [int]((& node --version).TrimStart('v').Split('.')[0])
  $nodeArgs = @()
  if ($major -lt 22) { $nodeArgs += '--experimental-websocket' }
  Start-Sleep -Seconds 3
  & node @nodeArgs --no-warnings (Join-Path $PSScriptRoot 'frame_times.mjs') $Port $Rounds $Out
  $code = $LASTEXITCODE
} finally {
  [void](Stop-VeyraIsolated -Launch $launch)
  [void](Remove-VeyraTempDir $root)
}
exit $code
