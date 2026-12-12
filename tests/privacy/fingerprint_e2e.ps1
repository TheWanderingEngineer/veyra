<#
.SYNOPSIS
  What a web page can learn about Veyra, and what it can make Veyra send (PRIV-013, PRIV-021, PRIV-010 storage
  partitioning; the PRIV-018 fingerprint survey).

.DESCRIPTION
  Starts the build's veyra.exe on a fresh profile with a test-only loopback CDP port (test builds: win-x64-dev or
  *-debug); tests/privacy/fingerprint_cdp.mjs serves its own loopback pages and drives the first tab (no desktop
  input, no outside site): Sec-GPC and navigator.globalPrivacyControl, no <a ping> hyperlink-auditing pings, no
  Veyra/CEF marker a page can read, Veyra's page scripts leave common built-ins native, third-party storage
  partitioned; plus INFO lines with the fingerprint readouts (client hints, screen, canvas/WebGL/audio, fonts,
  Privacy Sandbox APIs, ...). One window appears for about 30 s. -ReportJson keeps every readout.
  The macOS version is fingerprint_e2e_mac.sh.

.EXAMPLE
  powershell -File tests/privacy/fingerprint_e2e.ps1 -ExePath E:/veyra_wt/privacy/app/Release/veyra.exe
#>
[CmdletBinding()]
param(
  [string] $ExePath = '',
  [string] $ReportJson = '-'
)

$ErrorActionPreference = 'Stop'
Import-Module (Join-Path $PSScriptRoot '..\security\VeyraTestCommon.psm1') -Force
$exe = Resolve-VeyraExe $ExePath

function Get-FreePort {
  $l = [System.Net.Sockets.TcpListener]::new([System.Net.IPAddress]::Loopback, 0)
  $l.Start(); $p = $l.LocalEndpoint.Port; $l.Stop(); return $p
}
$cdp = Get-FreePort
$fixture = Get-FreePort
$root = New-VeyraTempDir -Prefix 'fingerprint'
$run = Start-VeyraIsolated -ExePath $exe -ProfileRoot $root -ExtraArgs @("--veyra-test-remote-debugging-port=$cdp",
  '--disable-backgrounding-occluded-windows', '--veyra-start-url=about:blank')
$code = 1
try {
  Assert-VeyraProfileIsolated -Launch $run -ProfileRoot $root
  if (-not (Wait-VeyraWindow -Launch $run -TimeoutSec 60)) { throw 'no window' }
  $major = [int]((& node --version).TrimStart('v').Split('.')[0])
  $nodeArgs = @()
  if ($major -lt 22) { $nodeArgs += '--experimental-websocket' }
  & node @nodeArgs --no-warnings (Join-Path $PSScriptRoot 'fingerprint_cdp.mjs') $cdp $fixture $ReportJson
  $code = $LASTEXITCODE
} finally {
  [void](Stop-VeyraIsolated -Launch $run)
  [void](Remove-VeyraTempDir $root)
}
exit $code
