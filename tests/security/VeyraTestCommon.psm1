<#
  Shared helpers for Veyra's process-level checks (tests/security, tests/privacy, tests/perf).
  Windows PowerShell 5.1 compatible.

  Rules these helpers enforce:
    * Every launch uses a fresh, isolated profile (--veyra-user-data-dir=<temp dir>).
    * Only processes in the tree of the browser PID *we* launched are ever inspected or
      killed (verified by parent PID chain + creation time, so PID reuse cannot hit an
      unrelated veyra.exe the developer is using).
    * Shutdown is graceful first (CloseMainWindow), force-kill of our own tree is the fallback.
#>

Set-StrictMode -Version 2

function Resolve-VeyraExe {
  param([string] $ExePath)
  $repoRoot = Split-Path -Parent (Split-Path -Parent $PSScriptRoot)
  if (-not $ExePath) { $ExePath = Join-Path $repoRoot 'out\win-x64-release\app\Release\veyra.exe' }
  elseif (-not [System.IO.Path]::IsPathRooted($ExePath)) { $ExePath = Join-Path $repoRoot $ExePath }
  if (-not (Test-Path -LiteralPath $ExePath -PathType Leaf)) {
    throw "veyra.exe not found: $ExePath (pass -ExePath)"
  }
  return (Resolve-Path -LiteralPath $ExePath).ProviderPath
}

function New-VeyraTempDir {
  param([string] $Prefix = 'run')
  $dir = Join-Path ([System.IO.Path]::GetTempPath()) ("veyra-test-{0}-{1}" -f $Prefix, [guid]::NewGuid().ToString('N').Substring(0, 12))
  New-Item -ItemType Directory -Path $dir -Force | Out-Null
  return $dir
}

function Remove-VeyraTempDir {
  param([string] $Path)
  if (-not $Path -or -not (Test-Path -LiteralPath $Path)) { return $true }
  for ($i = 0; $i -lt 20; $i++) {
    try {
      Remove-Item -LiteralPath $Path -Recurse -Force -ErrorAction Stop
      return $true
    } catch {
      Start-Sleep -Milliseconds 500
    }
  }
  Write-Warning "Could not remove temp dir (files still locked?): $Path"
  return $false
}

function ConvertTo-ArgString {
  param([string[]] $Arguments)
  $parts = foreach ($a in $Arguments) {
    if ($a -match '[\s"]') { '"' + ($a -replace '"', '\"') + '"' } else { $a }
  }
  return ($parts -join ' ')
}

# Starts veyra.exe with an isolated profile. Returns an object with the Process, the
# launch stopwatch (started immediately before Process.Start) and the args used.
function Start-VeyraIsolated {
  param(
    [Parameter(Mandatory)] [string] $ExePath,
    [Parameter(Mandatory)] [string] $ProfileRoot,
    [string[]] $ExtraArgs = @()
  )
  $argList = @("--veyra-user-data-dir=$ProfileRoot") + $ExtraArgs
  $psi = New-Object System.Diagnostics.ProcessStartInfo
  $psi.FileName = $ExePath
  $psi.Arguments = ConvertTo-ArgString $argList
  $psi.UseShellExecute = $false
  $psi.WorkingDirectory = Split-Path -Parent $ExePath
  $sw = [System.Diagnostics.Stopwatch]::StartNew()
  $proc = [System.Diagnostics.Process]::Start($psi)
  $start = $proc.StartTime
  return [pscustomobject]@{
    Process   = $proc
    Pid       = $proc.Id
    StartTime = $start
    Stopwatch = $sw
    Arguments = $psi.Arguments
    Tracked   = @{}   # pid -> creation time (DateTime), filled by Get-VeyraProcessTree
  }
}

# Waits until the browser process owns a visible top-level window. Returns elapsed
# seconds (from just before Process.Start) or $null on timeout / early exit.
function Wait-VeyraWindow {
  param([Parameter(Mandatory)] $Launch, [int] $TimeoutSec = 30)
  $p = $Launch.Process
  $deadline = [DateTime]::UtcNow.AddSeconds($TimeoutSec)
  while ([DateTime]::UtcNow -lt $deadline) {
    if ($p.HasExited) { return $null }
    $p.Refresh()
    if ($p.MainWindowHandle -ne [IntPtr]::Zero) { return $Launch.Stopwatch.Elapsed.TotalSeconds }
    Start-Sleep -Milliseconds 10
  }
  return $null
}

# Safety guard: proves the build honoured --veyra-user-data-dir (the profile appears in
# <ProfileRoot>\Default). A build that ignores the switch would run on the developer's real
# profile, so in that case the launched tree is force-killed immediately and we throw.
function Assert-VeyraProfileIsolated {
  param([Parameter(Mandatory)] $Launch, [Parameter(Mandatory)] [string] $ProfileRoot, [int] $TimeoutSec = 10)
  $marker = Join-Path $ProfileRoot 'Default'
  $deadline = [DateTime]::UtcNow.AddSeconds($TimeoutSec)
  while ([DateTime]::UtcNow -lt $deadline) {
    if (Test-Path -LiteralPath $marker) { return }
    Start-Sleep -Milliseconds 200
  }
  try { [void](Get-VeyraProcessTree -Launch $Launch) } catch { }
  Stop-VeyraTrackedProcesses -Launch $Launch
  throw "Profile isolation failed: '$marker' was not created, so this build probably ignores --veyra-user-data-dir and used the default profile. Aborted (launched tree killed)."
}

