<#
.SYNOPSIS
  Sleeping tabs end to end, fully offline. Covers: MEM-001 (timeout sleep, placeholder keeps title and favicon,
  wake on activation with the scroll position), MEM-002 (active, pinned, never-sleep site, audible media, edited
  form, beforeunload handler and camera capture stay awake), MEM-003 (simulated memory pressure sleeps the least
  recently used eligible tabs), MEM-004 ("Sleep tab", "Sleep other tabs", tab.sleep on the active tab), INC-001
  (a private window's tabs sleep and wake the same way and its page token never reaches the disk), TAB-005 (the tab
  speaker for audio in a cross-site frame and in a private window, gone when the tab sleeps).

.DESCRIPTION
  Starts tests/memory/memory_server.js (loopback only) and runs veyra.exe --veyra-memory-test=<server> on a fresh,
  isolated profile (app/core/memory_selftest.cc) with Chromium's test switches for autoplay and a fake camera, and
  with occluded windows treated as visible (another app full screen would otherwise defer the pages' media).
  The app writes "MEMTEST ... PASS|FAIL|SKIP" lines and "MEMTEST RESULT PASS|FAIL" to the debug log and exits with
  code 0 only on pass. Afterwards every file of the profile (the debug log excepted) is scanned for the private
  window's page token (ASCII and UTF-16LE). Needs node.js.

.EXAMPLE
  ./tests/memory/memory_e2e.ps1 -ExePath out\win-x64-dev\app\Release\veyra.exe -WorkDir D:\VeyraCache\memtest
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
$id = [guid]::NewGuid().ToString('N').Substring(0, 8)
if ($WorkDir) {
  $root = Join-Path $WorkDir "memory-test-$id"
  New-Item -ItemType Directory -Path $root -Force | Out-Null
} else {
  $root = New-VeyraTempDir -Prefix 'memory'
}
$profileRoot = Join-Path $root 'profile'
New-Item -ItemType Directory -Path $profileRoot -Force | Out-Null
Write-Host "Profile: $profileRoot"

$portFile = Join-Path $root 'port.txt'
$server = Start-Process -FilePath 'node' -ArgumentList @("`"$(Join-Path $PSScriptRoot 'memory_server.js')`"", "`"$portFile`"") `
  -PassThru -WindowStyle Hidden
$ok = $false
try {
  for ($i = 0; $i -lt 50 -and -not (Test-Path $portFile); $i++) { Start-Sleep -Milliseconds 100 }
  if (-not (Test-Path $portFile)) { throw 'test server did not start' }
  $port = (Get-Content $portFile).Trim()
  $base = "http://127.0.0.1:$port/"
  Write-Host "Test pages: $base"

  $launch = Start-VeyraIsolated -ExePath $exe -ProfileRoot $profileRoot -ExtraArgs @(
    "--veyra-memory-test=$base",
    '--autoplay-policy=no-user-gesture-required',
    '--use-fake-ui-for-media-stream',
    '--use-fake-device-for-media-stream',
    '--disable-backgrounding-occluded-windows')
  Assert-VeyraProfileIsolated -Launch $launch -ProfileRoot $profileRoot
  $timedOut = -not $launch.Process.WaitForExit($TimeoutSec * 1000)
  if ($timedOut) {
    Write-Warning "Timed out after $TimeoutSec s; stopping the launched browser"
    [void](Stop-VeyraIsolated -Launch $launch)
  }
  $exitCode = if ($timedOut) { -1 } else { $launch.Process.ExitCode }

  $log = Join-Path $profileRoot 'veyra_debug.log'
  $lines = @()
  if (Test-Path -LiteralPath $log) {
    $lines = @(Get-Content -LiteralPath $log | Where-Object { $_ -match 'MEMTEST ' } |
        ForEach-Object { $_.Substring($_.IndexOf('MEMTEST ')) })
  }
  $lines | ForEach-Object { Write-Host "  $_" }
  $inApp = (-not $timedOut) -and $exitCode -eq 0 -and [bool]($lines | Where-Object { $_ -eq 'MEMTEST RESULT PASS' })

  # The private window's page token must not be on disk (INC-001), the debug log excepted.
  $tokenLine = $lines | Where-Object { $_ -match '^MEMTEST private-token (\w+)$' } | Select-Object -First 1
  $hits = @()
  if ($tokenLine -and $tokenLine -match '^MEMTEST private-token (\w+)$') {
    $token = $Matches[1]
    $needles = @([System.Text.Encoding]::ASCII.GetBytes($token), [System.Text.Encoding]::Unicode.GetBytes($token))
    $hits = @(Get-ChildItem -LiteralPath $profileRoot -Recurse -File -Force |
        Where-Object { $_.FullName -ne $log -and $_.Length -lt 256MB } |
        Where-Object {
          $bytes = $null
          try { $bytes = [System.IO.File]::ReadAllBytes($_.FullName) } catch { return $false }
          foreach ($n in $needles) {
            $limit = $bytes.Length - $n.Length
            for ($i = [Array]::IndexOf($bytes, $n[0]); $i -ge 0 -and $i -le $limit; $i = [Array]::IndexOf($bytes, $n[0], $i + 1)) {
              $match = $true
              for ($j = 1; $j -lt $n.Length; $j++) { if ($bytes[$i + $j] -ne $n[$j]) { $match = $false; break } }
              if ($match) { return $true }
            }
          }
          return $false
        } | ForEach-Object { $_.FullName.Substring($profileRoot.Length + 1) })
    foreach ($h in $hits) { Write-Host "Private token found after exit in: $h" }
    Write-Host ("Private token on disk: {0} file(s)" -f $hits.Count)
  } else {
    Write-Host 'Private token: not logged (private phase not reached)'
    $inApp = $false
  }
  $ok = $inApp -and $hits.Count -eq 0
  Write-Host ("Memory end-to-end check: {0} (exit code {1})" -f $(if ($ok) { 'PASS' } else { 'FAIL' }), $exitCode)
} finally {
  New-Item -ItemType File -Path "$portFile.stop" -Force | Out-Null
  if (-not $server.WaitForExit(3000)) { Stop-Process -Id $server.Id -Force -ErrorAction SilentlyContinue }
  if (-not $KeepProfile) { [void](Remove-VeyraTempDir $root) }
}
exit $(if ($ok) { 0 } else { 1 })
