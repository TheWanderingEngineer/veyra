<#
.SYNOPSIS
  Certificate safety data (CRLSet, PKI Metadata / CT log list) from Veyra's own update feed, never from Google
  (PRIV-004, security audit S8; docs/adr/0017-certificate-data-via-own-feed.md).

.DESCRIPTION
  Needs a build with VEYRA_TEST_HOOKS (win-x64-dev) and node.js. Five runs of veyra.exe on fresh temp profiles,
  each with a NetLog and the test-only loopback CDP port (TST-003; tests/update/certdata_cdp.mjs drives a tab with
  CDP, no desktop input). The feed is tests/update/certdata_feed.mjs on 127.0.0.1, serving Google's genuine
  component files from tests/fixtures/certdata:
    1 off          no update server: the fetcher stays off, no check.
    2 unreachable  the feed's port is closed: the check fails quietly, pages load, nothing installed.
    3 install      CRLSet 10990 + PKI Metadata 1863 downloaded, verified, unpacked into <profile root>\
                   CertificateRevocation\10990 and PKIMetadata\1863; the run stays open 75 s so Chromium's own
                   component update check (60 s after start) runs and is refused (ERR_UNSAFE_PORT).
    4 current      same profile: Chromium loaded both versions at start (CefComponentUpdater); the fetcher sees
                   them current and downloads nothing (only index.json requested).
    5 tampered     fresh profile, a changed CRLSet byte and another component's file: both refused, nothing on disk.
  Every NetLog must show no host but loopback (no Google host at all), and every component-updater request must
  go to http://127.0.0.1:9/ and end with ERR_UNSAFE_PORT. The window shows for about three minutes in all.

.EXAMPLE
  powershell -File tests/update/certdata_e2e.ps1 -ExePath E:\veyra_wt\crlset37\app\Release\veyra.exe
#>
[CmdletBinding()]
param(
  [string] $ExePath = '',
  [switch] $KeepProfiles
)

$ErrorActionPreference = 'Stop'
Import-Module (Join-Path $PSScriptRoot '..\security\VeyraTestCommon.psm1') -Force
$exe = Resolve-VeyraExe $ExePath

function Get-FreePort {
  $l = [System.Net.Sockets.TcpListener]::new([System.Net.IPAddress]::Loopback, 0)
  $l.Start(); $p = $l.LocalEndpoint.Port; $l.Stop(); return $p
}
$major = [int]((& node --version).TrimStart('v').Split('.')[0])
$nodeArgs = @('--no-warnings')
if ($major -lt 22) { $nodeArgs += '--experimental-websocket' }

$script:fails = 0
function Check([bool] $ok, [string] $what, [string] $detail = '') {
  if ($ok) { Write-Host "PASS  $what" } else { Write-Host "FAIL  $what $(if ($detail) { "($detail)" })"; $script:fails++ }
}

$work = New-VeyraTempDir -Prefix 'certdata'
$profileA = Join-Path $work 'profileA'   # install + current
$profileB = Join-Path $work 'profileB'   # off, unreachable, tampered: fresh each time
New-Item -ItemType Directory -Force $profileA | Out-Null

