<#
.SYNOPSIS
  End-to-end check of single instance, command-line URLs, Default Apps registration and the default-browser state.
  Covers: ONB-002 (default-browser state from the user's choice), ONB-003 (links and files from outside open as
  tabs; registration for http/https and .htm/.html/.pdf/.svg/.webp), OSW-009 (installer registers the
  capabilities; uninstall removes them), OSW-004/OSW-006 (AppUserModelID on the Start-menu shortcut), SEC-006
  (veyra://, javascript: and switches smuggled through a link are refused), STR-001 (command-line URLs at startup).

.DESCRIPTION
  Part 1, single instance (the build folder's veyra.exe, temp user data, no network: http://127.0.0.1:9/ is a closed
  port, file pages are local):
    - a fresh start with a file and a URL opens both as tabs (instead of the new tab page);
    - a second veyra.exe with the same user data hands its URL and relative file over and exits within seconds;
      veyra:// and javascript: arguments are refused; an argument list with nothing valid opens no window;
      --veyra-private-window opens a private window, --veyra-new-window a new window;
    - a second veyra.exe with another user data folder is a separate browser.
  Part 2, installer (skipped with -SkipInstall; needs a dev/debug build with update test hooks): builds an installer
  with a test key, installs into a temp root with the Default Apps registration under the test-named key
  HKCU\Software\VeyraTest\Shell\VeyraDB (never the real Software\Clients / Classes / RegisteredApplications), checks
  every value it wrote, the shortcut's AppUserModelID, the default-browser state read from a fake UserChoice key
  (HKCU\Software\VeyraTest\Assoc\VeyraDB), a link handed over through the installed launcher with
  --single-argument (spaces, '&' and a smuggled --switch), an install without --veyra-shell-root that registers
  nothing, and that uninstall removes every registered value. The real registry entries are compared before and
  after. All test keys and temp folders are deleted at the end.

  The browser runs with --veyra-instance-test and writes "INSTANCETEST ..." lines (tabs of every window after a
  start or a hand-over; private windows as counts only) to <user data>\veyra_debug.log. Windows appear briefly; no
  input is sent.

.EXAMPLE
  powershell -File tests/defaultbrowser/defaultbrowser_e2e.ps1 -ExePath 'C:\...\out\win-x64-dev\app\Release\veyra.exe' -WorkDir D:\Temp\veyra-db-e2e
#>
[CmdletBinding()]
param(
  [Parameter(Mandatory = $true)] [string] $ExePath,
  [Parameter(Mandatory = $true)] [string] $WorkDir,
  [switch] $SkipInstall,
  [switch] $Keep
)

$ErrorActionPreference = 'Stop'
$repo = Split-Path -Parent (Split-Path -Parent $PSScriptRoot)
$ExePath = (Resolve-Path $ExePath).Path
$build = Split-Path -Parent $ExePath
$failures = New-Object System.Collections.Generic.List[string]
$testRoot = 'Software\VeyraTest\Shell\VeyraDB'
$assocRoot = 'Software\VeyraTest\Assoc\VeyraDB'
$uninstallKey = 'Software\VeyraTest\Uninstall\VeyraDB'

if (Test-Path $WorkDir) { Remove-Item -Recurse -Force $WorkDir }
New-Item -ItemType Directory -Force $WorkDir | Out-Null
$WorkDir = (Resolve-Path $WorkDir).Path

function Check([bool] $ok, [string] $what) {
  if ($ok) { Write-Host "PASS  $what" } else { Write-Host "FAIL  $what" -ForegroundColor Red; $failures.Add($what) }
}

# Processes started for |$data| (their command line names that user data folder), browser and children.
function Get-DataProcesses([string] $data) {
  @(Get-CimInstance Win32_Process -Filter "Name = 'veyra.exe'" | Where-Object {
      $_.CommandLine -and $_.CommandLine.Contains($data) })
}

function Stop-Data([string] $data) {
  foreach ($p in Get-DataProcesses $data) { Stop-Process -Id $p.ProcessId -Force -ErrorAction SilentlyContinue }
}

function Read-Log([string] $data) {
  $log = Join-Path $data 'veyra_debug.log'
  if (-not (Test-Path $log)) { return '' }
  $fs = [IO.File]::Open($log, 'Open', 'Read', 'ReadWrite')
  try { return (New-Object IO.StreamReader($fs)).ReadToEnd() } finally { $fs.Dispose() }
}

# Waits until the log has |$count| matches of |$pattern|; returns the last match (or $null).
function Wait-Log([string] $data, [string] $pattern, [int] $count = 1, [int] $TimeoutSec = 40) {
  $deadline = (Get-Date).AddSeconds($TimeoutSec)
  while ((Get-Date) -lt $deadline) {
    $m = [regex]::Matches((Read-Log $data), $pattern)
    if ($m.Count -ge $count) { return $m[$m.Count - 1] }
    Start-Sleep -Milliseconds 300
  }
  return $null
}

function Quote([string] $a) { if ($a -match '[\s"]') { '"' + $a.Replace('"', '\"') + '"' } else { $a } }

function Start-Veyra([string] $exe, [string[]] $argv, [string] $cwd = $WorkDir) {
  Start-Process -FilePath $exe -ArgumentList (($argv | ForEach-Object { Quote $_ }) -join ' ') -WorkingDirectory $cwd -PassThru
}

# Starts |$exe| with |$argv| and waits for it to exit; returns @{ exited; code; ms }.
function Invoke-Second([string] $exe, [string[]] $argv, [string] $cwd = $WorkDir, [int] $TimeoutSec = 15) {
  $sw = [Diagnostics.Stopwatch]::StartNew()
  $p = Start-Veyra $exe $argv $cwd
  $exited = $p.WaitForExit($TimeoutSec * 1000)
  return @{ exited = $exited; code = $(if ($exited) { $p.ExitCode } else { -1 }); ms = $sw.ElapsedMilliseconds }
}

# Values under HKCU\<key>, recursively, as "<subkey relative to key>|<name>=<data>" lines.
function Get-RegSnapshot([string] $key) {
  $path = "HKCU:\$key"
  if (-not (Test-Path $path)) { return @() }
  $out = New-Object System.Collections.Generic.List[string]
  $items = @(Get-Item $path) + @(Get-ChildItem $path -Recurse)
  foreach ($k in $items) {
    $rel = $k.Name.Substring(("HKEY_CURRENT_USER\$key").Length).TrimStart('\')
    foreach ($n in $k.GetValueNames()) { $out.Add("$rel|$n=$($k.GetValue($n))") }
  }
  return @($out | Sort-Object)
}

function Get-RealState {
  # What a test must never change: Veyra's real Default Apps entries (if a real install exists) and the user's choice.
  $lines = @()
  foreach ($k in @('Software\Clients\StartMenuInternet\Veyra', 'Software\Classes\VeyraHTML')) { $lines += Get-RegSnapshot $k }
  $ra = Get-ItemProperty 'HKCU:\Software\RegisteredApplications' -ErrorAction SilentlyContinue
  $lines += "RegisteredApplications|Veyra=$($ra.Veyra)"
  foreach ($s in @('http', 'https')) {
    foreach ($c in @('UserChoice', 'UserChoiceLatest')) {
      $u = Get-ItemProperty "HKCU:\Software\Microsoft\Windows\Shell\Associations\UrlAssociations\$s\$c" -ErrorAction SilentlyContinue
      $lines += "$s\$c=$($u.ProgId)"
    }
  }
  foreach ($e in @('.htm', '.html', '.pdf', '.svg', '.webp')) {
    $o = Get-ItemProperty "HKCU:\Software\Classes\$e\OpenWithProgids" -ErrorAction SilentlyContinue
    $lines += "$e|VeyraHTML=$(if ($o -and ($o.PSObject.Properties.Name -contains 'VeyraHTML')) { 'present' } else { 'absent' })"
  }
  return ($lines -join "`n")
}

$realBefore = Get-RealState
$common = @('--veyra-instance-test', '--veyra-shields-no-update')

try {
  # ===================================================================== Part 1: single instance
  Write-Host "== Part 1: single instance ($ExePath)"
  $pages = Join-Path $WorkDir 'pages'
  New-Item -ItemType Directory -Force $pages | Out-Null
  Set-Content -Path (Join-Path $pages 'start page.html') -Value '<!doctype html><title>start</title><p>start'
  Set-Content -Path (Join-Path $pages 'handed.html') -Value '<!doctype html><title>handed</title><p>handed'
  $data = Join-Path $WorkDir 'data1'
  $data2 = Join-Path $WorkDir 'data2'
  $startFile = Join-Path $pages 'start page.html'

  [void](Start-Veyra $ExePath (@("--veyra-user-data-dir=$data") + $common + @($startFile, 'http://127.0.0.1:9/start')))
  $m = Wait-Log $data 'INSTANCETEST startup window=\d+ profile=1 private=0 tabs=(\d+) urls=([^\r\n]*)'
  Check ($null -ne $m) 'fresh start: the browser logs its startup tabs'
  if ($m) {
    $urls = $m.Groups[2].Value
    Check ($m.Groups[1].Value -eq '2' -and $urls -match 'file:///.*/pages/start%20page\.html' -and $urls -match 'http://127\.0\.0\.1:9/start') "fresh start: file + URL open as the only two tabs ($urls)"
  }
  Check ((Read-Log $data) -match 'INSTANCETEST defaultbrowser supported=1 installed=0 registered=0') 'build folder: reported as not installed / not registered'
  Check ((Test-Path (Join-Path $data 'Default'))) 'the browser uses the temp user data'

  # Second launch, same data: hands over and exits. (veyra.exe, CEF's bootstrap, starts in its own folder, so a
  # relative file name means that folder; the installed launcher makes relative names absolute: part 2.)
  $r = Invoke-Second $ExePath @("--veyra-user-data-dir=$data", 'http://127.0.0.1:9/second?a=1&b=2', (Join-Path $pages 'handed.html'), 'veyra://settings', 'javascript:alert(1)') $pages
  Check ($r.exited -and $r.ms -lt 8000) "second launch exited quickly ($($r.ms) ms, exit code $($r.code))"
  $m = Wait-Log $data 'INSTANCETEST relaunch window=\d+ profile=1 private=0 tabs=(\d+) urls=([^\r\n]*)'
  if ($m) {
    $urls = $m.Groups[2].Value
    Check ($m.Groups[1].Value -eq '4' -and $urls -match 'http://127\.0\.0\.1:9/second\?a=1&b=2' -and $urls -match 'file:///.*/pages/handed\.html') "hand-over: URL and file open as tabs of the running window ($urls)"
  } else { Check $false 'hand-over: the running browser logged its tabs' }
  $log = Read-Log $data
  Check ($log -match 'refused a command-line argument \(scheme veyra\)') 'hand-over: veyra:// refused'
  Check ($log -match 'refused a command-line argument \(scheme javascript\)') 'hand-over: javascript: refused'
  Check ($log -notmatch 'Adopting stray browser') 'no Chromium default window was created for the relaunch'
  $browsers = @(Get-DataProcesses $data | Where-Object { $_.CommandLine -notmatch '--type=' })
  Check ($browsers.Count -eq 1) "one browser process for the user data ($($browsers.Count))"

  # Only refused arguments: nothing opens.
  $r = Invoke-Second $ExePath @("--veyra-user-data-dir=$data", 'veyra://settings')
  $m = Wait-Log $data 'INSTANCETEST relaunch windows=(\d+)' 2
  Check ($r.exited -and $m -and $m.Groups[1].Value -eq '1') 'only a refused argument: no new window'

  # Private window, then a new window (jump list tasks).
  $r = Invoke-Second $ExePath @("--veyra-user-data-dir=$data", '--veyra-private-window', 'http://127.0.0.1:9/private')
  $m = Wait-Log $data 'INSTANCETEST relaunch windows=(\d+)' 3
  $log = Read-Log $data
  Check ($r.exited -and $m -and $m.Groups[1].Value -eq '2' -and $log -match 'private=1 tabs=1 urls=<private>') '--veyra-private-window: a private window (URL not logged)'
  Check ($log -notmatch '127\.0\.0\.1:9/private') 'the private URL is never written to the log'
  $r = Invoke-Second $ExePath @("--veyra-user-data-dir=$data", '--veyra-new-window')
  $m = Wait-Log $data 'INSTANCETEST relaunch windows=(\d+)' 4
  Check ($r.exited -and $m -and $m.Groups[1].Value -eq '3') '--veyra-new-window: a new window'
  # Default Apps passes a link after --single-argument: one argument, even if it looks like a switch.
  $psi = New-Object Diagnostics.ProcessStartInfo
  $psi.FileName = $ExePath
  $psi.UseShellExecute = $false
  $psi.Arguments = "`"--veyra-user-data-dir=$data`" --single-argument --veyra-new-window"
  $lp = [Diagnostics.Process]::Start($psi); $lp.WaitForExit(15000) | Out-Null
  $m = Wait-Log $data 'INSTANCETEST relaunch windows=(\d+)' 5
  Check ($m -and $m.Groups[1].Value -eq '3' -and (Read-Log $data) -match 'handed over 0 URL\(s\), refused \d+, opened from another app') '--single-argument --veyra-new-window: not obeyed as a switch, no new window'
  $psi.Arguments = "`"--veyra-user-data-dir=$data`" --single-argument http://127.0.0.1:9/single arg?x=1&y=2"
  $lp = [Diagnostics.Process]::Start($psi); $lp.WaitForExit(15000) | Out-Null
  $m = Wait-Log $data 'INSTANCETEST relaunch windows=(\d+)' 6
  Start-Sleep -Milliseconds 500
  Check ((Read-Log $data) -match 'urls=[^\r\n]*http://127\.0\.0\.1:9/single%20arg\?x=1&y=2') '--single-argument: a link with a space and & opens as one tab'

  # Another user data folder: a separate browser.
  $sw = [Diagnostics.Stopwatch]::StartNew()
  $p2 = Start-Veyra $ExePath (@("--veyra-user-data-dir=$data2") + $common + @('http://127.0.0.1:9/other'))
  $m = Wait-Log $data2 'INSTANCETEST startup window=\d+ profile=1 private=0 tabs=1 urls=http://127\.0\.0\.1:9/other'
  Check ($null -ne $m -and -not $p2.HasExited) 'other user data: a separate browser with its own window'
  Check ((Read-Log $data) -notmatch '127\.0\.0\.1:9/other') 'other user data: nothing handed to the first browser'

  # Quit both through a hand-over (test switch).
  [void](Invoke-Second $ExePath @("--veyra-user-data-dir=$data2", '--veyra-instance-test-quit'))
  [void](Invoke-Second $ExePath @("--veyra-user-data-dir=$data", '--veyra-instance-test-quit'))
  $deadline = (Get-Date).AddSeconds(30)
  while ((Get-Date) -lt $deadline -and ((Get-DataProcesses $data).Count + (Get-DataProcesses $data2).Count) -gt 0) { Start-Sleep -Milliseconds 500 }
  Check (((Get-DataProcesses $data).Count + (Get-DataProcesses $data2).Count) -eq 0) 'both browsers quit'

  # ===================================================================== Part 2: installer
  if (-not $SkipInstall) {
    Write-Host '== Part 2: installer registration (test-named HKCU keys)'
    $tool = Join-Path $build 'veyra_release_tool.exe'
    $keys = Join-Path $WorkDir 'keys'
    New-Item -ItemType Directory -Force $keys | Out-Null
    $secret = Join-Path $keys 'test.key'
    $public = Join-Path $keys 'test.pub'
    & $tool keygen "--secret=$secret" "--public=$public" | Out-Null
    $out = Join-Path $WorkDir 'out'
    & (Join-Path $repo 'tools\release\package.ps1') -BuildDir $build -OutDir $out -SecretKey $secret -PublicKey $public | Out-Null
    $setup = @(Get-ChildItem $out -Filter 'veyra-setup-*.exe')[0].FullName
    Check (Test-Path $setup) 'installer built'
    $install = Join-Path $WorkDir 'install'
    $shortcuts = Join-Path $WorkDir 'shortcuts'
    $p = Start-Process -FilePath $setup -PassThru -Wait -ArgumentList @('--quiet', "`"--veyra-install-root=$install`"",
      "`"--veyra-shortcut-dir=$shortcuts`"", "`"--veyra-uninstall-key=$uninstallKey`"", "`"--veyra-shell-root=$testRoot`"",
      '--veyra-no-launch', "`"--veyra-update-test-key=$public`"")
    Check ($p.ExitCode -eq 0) "installer exit code 0 (got $($p.ExitCode))"
    $exe = Join-Path $install 'veyra.exe'
    $icon = "$exe,0"
    $caps = "$testRoot\Clients\StartMenuInternet\Veyra\Capabilities"
    $expected = @(
      "Classes\VeyraHTML|=Veyra HTML Document", "Classes\VeyraHTML|AppUserModelID=Veyra.Browser",
      "Classes\VeyraHTML\Application|ApplicationName=Veyra", "Classes\VeyraHTML\Application|ApplicationIcon=$icon",
      "Classes\VeyraHTML\Application|ApplicationDescription=Veyra - The web, quietly.",
      "Classes\VeyraHTML\Application|ApplicationCompany=Veyra", "Classes\VeyraHTML\Application|AppUserModelID=Veyra.Browser",
      "Classes\VeyraHTML\DefaultIcon|=$icon", "Classes\VeyraHTML\shell\open\command|=`"$exe`" --single-argument %1",
      "Clients\StartMenuInternet\Veyra|=Veyra", "Clients\StartMenuInternet\Veyra\Capabilities|ApplicationName=Veyra",
      "Clients\StartMenuInternet\Veyra\Capabilities|ApplicationIcon=$icon",
      "Clients\StartMenuInternet\Veyra\Capabilities|ApplicationDescription=Veyra - The web, quietly.",
      "Clients\StartMenuInternet\Veyra\Capabilities\StartMenu|StartMenuInternet=Veyra",
      "Clients\StartMenuInternet\Veyra\Capabilities\URLAssociations|http=VeyraHTML",
      "Clients\StartMenuInternet\Veyra\Capabilities\URLAssociations|https=VeyraHTML",
      "Clients\StartMenuInternet\Veyra\DefaultIcon|=$icon", "Clients\StartMenuInternet\Veyra\shell\open\command|=`"$exe`"",
      "RegisteredApplications|Veyra=$caps")
    foreach ($e in @('.htm', '.html', '.pdf', '.shtml', '.svg', '.webp', '.xht', '.xhtml')) {
      $expected += "Clients\StartMenuInternet\Veyra\Capabilities\FileAssociations|$e=VeyraHTML"
      $expected += "Classes\$e\OpenWithProgids|VeyraHTML="
    }
    $expected = @($expected | Sort-Object)
    $got = Get-RegSnapshot $testRoot
    $missing = @($expected | Where-Object { $got -notcontains $_ })
    $extra = @($got | Where-Object { $expected -notcontains $_ })
    Check ($missing.Count -eq 0 -and $extra.Count -eq 0) "registration: exactly the expected $($expected.Count) values under HKCU\$testRoot (missing: $($missing -join '; ') extra: $($extra -join '; '))"
    $lnk = (New-Object -ComObject Shell.Application).NameSpace($shortcuts).ParseName('Veyra.lnk')
    $aumid = if ($lnk) { $lnk.ExtendedProperty('System.AppUserModel.ID') } else { '' }
    Check ($aumid -eq 'Veyra.Browser') "Start-menu shortcut AppUserModelID = Veyra.Browser (got '$aumid')"
    Check ((Get-RealState) -eq $realBefore) 'real Default Apps entries and user choices unchanged after the test install'

    # Default-browser state from a fake UserChoice (both http and https = VeyraHTML).
    foreach ($s in @('http', 'https')) {
      New-Item -Force "HKCU:\$assocRoot\$s\UserChoice" | Out-Null
      Set-ItemProperty "HKCU:\$assocRoot\$s\UserChoice" -Name ProgId -Value 'VeyraHTML'
    }
    $data3 = Join-Path $WorkDir 'data3'
    $shellArgs = @("--veyra-shell-root=$testRoot", "--veyra-shell-assoc-root=$assocRoot", '--veyra-launcher-quiet', "--veyra-update-test-key=$public")
    [void](Start-Veyra $exe (@("--veyra-user-data-dir=$data3") + $common + $shellArgs))
    $m = Wait-Log $data3 'INSTANCETEST defaultbrowser supported=1 installed=(\d) registered=(\d) state=(\w+)' 1 60
    Check ($m -and $m.Groups[1].Value -eq '1' -and $m.Groups[2].Value -eq '1' -and $m.Groups[3].Value -eq 'default') "installed copy: installed=1 registered=1 state=default ($(if ($m) { $m.Value }))"

    # A link through the installed launcher, the way Default Apps starts it.
    Set-ItemProperty "HKCU:\$assocRoot\https\UserChoice" -Name ProgId -Value 'ChromeHTML'
    $psi = New-Object Diagnostics.ProcessStartInfo
    $psi.FileName = $exe
    $psi.UseShellExecute = $false
    $psi.Arguments = "`"--veyra-user-data-dir=$data3`" --veyra-launcher-quiet --single-argument http://127.0.0.1:9/single arg?a=1&b=2"
    $lp = [Diagnostics.Process]::Start($psi); $lp.WaitForExit(15000) | Out-Null
    $m = Wait-Log $data3 'INSTANCETEST relaunch windows=' 1
    $m = Wait-Log $data3 'INSTANCETEST relaunch window=\d+ profile=1 private=0 tabs=\d+ urls=([^\r\n]*)'
    Check ($m -and $m.Groups[1].Value -match 'http://127\.0\.0\.1:9/single%20arg\?a=1&b=2') "launcher --single-argument: the whole link opens as one tab ($(if ($m) { $m.Groups[1].Value }))"
    $m = Wait-Log $data3 'INSTANCETEST defaultbrowser supported=1 installed=1 registered=1 state=(\w+)' 2
    Check ($m -and $m.Groups[1].Value -eq 'partial') 'fake UserChoice https=ChromeHTML: state=partial'
    # A file name relative to the folder the launcher was started in.
    $psi.WorkingDirectory = $pages
    $psi.Arguments = "`"--veyra-user-data-dir=$data3`" --veyra-launcher-quiet handed.html"
    $lp = [Diagnostics.Process]::Start($psi); $lp.WaitForExit(15000) | Out-Null
    $m = Wait-Log $data3 'INSTANCETEST relaunch windows=' 2
    Start-Sleep -Milliseconds 500
    $urls = [regex]::Matches((Read-Log $data3), 'INSTANCETEST relaunch window=\d+ profile=1 private=0 tabs=\d+ urls=([^\r\n]*)')
    $last = if ($urls.Count) { $urls[$urls.Count - 1].Groups[1].Value } else { '' }
    Check ($last -match 'file:///.*/pages/handed\.html') "launcher: a relative file name opens from the launcher's folder ($last)"
    # A switch smuggled in through a link is one (refused) argument, not a switch.
    $psi.Arguments = "`"--veyra-user-data-dir=$data3`" --veyra-launcher-quiet --single-argument --veyra-instance-test-quit"
    $lp = [Diagnostics.Process]::Start($psi); $lp.WaitForExit(15000) | Out-Null
    $m = Wait-Log $data3 'INSTANCETEST relaunch windows=' 3
    Start-Sleep -Seconds 2
    $log = Read-Log $data3
    Check ($m -and $log -notmatch 'INSTANCETEST quit requested' -and $log -match 'handed over 0 URL\(s\), refused \d+, opened from another app' -and (Get-DataProcesses $data3).Count -gt 0) 'a --switch after --single-argument is not obeyed (browser keeps running)'
    [void](Invoke-Second $exe @("--veyra-user-data-dir=$data3", '--veyra-launcher-quiet', '--veyra-instance-test-quit'))
    $deadline = (Get-Date).AddSeconds(30)
    while ((Get-Date) -lt $deadline -and (Get-DataProcesses $data3).Count -gt 0) { Start-Sleep -Milliseconds 500 }
    Stop-Data $data3

    # An install into another root without --veyra-shell-root registers nothing (e.g. the update e2e test).
    $install2 = Join-Path $WorkDir 'install2'
    $p = Start-Process -FilePath $setup -PassThru -Wait -ArgumentList @('--quiet', "`"--veyra-install-root=$install2`"",
      "`"--veyra-shortcut-dir=$shortcuts\2`"", "`"--veyra-uninstall-key=$uninstallKey-2`"", '--veyra-no-launch', "`"--veyra-update-test-key=$public`"")
    $l2 = Get-Content -Raw (Join-Path $install2 'launcher.log')
    Check ($p.ExitCode -eq 0 -and $l2 -match 'Default Apps registration skipped') 'install without --veyra-shell-root: registration skipped'
    Check ((Get-RealState) -eq $realBefore) 'real entries unchanged after the install without --veyra-shell-root'
    $p = Start-Process -FilePath (Join-Path $install2 'veyra.exe') -PassThru -Wait -ArgumentList @('--uninstall', '--quiet',
      "`"--veyra-shortcut-dir=$shortcuts\2`"", "`"--veyra-uninstall-key=$uninstallKey-2`"")
    for ($i = 0; $i -lt 60 -and (Test-Path $install2); $i++) { Start-Sleep -Milliseconds 500 }
    Check ((Get-RealState) -eq $realBefore -and (Get-RegSnapshot $testRoot).Count -eq $expected.Count) 'its uninstall touches neither the real nor the other install''s registration'

    # Uninstall removes every registered value.
    $p = Start-Process -FilePath $exe -PassThru -Wait -ArgumentList @('--uninstall', '--quiet',
      "`"--veyra-shortcut-dir=$shortcuts`"", "`"--veyra-uninstall-key=$uninstallKey`"", "`"--veyra-shell-root=$testRoot`"")
    for ($i = 0; $i -lt 60 -and (Test-Path $install); $i++) { Start-Sleep -Milliseconds 500 }
    $left = Get-RegSnapshot $testRoot
    Check (-not (Test-Path $install) -and $left.Count -eq 0) "uninstall removed the registration (left: $($left -join '; '))"
    Check (-not (Test-Path "HKCU:\$testRoot\Classes\.html") -and -not (Test-Path "HKCU:\$testRoot\Classes\VeyraHTML") -and -not (Test-Path "HKCU:\$testRoot\Clients\StartMenuInternet\Veyra")) 'uninstall removed Veyra''s keys and the empty OpenWithProgids keys'
  }
} catch {
  Check $false "unexpected error: $_"
} finally {
  foreach ($d in @('data1', 'data2', 'data3')) { Stop-Data (Join-Path $WorkDir $d) }
  Get-Process -ErrorAction SilentlyContinue | Where-Object {
    try { $_.Path -and $_.Path.StartsWith($WorkDir, [StringComparison]::OrdinalIgnoreCase) } catch { $false }
  } | Stop-Process -Force -ErrorAction SilentlyContinue
  foreach ($k in @($testRoot, $assocRoot, $uninstallKey, "$uninstallKey-2")) {
    if (Test-Path "HKCU:\$k") { Remove-Item -Recurse -Force "HKCU:\$k" }
  }
  foreach ($k in @('Software\VeyraTest\Shell', 'Software\VeyraTest\Assoc', 'Software\VeyraTest\Uninstall', 'Software\VeyraTest')) {
    if ((Test-Path "HKCU:\$k") -and -not (Get-ChildItem "HKCU:\$k") -and -not (Get-Item "HKCU:\$k").ValueCount) {
      Remove-Item -Force "HKCU:\$k"
    }
  }
  Check ((Get-RealState) -eq $realBefore) 'real Default Apps entries and user choices unchanged at the end'
  if (-not $Keep) {
    Start-Sleep -Seconds 1
    Remove-Item -Recurse -Force $WorkDir -ErrorAction SilentlyContinue
  }
}

if ($failures.Count -gt 0) {
  Write-Host "defaultbrowser_e2e: $($failures.Count) FAILED" -ForegroundColor Red
  exit 1
}
Write-Host 'defaultbrowser_e2e: all checks passed'
exit 0
