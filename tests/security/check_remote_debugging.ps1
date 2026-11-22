<#
.SYNOPSIS
  Runtime check of the remote-debugging rules. Covers: SEC-003 (no remote debugging from the command line),
  TST-003 (test-only loopback CDP port).

.DESCRIPTION
  Two launches, each with a fresh isolated profile:
    1. veyra.exe --remote-debugging-port=<p1>: Chromium's own switch must be stripped in every build, so nothing
       may listen on <p1>.
    2. veyra.exe --veyra-test-remote-debugging-port=<p2>:
         build with test hooks (win-x64-dev / *-debug presets, VEYRA_TEST_HOOKS=ON): http://127.0.0.1:<p2>/json/version
         must answer with a DevTools "webSocketDebuggerUrl" on 127.0.0.1, and the port must be bound to 127.0.0.1
         only (Get-NetTCPConnection);
         build without test hooks (release presets): nothing may listen on <p2>.
  Whether the build has test hooks is read from out/<preset>/CMakeCache.txt next to the exe (VEYRA_TEST_HOOKS);
  -TestHooks On|Off overrides that (for a copied build).

.EXAMPLE
  ./tests/security/check_remote_debugging.ps1 -ExePath out\win-x64-dev\app\Release\veyra.exe
  ./tests/security/check_remote_debugging.ps1 -ExePath out\win-x64-release\app\Release\veyra.exe
#>
[CmdletBinding()]
param(
  [string] $ExePath = '',
  [string] $WorkDir = '',
  [ValidateSet('Auto', 'On', 'Off')] [string] $TestHooks = 'Auto',
  [int] $WaitSec = 8
)

$ErrorActionPreference = 'Stop'
Import-Module (Join-Path $PSScriptRoot 'VeyraTestCommon.psm1') -Force
$exe = Resolve-VeyraExe $ExePath
if ($TestHooks -eq 'Auto') {
  # <preset dir>\app\Release\veyra.exe -> <preset dir>\CMakeCache.txt
  $presetDir = Split-Path -Parent (Split-Path -Parent (Split-Path -Parent $exe))
  $cache = Join-Path $presetDir 'CMakeCache.txt'
  if (-not (Test-Path -LiteralPath $cache)) { throw "Cannot tell whether the build has test hooks ($cache missing); pass -TestHooks On|Off" }
  $TestHooks = if (Select-String -LiteralPath $cache -Pattern '^VEYRA_TEST_HOOKS:BOOL=(ON|TRUE|1)$' -Quiet) { 'On' } else { 'Off' }
}
Write-Host "Build test hooks: $TestHooks"

function Get-FreePort {
  $l = [System.Net.Sockets.TcpListener]::new([System.Net.IPAddress]::Loopback, 0)
  $l.Start(); $port = $l.LocalEndpoint.Port; $l.Stop()
  return $port
}

function Invoke-Run([string[]] $extra, [int] $port) {
  if ($WorkDir) {
    $root = Join-Path $WorkDir ('rdp-' + [guid]::NewGuid().ToString('N').Substring(0, 8))
    New-Item -ItemType Directory -Path $root -Force | Out-Null
  } else {
    $root = New-VeyraTempDir -Prefix 'rdp'
  }
  $launch = Start-VeyraIsolated -ExePath $exe -ProfileRoot $root -ExtraArgs $extra
  try {
    Assert-VeyraProfileIsolated -Launch $launch -ProfileRoot $root
    [void](Wait-VeyraWindow -Launch $launch -TimeoutSec 60)
    Start-Sleep -Seconds $WaitSec
    $tree = @(Get-VeyraProcessTree -Launch $launch | ForEach-Object { $_.Pid })
    $listeners = @(Get-NetTCPConnection -State Listen -LocalPort $port -ErrorAction SilentlyContinue)
    $ours = @($listeners | Where-Object { $tree -contains [int]$_.OwningProcess })
    $version = $null
    try {
      $version = Invoke-RestMethod -Uri "http://127.0.0.1:$port/json/version" -TimeoutSec 5 -UseBasicParsing
    } catch { }
    return [pscustomobject]@{ Listeners = $ours; Version = $version }
  } finally {
    [void](Stop-VeyraIsolated -Launch $launch)
    [void](Remove-VeyraTempDir $root)
  }
}

$ok = $true

# 1. Chromium's switch is stripped in every build (SEC-003).
$p1 = Get-FreePort
$r1 = Invoke-Run @("--remote-debugging-port=$p1") $p1
if ($r1.Listeners.Count -eq 0 -and -not $r1.Version) {
  Write-Host "PASS  --remote-debugging-port=$p1 ignored (no listener)"
} else {
  Write-Host "FAIL  --remote-debugging-port=$p1 opened a DevTools port" -ForegroundColor Red
  $ok = $false
}

# 2. The test switch (TST-003).
$p2 = Get-FreePort
$r2 = Invoke-Run @("--veyra-test-remote-debugging-port=$p2") $p2
if ($TestHooks -eq 'On') {
  $addresses = @($r2.Listeners | ForEach-Object { $_.LocalAddress } | Sort-Object -Unique)
  $wsOk = $r2.Version -and ("$($r2.Version.webSocketDebuggerUrl)" -match '^ws://127\.0\.0\.1:')
  $loopbackOnly = $addresses.Count -gt 0 -and -not ($addresses | Where-Object { $_ -ne '127.0.0.1' })
  if ($wsOk -and $loopbackOnly) {
    Write-Host "PASS  test build: CDP on 127.0.0.1:$p2 ($($r2.Version.Browser)), bound to $($addresses -join ', ') only"
  } else {
    Write-Host "FAIL  test build: CDP endpoint missing or not loopback-only (bound to: $($addresses -join ', '); webSocketDebuggerUrl: $($r2.Version.webSocketDebuggerUrl))" -ForegroundColor Red
    $ok = $false
  }
} else {
  if ($r2.Listeners.Count -eq 0 -and -not $r2.Version) {
    Write-Host "PASS  build without test hooks: --veyra-test-remote-debugging-port has no effect"
  } else {
    Write-Host "FAIL  build without test hooks opened a DevTools port on $p2" -ForegroundColor Red
    $ok = $false
  }
}

Write-Host ("RESULT: " + $(if ($ok) { 'PASS' } else { 'FAIL' }))
exit $(if ($ok) { 0 } else { 1 })
