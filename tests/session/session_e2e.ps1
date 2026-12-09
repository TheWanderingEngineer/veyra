<#
.SYNOPSIS
  Tabs always come back, and a crash says so once (Windows). Covers: SES-001 (restore is the default, everything comes
  back after a normal quit), SES-003 (after a crash), SES-011 (the end of the OS session saves and exits cleanly),
  TAB-005 (muted tabs come back muted), TAB-014 (rename in the row, kept across reload and restarts), WIN-004 (window
  size, hidden tab panel), REL-011 (the crash notice once, Save report writes a valid zip, the Settings list).

.DESCRIPTION
  Four runs of veyra.exe on one fresh, isolated profile, driven by session_cdp.mjs over the test-only CDP port (bridge
  commands and DevTools input into the sidebar pages, never OS input; pages from a loopback server):
    setup       two windows with pinned / grouped / renamed / muted / ghost tabs, a hidden tab panel; app.quit.
    afterquit   all of it came back; a change, then reliability.crashTest crashes the browser process (Crashpad
                writes a minidump; test builds only).
    aftercrash  all of it came back; the crash notice, Save report (--veyra-crashreport-test=<zip>, no dialog), the
                zip checked; a last change, then this script sends WM_QUERYENDSESSION + WM_ENDSESSION to Veyra's
                session-end window (a window message to the test's own process, not input) and kills the process,
                as Windows does at shutdown or sign-out.
    afterend    the last change came back, the run counted as a clean exit, no second crash notice.
  Crash reports need crash_reporter.cfg next to veyra.exe: the script copies resources\crash_reporter.cfg there for
  the run (and removes it again if it was not there) and sets BREAKPAD_DUMP_LOCATION to <profile>\Crashpad, so no
  report ever lands in the real %LOCALAPPDATA%\Veyra\User Data\Crashpad (checked).

.EXAMPLE
  ./tests/session/session_e2e.ps1 -ExePath E:\veyra_wt\session\app\Release\veyra.exe -WorkDir E:\veyra_wt\tmp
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
  $profileRoot = Join-Path $WorkDir ('session-' + [guid]::NewGuid().ToString('N').Substring(0, 8))
  New-Item -ItemType Directory -Path $profileRoot -Force | Out-Null
} else {
  $profileRoot = New-VeyraTempDir -Prefix 'session'
}
$pagesPort = Get-FreePort
$zip = Join-Path $profileRoot 'saved\Veyra crash report.zip'
New-Item -ItemType Directory -Path (Split-Path -Parent $zip) -Force | Out-Null
$log = Join-Path $profileRoot 'veyra_debug.log'
Write-Host "Profile: $profileRoot (pages port $pagesPort)"
$major = [int]((& node --version).TrimStart('v').Split('.')[0])
$nodeArgs = @()
if ($major -lt 22) { $nodeArgs += '--experimental-websocket' }

# Crash reports stay inside the test profile (inherited by veyra.exe and its children).
$env:BREAKPAD_DUMP_LOCATION = Join-Path $profileRoot 'Crashpad'
$realCrashpad = Join-Path $env:LOCALAPPDATA 'Veyra\User Data\Crashpad'
$realCrashpadBefore = Test-Path -LiteralPath $realCrashpad
$cfg = Join-Path (Split-Path -Parent $exe) 'crash_reporter.cfg'
$cfgAdded = $false
if (-not (Test-Path -LiteralPath $cfg)) {
  Copy-Item -LiteralPath (Join-Path $PSScriptRoot '..\..\resources\crash_reporter.cfg') -Destination $cfg
  $cfgAdded = $true
}

Add-Type -Namespace VeyraSessionTest -Name User32 -MemberDefinition @'
[DllImport("user32.dll", CharSet = CharSet.Unicode)]
public static extern IntPtr FindWindowEx(IntPtr parent, IntPtr after, string cls, string title);
[DllImport("user32.dll")]
public static extern uint GetWindowThreadProcessId(IntPtr hwnd, out uint pid);
[DllImport("user32.dll")]
public static extern IntPtr SendMessageTimeout(IntPtr hwnd, uint msg, IntPtr w, IntPtr l, uint flags, uint timeout, out IntPtr result);
'@
# What Windows sends every top-level window at shutdown / sign-out, to the given process's session-end window only.
function Send-EndSession([int] $ProcessId) {
  $hwnd = [IntPtr]::Zero
  while ($true) {
    $hwnd = [VeyraSessionTest.User32]::FindWindowEx([IntPtr]::Zero, $hwnd, 'VeyraSessionEndWatcher', $null)
    if ($hwnd -eq [IntPtr]::Zero) { return $false }
    $owner = 0
    [void][VeyraSessionTest.User32]::GetWindowThreadProcessId($hwnd, [ref] $owner)
    if ($owner -eq $ProcessId) { break }
  }
  $r = [IntPtr]::Zero
  [void][VeyraSessionTest.User32]::SendMessageTimeout($hwnd, 0x11, [IntPtr]::Zero, [IntPtr]1, 2, 10000, [ref] $r)  # WM_QUERYENDSESSION
  $ok = [VeyraSessionTest.User32]::SendMessageTimeout($hwnd, 0x16, [IntPtr]1, [IntPtr]1, 2, 20000, [ref] $r)      # WM_ENDSESSION
  return $ok -ne [IntPtr]::Zero
}

