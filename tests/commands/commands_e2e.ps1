<#
.SYNOPSIS
  Commands from the address bar and custom keyboard shortcuts end to end on a fresh, isolated profile, fully offline.
  Covers: OMN-011 (the Actions section of the address bar), KEY-002 (Settings > Keyboard shortcuts: record, conflicts,
  reserved keys, reset; live in the window, the palette list, the menus, the native table), KEY-005 (Esc / Tab in the
  recorder, the conflict's focus).

.DESCRIPTION
  One run of veyra.exe with the test-only CDP port and --veyra-commands-test (VEYRA_TEST_HOOKS builds), driven by
  commands_cdp.mjs: typing goes into the sidebar's address bar as DevTools Input events, keys for shortcuts through
  commands.testKey (CEF's own input path), never OS input; pages from a loopback server the script starts. The copy
  commands write to a test buffer, not the real clipboard. -WorkDir puts the profile there instead of %TEMP%.

.EXAMPLE
  ./tests/commands/commands_e2e.ps1 -ExePath E:\veyra_wt\commands\app\Release\veyra.exe -WorkDir E:\veyra_wt\tmp
#>
[CmdletBinding()]
param(
  [string] $ExePath = '',
  [string] $WorkDir = '',
  [switch] $KeepProfile
)

$ErrorActionPreference = 'Stop'
Import-Module (Join-Path $PSScriptRoot '..\security\VeyraTestCommon.psm1') -Force

$exe = Resolve-VeyraExe $ExePath
function Get-FreePort {
  $l = [System.Net.Sockets.TcpListener]::new([System.Net.IPAddress]::Loopback, 0)
  $l.Start(); $p = $l.LocalEndpoint.Port; $l.Stop(); return $p
}
if ($WorkDir) {
  $profileRoot = Join-Path $WorkDir ('commands-' + [guid]::NewGuid().ToString('N').Substring(0, 8))
  New-Item -ItemType Directory -Path $profileRoot -Force | Out-Null
} else {
  $profileRoot = New-VeyraTempDir -Prefix 'commands'
}
$major = [int]((& node --version).TrimStart('v').Split('.')[0])
$nodeArgs = @()
if ($major -lt 22) { $nodeArgs += '--experimental-websocket' }

$port = Get-FreePort
Write-Host "Profile: $profileRoot (CDP port $port)"
$extra = @("--veyra-test-remote-debugging-port=$port", '--veyra-commands-test', '--disable-features=CalculateNativeWinOcclusion')
$launch = Start-VeyraIsolated -ExePath $exe -ProfileRoot $profileRoot -ExtraArgs $extra
$code = 1
try {
  Assert-VeyraProfileIsolated -Launch $launch -ProfileRoot $profileRoot
  & node @nodeArgs --no-warnings (Join-Path $PSScriptRoot 'commands_cdp.mjs') $port win
  $code = $LASTEXITCODE
} finally {
  [void](Stop-VeyraIsolated -Launch $launch)
}
if (-not $KeepProfile) { [void](Remove-VeyraTempDir $profileRoot) }
Write-Host ("Commands and shortcuts end-to-end check: " + $(if ($code -eq 0) { 'PASS' } else { 'FAIL' }))
exit $code
