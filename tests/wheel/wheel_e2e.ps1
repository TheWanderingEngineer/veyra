<#
.SYNOPSIS
  Quick Wheel end to end on a fresh, isolated profile, fully offline (a local fixture page). Covers: UI-060 (quick
  click = normal menu, hold = wheel, angle selection, centre cancel, each context's ring and actions, no wheel during
  drags / text-selection drags / on pages that cancel the menu, open latency and frame timings, settings validation
  and persistence across a restart, click mode).

.DESCRIPTION
  Starts veyra.exe with --veyra-wheel-test and the test-only CDP port and runs wheel_cdp.mjs (bridge commands; mouse
  events posted to Veyra's own windows, never OS input). Phase "main", then a restart on the same profile and phase
  "verify". -ShotsDir saves light and dark pictures of the wheel (a screen capture of its rectangle).

.EXAMPLE
  ./tests/wheel/wheel_e2e.ps1 -ExePath E:\veyra_wt\wheel\app\Release\veyra.exe -WorkDir E:\veyra_wt\tmp -ShotsDir E:\veyra_wt\wheel_shots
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
  $profileRoot = Join-Path $WorkDir ('wheel-' + [guid]::NewGuid().ToString('N').Substring(0, 8))
  New-Item -ItemType Directory -Path $profileRoot -Force | Out-Null
} else {
  $profileRoot = New-VeyraTempDir -Prefix 'wheel'
}
Write-Host "Profile: $profileRoot (CDP port $Port)"
$major = [int]((& node --version).TrimStart('v').Split('.')[0])
$nodeArgs = @()
if ($major -lt 22) { $nodeArgs += '--experimental-websocket' }

$extra = @("--veyra-test-remote-debugging-port=$Port", '--veyra-wheel-test', '--disable-features=CalculateNativeWinOcclusion')
$code = 1
try {
  foreach ($phase in @('main', 'verify')) {
    $launch = Start-VeyraIsolated -ExePath $exe -ProfileRoot $profileRoot -ExtraArgs $extra
    try {
      Assert-VeyraProfileIsolated -Launch $launch -ProfileRoot $profileRoot
      & node @nodeArgs --no-warnings (Join-Path $PSScriptRoot 'wheel_cdp.mjs') $Port win $phase $ShotsDir
      $code = $LASTEXITCODE
    } finally {
      [void](Stop-VeyraIsolated -Launch $launch)
    }
    if ($code -ne 0) { break }
  }
} finally {
  if (-not $KeepProfile) { [void](Remove-VeyraTempDir $profileRoot) }
}
Write-Host ("Quick Wheel end-to-end check: " + $(if ($code -eq 0) { 'PASS' } else { 'FAIL' }))
exit $code
