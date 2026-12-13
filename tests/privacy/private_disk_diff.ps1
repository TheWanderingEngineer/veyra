<#
.SYNOPSIS
  Private browsing disk check. Covers: INC-001 (nothing written to disk), INC-002 (data destroyed with the last
  private window), INC-003 (new tab page works and is marked private), INC-007 (third-party cookies blocked).

.DESCRIPTION
  Runs veyra.exe --veyra-private-test=<token> with a fresh isolated profile. Inside the browser
  (VeyraWindow::RunPrivateTestStep) the first, normal window:
    1. snapshots every file of the user data directory (paths, sizes, modification times);
    2. opens a private window on a page of the built-in loopback fixture server
       (http://127.0.0.1:<port>/page?...&veyra_private_test=<token>, app/core/test_fixtures.cc; its response
       sets a cookie and is cacheable) and writes a cookie, localStorage, sessionStorage, IndexedDB and Cache
       Storage entry named after the token and registers a service worker (its script URL names the token);
    3. checks the cookie exists in the private (in-memory) cookie store, that the private tab uses the
       private context, that third-party cookies are blocked and that veyra://newtab/ loads in the private
       window with its private marker;
    4. closes the private window, checks the private context was released, diffs the directory against the
       snapshot (no file added, changed or removed) and scans every file for the token (history.db and
       session.db included);
    5. opens a second private window and checks it starts with an empty cookie store, then quits.
  After the app has exited this script scans the profile for the token once more (catches anything written
  at shutdown) and fails unless the log says "PRIVATETEST RESULT PASS".

  Offline: no external website is contacted (TST-004; tests/privacy/selftest_offline.ps1 checks that).

.EXAMPLE
  ./tests/privacy/private_disk_diff.ps1 -ExePath out\win-x64-dev\app\Release\veyra.exe
#>
[CmdletBinding()]
param(
  # Default: out\win-x64-release\app\Release\veyra.exe relative to the repo root.
  [string] $ExePath = '',
  # Parent folder for the temporary profile (default: the system temp folder).
  [string] $WorkDir = '',
  [int] $TimeoutSec = 120,
  [switch] $KeepProfile
)

$ErrorActionPreference = 'Stop'
Import-Module (Join-Path $PSScriptRoot '..\security\VeyraTestCommon.psm1') -Force

$exe = Resolve-VeyraExe $ExePath
$token = 'vpt' + [guid]::NewGuid().ToString('N').Substring(0, 20)
if ($WorkDir) {
  $profileRoot = Join-Path $WorkDir ('private-test-' + [guid]::NewGuid().ToString('N').Substring(0, 8))
  New-Item -ItemType Directory -Path $profileRoot -Force | Out-Null
} else {
  $profileRoot = New-VeyraTempDir -Prefix 'private'
}
Write-Host "Profile: $profileRoot"

$launch = Start-VeyraIsolated -ExePath $exe -ProfileRoot $profileRoot -ExtraArgs @("--veyra-private-test=$token")
Assert-VeyraProfileIsolated -Launch $launch -ProfileRoot $profileRoot
[void](Get-VeyraProcessTree -Launch $launch)
if (-not $launch.Process.WaitForExit($TimeoutSec * 1000)) {
  Write-Warning "Timed out after $TimeoutSec s; stopping the launched browser"
  [void](Stop-VeyraIsolated -Launch $launch)
}

$log = Join-Path $profileRoot 'veyra_debug.log'
$lines = @()
if (Test-Path -LiteralPath $log) {
  $lines = @(Select-String -LiteralPath $log -Pattern 'PRIVATETEST' | ForEach-Object {
      $_.Line.Substring($_.Line.IndexOf('PRIVATETEST'))
    })
}
$lines | ForEach-Object { Write-Host $_ }
$inApp = [bool]($lines | Where-Object { $_ -eq 'PRIVATETEST RESULT PASS' })

# Post-exit token scan (ASCII and UTF-16LE), the debug log excepted (it names the test URL).
$needles = @([System.Text.Encoding]::ASCII.GetBytes($token), [System.Text.Encoding]::Unicode.GetBytes($token))
function Test-FileHasToken([string] $Path) {
  try { $bytes = [System.IO.File]::ReadAllBytes($Path) } catch { return $false }
  foreach ($n in $needles) {
    $first = $n[0]
    $limit = $bytes.Length - $n.Length
    for ($i = [Array]::IndexOf($bytes, $first); $i -ge 0 -and $i -le $limit; $i = [Array]::IndexOf($bytes, $first, $i + 1)) {
      $match = $true
      for ($j = 1; $j -lt $n.Length; $j++) { if ($bytes[$i + $j] -ne $n[$j]) { $match = $false; break } }
      if ($match) { return $true }
    }
  }
  return $false
}
$hits = @(Get-ChildItem -LiteralPath $profileRoot -Recurse -File -Force |
    Where-Object { $_.FullName -ne $log -and $_.Length -lt 256MB -and (Test-FileHasToken $_.FullName) } |
    ForEach-Object { $_.FullName.Substring($profileRoot.Length + 1) })
foreach ($h in $hits) { Write-Host "Token found after exit in: $h" }

$ok = $inApp -and $hits.Count -eq 0
Write-Host ("INC-001 private disk check: " + ($(if ($ok) { 'PASS' } else { 'FAIL' })) +
  " (in-app result: $(if ($inApp) { 'PASS' } else { 'FAIL/missing' }), files with the token after exit: $($hits.Count))")
if (-not $KeepProfile) { [void](Remove-VeyraTempDir $profileRoot) }
exit $(if ($ok) { 0 } else { 1 })