# One run: optional feed stand-in (mode), Veyra with a NetLog, the CDP driver for |phase|.
function Invoke-Run([string] $phase, [string] $profileRoot, [string] $feedMode, [int] $hold = 0, [int] $minUpdaterChecks = 0) {
  $cdp = Get-FreePort
  $page = Get-FreePort
  $feedPort = Get-FreePort
  $netlog = Join-Path $work "$phase.netlog.json"
  $requests = Join-Path $work "$phase.requests.txt"
  $status = Join-Path $work "$phase.status.json"
  Set-Content -LiteralPath $requests -Value '' -NoNewline
  $feed = $null
  if ($feedMode) {
    $feed = Start-Process -FilePath 'node' -ArgumentList @("`"$(Join-Path $PSScriptRoot 'certdata_feed.mjs')`"", $feedPort, $feedMode, "`"$requests`"") -PassThru -WindowStyle Hidden
    # (Windows PowerShell does not quote arguments with spaces itself.) Up once it answers.
    $up = $false
    for ($i = 0; $i -lt 40 -and -not $up; $i++) {
      Start-Sleep -Milliseconds 250
      try { $c = [System.Net.Sockets.TcpClient]::new('127.0.0.1', $feedPort); $c.Close(); $up = $true } catch { }
    }
    Check $up "$phase`: feed stand-in listens on 127.0.0.1:$feedPort"
  }
  $extra = @("--veyra-test-remote-debugging-port=$cdp", '--disable-backgrounding-occluded-windows', '--veyra-shields-no-update',
    '--veyra-start-url=about:blank', '--veyra-certdata-test-first-check=2', "--log-net-log=$netlog", '--net-log-capture-mode=Default')
  # 'off' has no update server; 'unreachable' one whose port nobody listens on.
  if ($phase -ne 'off') { $extra += "--veyra-update-feed=http://127.0.0.1:$feedPort/" }
  $run = Start-VeyraIsolated -ExePath $exe -ProfileRoot $profileRoot -ExtraArgs $extra
  $code = 1
  try {
    Assert-VeyraProfileIsolated -Launch $run -ProfileRoot $profileRoot
    Check ($null -ne (Wait-VeyraWindow -Launch $run -TimeoutSec 60)) "$phase`: window opens"
    & node @nodeArgs (Join-Path $PSScriptRoot 'certdata_cdp.mjs') $cdp $page $phase $status $hold | Out-Host
    $code = $LASTEXITCODE
  } finally {
    $how = Stop-VeyraIsolated -Launch $run
    Write-Host "INFO  $phase`: browser stopped ($how)"
    if ($feed) { Stop-Process -Id $feed.Id -Force -ErrorAction SilentlyContinue }
  }
  if ($code -ne 0) { $script:fails++ }
  & node (Join-Path $PSScriptRoot 'certdata_netlog.mjs') $netlog $phase $minUpdaterChecks | Out-Host
  if ($LASTEXITCODE -ne 0) { $script:fails++ }
  return @(Get-Content -LiteralPath $requests | Where-Object { $_ })
}

function Get-VersionDirs([string] $dir) {
  if (-not (Test-Path -LiteralPath $dir)) { return @() }
  return @(Get-ChildItem -LiteralPath $dir -Directory | ForEach-Object Name)
}

try {
  # 1: no update server.
  $req = Invoke-Run 'off' $profileB ''
  Remove-VeyraTempDir $profileB | Out-Null

  # 2: feed down.
  $req = Invoke-Run 'unreachable' $profileB ''
  Check ((Get-VersionDirs (Join-Path $profileB 'CertificateRevocation')).Count -eq 0) 'unreachable: no CRLSet folder created'
  Remove-VeyraTempDir $profileB | Out-Null

  # 3: install from the feed; hold for Chromium's own component check.
  $req = Invoke-Run 'install' $profileA 'good' 75 1
  Write-Host "INFO  install: feed requests: $($req -join '; ')"
  Check (($req -contains 'GET /certdata/index.json 200') -and
         ($req -contains 'GET /certdata/hfnkpimlhhgieaddgfemjhofmfblmnib_10990.crx3 200') -and
         ($req -contains 'GET /certdata/efniojlnjndmcbiieegkicadnoecjjef_1863.crx3 200')) 'install: index and both files fetched from the feed'
  Check (Test-Path -LiteralPath (Join-Path $profileA 'CertificateRevocation\10990\crl-set') -PathType Leaf) 'install: <root>\CertificateRevocation\10990\crl-set on disk'
  Check (Test-Path -LiteralPath (Join-Path $profileA 'CertificateRevocation\10990\manifest.json') -PathType Leaf) 'install: CRLSet manifest.json on disk'
  Check (Test-Path -LiteralPath (Join-Path $profileA 'PKIMetadata\1863\ct_config.pb') -PathType Leaf) 'install: <root>\PKIMetadata\1863\ct_config.pb on disk'
  Check (-not (Test-Path -LiteralPath (Join-Path $profileA 'CertificateRevocation\.veyra-staging'))) 'install: no staging folder left'
  $crl = Get-Item -LiteralPath (Join-Path $profileA 'CertificateRevocation\10990\crl-set') -ErrorAction SilentlyContinue
  Check ($crl -and $crl.Length -eq 33572) 'install: crl-set is the signed file (33572 bytes)' "$(if ($crl) { $crl.Length })"

  # 4: restart: Chromium loads them; nothing downloaded again.
  $req = Invoke-Run 'current' $profileA 'good'
  Write-Host "INFO  current: feed requests: $($req -join '; ')"
  Check (($req.Count -ge 1) -and (@($req | Where-Object { $_ -notmatch '^GET /certdata/index\.json 200$' }).Count -eq 0)) 'current: only index.json requested'
  Check ((Get-VersionDirs (Join-Path $profileA 'CertificateRevocation')) -contains '10990') 'current: CRLSet 10990 kept by Chromium'

  # 5: tampered files.
  $req = Invoke-Run 'tampered' $profileB 'tampered'
  Write-Host "INFO  tampered: feed requests: $($req -join '; ')"
  Check ((Get-VersionDirs (Join-Path $profileB 'CertificateRevocation')).Count -eq 0) 'tampered: nothing in CertificateRevocation'
  Check ((Get-VersionDirs (Join-Path $profileB 'PKIMetadata')).Count -eq 0) 'tampered: nothing in PKIMetadata'
} finally {
  if ($KeepProfiles) { Write-Host "Kept: $work" } else { [void](Remove-VeyraTempDir $work) }
}

Write-Host ("Certificate data end-to-end: {0}" -f $(if ($script:fails) { "FAIL ($($script:fails))" } else { 'PASS' }))
exit $(if ($script:fails) { 1 } else { 0 })
