<#
.SYNOPSIS
  Built-in password manager end to end in real tabs against a local fixture server (no external hosts).
  Covers: PWD-002 (save prompt after a successful sign-in, update prompt, fill only after the user picked a login,
  never into a cross-site frame; login forms in open shadow roots and script sign-ins; the generator on a sign-up
  form), PWD-003 (vault round trip; no plaintext in passwords.db; vault key in the OS keystore; copied passwords
  cleared), PWD-005 (CSV export and import through the bridge commands), delete with Undo, Chromium's own password
  manager off; screenshots of the account chooser and Settings > Passwords in light and dark.

.DESCRIPTION
  Starts tests/passwords/passwords_server.js on 127.0.0.1 (random port; http://localhost:<port> is the second site)
  and runs veyra.exe --veyra-passwords-test=<port> on a fresh isolated profile
  (app/features/passwords/passwords_selftest.cc). OS re-authentication is skipped by the test switch. Afterwards:
    - "PWDTEST ..." result lines from <profile>\veyra_debug.log;
    - passwords.db (and its -wal) must not contain the test passwords in the clear;
    - the vault key item exists in <profile>\Keystore (DPAPI file);
    - Chromium's "Login Data" has no saved login (python's sqlite3, when python is available);
    - the exported CSV (<profile>\pwdtest\export.csv) exists (removed with the profile);
    - every "PWDTEST shot <name>" line of the log while the browser runs: screenshots of this test's own browser
      windows (PrintWindow, no input) as <ShotDir or work folder>\<name>-<n>.png.
  The clipboard is an in-process stand-in during the run (the desktop's clipboard is never touched) and the file
  dialogs are replaced by files in <profile>\pwdtest.
  -Chromium runs --veyra-passwords-test=<port>:chromium instead: Chromium's own manager is turned back on, the form
  is submitted, a screenshot of the browser's windows is saved (PrintWindow of this test's own process, no input)
  and the "Login Data" row count is reported: that answers whether Chromium would offer to save as well.

.EXAMPLE
  ./tests/passwords/passwords_e2e.ps1 -ExePath E:\veyra_wt\passwords\app\Release\veyra.exe -WorkDir E:\veyra_wt\runs
#>
# Covers: PWD-002, PWD-003
[CmdletBinding()]
param(
  [string] $ExePath = '',
  [string] $WorkDir = '',
  [int] $TimeoutSec = 480,
  [string] $ShotDir = '',
  [switch] $Chromium,
  [switch] $KeepProfile
)

$ErrorActionPreference = 'Stop'
Import-Module (Join-Path $PSScriptRoot '..\security\VeyraTestCommon.psm1') -Force

$exe = Resolve-VeyraExe $ExePath
$id = [guid]::NewGuid().ToString('N').Substring(0, 8)
if ($WorkDir) {
  $runDir = Join-Path $WorkDir ('passwords-test-' + $id)
  New-Item -ItemType Directory -Path $runDir -Force | Out-Null
} else {
  $runDir = New-VeyraTempDir -Prefix 'passwords'
}
$profileRoot = Join-Path $runDir 'profile'
New-Item -ItemType Directory -Path $profileRoot -Force | Out-Null
Write-Host "Work folder: $runDir"

Add-Type -AssemblyName System.Drawing
Add-Type @'
using System;
using System.Runtime.InteropServices;
public static class VeyraShot {
  public delegate bool EnumProc(IntPtr hwnd, IntPtr lp);
  [DllImport("user32.dll")] public static extern bool EnumWindows(EnumProc cb, IntPtr lp);
  [DllImport("user32.dll")] public static extern uint GetWindowThreadProcessId(IntPtr hwnd, out uint pid);
  [DllImport("user32.dll")] public static extern bool IsWindowVisible(IntPtr hwnd);
  [DllImport("user32.dll")] public static extern bool GetWindowRect(IntPtr hwnd, out RECT r);
  [DllImport("user32.dll")] public static extern bool PrintWindow(IntPtr hwnd, IntPtr hdc, uint flags);
  [StructLayout(LayoutKind.Sequential)] public struct RECT { public int Left, Top, Right, Bottom; }
}
'@

