# Runs every Windows e2e suite against a dev build (default: main's, E:\veyra_wt\main_dev), one after another
# (HANDBOOK section 4). Temp files on E: (C: is nearly full). Opens windows.
#   -Only a,b        run only these suites (names below; 'check' = check_test_code.ps1)
#   -ExePath <exe>   the dev build to test (a helper's: E:\veyra_wt\<name>\app\Release\veyra.exe)
#   -LogDir <dir>    one <suite>.log per suite (UTF-8) + summary.txt; default E:\veyra_wt\e2e30
#   -TmpRoot <dir>   temp profiles and work folders; default E:\veyra_wt\tmp
#   -UserPrefix p    sync test accounts are called <p>-<random> (e.g. veyratest-<helper>), else each suite's default
#   -TestServer url  the THROWAWAY sync server agent_tools_srv needs (HANDBOOK section 4 "vault"); default
#                    http://100.74.232.97:8791/. The suite is skipped with a clear message when it is not up.
# Suites that use the live sync server wait until 70 s have passed since the previous one (its rate limit on
# anonymous requests). The scripts run from the checkout this file is in.
param(
  [string[]] $Only = @(),
  [string] $ExePath = 'E:\veyra_wt\main_dev\app\Release\veyra.exe',
  [string] $LogDir = 'E:\veyra_wt\e2e30',
  [string] $TmpRoot = 'E:\veyra_wt\tmp',
  [string] $UserPrefix = '',
  [string] $Server = 'http://100.74.232.97:8788/',
  [string] $TestServer = 'http://100.74.232.97:8791/'
)
$ErrorActionPreference = 'Continue'
# With -File, '-Only a,b' arrives as one string 'a,b'.
$Only = @($Only | ForEach-Object { $_ -split ',' } | Where-Object { $_ })
$repo = (Resolve-Path (Join-Path $PSScriptRoot '..\..')).Path
$exe = $ExePath
$out = $LogDir
$tmp = $TmpRoot
$server = $Server
New-Item -ItemType Directory -Force $out, $tmp | Out-Null
$env:TMP = $tmp; $env:TEMP = $tmp
$runs = @(
  @('tabsplus2', "$repo\tests\tabs\tabsplus2_e2e.ps1", @{ ExePath = $exe }),
  @('tabsplus', "$repo\tests\tabs\tabsplus_e2e.ps1", @{ ExePath = $exe; ShotsDir = "$out\tabsplus" }),
  @('tabs', "$repo\tests\tabs\tabs_e2e.ps1", @{ ExePath = $exe }),
  @('splitview', "$repo\tests\splitview\splitview_e2e.ps1", @{ ExePath = $exe; WorkDir = "$tmp\sv40" }),
  @('spaces', "$repo\tests\spaces\spaces_e2e.ps1", @{ ExePath = $exe; WorkDir = $tmp }),
  @('commands', "$repo\tests\commands\commands_e2e.ps1", @{ ExePath = $exe; WorkDir = $tmp }),
  @('taskmanager', "$repo\tests\taskmanager\taskmanager_e2e.ps1", @{ ExePath = $exe; WorkDir = $tmp }),
  @('reauth', "$repo\tests\passwords\reauth_e2e.ps1", @{ ExePath = $exe; WorkDir = $tmp }),
  @('screenshot', "$repo\tests\screenshot\screenshot_e2e.ps1", @{ ExePath = $exe; ShotsDir = "$out\screenshot" }),
  @('import', "$repo\tests\import\import_e2e.ps1", @{ ExePath = $exe; Sqlite = 'E:\veyra_wt\tools\sqlite3.exe'; ShotsDir = "$out\import" }),
  @('welcome', "$repo\tests\welcome\welcome_e2e.ps1", @{ ExePath = $exe; ShotsDir = "$out\welcome" }),
  @('shields_v3', "$repo\tests\shields\shields_v3_e2e.ps1", @{ ExePath = $exe; ShotsDir = "$out\shields3" }),
  @('shields_v2', "$repo\tests\shields\shields_v2_e2e.ps1", @{ ExePath = $exe; ShotsDir = "$out\shields" }),
  @('shields', "$repo\tests\shields\shields_e2e.ps1", @{ ExePath = $exe }),
  @('palette', "$repo\tests\design\palette_e2e.ps1", @{ ExePath = $exe; ShotsDir = "$out\palette" }),
  @('layout', "$repo\tests\window\layout_e2e.ps1", @{ ExePath = $exe; ShotsDir = "$out\layout" }),
  @('window', "$repo\tests\window\window_e2e.ps1", @{ ExePath = $exe }),
  @('translate', "$repo\tests\translate\translate_e2e.ps1", @{ ExePath = $exe; OutDir = "$out\translate" }),
  @('widgets', "$repo\tests\newtab\widgets_e2e.ps1", @{ ExePath = $exe; ShotsDir = "$out\widgets" }),
  @('clipboard', "$repo\tests\sync\clipboard_e2e.ps1", @{ ExePath = $exe; Server = $server }),
  @('tools', "$repo\tests\tools\tools_e2e.ps1", @{ ExePath = $exe; ShotsDir = "$out\tools" }),
  @('update', "$repo\tests\update\update_e2e.ps1", @{ ExePath = $exe; WorkDir = "$tmp\upd30" }),
  @('readinglist', "$repo\tests\readinglist\readinglist_e2e.ps1", @{ ExePath = $exe; ShotsDir = "$out\readinglist" }),
  @('sharedgroups', "$repo\tests\sync\sharedgroups_e2e.ps1", @{ ExePath = $exe; Server = $server; ShotsDir = "$out\sharedgroups" }),
  @('sync_readinglist', "$repo\tests\sync\sync_readinglist_e2e.ps1", @{ ExePath = $exe; Server = $server }),
  @('settings', "$repo\tests\settings\settings_e2e.ps1", @{ ExePath = $exe }),
  @('memory', "$repo\tests\memory\memory_e2e.ps1", @{ ExePath = $exe }),
  @('syncpin', "$repo\tests\sync\syncpin_e2e.ps1", @{ ExePath = $exe; Server = $server }),
  @('sync_tabs', "$repo\tests\sync\sync_tabs_e2e.ps1", @{ ExePath = $exe; Server = $server; ShotsDir = "$out\synctabs" }),
  @('session', "$repo\tests\session\session_e2e.ps1", @{ ExePath = $exe; WorkDir = "$tmp\ses30" }),
  @('rename', "$repo\tests\tabs\rename_e2e.ps1", @{ ExePath = $exe; WorkDir = "$tmp\ren30" }),
  @('fullscreen', "$repo\tests\window\fullscreen_e2e.ps1", @{ ExePath = $exe; WorkDir = "$tmp\fs30" }),
  @('lasttab', "$repo\tests\window\lasttab_e2e.ps1", @{ ExePath = $exe }),
  @('reliability', "$repo\tests\reliability\reliability_e2e.ps1", @{ ExePath = $exe; WorkDir = "$tmp\rel30"; CrashReports = $true }),
  @('workspace', "$repo\tests\workspace\workspace_e2e.ps1", @{ ExePath = $exe; WorkDir = "$tmp\ws30" }),
  @('kanban', "$repo\tests\workspace\kanban_e2e.ps1", @{ ExePath = $exe; WorkDir = "$tmp\kb30" }),
  @('mindmap', "$repo\tests\workspace\mindmap_e2e.ps1", @{ ExePath = $exe; WorkDir = "$tmp\mm30" }),
  @('canvas', "$repo\tests\workspace\canvas_e2e.ps1", @{ ExePath = $exe; WorkDir = "$tmp\cv30" }),
  @('dashboard', "$repo\tests\workspace\dashboard_e2e.ps1", @{ ExePath = $exe; WorkDir = "$tmp\db30" }),
  @('keeptabs', "$repo\tests\session\keeptabs_e2e.ps1", @{ ExePath = $exe; WorkDir = "$tmp\kt32" }),
  @('fedcm', "$repo\tests\stability\fedcm_e2e.ps1", @{ ExePath = $exe }),
  @('sweep', "$repo\tests\stability\sweep_e2e.ps1", @{ ExePath = $exe; WorkDir = "$tmp\sw32" }),
  @('tabs3', "$repo\tests\tabs\tabs3_e2e.ps1", @{ ExePath = $exe; WorkDir = "$tmp\t332" }),
  @('wheel', "$repo\tests\wheel\wheel_e2e.ps1", @{ ExePath = $exe; WorkDir = "$tmp\wh32" }),
  @('wheel_sync', "$repo\tests\wheel\wheel_sync_e2e.ps1", @{ ExePath = $exe; Server = $server; WorkDir = "$tmp\ws32" }),
  @('agent', "$repo\tests\agent\agent_e2e.ps1", @{ ExePath = $exe }),
  @('agent_tools', "$repo\tests\agent\agent_tools_e2e.ps1", @{ ExePath = $exe; WorkDir = "$tmp\at34" }),
  @('livebg', "$repo\tests\newtab\livebg_e2e.ps1", @{ ExePath = $exe; OutDir = "$out\livebg"; WorkDir = "$tmp\livebg-e2e" }),
  @('vpn', "$repo\tests\vpn\vpn_e2e.ps1", @{ ExePath = $exe; Mode = 'both' }),
  @('fingerprint', "$repo\tests\privacy\fingerprint_e2e.ps1", @{ ExePath = $exe }),
  @('clear_data', "$repo\tests\privacy\clear_data_e2e.ps1", @{ ExePath = $exe }),
  @('dlrisk', "$repo\tests\downloads\dlrisk_e2e.ps1", @{ ExePath = $exe }),
  @('dlrisk_eicar', "$repo\tests\downloads\dlrisk_e2e.ps1", @{ ExePath = $exe; Phase = 'eicar'; DownloadDir = "$tmp\dl_eicar" }),
  @('agent_tools_srv', "$repo\tests\agent\agent_tools_e2e.ps1", @{ ExePath = $exe; WorkDir = "$tmp\at36"; Server = $TestServer }),
  @('privacy', "$repo\tests\privacy\privacy_e2e.ps1", @{ ExePath = $exe; WorkDir = "$tmp\priv37" }),
  @('selftest_offline', "$repo\tests\privacy\selftest_offline.ps1", @{ ExePath = $exe; WorkDir = "$tmp\sto39" }),
  @('https_only', "$repo\tests\security\https_only_e2e.ps1", @{ ExePath = $exe }),
  @('safebrowsing', "$repo\tests\safebrowsing\safebrowsing_e2e.ps1", @{ ExePath = $exe }),
  @('clipguard', "$repo\tests\clipguard\clipguard_e2e.ps1", @{ ExePath = $exe }),
  @('certdata', "$repo\tests\update\certdata_e2e.ps1", @{ ExePath = $exe }),
  @('layouts', "$repo\tests\newtab\layouts_e2e.ps1", @{ ExePath = $exe; ShotsDir = "$out\layouts"; WorkDir = "$tmp\lay37" })
)
# On the live sync server (rate limit: ~70 s between these). Each has a -User parameter.
$liveSync = @('clipboard', 'sharedgroups', 'sync_readinglist', 'syncpin', 'sync_tabs', 'wheel_sync')
$lastSyncEnd = [DateTime]::MinValue
$summary = Join-Path $out 'summary.txt'
"run $(Get-Date -Format s) exe $exe" | Out-File -FilePath $summary -Encoding utf8
function Write-Result([string] $line) { $line; $line | Out-File -FilePath $summary -Encoding utf8 -Append }
function Test-SyncServer([string] $url) {
  try {
    $r = Invoke-WebRequest -UseBasicParsing -TimeoutSec 5 -Uri ($url.TrimEnd('/') + '/healthz')
    return $r.StatusCode -eq 200
  } catch { return $false }
}
foreach ($r in $runs) {
  if ($Only.Count -and $Only -notcontains $r[0]) { continue }
  $name = $r[0]
  $log = Join-Path $out "$name.log"
  $a = $r[2].Clone()
  if ($a.ContainsKey('Server') -and $a.Server -eq $TestServer -and -not (Test-SyncServer $TestServer)) {
    "SKIPPED: $name needs a throwaway sync server at $TestServer (none answers /healthz). Start one as HANDBOOK section 4 'vault' says (port 8791), or pass -TestServer." |
      Out-File -FilePath $log -Encoding utf8
    Write-Result "${name}: SKIPPED (needs a throwaway sync server at $TestServer, HANDBOOK section 4)"
    continue
  }
  if ($liveSync -contains $name) {
    $wait = 70 - ((Get-Date) - $lastSyncEnd).TotalSeconds
    if ($wait -gt 0) { Start-Sleep -Seconds ([int][Math]::Ceiling($wait)) }
  }
  if ($UserPrefix -and ($liveSync -contains $name -or $name -eq 'agent_tools_srv')) {
    $a.User = "$UserPrefix-" + -join ((1..6) | ForEach-Object { [char[]]'abcdefghijkmnpqrstuvwxyz23456789' | Get-Random })
  }
  $argText = ($a.GetEnumerator() | ForEach-Object { if ($_.Value -is [bool]) { "-$($_.Key)" } else { "-$($_.Key) '$($_.Value)'" } }) -join ' '
  # Plain bytes to the log (stdout, then stderr): no PowerShell re-encoding of the suites' output.
  # (Start-Process joins -ArgumentList without quoting: one string, the command in double quotes.)
  $cmd = "`$env:TMP='$tmp'; `$env:TEMP='$tmp'; & '$($r[1])' $argText; exit `$LASTEXITCODE"
  $p = Start-Process -FilePath 'powershell.exe' -NoNewWindow -PassThru `
    -RedirectStandardOutput $log -RedirectStandardError "$log.err" `
    -ArgumentList "-NoProfile -ExecutionPolicy Bypass -Command `"$cmd`""
  [void]$p.Handle  # Keeps the exit code readable (PowerShell 5.1).
  $p.WaitForExit()  # This process only (-Wait would also wait for anything a suite left running).
  $code = $p.ExitCode
  if ((Test-Path "$log.err") -and (Get-Item "$log.err").Length -gt 0) { Get-Content "$log.err" | Add-Content -Path $log }
  Remove-Item "$log.err" -ErrorAction SilentlyContinue
  if ($liveSync -contains $name) { $lastSyncEnd = Get-Date }
  $pass = @(Select-String -Path $log -Pattern '^\s*\[?PASS|\bPASS\b' -CaseSensitive -ErrorAction SilentlyContinue).Count
  $fail = @(Select-String -Path $log -Pattern '^\s*\[?FAIL|\bFAIL\b' -CaseSensitive -ErrorAction SilentlyContinue).Count
  Write-Result ("{0}: exit {1} pass-lines={2} fail-lines={3}" -f $name, $code, $pass, $fail)
}
if (-not $Only.Count -or $Only -contains 'check') {
  & powershell -NoProfile -ExecutionPolicy Bypass -File "$repo\tests\security\check_test_code.ps1" *> (Join-Path $out 'check_test_code.log')
  Write-Result "check_test_code: exit $LASTEXITCODE"
}
