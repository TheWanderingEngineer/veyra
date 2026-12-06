<#
.SYNOPSIS
  Tabs pack end to end on a fresh, isolated profile, fully offline. Covers: TAB-008 (hover cards with pictures of the
  active, a background and a sleeping tab; capture cost), TAB-011 (Ctrl-click, Shift-click, Esc, the adapted menu,
  bulk group / move to a new window / close, dragging two tabs), TAB-012 ("Already open": Switch / Keep both, "Close
  duplicate tabs"), WIN-007 (focus mode on, hover peek, off), plus the browser's idle CPU afterwards.

.DESCRIPTION
  Starts veyra.exe with the test-only CDP port and runs tabsplus_cdp.mjs against the sidebar page (DevTools Input
  events into the sidebar, never OS input; pages from a loopback server the script starts). Then samples the CPU time
  of the whole Veyra process tree for -IdleSec seconds with nothing happening. -ShotsDir saves sidebar screenshots
  and whole-window ones (tabsplus_shot.ps1, PrintWindow of the test window). -WorkDir puts the profile there instead
  of %TEMP%.

.EXAMPLE
  ./tests/tabs/tabsplus_e2e.ps1 -ExePath E:\veyra_wt\tabsplus\app\Release\veyra.exe -ShotsDir E:\veyra_wt\tabsplus-shots -WorkDir E:\veyra_wt\tmp
#>
[CmdletBinding()]
param(
  [string] $ExePath = '',
  [string] $ShotsDir = '',
  [string] $WorkDir = '',
  [int] $Port = 0,
  [int] $IdleSec = 10,
  [switch] $KeepProfile
)

$ErrorActionPreference = 'Stop'
Import-Module (Join-Path $PSScriptRoot '..\security\VeyraTestCommon.psm1') -Force

$exe = Resolve-VeyraExe $ExePath
if (-not $Port) {
  $l = [System.Net.Sockets.TcpListener]::new([System.Net.IPAddress]::Loopback, 0)
  $l.Start(); $Port = $l.LocalEndpoint.Port; $l.Stop()
}
if ($WorkDir) {
  $profileRoot = Join-Path $WorkDir ('tabsplus-' + [guid]::NewGuid().ToString('N').Substring(0, 8))
  New-Item -ItemType Directory -Path $profileRoot -Force | Out-Null
} else {
  $profileRoot = New-VeyraTempDir -Prefix 'tabsplus'
}
Write-Host "Profile: $profileRoot (CDP port $Port)"
$major = [int]((& node --version).TrimStart('v').Split('.')[0])
$nodeArgs = @()
if ($major -lt 22) { $nodeArgs += '--experimental-websocket' }

$extra = @("--veyra-test-remote-debugging-port=$Port", '--disable-features=CalculateNativeWinOcclusion')
$launch = Start-VeyraIsolated -ExePath $exe -ProfileRoot $profileRoot -ExtraArgs $extra
$code = 1
try {
  Assert-VeyraProfileIsolated -Launch $launch -ProfileRoot $profileRoot
  & node @nodeArgs --no-warnings (Join-Path $PSScriptRoot 'tabsplus_cdp.mjs') $Port win $launch.Pid $ShotsDir
  $code = $LASTEXITCODE
  # Idle CPU: the whole tree, nothing happening (the windows stay open).
  Start-Sleep -Seconds 3
  # Per process (one that exits or starts in between counts from 0).
  $a = @{}
  foreach ($p in @(Get-VeyraProcessTree -Launch $launch)) { $a[$p.Pid] = $p.CpuTime100ns }
  Start-Sleep -Seconds $IdleSec
  $b = @(Get-VeyraProcessTree -Launch $launch)
  $used = 0
  foreach ($p in $b) { $used += $p.CpuTime100ns - $(if ($a.ContainsKey($p.Pid)) { $a[$p.Pid] } else { 0 }) }
  $pct = ($used / 1e7) / $IdleSec * 100 / [Environment]::ProcessorCount
  Write-Host ("INFO  idle CPU over {0} s: {1:N2}% of the machine ({2:N0} ms CPU, {3} processes, {4} logical CPUs)" -f $IdleSec, $pct, ($used / 1e4), $b.Count, [Environment]::ProcessorCount)
  $log = Join-Path $profileRoot 'veyra_debug.log'
  if (Test-Path $log) { Select-String -Path $log -Pattern 'TABSPLUS' | Select-Object -Last 12 | ForEach-Object { Write-Host ("LOG   " + ($_.Line -replace '^.*\] ', '')) } }
} finally {
  [void](Stop-VeyraIsolated -Launch $launch)
  if (-not $KeepProfile) { [void](Remove-VeyraTempDir $profileRoot) }
}
Write-Host ("Tabs pack end-to-end check: " + $(if ($code -eq 0) { 'PASS' } else { 'FAIL' }))
exit $code
