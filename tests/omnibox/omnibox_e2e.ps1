<#
.SYNOPSIS
  Omnibox end-to-end check against a local fixture engine. Covers: OMN-006 (keyword search, keyword mode chip,
  Tab/Space/Backspace), OMN-007 (suggestions can be disabled; nothing is requested then), INC-005 (no suggestion
  requests from a private window by default), OMN-003 (remote suggestions arrive, no cookies sent, typed addresses
  never sent), OMN-004 (local suggestion latency, reported), OMN-009 (Shift+Delete), OMN-010 (quick answer row).

.DESCRIPTION
  Starts tests/omnibox/fixture_server.mjs (node) on 127.0.0.1 with an ephemeral port, then runs
  veyra.exe --veyra-omnibox-test=http://127.0.0.1:<port> with a fresh isolated profile. The browser points its
  default engine and a keyword engine ("fx2") at the fixture before anything is typed, so no real search engine is
  contacted, and drives the sidebar's address field with synthetic DOM events (app/core/omnibox_selftest.cc).
  Pass = "OMNIBOXTEST RESULT PASS" in the debug log AND the fixture's request log shows:
    - suggestion requests for "alphaon" (default engine) and "kittens" (keyword engine, chip mode);
    - none for "betaoff" (suggestions off), "gammapriv" (private window) or "secret-host.example" (an address);
    - no Cookie header on any suggestion request, although the fixture's pages set a cookie;
    - the keyword search page /two?q=omnicats was loaded.

.EXAMPLE
  ./tests/omnibox/omnibox_e2e.ps1 -ExePath out\win-x64-dev\app\Release\veyra.exe -WorkDir D:\VeyraCache\omni
#>
[CmdletBinding()]
param(
  [string] $ExePath = '',
  [string] $WorkDir = '',
  [int] $TimeoutSec = 150,
  [switch] $KeepProfile
)

$ErrorActionPreference = 'Stop'
Import-Module (Join-Path $PSScriptRoot '..\security\VeyraTestCommon.psm1') -Force

$exe = Resolve-VeyraExe $ExePath
if ($WorkDir) {
  $profileRoot = Join-Path $WorkDir ('omnibox-test-' + [guid]::NewGuid().ToString('N').Substring(0, 8))
  New-Item -ItemType Directory -Path $profileRoot -Force | Out-Null
} else {
  $profileRoot = New-VeyraTempDir -Prefix 'omnibox'
}
Write-Host "Profile: $profileRoot"

$fixtureLog = Join-Path $profileRoot 'fixture-requests.jsonl'
$portFile = Join-Path $profileRoot 'fixture-port.txt'
$node = (Get-Command node -ErrorAction Stop).Source
$fixture = Start-Process -FilePath $node -PassThru -WindowStyle Hidden -ArgumentList @(
  ('"' + (Join-Path $PSScriptRoot 'fixture_server.mjs') + '"'), '--log', ('"' + $fixtureLog + '"'),
  '--port-file', ('"' + $portFile + '"'))
$ok = $false
try {
  $deadline = [DateTime]::UtcNow.AddSeconds(15)
  while (-not (Test-Path -LiteralPath $portFile) -and [DateTime]::UtcNow -lt $deadline) { Start-Sleep -Milliseconds 100 }
  if (-not (Test-Path -LiteralPath $portFile)) { throw 'fixture server did not start' }
  $port = (Get-Content -LiteralPath $portFile -Raw).Trim()
  $base = "http://127.0.0.1:$port"
  Write-Host "Fixture: $base"

  $launch = Start-VeyraIsolated -ExePath $exe -ProfileRoot $profileRoot -ExtraArgs @("--veyra-omnibox-test=$base")
  Assert-VeyraProfileIsolated -Launch $launch -ProfileRoot $profileRoot
  if (-not $launch.Process.WaitForExit($TimeoutSec * 1000)) {
    Write-Warning "Timed out after $TimeoutSec s; stopping the launched browser"
    [void](Stop-VeyraIsolated -Launch $launch)
  }
  $exitCode = $launch.Process.ExitCode

  $log = Join-Path $profileRoot 'veyra_debug.log'
  $lines = @()
  if (Test-Path -LiteralPath $log) {
    $lines = @(Select-String -LiteralPath $log -Pattern 'OMNIBOXTEST ' | ForEach-Object {
        $line = $_.Line
        $line.Substring($line.IndexOf('OMNIBOXTEST'))
      })
  }
  $lines | ForEach-Object { Write-Host $_ }
  $browserOk = [bool]($lines | Where-Object { $_ -eq 'OMNIBOXTEST RESULT PASS' }) -and $exitCode -eq 0

  # The fixture's view of what was requested.
  $requests = @()
  if (Test-Path -LiteralPath $fixtureLog) {
    $requests = @(Get-Content -LiteralPath $fixtureLog | Where-Object { $_ } | ForEach-Object { $_ | ConvertFrom-Json })
  }
  $suggest = @($requests | Where-Object { $_.path -eq '/suggest' -or $_.path -eq '/two-suggest' })
  Write-Host ("Fixture saw {0} requests, {1} suggestion requests" -f $requests.Count, $suggest.Count)
  $checks = [ordered]@{
    'fixture: alphaon suggested (default engine)'   = [bool]($suggest | Where-Object { $_.path -eq '/suggest' -and $_.q -eq 'alphaon' })
    'fixture: kittens suggested (keyword engine)'   = [bool]($suggest | Where-Object { $_.path -eq '/two-suggest' -and $_.q -eq 'kittens' })
    'fixture: "fx2 omnicats" sent only "omnicats" to the keyword engine' = -not [bool]($suggest | Where-Object { $_.q -like 'fx2 *' })
    'fixture: nothing for betaoff (disabled)'       = -not [bool]($requests | Where-Object { $_.q -like '*betaoff*' })
    'fixture: nothing for gammapriv (private)'      = -not [bool]($requests | Where-Object { $_.q -like '*gammapriv*' })
    'fixture: typed address never sent'             = -not [bool]($requests | Where-Object { $_.q -like '*secret-host*' })
    'fixture: "=2^10" answered locally, not sent'   = -not [bool]($requests | Where-Object { $_.q -like '=*' })
    'fixture: keyword search typed in full suggests from the keyword engine' = [bool]($suggest | Where-Object { $_.path -eq '/two-suggest' -and $_.q -eq 'omnicats' })
    'fixture: no cookies on suggestion requests'    = -not [bool]($suggest | Where-Object { $_.cookie })
    'fixture: page cookie was set (control)'        = [bool]($requests | Where-Object { $_.path -ne '/suggest' -and $_.path -ne '/two-suggest' -and $_.cookie })
    'fixture: keyword search page loaded'           = [bool]($requests | Where-Object { $_.path -eq '/two' -and $_.q -eq 'omnicats' })
  }
  $fixtureOk = $true
  foreach ($k in $checks.Keys) {
    Write-Host ("{0}: {1}" -f $k, $(if ($checks[$k]) { 'PASS' } else { 'FAIL' }))
    if (-not $checks[$k]) { $fixtureOk = $false }
  }
  $ok = $browserOk -and $fixtureOk
} finally {
  if ($fixture -and -not $fixture.HasExited) { Stop-Process -Id $fixture.Id -Force -ErrorAction SilentlyContinue }
}
Write-Host ("Omnibox end-to-end check: " + $(if ($ok) { 'PASS' } else { 'FAIL' }))
if (-not $KeepProfile) { [void](Remove-VeyraTempDir $profileRoot) }
exit $(if ($ok) { 0 } else { 1 })