function Get-VeyraProcessKind {
  param([string] $CommandLine)
  if (-not $CommandLine) { return 'unknown' }
  $type = $null
  if ($CommandLine -match '(?:^|\s)"?--type=([^\s"]+)') { $type = $Matches[1] }
  if (-not $type) { return 'browser' }
  if ($type -eq 'utility') {
    if ($CommandLine -match '--utility-sub-type=([^\s"]+)') {
      $sub = $Matches[1]
      switch -Regex ($sub) {
        '^network\.mojom\.NetworkService$' { return 'utility:network' }
        '^storage\.mojom\.StorageService$' { return 'utility:storage' }
        '^audio\.mojom\.AudioService$'     { return 'utility:audio' }
        default { return "utility:$sub" }
      }
    }
    return 'utility'
  }
  return $type
}

# Enumerates the process tree rooted at the launched browser PID. Children are matched by
# parent PID *and* must have been created after their parent (guards against PID reuse).
# Records every PID seen into $Launch.Tracked so cleanup can find orphans later.
function Get-VeyraProcessTree {
  param([Parameter(Mandatory)] $Launch)
  $all = @(Get-CimInstance -ClassName Win32_Process -ErrorAction Stop)
  $byParent = @{}
  foreach ($p in $all) {
    $key = [int]$p.ParentProcessId
    if (-not $byParent.ContainsKey($key)) { $byParent[$key] = New-Object System.Collections.ArrayList }
    [void]$byParent[$key].Add($p)
  }
  $root = $all | Where-Object { $_.ProcessId -eq $Launch.Pid } | Select-Object -First 1
  $result = New-Object System.Collections.ArrayList
  if (-not $root) { return @() }
  # Root sanity: creation time must match the process we started (+-2 s).
  if ([Math]::Abs(($root.CreationDate - $Launch.StartTime).TotalSeconds) -gt 2) { return @() }
  $queue = New-Object System.Collections.Queue
  $queue.Enqueue($root)
  while ($queue.Count -gt 0) {
    $cur = $queue.Dequeue()
    [void]$result.Add($cur)
    $Launch.Tracked[[int]$cur.ProcessId] = $cur.CreationDate
    $kids = $byParent[[int]$cur.ProcessId]
    if ($kids) {
      foreach ($k in $kids) {
        if ($k.ProcessId -ne $cur.ProcessId -and $k.CreationDate -ge $cur.CreationDate.AddSeconds(-1)) {
          $queue.Enqueue($k)
        }
      }
    }
  }
  return @($result | ForEach-Object {
    [pscustomobject]@{
      Pid          = [int]$_.ProcessId
      ParentPid    = [int]$_.ParentProcessId
      Name         = $_.Name
      Kind         = Get-VeyraProcessKind $_.CommandLine
      CommandLine  = $_.CommandLine
      CreationDate = $_.CreationDate
      PrivateBytes = [int64]$_.PrivatePageCount
      WorkingSet   = [int64]$_.WorkingSetSize
      CpuTime100ns = [int64]$_.KernelModeTime + [int64]$_.UserModeTime
    }
  })
}

# Kills only processes we tracked, and only if their creation time still matches.
function Stop-VeyraTrackedProcesses {
  param([Parameter(Mandatory)] $Launch)
  foreach ($procId in @($Launch.Tracked.Keys)) {
    $created = $Launch.Tracked[$procId]
    $cim = Get-CimInstance -ClassName Win32_Process -Filter "ProcessId=$procId" -ErrorAction SilentlyContinue
    if ($cim -and [Math]::Abs(($cim.CreationDate - $created).TotalSeconds) -lt 2) {
      Stop-Process -Id $procId -Force -ErrorAction SilentlyContinue
    }
  }
}

# Graceful shutdown via the main window; force-kill our own tree as a fallback.
# Returns 'graceful', 'forced' or 'already-exited'.
function Stop-VeyraIsolated {
  param([Parameter(Mandatory)] $Launch, [int] $GraceSec = 15)
  $p = $Launch.Process
  # Make sure children are tracked before the root goes away.
  try { [void](Get-VeyraProcessTree -Launch $Launch) } catch { }
  $how = 'graceful'
  if ($p.HasExited) {
    $how = 'already-exited'
  } else {
    $p.Refresh()
    $sent = $false
    try { $sent = $p.CloseMainWindow() } catch { $sent = $false }
    if (-not $sent -or -not $p.WaitForExit($GraceSec * 1000)) {
      $how = 'forced'
      try { [void](Get-VeyraProcessTree -Launch $Launch) } catch { }
      Stop-VeyraTrackedProcesses -Launch $Launch
      [void]$p.WaitForExit(5000)
    }
  }
  # Children normally exit with the browser; give them a moment, then clean up stragglers.
  $deadline = [DateTime]::UtcNow.AddSeconds(10)
  while ([DateTime]::UtcNow -lt $deadline) {
    $alive = @($Launch.Tracked.Keys | Where-Object { Get-Process -Id $_ -ErrorAction SilentlyContinue })
    if ($alive.Count -eq 0) { break }
    Start-Sleep -Milliseconds 250
  }
  $alive = @($Launch.Tracked.Keys | Where-Object { Get-Process -Id $_ -ErrorAction SilentlyContinue })
  if ($alive.Count -gt 0) {
    Stop-VeyraTrackedProcesses -Launch $Launch
    if ($how -eq 'graceful') { $how = 'graceful+stragglers-killed' }
  }
  return $how
}

Export-ModuleMember -Function Resolve-VeyraExe, New-VeyraTempDir, Remove-VeyraTempDir, Start-VeyraIsolated,
  Wait-VeyraWindow, Assert-VeyraProfileIsolated, Get-VeyraProcessKind, Get-VeyraProcessTree, Stop-VeyraTrackedProcesses, Stop-VeyraIsolated
