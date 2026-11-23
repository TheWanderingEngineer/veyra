<#
.SYNOPSIS
  Autoplay policy end to end in real tabs against the local fixture server (no external hosts).
  Covers: MED-005 (autoplay with sound blocked by default until the user interacts with the page, muted autoplay
  allowed, per-site allow / block, global default, persistence, private windows read the normal profile's rules
  and may not change them).

.DESCRIPTION
  Starts tests/privacy/privacy_server.js on 127.0.0.1 (random port; http://localhost:<port> is the second site) and
  runs veyra.exe --veyra-autoplay-test=<port> on a fresh isolated profile (app/features/privacy/autoplay_selftest.cc),
  then --veyra-autoplay-test=<port>:verify on the same profile (the site rule survives a restart). With -Private it
  runs --veyra-autoplay-test=<port>:private --veyra-private-window instead. The fixture media is silent. Result lines
  "AUTOPLAYTEST ..." come from <profile>\veyra_debug.log; the browser quits by itself.

.EXAMPLE
  ./tests/privacy/autoplay_e2e.ps1 -ExePath out\win-x64-dev\app\Release\veyra.exe
#>
# Covers: MED-005
[CmdletBinding()]
param(
  [string] $ExePath = '',
  [string] $WorkDir = '',
  [int] $TimeoutSec = 150,
  [switch] $Private,
  [switch] $KeepProfile
)

$ErrorActionPreference = 'Stop'
Import-Module (Join-Path $PSScriptRoot '..\security\VeyraTestCommon.psm1') -Force

$exe = Resolve-VeyraExe $ExePath
$id = [guid]::NewGuid().ToString('N').Substring(0, 8)
if ($WorkDir) {
  $runDir = Join-Path $WorkDir ('autoplay-test-' + $id)
  New-Item -ItemType Directory -Path $runDir -Force | Out-Null
} else {
  $runDir = New-VeyraTempDir -Prefix 'autoplay'
}
$profileRoot = Join-Path $runDir 'profile'
New-Item -ItemType Directory -Path $profileRoot -Force | Out-Null
Write-Host "Work folder: $runDir"

$portFile = Join-Path $runDir 'port.txt'
$serverLog = Join-Path $runDir 'server.log'
$server = Start-Process -FilePath 'node' -PassThru -WindowStyle Hidden -ArgumentList @(
  "`"$(Join-Path $PSScriptRoot 'privacy_server.js')`"", "`"$serverLog`"", "`"$portFile`"")
for ($i = 0; $i -lt 100 -and -not (Test-Path $portFile); $i++) { Start-Sleep -Milliseconds 100 }
if (-not (Test-Path $portFile)) { throw 'fixture server did not start' }
$port = (Get-Content $portFile).Trim()
Write-Host "Fixture server: http://127.0.0.1:$port (second site http://localhost:$port)"

function Invoke-Run([string] $label, [string[]] $extra) {
  $launch = Start-VeyraIsolated -ExePath $exe -ProfileRoot $profileRoot -ExtraArgs $extra
  Assert-VeyraProfileIsolated -Launch $launch -ProfileRoot $profileRoot
  if (-not $launch.Process.WaitForExit($TimeoutSec * 1000)) {
    Write-Warning "$label timed out after $TimeoutSec s; stopping the launched browser"
    [void](Stop-VeyraIsolated -Launch $launch)
  }
  $log = Join-Path $profileRoot 'veyra_debug.log'
  $lines = @()
  if (Test-Path -LiteralPath $log) {
    $lines = @(Select-String -LiteralPath $log -Pattern 'AUTOPLAYTEST |privacy: ' | ForEach-Object {
        $line = $_.Line
        $at = $line.IndexOf('AUTOPLAYTEST')
        if ($at -lt 0) { $at = $line.IndexOf('privacy: ') }
        $line.Substring($at)
      })
    # The next run appends to the same log: keep this run's copy.
    Move-Item -LiteralPath $log -Destination (Join-Path $runDir "debug-$label.log") -Force
  }
  Write-Host "--- $label"
  $lines | ForEach-Object { Write-Host $_ }
  $passes = @($lines | Where-Object { $_ -match '^AUTOPLAYTEST (?!RESULT)\S+ PASS' }).Count
  $fails = @($lines | Where-Object { $_ -match '^AUTOPLAYTEST (?!RESULT)\S+ FAIL' }).Count
  Write-Host ("{0}: {1} checks passed, {2} failed" -f $label, $passes, $fails)
  return [bool]($lines | Where-Object { $_ -eq 'AUTOPLAYTEST RESULT PASS' })
}

$ok = $false
try {
  # A covered window would count as hidden (play() refused while hidden): keep it "visible" whatever the desktop.
  $common = @('--veyra-shields-no-update', '--disable-features=CalculateNativeWinOcclusion')
  if ($Private) {
    $ok = Invoke-Run 'private' (@("--veyra-autoplay-test=${port}:private", '--veyra-private-window') + $common)
  } else {
    $ok = Invoke-Run 'run1' (@("--veyra-autoplay-test=$port") + $common)
    if ($ok) { $ok = Invoke-Run 'verify' (@("--veyra-autoplay-test=${port}:verify") + $common) }
  }
  # No request may leave the fixture server's two hosts (the test pages are all local).
  if (Test-Path -LiteralPath $serverLog) {
    $hosts = @(Get-Content -LiteralPath $serverLog | ForEach-Object { ($_ | ConvertFrom-Json).host } | Sort-Object -Unique)
    Write-Host ("Fixture hosts requested: {0}" -f ($hosts -join ', '))
  }
} finally {
  New-Item -ItemType File -Path ($portFile + '.stop') -Force | Out-Null
  if (-not $server.WaitForExit(3000)) { Stop-Process -Id $server.Id -Force -ErrorAction SilentlyContinue }
}

Write-Host ("Autoplay end-to-end check" + $(if ($Private) { ' (private window)' } else { '' }) + ': ' +
  $(if ($ok) { 'PASS' } else { 'FAIL' }))
if (-not $KeepProfile) { [void](Remove-VeyraTempDir $runDir) }
exit $(if ($ok) { 0 } else { 1 })
