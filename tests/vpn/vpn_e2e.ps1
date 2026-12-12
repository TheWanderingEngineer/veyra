<#
.SYNOPSIS
  Veyra's VPN end to end on Windows, offline. Covers: VPN-001..VPN-010, VPN-012 (import, country from the file name,
  keys never returned, proxy through the engine, pages and DNS through the tunnel, WebRTC, loopback and own bypass,
  kill switch and its page, recovery, private windows' own setting, off restores everything; leak checks).

.DESCRIPTION
  -Mode stub: builds tests/vpn/stub_engine.rs with rustc (into the temp folder) and starts Veyra with
  --veyra-vpn-engine-test=<stub>. -Mode real: the veyra-vpn next to veyra.exe and veyra-vpn-testpeer (test builds) as
  a local WireGuard server. Each run uses a fresh, isolated profile and the test-only CDP port; vpn_cdp.mjs does the
  checks. -ShotsDir saves the kill switch page, Settings → VPN and the sidebar popover in light and dark.

.EXAMPLE
  ./tests/vpn/vpn_e2e.ps1 -ExePath E:\veyra_wt\vpnui\app\Release\veyra.exe -Mode stub -ShotsDir E:\veyra_wt\vpnui-shots
#>
[CmdletBinding()]
param(
  [string] $ExePath = '',
  [ValidateSet('stub', 'real', 'both')] [string] $Mode = 'both',
  [string] $ShotsDir = '',
  [int] $Port = 9351,
  [switch] $KeepProfile
)

$ErrorActionPreference = 'Stop'
Import-Module (Join-Path $PSScriptRoot '..\security\VeyraTestCommon.psm1') -Force

$exe = Resolve-VeyraExe $ExePath
$binDir = Split-Path -Parent $exe
$major = [int]((& node --version).TrimStart('v').Split('.')[0])
$nodeArgs = @()
if ($major -lt 22) { $nodeArgs += '--experimental-websocket' }
$modes = if ($Mode -eq 'both') { @('stub', 'real') } else { @($Mode) }
$allOk = $true
foreach ($m in $modes) {
  $profileRoot = New-VeyraTempDir -Prefix "vpn$m"
  $work = New-VeyraTempDir -Prefix "vpnwork$m"
  Write-Host "Profile ($m): $profileRoot"
  $extra = @("--veyra-test-remote-debugging-port=$Port", '--disable-features=CalculateNativeWinOcclusion')
  $peer = ''
  if ($m -eq 'stub') {
    $rustc = (Get-Command rustc -ErrorAction SilentlyContinue).Source
    if (-not $rustc) { $rustc = Join-Path $env:USERPROFILE '.cargo\bin\rustc.exe' }
    $stub = Join-Path $work 'veyra-vpn-stub.exe'
    & $rustc -O --edition 2021 (Join-Path $PSScriptRoot 'stub_engine.rs') -o $stub
    if ($LASTEXITCODE -ne 0) { throw 'stub engine did not build' }
    $extra += "--veyra-vpn-engine-test=$stub"
    $env:VEYRA_VPN_STUB_LOG = Join-Path $work 'stub.log'
    $env:VEYRA_VPN_STUB_CTL = Join-Path $work 'stub.ctl'
  } else {
    $peer = Join-Path $binDir 'veyra-vpn-testpeer.exe'
    if (-not (Test-Path (Join-Path $binDir 'veyra-vpn.exe'))) { throw "no veyra-vpn.exe next to $exe" }
    if (-not (Test-Path $peer)) { throw "no veyra-vpn-testpeer.exe next to $exe (a test build has it)" }
  }
  $launch = Start-VeyraIsolated -ExePath $exe -ProfileRoot $profileRoot -ExtraArgs $extra
  $code = 1
  try {
    Assert-VeyraProfileIsolated -Launch $launch -ProfileRoot $profileRoot
    $shots = if ($ShotsDir) { $ShotsDir } else { '-' }
    & node @nodeArgs --no-warnings (Join-Path $PSScriptRoot 'vpn_cdp.mjs') $Port $m $work $shots $peer
    $code = $LASTEXITCODE
  } finally {
    [void](Stop-VeyraIsolated -Launch $launch)
    Remove-Item Env:VEYRA_VPN_STUB_LOG, Env:VEYRA_VPN_STUB_CTL -ErrorAction SilentlyContinue
    if (-not $KeepProfile) { [void](Remove-VeyraTempDir $profileRoot); [void](Remove-VeyraTempDir $work) }
  }
  Write-Host ("VPN ({0}): {1}" -f $m, $(if ($code -eq 0) { 'PASS' } else { 'FAIL' }))
  if ($code -ne 0) { $allOk = $false }
}
Write-Host ("VPN end-to-end check: " + $(if ($allOk) { 'PASS' } else { 'FAIL' }))
exit $(if ($allOk) { 0 } else { 1 })
