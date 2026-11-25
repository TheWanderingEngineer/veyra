<#
.SYNOPSIS
  UI sound effects end to end, silent. Covers: SFX-001 (off by default; native cues from tab events and
  FeatureHost::Cue; sidebar cues for clicks and menus), SFX-002 (styles, previews), SFX-003 (rate limits, a window's
  own activations are not switches), SFX-004 (player thread and output only while needed, latency, bounded output),
  SFX-005 (private windows, quiet while busy), SFX-006 (the Settings section).

.DESCRIPTION
  Starts the build's veyra.exe on a fresh profile under %TEMP% with --veyra-start-url=veyra://settings/#sounds,
  --veyra-sounds-null-sink (the player renders to a null output: no audio device is opened, nothing is heard) and the
  test-only loopback CDP port (TST-003, test builds: win-x64-dev or *-debug). tests/sounds/sounds_cdp.mjs then drives
  the settings page and the sidebar with CDP input events and the sounds.test* hooks (VEYRA_TEST_HOOKS builds only):
  opens, switches, pins and closes tabs, opens and closes the main menu, clicks a button, sends download / bookmark /
  error cues, a burst of clicks, simulated "busy", and checks what the player received. With -ShotsDir it saves
  screenshots of the section in light and dark and several finishes. The window appears on screen (about 40 s).

.EXAMPLE
  powershell -File tests/sounds/sounds_e2e.ps1 -ExePath out\win-x64-dev\app\Release\veyra.exe -ShotsDir D:\Temp\shots
#>
[CmdletBinding()]
param(
  [string] $ExePath = '',
  [string] $ShotsDir = ''
)

$ErrorActionPreference = 'Stop'
Import-Module (Join-Path $PSScriptRoot '..\security\VeyraTestCommon.psm1') -Force
$exe = Resolve-VeyraExe $ExePath

$l = [System.Net.Sockets.TcpListener]::new([System.Net.IPAddress]::Loopback, 0)
$l.Start(); $port = $l.LocalEndpoint.Port; $l.Stop()

$root = New-VeyraTempDir -Prefix 'sounds'
$launch = Start-VeyraIsolated -ExePath $exe -ProfileRoot $root -ExtraArgs @(
  "--veyra-test-remote-debugging-port=$port", '--veyra-sounds-null-sink', '--veyra-ambient-null-sink',
  '--disable-backgrounding-occluded-windows', '--veyra-start-url=veyra://settings/#sounds')
$code = 1
try {
  Assert-VeyraProfileIsolated -Launch $launch -ProfileRoot $root
  if (-not (Wait-VeyraWindow -Launch $launch -TimeoutSec 60)) { throw 'no window' }
  $major = [int]((& node --version).TrimStart('v').Split('.')[0])
  $nodeArgs = @()
  if ($major -lt 22) { $nodeArgs += '--experimental-websocket' }
  & node @nodeArgs --no-warnings (Join-Path $PSScriptRoot 'sounds_cdp.mjs') $port $ShotsDir
  $code = $LASTEXITCODE
} finally {
  [void](Stop-VeyraIsolated -Launch $launch)
  [void](Remove-VeyraTempDir $root)
}
Write-Host ("Sound effects end-to-end check: {0}" -f $(if ($code -eq 0) { 'PASS' } else { 'FAIL' }))
exit $code
