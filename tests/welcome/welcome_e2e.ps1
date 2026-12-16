<#
.SYNOPSIS
  End-to-end check of the first-run welcome page. Covers: ONB-001 (shown once for a new profile, every step,
  never again, reopened on demand, never for a profile that existed before).

.DESCRIPTION
  Four starts of the build's veyra.exe with the test-only loopback CDP port (tests/welcome/welcome_cdp.mjs):
    1. a new profile with --veyra-welcome-test (test builds open the page only with it): the steps;
    2. the same profile again: not shown; the command opens it on demand;
    3. another new profile without the switch: the prefs exist but no welcome decision, like a profile of 0.3.x;
    4. that profile with the switch (an update to this version): not shown.
  --veyra-import-roots-test points at an empty folder (the import step never looks at the real browsers).
  Each window appears on screen while it runs (about a minute in all).
#>
[CmdletBinding()]
param(
  [string] $ExePath = '',
  [string] $ShotsDir = ''
)

$ErrorActionPreference = 'Stop'
Import-Module (Join-Path $PSScriptRoot '..\security\VeyraTestCommon.psm1') -Force
$exe = Resolve-VeyraExe $ExePath
$major = [int]((& node --version).TrimStart('v').Split('.')[0])
$nodeArgs = @()
if ($major -lt 22) { $nodeArgs += '--experimental-websocket' }

function Invoke-Phase([string] $Root, [string] $Phase, [bool] $Switch) {
  $l = [System.Net.Sockets.TcpListener]::new([System.Net.IPAddress]::Loopback, 0)
  $l.Start(); $port = $l.LocalEndpoint.Port; $l.Stop()
  $browsers = Join-Path $Root 'browsers'
  $null = New-Item -ItemType Directory -Force $browsers
  $extra = @("--veyra-test-remote-debugging-port=$port", '--disable-backgrounding-occluded-windows', "--veyra-import-roots-test=$browsers")
  if ($Switch) { $extra += '--veyra-welcome-test' }
  $launch = Start-VeyraIsolated -ExePath $exe -ProfileRoot $Root -ExtraArgs $extra
  try {
    $null = Assert-VeyraProfileIsolated -Launch $launch -ProfileRoot $Root -TimeoutSec 40
    if (-not (Wait-VeyraWindow -Launch $launch -TimeoutSec 60)) { throw 'no window' }
    & node @nodeArgs --no-warnings (Join-Path $PSScriptRoot 'welcome_cdp.mjs') $port win $Phase $ShotsDir | Out-Host
    return $LASTEXITCODE
  } finally {
    [void](Stop-VeyraIsolated -Launch $launch)
  }
}

$a = New-VeyraTempDir -Prefix 'welcome-a'
$b = New-VeyraTempDir -Prefix 'welcome-b'
$code = 0
try {
  if (Invoke-Phase $a 'fresh' $true) { $code = 1 }
  if (Invoke-Phase $a 'again' $true) { $code = 1 }
  if (Invoke-Phase $b 'plain' $false) { $code = 1 }
  if (Invoke-Phase $b 'existing' $true) { $code = 1 }
} finally {
  [void](Remove-VeyraTempDir $a)
  [void](Remove-VeyraTempDir $b)
}
exit $code
