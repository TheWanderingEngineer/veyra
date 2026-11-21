<#
.SYNOPSIS
  Runtime sandbox / site-isolation / dangerous-switch check for a built veyra.exe.
  Covers: SEC-001, SEC-002, SEC-003 (runtime half; the static half is scan_forbidden_switches.ps1).

.DESCRIPTION
  Launches Veyra with a fresh isolated profile, waits for the main window plus a settle
  period, enumerates the process tree it launched and then:
    1. FAILs if any process command line contains a forbidden switch
       (--no-sandbox, --disable-web-security, --ignore-certificate-errors,
        --allow-running-insecure-content, --disable-site-isolation-trials,
        --remote-debugging-port, --single-process, --disable-gpu-sandbox)
       or disables site isolation via --disable-features=...SitePerProcess/IsolateOrigins.
    2. Reads each process token (integrity level, AppContainer flag, restricted token):
         renderer          : must be Untrusted, or Low inside an AppContainer -> else FAIL
         gpu-process       : must be below Medium                               -> else FAIL
         utility:network   : Medium is a WARN (known CEF/Chromium default; compare with Chrome)
         other utility     : Medium or above is a FAIL (SEC-001 covers utility processes)
         browser / crashpad: informational
       A token that cannot be read is a FAIL for renderer/GPU/utility (cannot prove sandboxing).
    3. FAILs if no renderer or no GPU process was found (nothing to assert = not a pass).
  Prints a table; exit code 0 = pass (warnings allowed), 1 = fail.

.EXAMPLE
  ./tests/security/check_sandbox.ps1 -ExePath D:\VeyraCache\test-build\veyra.exe
#>
[CmdletBinding()]
param(
  # Default: out\win-x64-release\app\Release\veyra.exe relative to the repo root.
  [string] $ExePath = '',
  [int] $SettleSec = 5,
  [int] $WindowTimeoutSec = 60
)

$ErrorActionPreference = 'Stop'
Import-Module (Join-Path $PSScriptRoot 'VeyraTestCommon.psm1') -Force

if (-not ('VeyraSandboxProbe' -as [type])) {
  Add-Type -TypeDefinition @'
using System;
using System.Runtime.InteropServices;

public class VeyraTokenInfo {
  public int IntegrityRid = -1;     // 0x0000 Untrusted, 0x1000 Low, 0x2000 Medium, 0x3000 High, 0x4000 System
  public int AppContainer = -1;     // 1 = AppContainer token
  public int Restricted = -1;       // 1 = restricted token (IsTokenRestricted)
  public string Error = null;
}

public static class VeyraSandboxProbe {
  const uint PROCESS_QUERY_LIMITED_INFORMATION = 0x1000;
  const uint TOKEN_QUERY = 0x0008;
  const int TokenIntegrityLevel = 25;
  const int TokenIsAppContainer = 29;

  [DllImport("kernel32.dll", SetLastError = true)] static extern IntPtr OpenProcess(uint access, bool inherit, int pid);
  [DllImport("kernel32.dll", SetLastError = true)] static extern bool CloseHandle(IntPtr h);
  [DllImport("advapi32.dll", SetLastError = true)] static extern bool OpenProcessToken(IntPtr process, uint access, out IntPtr token);
  [DllImport("advapi32.dll", SetLastError = true)] static extern bool GetTokenInformation(IntPtr token, int cls, IntPtr buffer, int length, out int returned);
  [DllImport("advapi32.dll", SetLastError = true)] static extern bool IsTokenRestricted(IntPtr token);
  [DllImport("advapi32.dll")] static extern IntPtr GetSidSubAuthorityCount(IntPtr sid);
  [DllImport("advapi32.dll")] static extern IntPtr GetSidSubAuthority(IntPtr sid, uint index);

  public static VeyraTokenInfo Query(int pid) {
    var info = new VeyraTokenInfo();
    IntPtr proc = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, false, pid);
    if (proc == IntPtr.Zero) { info.Error = "OpenProcess failed: " + Marshal.GetLastWin32Error(); return info; }
    IntPtr token = IntPtr.Zero;
    try {
      if (!OpenProcessToken(proc, TOKEN_QUERY, out token)) {
        info.Error = "OpenProcessToken failed: " + Marshal.GetLastWin32Error(); return info;
      }
      int needed;
      GetTokenInformation(token, TokenIntegrityLevel, IntPtr.Zero, 0, out needed);
      if (needed > 0) {
        IntPtr buf = Marshal.AllocHGlobal(needed);
        try {
          if (GetTokenInformation(token, TokenIntegrityLevel, buf, needed, out needed)) {
            IntPtr sid = Marshal.ReadIntPtr(buf);  // TOKEN_MANDATORY_LABEL.Label.Sid
            int count = Marshal.ReadByte(GetSidSubAuthorityCount(sid));
            info.IntegrityRid = Marshal.ReadInt32(GetSidSubAuthority(sid, (uint)(count - 1)));
          } else {
            info.Error = "TokenIntegrityLevel failed: " + Marshal.GetLastWin32Error();
          }
        } finally { Marshal.FreeHGlobal(buf); }
      }
      IntPtr ac = Marshal.AllocHGlobal(4);
      try {
        int ret;
        if (GetTokenInformation(token, TokenIsAppContainer, ac, 4, out ret)) info.AppContainer = Marshal.ReadInt32(ac) != 0 ? 1 : 0;
      } finally { Marshal.FreeHGlobal(ac); }
      info.Restricted = IsTokenRestricted(token) ? 1 : 0;
      return info;
    } finally {
      if (token != IntPtr.Zero) CloseHandle(token);
      CloseHandle(proc);
    }
  }
}
'@
}