# Screenshots of every visible top-level window of process |procId| (our own launched browser only).
function Save-WindowShots([int] $procId, [string] $prefix) {
  $handles = New-Object System.Collections.ArrayList
  [VeyraShot]::EnumWindows({ param($h, $l)
      $p = 0; [void][VeyraShot]::GetWindowThreadProcessId($h, [ref]$p)
      if ($p -eq $procId -and [VeyraShot]::IsWindowVisible($h)) { [void]$handles.Add($h) }
      return $true }, [IntPtr]::Zero) | Out-Null
  $n = 0
  foreach ($h in $handles) {
    $r = New-Object VeyraShot+RECT
    [void][VeyraShot]::GetWindowRect($h, [ref]$r)
    $w = $r.Right - $r.Left; $hh = $r.Bottom - $r.Top
    if ($w -lt 40 -or $hh -lt 40) { continue }
    $bmp = New-Object System.Drawing.Bitmap $w, $hh
    $g = [System.Drawing.Graphics]::FromImage($bmp)
    $dc = $g.GetHdc()
    [void][VeyraShot]::PrintWindow($h, $dc, 2)  # PW_RENDERFULLCONTENT
    $g.ReleaseHdc($dc); $g.Dispose()
    $file = "$prefix-$n.png"
    $bmp.Save($file, [System.Drawing.Imaging.ImageFormat]::Png); $bmp.Dispose()
    Write-Host "Screenshot: $file (${w}x$hh)"
    $n++
  }
  return $n
}

function Get-LoginDataRows([string] $dbPath) {
  if (-not (Test-Path -LiteralPath $dbPath)) { return 'no file' }
  # A real interpreter, not the Microsoft Store alias.
  $py = Get-Command python -All -ErrorAction SilentlyContinue | Where-Object { $_.Source -notlike '*WindowsApps*' } |
    Select-Object -First 1
  if (-not $py) { return 'python not found' }
  $copy = "$dbPath.copy"
  Copy-Item -LiteralPath $dbPath -Destination $copy -Force
  $code = "import sqlite3,sys; c=sqlite3.connect(sys.argv[1]); print(c.execute('select count(*) from logins').fetchone()[0])"
  $out = & $py.Source -I -c $code $copy 2>&1
  Remove-Item -LiteralPath $copy -Force -ErrorAction SilentlyContinue
  return ($out | Out-String).Trim()
}

$portFile = Join-Path $runDir 'port.txt'
$serverLog = Join-Path $runDir 'server.log'
$server = Start-Process -FilePath 'node' -PassThru -WindowStyle Hidden -ArgumentList @(
  "`"$(Join-Path $PSScriptRoot 'passwords_server.js')`"", "`"$serverLog`"", "`"$portFile`"")
for ($i = 0; $i -lt 100 -and -not (Test-Path $portFile); $i++) { Start-Sleep -Milliseconds 100 }
if (-not (Test-Path $portFile)) { throw 'fixture server did not start' }
$port = (Get-Content $portFile).Trim()
Write-Host "Fixture server: http://127.0.0.1:$port (second site http://localhost:$port)"

