<#
.SYNOPSIS
  Crash sweep over about 25 heavy live sites (Windows; REL-012): fast tab switching, hover cards, sleep and wake,
  close and reopen, then a restart that must bring every tab back. Fails when the browser process dies, a tab
  crashes ("Page crashed") or tabs are lost. Needs the internet. tests/stability/sweep_cdp.mjs drives it.

.DESCRIPTION
  One fresh profile, the test-only CDP port, never OS input. Afterwards the profile's veyra_debug.log is searched
  for renderer and GPU process deaths (reported as INFO with the lines: a renderer that died while the page was
  hidden or asleep does not show a crashed page). No crash_reporter.cfg is added: Crashpad writes no reports.

.EXAMPLE
  ./tests/stability/sweep_e2e.ps1 -ExePath E:\veyra_wt\stab\app\Release\veyra.exe -WorkDir E:\veyra_wt\tmp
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
  $profileRoot = Join-Path $WorkDir ('sweep-' + [guid]::NewGuid().ToString('N').Substring(0, 8))
  New-Item -ItemType Directory -Path $profileRoot -Force | Out-Null
} else {
  $profileRoot = New-VeyraTempDir -Prefix 'sweep'
}
$stateFile = Join-Path $profileRoot 'sweep-state.json'
Write-Host "Profile: $profileRoot"
$major = [int]((& node --version).TrimStart('v').Split('.')[0])
$nodeArgs = @()
if ($major -lt 22) { $nodeArgs += '--experimental-websocket' }

$failed = 0
try {
  foreach ($phase in @('sweep', 'restore')) {
    $port = Get-FreePort
    $extra = @("--veyra-test-remote-debugging-port=$port", '--disable-features=CalculateNativeWinOcclusion',
      '--disable-backgrounding-occluded-windows')
    Write-Host "--- $phase (CDP port $port)"
    $launch = Start-VeyraIsolated -ExePath $exe -ProfileRoot $profileRoot -ExtraArgs $extra
    try {
      if ($phase -eq 'sweep') { Assert-VeyraProfileIsolated -Launch $launch -ProfileRoot $profileRoot }
      & node @nodeArgs --no-warnings (Join-Path $PSScriptRoot 'sweep_cdp.mjs') $port win $phase $stateFile | ForEach-Object { Write-Host $_ }
      if ($LASTEXITCODE -ne 0) { $failed++ }
      if (-not $launch.Process.WaitForExit(45000)) { Write-Host 'FAIL  the browser did not quit'; $failed++ }
      elseif ($launch.Process.ExitCode -ne 0) { Write-Host "FAIL  the browser exited with code $($launch.Process.ExitCode)"; $failed++ }
    } finally {
      [void](Stop-VeyraIsolated -Launch $launch)
    }
    if ($failed) { break }
  }
  $log = Get-ChildItem -LiteralPath $profileRoot -Recurse -Filter 'veyra_debug.log' -ErrorAction SilentlyContinue | Select-Object -First 1
  if ($log) {
    $deaths = Select-String -LiteralPath $log.FullName -Pattern 'renderer terminated|Renderer of tab|Render process|GPU process|crashed|Unexpected close of tab' |
      ForEach-Object { $_.Line }
    if ($deaths) { $deaths | Select-Object -First 20 | ForEach-Object { Write-Host "INFO  log: $_" } }
    else { Write-Host 'INFO  log: no process deaths logged' }
  }
} finally {
  if (-not $KeepProfile -and $failed -eq 0) { [void](Remove-VeyraTempDir $profileRoot) }
}
if ($failed -eq 0) { Write-Host 'Crash sweep (Windows): PASS'; exit 0 }
Write-Host "Crash sweep (Windows): FAIL (profile kept: $profileRoot)"
exit 1
