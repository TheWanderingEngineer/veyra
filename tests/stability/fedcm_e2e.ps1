<#
.SYNOPSIS
  FedCM check on Windows (REL-012; tests/stability/fedcm_cdp.mjs): a FedCM sign-in request (the request that crashed
  the macOS 0.3.1 build on reddit.com) leaves the browser running. Windows keeps FedCM (Chrome-style tabs have
  Chromium's account chooser). Fresh profile, the test-only CDP port, loopback servers only, never OS input.

.EXAMPLE
  ./tests/stability/fedcm_e2e.ps1 -ExePath E:\veyra_wt\stab\app\Release\veyra.exe
#>
[CmdletBinding()]
param(
  [string] $ExePath = '',
  [switch] $KeepProfile
)

$ErrorActionPreference = 'Stop'
Import-Module (Join-Path $PSScriptRoot '..\security\VeyraTestCommon.psm1') -Force
$exe = Resolve-VeyraExe $ExePath
$l = [System.Net.Sockets.TcpListener]::new([System.Net.IPAddress]::Loopback, 0)
$l.Start(); $port = $l.LocalEndpoint.Port; $l.Stop()
$profileRoot = New-VeyraTempDir -Prefix 'fedcm'
$major = [int]((& node --version).TrimStart('v').Split('.')[0])
$nodeArgs = @()
if ($major -lt 22) { $nodeArgs += '--experimental-websocket' }
$code = 1
$launch = Start-VeyraIsolated -ExePath $exe -ProfileRoot $profileRoot -ExtraArgs @("--veyra-test-remote-debugging-port=$port",
  '--disable-features=CalculateNativeWinOcclusion', '--disable-backgrounding-occluded-windows')
try {
  Assert-VeyraProfileIsolated -Launch $launch -ProfileRoot $profileRoot
  & node @nodeArgs --no-warnings (Join-Path $PSScriptRoot 'fedcm_cdp.mjs') $port win | ForEach-Object { Write-Host $_ }
  $code = $LASTEXITCODE
} finally {
  [void](Stop-VeyraIsolated -Launch $launch)
  if (-not $KeepProfile -and $code -eq 0) { [void](Remove-VeyraTempDir $profileRoot) }
}
if ($code -eq 0) { Write-Host 'FedCM check (Windows): PASS'; exit 0 }
Write-Host "FedCM check (Windows): FAIL (profile kept: $profileRoot)"
exit 1