$ok = $false
try {
  $switch = if ($Chromium) { "--veyra-passwords-test=${port}:chromium" } else { "--veyra-passwords-test=$port" }
  $extra = @($switch, '--veyra-shields-no-update', '--disable-features=CalculateNativeWinOcclusion')
  $launch = Start-VeyraIsolated -ExePath $exe -ProfileRoot $profileRoot -ExtraArgs $extra
  Assert-VeyraProfileIsolated -Launch $launch -ProfileRoot $profileRoot
  $log = Join-Path $profileRoot 'veyra_debug.log'
  $shotDir = if ($ShotDir) { $ShotDir } else { $runDir }
  New-Item -ItemType Directory -Path $shotDir -Force | Out-Null
  # The screenshots the test asks for ("PWDTEST shot <name>"; it waits for them). "after-sign-in" is taken while
  # Veyra's save question shows: with Veyra's defaults the browser has one window then (no Chromium save bubble,
  # its own top-level window). -Chromium: the form is submitted about 3-4 s after the window opens, the bubble would
  # show right after: windows at 9 s.
  $started = [DateTime]::UtcNow
  $windowsChecked = $false
  $windows = 0
  $shotsTaken = @{}
  while (-not $launch.Process.HasExited) {
    $elapsed = ([DateTime]::UtcNow - $started).TotalSeconds
    if ($Chromium -and -not $windowsChecked -and $elapsed -ge 9) {
      $windowsChecked = $true
      $windows = Save-WindowShots $launch.Pid (Join-Path $shotDir 'chromium')
      Write-Host "Visible top-level windows of the browser after the sign-in: $windows"
    }
    if (Test-Path -LiteralPath $log) {
      $wanted = @()
      try {
        $wanted = @(Select-String -LiteralPath $log -Pattern 'PWDTEST shot (\S+)' |
            ForEach-Object { $_.Matches[0].Groups[1].Value })
      } catch { }  # Being written: next round.
      foreach ($name in $wanted) {
        if ($shotsTaken.ContainsKey($name)) { continue }
        $shotsTaken[$name] = Save-WindowShots $launch.Pid (Join-Path $shotDir $name)
        if ($name -eq 'after-sign-in') {
          $windowsChecked = $true
          $windows = $shotsTaken[$name]
          Write-Host "Visible top-level windows of the browser after the sign-in: $windows"
        }
      }
    }
    if ($elapsed -gt $TimeoutSec) {
      Write-Warning "timed out after $TimeoutSec s; stopping the launched browser"
      [void](Stop-VeyraIsolated -Launch $launch)
      break
    }
    Start-Sleep -Milliseconds 200
  }
  $extraWindow = (-not $Chromium) -and (-not $windowsChecked -or $windows -gt 1)
  $lines = @()
  if (Test-Path -LiteralPath $log) {
    $lines = @(Select-String -LiteralPath $log -Pattern 'PWDTEST |Password' | ForEach-Object {
        $line = $_.Line
        $at = $line.IndexOf('PWDTEST')
        if ($at -lt 0) { $at = [Math]::Max(0, $line.IndexOf('Password')) }
        $line.Substring($at)
      })
  }
  $lines | ForEach-Object { Write-Host $_ }
  $passes = @($lines | Where-Object { $_ -match '^PWDTEST (?!RESULT)\S+ PASS' }).Count
  $fails = @($lines | Where-Object { $_ -match '^PWDTEST (?!RESULT)\S+ FAIL' }).Count
  Write-Host ("{0} checks passed, {1} failed" -f $passes, $fails)
  $ok = [bool]($lines | Where-Object { $_ -eq 'PWDTEST RESULT PASS' })

  $loginData = Get-LoginDataRows (Join-Path $profileRoot 'Default\Login Data')
  Write-Host "Chromium 'Login Data' saved logins: $loginData"
  if (-not $Chromium) {
    if ($extraWindow) { Write-Host 'FAIL  another window (Chromium''s save bubble?) was open after the sign-in, or no count'; $ok = $false }
    if ($loginData -match '^\d+$' -and [int]$loginData -ne 0) { Write-Host 'FAIL  Chromium saved a login'; $ok = $false }
    # No test password in the clear in the vault files.
    foreach ($f in @('passwords.db', 'passwords.db-wal')) {
      $p = Join-Path $profileRoot "Default\Veyra\$f"
      if (-not (Test-Path -LiteralPath $p)) { continue }
      $bytes = [System.IO.File]::ReadAllBytes($p)
      $text = [System.Text.Encoding]::ASCII.GetString($bytes)
      foreach ($secret in @('S3cret-Pass!x', 'N3w-Pass!word9', 'Shad0w-Pass!7', 'Changed-Pass!8', 'Dave-Pass!123', 'Dana-Pass!42', 'Erik-Pass!43', 'Blank-Pass!44')) {
        if ($text.Contains($secret)) { Write-Host "FAIL  $f holds a password in the clear"; $ok = $false }
      }
      Write-Host "PASS  ${f}: no plaintext password ($($bytes.Length) bytes)"
    }
    $export = Join-Path $profileRoot 'pwdtest\export.csv'
    if (Test-Path -LiteralPath $export) { Write-Host "PASS  export written ($((Get-Item -LiteralPath $export).Length) bytes, removed with the profile)" }
    else { Write-Host "FAIL  no export at $export"; $ok = $false }
    foreach ($name in @('after-sign-in', 'chooser-light', 'chooser-dark', 'settings-light', 'settings-dark',
        'settings-import-light', 'settings-import-dark', 'import-guide-light', 'import-guide-dark',
        'ts-offer-save', 'ts-offer-username', 'ts-chooser-identifier')) {
      if (-not $shotsTaken[$name]) { Write-Host "FAIL  no screenshot $name"; $ok = $false }
    }
    $key = Join-Path $profileRoot 'Keystore\item-passwords.vault.Default.dpapi'
    if (Test-Path -LiteralPath $key) { Write-Host 'PASS  vault key in the OS keystore (DPAPI item)' }
    else { Write-Host "FAIL  no keystore item at $key"; $ok = $false }
  }
  if (Test-Path -LiteralPath $serverLog) {
    $hosts = @(Get-Content -LiteralPath $serverLog | ForEach-Object { ($_ | ConvertFrom-Json).host } | Sort-Object -Unique)
    Write-Host ("Fixture hosts requested: {0}" -f ($hosts -join ', '))
  }
} finally {
  New-Item -ItemType File -Path ($portFile + '.stop') -Force | Out-Null
  if (-not $server.WaitForExit(3000)) { Stop-Process -Id $server.Id -Force -ErrorAction SilentlyContinue }
}

Write-Host ('Password manager end-to-end check' + $(if ($Chromium) { ' (Chromium manager on)' } else { '' }) + ': ' +
  $(if ($ok) { 'PASS' } else { 'FAIL' }))
if (-not $KeepProfile -and -not $Chromium) { [void](Remove-VeyraTempDir $runDir) }
exit $(if ($ok) { 0 } else { 1 })
