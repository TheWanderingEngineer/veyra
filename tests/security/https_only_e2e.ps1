<#
.SYNOPSIS
  "Always use secure connections" (SEC-020 HTTPS-Only, security audit 2026-12-12 S8(c)) end to end.

.DESCRIPTION
  Starts the build's veyra.exe (a test build: win-x64-dev or *-debug) on a fresh profile with a test-only loopback CDP
  port; tests/security/https_only_cdp.mjs serves loopback http and https pages (a throwaway self-signed certificate,
  made with openssl: Git for Windows has one) and checks, in real tabs: setting off -> a plain http page loads; on ->
  an https-capable host is upgraded (the http:// address is never asked), a host without https shows the warning page
  (nothing loaded over http before the user chose), "Go back" (with and without history), "Continue to site" loads
  the page and is remembered for that host only, an https page that redirects back to http:// warns, exempt hosts
  (localhost, a .test name) load directly, setting off again -> http loads; and the Settings row.
  Browser switches: --host-resolver-rules maps *.example and *.test to 127.0.0.1, --ignore-certificate-errors accepts
  the test certificate (test runs only), --veyra-https-only-test=<http>:<https> sends upgrades of the test server's
  http port to its https port. One window appears for about half a minute. The macOS version is
  https_only_e2e_mac.sh.

.EXAMPLE
  powershell -File tests/security/https_only_e2e.ps1 -ExePath E:/veyra_wt/https37/app/Release/veyra.exe
#>
[CmdletBinding()]
param([string] $ExePath = '')

$ErrorActionPreference = 'Stop'
Import-Module (Join-Path $PSScriptRoot 'VeyraTestCommon.psm1') -Force
$exe = Resolve-VeyraExe $ExePath

function Get-FreePort {
  $l = [System.Net.Sockets.TcpListener]::new([System.Net.IPAddress]::Loopback, 0)
  $l.Start(); $p = $l.LocalEndpoint.Port; $l.Stop(); return $p
}
$major = [int]((& node --version).TrimStart('v').Split('.')[0])
$nodeArgs = @()
if ($major -lt 22) { $nodeArgs += '--experimental-websocket' }
if (-not $env:OPENSSL -and -not (Get-Command openssl -ErrorAction SilentlyContinue)) {
  foreach ($c in @("$env:ProgramFiles\Git\usr\bin\openssl.exe", "$env:ProgramFiles\Git\mingw64\bin\openssl.exe")) {
    if (Test-Path -LiteralPath $c) { $env:OPENSSL = $c; break }
  }
}
$root = New-VeyraTempDir -Prefix 'httpsonly'
$work = New-VeyraTempDir -Prefix 'httpsonly-srv'
$code = 1
try {
  $cdp = Get-FreePort; $http = Get-FreePort; $plain = Get-FreePort; $https = Get-FreePort
  $run = Start-VeyraIsolated -ExePath $exe -ProfileRoot $root -ExtraArgs @("--veyra-test-remote-debugging-port=$cdp",
    '--host-resolver-rules=MAP *.example 127.0.0.1, MAP *.test 127.0.0.1', '--ignore-certificate-errors',
    "--veyra-https-only-test=${http}:${https}", '--disable-backgrounding-occluded-windows', '--veyra-start-url=about:blank')
  try {
    Assert-VeyraProfileIsolated -Launch $run -ProfileRoot $root
    if (-not (Wait-VeyraWindow -Launch $run -TimeoutSec 60)) { throw 'no window' }
    & node @nodeArgs --no-warnings (Join-Path $PSScriptRoot 'https_only_cdp.mjs') $cdp $http $plain $https $work
    $code = $LASTEXITCODE
  } finally {
    [void](Stop-VeyraIsolated -Launch $run)
  }
} finally {
  [void](Remove-VeyraTempDir $root)
  [void](Remove-VeyraTempDir $work)
}
if ($code -eq 0) { Write-Host 'Always use secure connections (Windows): PASS' } else { Write-Host 'Always use secure connections (Windows): FAIL' }
exit $code
