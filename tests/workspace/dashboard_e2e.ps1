<#
.SYNOPSIS
  The Dashboard page end to end on a fresh, isolated profile, offline (WRK-005): dashboard.fetch's rules, the page
  (picker, edit mode: drag, resize, keys, remove, undo; the name), live widgets on a local fixture server (a part
  of a page, a feed found from its page, a JSON value; their changes), and everything kept across a reload and a
  restart.

.DESCRIPTION
  Starts tests/workspace/dashboard_server.mjs (loopback) and two runs of veyra.exe on one profile with the test-only
  CDP port, --veyra-test-dashboard-fast (answers reused 1 s instead of 60 s), the Shields test rule
  ||ads.dashboard.test^ and *.test mapped to 127.0.0.1 (a public-looking name for the redirect check). Driven by
  dashboard_cdp.mjs (bridge commands and DevTools Input events, never OS input):
    main     everything above; ends by setting the startup mode to "continue" and quitting.
    restart  the dashboard's tab comes back with its widgets and their last values.
    look     the layout check (layout_check.mjs) of the Dashboard (every widget kind, the widget menu, edit mode,
             settings sheets, the picker, the starter layouts) and the Pomodoro page (idle, running, its settings
             sheet) in the light and dark themes; -ShotsDir keeps the screenshots.
  -Live also checks the real Open-Meteo, Frankfurter and Coinbase answers (needs the internet).
  -WorkDir puts the profile there instead of %TEMP%.

.EXAMPLE
  ./tests/workspace/dashboard_e2e.ps1 -ExePath E:\veyra_wt\dashboard\app\Release\veyra.exe -WorkDir E:\veyra_wt\tmp
#>
[CmdletBinding()]
param(
  [string] $ExePath = '',
  [string] $WorkDir = '',
  [switch] $Live,
  [switch] $KeepProfile,
  # The look phase's screenshots (Dashboard and Pomodoro, light and dark) go here when given.
  [string] $ShotsDir = '',
  [string[]] $Phases = @('main', 'restart', 'look')
)

$ErrorActionPreference = 'Stop'
Import-Module (Join-Path $PSScriptRoot '..\security\VeyraTestCommon.psm1') -Force

$exe = Resolve-VeyraExe $ExePath
function Get-FreePort {
  $l = [System.Net.Sockets.TcpListener]::new([System.Net.IPAddress]::Loopback, 0)
  $l.Start(); $p = $l.LocalEndpoint.Port; $l.Stop(); return $p
}
if ($WorkDir) {
  $profileRoot = Join-Path $WorkDir ('dashboard-' + [guid]::NewGuid().ToString('N').Substring(0, 8))
  New-Item -ItemType Directory -Path $profileRoot -Force | Out-Null
} else {
  $profileRoot = New-VeyraTempDir -Prefix 'dashboard'
}
Write-Host "Profile: $profileRoot"
$major = [int]((& node --version).TrimStart('v').Split('.')[0])
$nodeArgs = @()
if ($major -lt 22) { $nodeArgs += '--experimental-websocket' }

# The fixture server.
$serverDir = Join-Path $profileRoot 'server'
New-Item -ItemType Directory -Force $serverDir | Out-Null
$portFile = Join-Path $serverDir 'port.txt'
$serverLog = Join-Path $serverDir 'requests.log'
$server = Start-Process -FilePath 'node' -PassThru -WindowStyle Hidden -ArgumentList @(
  "`"$(Join-Path $PSScriptRoot 'dashboard_server.mjs')`"", "`"$portFile`"", "`"$serverLog`"")
for ($i = 0; $i -lt 100 -and -not (Test-Path $portFile); $i++) { Start-Sleep -Milliseconds 100 }
if (-not (Test-Path $portFile)) { throw 'dashboard_server.mjs did not start' }
$fixturePort = (Get-Content $portFile -Raw).Trim()
$rules = Join-Path $PSScriptRoot 'fixtures\dashboard_rules.txt'
if ($Live) { $env:VEYRA_DASH_LIVE = '1' } else { Remove-Item Env:VEYRA_DASH_LIVE -ErrorAction SilentlyContinue }

$codes = @()
$ids = '{}'
try {
  if ($ShotsDir) { $env:VEYRA_SHOTS = $ShotsDir } else { Remove-Item Env:VEYRA_SHOTS -ErrorAction SilentlyContinue }
  foreach ($phase in $Phases) {
    $port = Get-FreePort
    $extra = @("--veyra-test-remote-debugging-port=$port", '--disable-features=CalculateNativeWinOcclusion',
      '--veyra-test-dashboard-fast', "--veyra-test-shields-rules=$rules", '--veyra-shields-no-update',
      '--host-resolver-rules=MAP *.test 127.0.0.1', '--disable-backgrounding-occluded-windows')
    Write-Host "--- phase $phase (CDP port $port, fixtures on $fixturePort)"
    $launch = Start-VeyraIsolated -ExePath $exe -ProfileRoot $profileRoot -ExtraArgs $extra
    $code = 1
    try {
      if ($phase -eq 'main') { Assert-VeyraProfileIsolated -Launch $launch -ProfileRoot $profileRoot }
      $env:VEYRA_WS_IDS = $ids
      & node @nodeArgs --no-warnings (Join-Path $PSScriptRoot 'dashboard_cdp.mjs') $port $fixturePort win $phase | ForEach-Object {
        Write-Host $_
        if ($_ -match '^IDS (.*)$') { $script:ids = $Matches[1] }
      }
      $code = $LASTEXITCODE
      if ($phase -eq 'main') {
        if (-not $launch.Process.WaitForExit(30000)) { Write-Host 'FAIL  the browser did not quit'; $code = 1 }
        # No request reached the server with a cookie, and every one came from the browser (its user agent).
        $lines = @(Get-Content $serverLog | ForEach-Object { $_ | ConvertFrom-Json })
        $withCookie = @($lines | Where-Object { $_.cookie })
        if ($withCookie.Count) { Write-Host "FAIL  $($withCookie.Count) requests carried a cookie"; $code = 1 }
        else { Write-Host "PASS  none of the $($lines.Count) requests to the fixture server carried a cookie" }
        $blocked = @($lines | Where-Object { $_.host -like 'ads.dashboard.test*' })
        if ($blocked.Count) { Write-Host 'FAIL  a request blocked by Shields reached the server'; $code = 1 }
        else { Write-Host 'PASS  the request blocked by Shields never left the browser' }
      }
    } finally {
      [void](Stop-VeyraIsolated -Launch $launch)
    }
    $codes += $code
    if ($code -ne 0) { break }
  }
} finally {
  if ($server -and -not $server.HasExited) { Stop-Process -Id $server.Id -Force -ErrorAction SilentlyContinue }
  Remove-Item Env:VEYRA_WS_IDS -ErrorAction SilentlyContinue
  Remove-Item Env:VEYRA_DASH_LIVE -ErrorAction SilentlyContinue
}
if (-not $KeepProfile) { [void](Remove-VeyraTempDir $profileRoot) }
$ok = ($codes.Count -eq $Phases.Count) -and -not ($codes | Where-Object { $_ -ne 0 })
Write-Host ("Dashboard end-to-end check: " + $(if ($ok) { 'PASS' } else { 'FAIL' }))
exit $(if ($ok) { 0 } else { 1 })