$forbidden = @(
  '--no-sandbox', '--disable-web-security', '--ignore-certificate-errors',
  '--allow-running-insecure-content', '--disable-site-isolation-trials',
  '--remote-debugging-port', '--single-process', '--disable-gpu-sandbox'
)

function Get-IntegrityName([int] $rid) {
  if ($rid -lt 0) { return '?' }
  if ($rid -lt 0x1000) { return 'Untrusted' }
  if ($rid -lt 0x2000) { return 'Low' }
  if ($rid -lt 0x3000) { return 'Medium' }
  if ($rid -lt 0x4000) { return 'High' }
  return 'System'
}

$exe = Resolve-VeyraExe $ExePath
$profileRoot = New-VeyraTempDir 'sandbox'
$launch = $null
$rows = New-Object System.Collections.ArrayList
$failures = New-Object System.Collections.ArrayList
$warnings = New-Object System.Collections.ArrayList
$exitCode = 1

try {
  Write-Host "veyra.exe : $exe"
  Write-Host "profile   : $profileRoot"
  $launch = Start-VeyraIsolated -ExePath $exe -ProfileRoot $profileRoot
  $t = Wait-VeyraWindow -Launch $launch -TimeoutSec $WindowTimeoutSec
  if ($null -eq $t) { throw "Main window did not appear within $WindowTimeoutSec s (or the process exited)." }
  Assert-VeyraProfileIsolated -Launch $launch -ProfileRoot $profileRoot
  Write-Host ("window    : visible after {0:N2} s; settling {1} s" -f $t, $SettleSec)
  Start-Sleep -Seconds $SettleSec

  $tree = @(Get-VeyraProcessTree -Launch $launch)
  if ($tree.Count -eq 0) { throw 'Could not enumerate the launched process tree.' }

  foreach ($p in $tree) {
    $tok = [VeyraSandboxProbe]::Query($p.Pid)
    $il = Get-IntegrityName $tok.IntegrityRid
    $hits = @($forbidden | Where-Object { $p.CommandLine -match ('(?<![\w-])' + [regex]::Escape($_) + '(?![\w-])') })
    if ($p.CommandLine -match '--disable-features=(?:"?)([^\s"]*)') {
      $disabled = $Matches[1] -split ','
      foreach ($f in @('SitePerProcess', 'IsolateOrigins', 'SiteIsolation')) {
        if ($disabled -contains $f) { $hits += "--disable-features=$f" }
      }
    }

    $verdict = 'OK'
    $notes = @()
    if ($hits.Count -gt 0) { $verdict = 'FAIL'; $notes += ('forbidden: ' + ($hits -join ' ')) }

    $kind = $p.Kind
    $isUtility = $kind -like 'utility*'
    if ($tok.Error -and ($kind -eq 'renderer' -or $kind -eq 'gpu-process' -or $isUtility)) {
      $verdict = 'FAIL'; $notes += "token unreadable ($($tok.Error))"
    } elseif ($kind -eq 'renderer') {
      $ok = ($tok.IntegrityRid -lt 0x1000) -or ($tok.IntegrityRid -lt 0x2000 -and $tok.AppContainer -eq 1)
      if (-not $ok) { $verdict = 'FAIL'; $notes += "renderer must be Untrusted or Low+AppContainer, is $il" }
    } elseif ($kind -eq 'gpu-process') {
      if ($tok.IntegrityRid -ge 0x2000) { $verdict = 'FAIL'; $notes += "GPU process must be below Medium, is $il" }
    } elseif ($kind -eq 'utility:network') {
      if ($tok.IntegrityRid -ge 0x2000 -and $verdict -ne 'FAIL') {
        $verdict = 'WARN'; $notes += "network service unsandboxed ($il) - compare with Chrome 158"
      }
    } elseif ($isUtility) {
      if ($tok.IntegrityRid -ge 0x2000) { $verdict = 'FAIL'; $notes += "utility process must be sandboxed, is $il" }
    } elseif ($verdict -eq 'OK') {
      $verdict = 'INFO'
    }

    if ($verdict -eq 'FAIL') { [void]$failures.Add("PID $($p.Pid) [$kind]: $($notes -join '; ')") }
    if ($verdict -eq 'WARN') { [void]$warnings.Add("PID $($p.Pid) [$kind]: $($notes -join '; ')") }
    [void]$rows.Add([pscustomobject]@{
      PID        = $p.Pid
      Kind       = $kind
      Integrity  = $il
      AppCont    = if ($tok.AppContainer -lt 0) { '?' } elseif ($tok.AppContainer -eq 1) { 'yes' } else { 'no' }
      Restricted = if ($tok.Restricted -lt 0) { '?' } elseif ($tok.Restricted -eq 1) { 'yes' } else { 'no' }
      Verdict    = $verdict
      Notes      = ($notes -join '; ')
    })
  }

  if (@($tree | Where-Object { $_.Kind -eq 'renderer' }).Count -eq 0) { [void]$failures.Add('No renderer process found - nothing to assert.') }
  if (@($tree | Where-Object { $_.Kind -eq 'gpu-process' }).Count -eq 0) { [void]$failures.Add('No GPU process found - nothing to assert.') }

  $rows | Sort-Object Kind, PID | Format-Table -AutoSize | Out-String -Width 220 | Write-Host

  foreach ($w in $warnings) { Write-Host "WARN: $w" -ForegroundColor Yellow }
  foreach ($f in $failures) { Write-Host "FAIL: $f" -ForegroundColor Red }
  if ($failures.Count -eq 0) {
    Write-Host ("RESULT: PASS ({0} processes, {1} warning(s))" -f $tree.Count, $warnings.Count) -ForegroundColor Green
    $exitCode = 0
  } else {
    Write-Host ("RESULT: FAIL ({0} failure(s))" -f $failures.Count) -ForegroundColor Red
  }
} catch {
  Write-Host "ERROR: $($_.Exception.Message)" -ForegroundColor Red
  $exitCode = 1
} finally {
  if ($launch) {
    $how = Stop-VeyraIsolated -Launch $launch
    Write-Host "shutdown  : $how"
  }
  [void](Remove-VeyraTempDir $profileRoot)
}
exit $exitCode
