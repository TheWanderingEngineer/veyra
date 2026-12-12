<#
.SYNOPSIS
  Design screenshots of every Veyra surface (sidebar, menus, internal pages, new tab page, private window) in the
  light and the dark theme, from a test build on a fresh temp profile. Used for the before/after pairs of
  docs/design/REDESIGN.md.

.DESCRIPTION
  Starts tools/design/demo_server.mjs (a loopback site with realistic titles and favicons), starts veyra.exe on a new
  temp profile with the test-only CDP port and a 1920x1080 maximized window, then runs shots_cdp.mjs. The owner's
  Veyra and profile are never touched; only the processes started here are stopped.

.EXAMPLE
  ./tools/design/shots.ps1 -ExePath E:\veyra_wt\redesign\app\Release\veyra.exe -OutDir E:\veyra_wt\redesign-shots -Tag after
#>
[CmdletBinding()]
param(
  [Parameter(Mandatory)] [string] $ExePath,
  [Parameter(Mandatory)] [string] $OutDir,
  [string] $Tag = 'shot',
  # sidebar, menus, pages, newtab, private (comma list).
  [string] $Sets = 'sidebar,menus,pages,newtab,private',
  # Prefs for the fresh profile, 'key|type|value' (type 0 bool, 1 int, 2 string), e.g. 'appearance.finish|2|aurora'.
  [string[]] $Prefs = @(),
  [string[]] $ExtraArgs = @(),
  [int] $Port = 9347,
  # Another driver in this folder instead of shots_cdp.mjs (same arguments), e.g. shots_scenes.mjs; -Sets is then
  # that driver's fifth argument and -ScriptArgs any further ones.
  [string] $Script = 'shots_cdp.mjs',
  [string[]] $ScriptArgs = @(),
  # Prints the CPU use of the browser's processes (percent of one core, per kind) between each
  # "MEASURE START <name>" and "MEASURE END <name>" line of the driver.
  [switch] $Cpu
)

$ErrorActionPreference = 'Stop'
$repo = Split-Path -Parent (Split-Path -Parent $PSScriptRoot)
Import-Module (Join-Path $repo 'tests\security\VeyraTestCommon.psm1') -Force

$exe = Resolve-VeyraExe $ExePath
$root = New-VeyraTempDir -Prefix 'shots'
$portFile = Join-Path $root 'demo-port.txt'
$server = Start-Process -FilePath 'node' -PassThru -WindowStyle Hidden -ArgumentList @(
    "`"$(Join-Path $PSScriptRoot 'demo_server.mjs')`"", "`"$portFile`"")
for ($i = 0; $i -lt 50 -and -not (Test-Path $portFile); $i++) { Start-Sleep -Milliseconds 100 }
$base = "http://127.0.0.1:$((Get-Content $portFile).Trim())/"

# Seed the fresh profile's prefs.db: a maximized window (1920x1080 on the owner's display) and any -Prefs.
$all = @('window.lastPlacement|2|0,0,1600,900,1') + $Prefs
$sqlite = 'E:\veyra_wt\tools\sqlite3.exe'
$dir = Join-Path $root 'Default\Veyra'
New-Item -ItemType Directory -Path $dir -Force | Out-Null
$sql = 'CREATE TABLE prefs (key TEXT PRIMARY KEY NOT NULL, type INTEGER NOT NULL, value TEXT NOT NULL) WITHOUT ROWID; PRAGMA user_version=1;'
foreach ($p in $all) {
  $k, $t, $v = $p.Split('|', 3)
  $sql += " INSERT INTO prefs VALUES('$($k -replace "'", "''")', $([int]$t), '$($v -replace "'", "''")');"
}
& $sqlite (Join-Path $dir 'prefs.db') $sql

$launch = Start-VeyraIsolated -ExePath $exe -ProfileRoot $root -ExtraArgs (@(
    "--veyra-test-remote-debugging-port=$Port", '--disable-features=CalculateNativeWinOcclusion',
    '--disable-backgrounding-occluded-windows', '--mute-audio', '--veyra-sounds-null-sink', '--veyra-ambient-null-sink') + $ExtraArgs)
$code = 1
try {
  Assert-VeyraProfileIsolated -Launch $launch -ProfileRoot $root
  $major = [int]((& node --version).TrimStart('v').Split('.')[0])
  $nodeArgs = @()
  if ($major -lt 22) { $nodeArgs += '--experimental-websocket' }
  # The driver may look at the profile on disk (e.g. the live backgrounds cache folder).
  $env:VEYRA_SHOTS_PROFILE = $root
  $all = $nodeArgs + @('--no-warnings', (Join-Path $PSScriptRoot $Script), $Port, $base, $OutDir, $Tag, $Sets) + $ScriptArgs
  if (-not $Cpu) {
    & node @all
    $code = $LASTEXITCODE
  } else {
    $log = Join-Path $root 'driver.log'
    $quoted = ($all | ForEach-Object { if ("$_" -match '\s') { '"' + $_ + '"' } else { "$_" } }) -join ' '
    $node = Start-Process -FilePath 'node' -ArgumentList $quoted -PassThru -WindowStyle Hidden -RedirectStandardOutput $log
    function Get-Cpu {
      $map = @{}
      foreach ($p in @(Get-VeyraProcessTree -Launch $launch)) {
        if (-not $map.ContainsKey($p.Kind)) { $map[$p.Kind] = 0.0 }
        $map[$p.Kind] += $p.CpuTime100ns / 1e7
      }
      return $map
    }
    $seen = 0; $start = $null; $t0 = $null
    while ($true) {
      $lines = @(); if (Test-Path $log) { $lines = @(Get-Content $log) }
      for (; $seen -lt $lines.Count; $seen++) {
        $line = $lines[$seen]
        if ($line -like 'MEASURE START*') { $start = Get-Cpu; $t0 = [DateTime]::UtcNow }
        elseif ($line -like 'MEASURE END*' -and $start) {
          $end = Get-Cpu; $dt = ([DateTime]::UtcNow - $t0).TotalSeconds
          $parts = foreach ($k in ($end.Keys | Sort-Object)) { '{0} {1:N1}%' -f $k, (100 * ($end[$k] - $(if ($start.ContainsKey($k)) { $start[$k] } else { 0 })) / $dt) }
          Write-Host ("cpu   {0}: {1}  (over {2:N1} s, percent of one core)" -f $line.Substring(12), ($parts -join ', '), $dt)
          $start = $null
        } else { Write-Host $line }
      }
      if ($node.HasExited) { if ($seen -ge @(Get-Content $log).Count) { break } } else { Start-Sleep -Milliseconds 150 }
    }
    $code = $node.ExitCode
  }
} finally {
  [void](Stop-VeyraIsolated -Launch $launch)
  Stop-Process -Id $server.Id -Force -ErrorAction SilentlyContinue
  [void](Remove-VeyraTempDir $root)
}
exit $code
