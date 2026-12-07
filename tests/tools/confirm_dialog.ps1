<#
.SYNOPSIS
  Answers Chromium's own extension "Remove ...?" dialog in a test Veyra (EXT-011, tools_e2e.ps1): finds the dialog
  window of the given Veyra browser process by its title and posts a key to it (Enter = Remove, Escape = Cancel).

.DESCRIPTION
  The key is posted to that window's own message queue (PostMessage), so it reaches only the test browser's dialog:
  no desktop input, no cursor, no focus change, nothing sent to any other application. Prints "posted <key> to
  <title>" or "no dialog" and exits 0 / 1.
#>
param(
  [Parameter(Mandatory)] [int] $BrowserPid,
  [string] $Title = 'Remove "*"?',
  [ValidateSet('Enter', 'Escape')] [string] $Key = 'Enter',
  [int] $TimeoutSec = 15
)

Add-Type -Namespace VeyraTest -Name Win -MemberDefinition @'
public delegate bool EnumProc(System.IntPtr hwnd, System.IntPtr lparam);
[System.Runtime.InteropServices.DllImport("user32.dll")] public static extern bool EnumWindows(EnumProc cb, System.IntPtr lparam);
[System.Runtime.InteropServices.DllImport("user32.dll")] public static extern uint GetWindowThreadProcessId(System.IntPtr hwnd, out uint pid);
[System.Runtime.InteropServices.DllImport("user32.dll")] public static extern bool IsWindowVisible(System.IntPtr hwnd);
[System.Runtime.InteropServices.DllImport("user32.dll", CharSet = System.Runtime.InteropServices.CharSet.Unicode)] public static extern int GetWindowText(System.IntPtr hwnd, System.Text.StringBuilder s, int n);
[System.Runtime.InteropServices.DllImport("user32.dll")] public static extern bool PostMessage(System.IntPtr hwnd, uint msg, System.IntPtr w, System.IntPtr l);
'@

$vk = if ($Key -eq 'Enter') { 0x0D } else { 0x1B }
$scan = if ($Key -eq 'Enter') { 0x1C } else { 0x01 }
$deadline = (Get-Date).AddSeconds($TimeoutSec)
while ((Get-Date) -lt $deadline) {
  $found = [IntPtr]::Zero
  $foundTitle = ''
  $cb = [VeyraTest.Win+EnumProc] {
    param($h, $l)
    $procId = [uint32]0
    [void][VeyraTest.Win]::GetWindowThreadProcessId($h, [ref]$procId)
    if ($procId -eq $BrowserPid -and [VeyraTest.Win]::IsWindowVisible($h)) {
      $sb = New-Object System.Text.StringBuilder 512
      [void][VeyraTest.Win]::GetWindowText($h, $sb, 512)
      if ($sb.ToString() -like $Title) { $script:found = $h; $script:foundTitle = $sb.ToString(); return $false }
    }
    return $true
  }
  [void][VeyraTest.Win]::EnumWindows($cb, [IntPtr]::Zero)
  if ($script:found -ne [IntPtr]::Zero) {
    $down = [IntPtr](1 -bor ($scan -shl 16))
    $up = [IntPtr]([int64]1 -bor ($scan -shl 16) -bor (1 -shl 30) -bor ([int64]1 -shl 31))
    [void][VeyraTest.Win]::PostMessage($script:found, 0x0100, [IntPtr]$vk, $down)  # WM_KEYDOWN
    [void][VeyraTest.Win]::PostMessage($script:found, 0x0101, [IntPtr]$vk, $up)    # WM_KEYUP
    Write-Host "posted $Key to $($script:foundTitle)"
    exit 0
  }
  Start-Sleep -Milliseconds 250
}
Write-Host 'no dialog'
exit 1