$codes = @()
try {
  foreach ($phase in @('setup', 'afterquit', 'aftercrash', 'afterend')) {
    $port = Get-FreePort
    $extra = @("--veyra-test-remote-debugging-port=$port", '--disable-features=CalculateNativeWinOcclusion',
      '--disable-backgrounding-occluded-windows')
    if ($phase -eq 'aftercrash') { $extra += "--veyra-crashreport-test=$zip" }
    Write-Host "--- phase $phase (CDP port $port)"
    $launch = Start-VeyraIsolated -ExePath $exe -ProfileRoot $profileRoot -ExtraArgs $extra
    $code = 1
    try {
      if ($phase -eq 'setup') { Assert-VeyraProfileIsolated -Launch $launch -ProfileRoot $profileRoot }
      $out = & node @nodeArgs --no-warnings (Join-Path $PSScriptRoot 'session_cdp.mjs') $port win $phase $pagesPort $zip
      $code = $LASTEXITCODE
      $out | Where-Object { $_ -ne 'READY_FOR_ENDSESSION' } | ForEach-Object { Write-Host $_ }
      if ($phase -eq 'afterquit') {
        # The browser process crashed: Crashpad wrote a minidump into the test profile.
        if (-not $launch.Process.WaitForExit(30000)) { Write-Host 'FAIL  the browser did not crash'; $code = 1 }
        else { Write-Host "PASS  the browser process crashed (exit code 0x$('{0:X8}' -f $launch.Process.ExitCode))" }
        Start-Sleep -Seconds 2  # The handler finishes writing.
        $dumps = @(Get-ChildItem -LiteralPath $env:BREAKPAD_DUMP_LOCATION -Recurse -Filter *.dmp -ErrorAction SilentlyContinue)
        if ($dumps.Count -ge 1) { Write-Host "PASS  Crashpad wrote $($dumps.Count) minidump(s) in the test profile" }
        else { Write-Host 'FAIL  no minidump in the test profile'; $code = 1 }
      } elseif ($phase -eq 'aftercrash') {
        if ($out -notcontains 'READY_FOR_ENDSESSION') { Write-Host 'FAIL  the script did not get to the end of the session'; $code = 1 }
        elseif (Send-EndSession -ProcessId $launch.Pid) { Write-Host 'PASS  WM_QUERYENDSESSION + WM_ENDSESSION handled' }
        else { Write-Host 'FAIL  no session-end window answered'; $code = 1 }
        # Windows ends the process right after WM_ENDSESSION returns.
        [void](Stop-VeyraIsolated -Launch $launch)
      } elseif (-not $launch.Process.WaitForExit(30000)) {
        Write-Host 'FAIL  the browser did not quit'; $code = 1
      }
    } finally {
      [void](Stop-VeyraIsolated -Launch $launch)
    }
    $codes += $code
    if ($code -ne 0) { break }
  }
  if ($codes.Count -eq 4) {
    # The log is rotated at every start: this run, the one before (.1) and the one before that (.2).
    $lines = @(foreach ($f in @($log, ($log -replace '\.log$', '.1.log'), ($log -replace '\.log$', '.2.log'))) { Get-Content -LiteralPath $f -ErrorAction SilentlyContinue })
    $unclean = @($lines | Where-Object { $_ -match 'the previous run did not exit cleanly' }).Count
    $ended = @($lines | Where-Object { $_ -match 'saved for the end of the OS session' }).Count
    if ($unclean -eq 1) { Write-Host 'PASS  only the crash counted as an unclean exit (the end of the OS session did not)' }
    else { Write-Host "FAIL  unclean exits in the log: $unclean (want 1: the crash)"; $codes += 1 }
    if ($ended -ge 1) { Write-Host 'PASS  the log says the session was saved for the end of the OS session' }
    else { Write-Host 'FAIL  no session-end save in the log'; $codes += 1 }
  }
} finally {
  Remove-Item Env:BREAKPAD_DUMP_LOCATION -ErrorAction SilentlyContinue
  if ($cfgAdded) { Remove-Item -LiteralPath $cfg -ErrorAction SilentlyContinue }
}
if (-not $realCrashpadBefore -and (Test-Path -LiteralPath $realCrashpad)) {
  Write-Host "FAIL  crash reports reached $realCrashpad"
  $codes += 1
}
if (-not $KeepProfile) { [void](Remove-VeyraTempDir $profileRoot) }
$ok = ($codes.Count -ge 4) -and -not ($codes | Where-Object { $_ -ne 0 })
Write-Host ("Session end-to-end check: " + $(if ($ok) { 'PASS' } else { 'FAIL' }))
exit $(if ($ok) { 0 } else { 1 })
