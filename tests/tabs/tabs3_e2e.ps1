<#
.SYNOPSIS
  Tabs pack 3: closing a tab shows the tab used before it (TAB-019), "Never sleep this tab" (MEM-009), a tab's name
  wins over every page title change (TAB-014), clean shorter titles (TAB-018), the auto-hiding sidebar (VT-006) and
  closing the last tab keeping the window (TAB-001). Driven by tabs3_cdp.mjs over the test-only CDP port (bridge
  calls, DevTools input into the sidebar page and sidebar.autoHideTest's simulated pointer; never OS input), one
  fresh isolated profile, two runs (the second after a restart: names, pinned and kept-awake tabs come back).

.EXAMPLE
  ./tests/tabs/tabs3_e2e.ps1 -ExePath E:\veyra_wt\tabs3\app\Release\veyra.exe -WorkDir E:\veyra_wt\tmp -ShotsDir E:\veyra_wt\tmp\tabs3-shots
#>
[CmdletBinding()]
param(
  [string] $ExePath = '',
  [string] $WorkDir = '',
  [string] $ShotsDir = ''
)

$ErrorActionPreference = 'Stop'
Import-Module (Join-Path $PSScriptRoot '..\security\VeyraTestCommon.psm1') -Force

$exe = Resolve-VeyraExe $ExePath
if ($WorkDir) {
  $profileRoot = Join-Path $WorkDir ('tabs3-' + [guid]::NewGuid().ToString('N').Substring(0, 8))
  New-Item -ItemType Directory -Path $profileRoot -Force | Out-Null
} else {
  $profileRoot = New-VeyraTempDir -Prefix 'tabs3'
}
if ($ShotsDir) { New-Item -ItemType Directory -Path $ShotsDir -Force | Out-Null }
$major = [int]((& node --version).TrimStart('v').Split('.')[0])
$nodeArgs = @()
if ($major -lt 22) { $nodeArgs += '--experimental-websocket' }

$code = 0
foreach ($phase in @('one', 'two')) {
  $l = [System.Net.Sockets.TcpListener]::new([System.Net.IPAddress]::Loopback, 0)
  $l.Start(); $port = $l.LocalEndpoint.Port; $l.Stop()
  $launch = Start-VeyraIsolated -ExePath $exe -ProfileRoot $profileRoot -ExtraArgs @("--veyra-test-remote-debugging-port=$port",
    '--veyra-shields-no-update', '--disable-features=CalculateNativeWinOcclusion', '--disable-backgrounding-occluded-windows')
  try {
    Assert-VeyraProfileIsolated -Launch $launch -ProfileRoot $profileRoot
    Write-Host "Run $phase"
    $shotArgs = @()
    if ($ShotsDir) { $shotArgs = @($ShotsDir) }
    & node @nodeArgs --no-warnings (Join-Path $PSScriptRoot 'tabs3_cdp.mjs') $port win $phase $launch.Process.Id @shotArgs
    if ($LASTEXITCODE -ne 0) { $code = 1 }
    if ($phase -eq 'one') {
      # The window closed itself (window.close): the app quits and the session is saved.
      if (-not $launch.Process.WaitForExit(15000)) {
        Write-Host 'FAIL  the app did not quit after its window closed'; $code = 1
        $log = Join-Path $profileRoot 'veyra_debug.log'
        if (Test-Path -LiteralPath $log) {
          Get-Content -LiteralPath $log | Where-Object { $_ -match 'clos|quit|CanClose|window' } | Select-Object -Last 25 | ForEach-Object { Write-Host "  log: $_" }
        }
      }
      else { Write-Host 'PASS  the app quit after its window closed' }
    }
  } finally {
    [void](Stop-VeyraIsolated -Launch $launch)
  }
  if ($code -ne 0) { break }
}
[void](Remove-VeyraTempDir $profileRoot)
Write-Host ("Tabs pack 3 end-to-end check: " + $(if ($code -eq 0) { 'PASS' } else { 'FAIL' }))
exit $code
