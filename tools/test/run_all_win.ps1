# Runs every Windows e2e suite against the dev build of main (E:\veyra_wt\main_dev), one after another (HANDBOOK §4).
# Logs in E:\veyra_wt\e2e30 (UTF-16). Temp files on E: (C: is nearly full). -Only a,b runs selected suites. Opens windows.
param([string[]] $Only = @())
$ErrorActionPreference = 'Continue'
$repo = 'C:\Users\HDtog\Desktop\Veyra Browser'
$exe = 'E:\veyra_wt\main_dev\app\Release\veyra.exe'
$out = 'E:\veyra_wt\e2e30'
$server = 'http://100.74.232.97:8788/'
New-Item -ItemType Directory -Force $out, 'E:\veyra_wt\tmp' | Out-Null
$env:TMP = 'E:\veyra_wt\tmp'; $env:TEMP = 'E:\veyra_wt\tmp'
$runs = @(
  @('tabsplus2', "$repo\tests\tabs\tabsplus2_e2e.ps1", @{ ExePath = $exe }),
  @('tabsplus', "$repo\tests\tabs\tabsplus_e2e.ps1", @{ ExePath = $exe; ShotsDir = "$out\tabsplus" }),
  @('tabs', "$repo\tests\tabs\tabs_e2e.ps1", @{ ExePath = $exe }),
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
  @('update', "$repo\tests\update\update_e2e.ps1", @{ ExePath = $exe; WorkDir = "E:\veyra_wt\tmp\upd30" }),
  @('readinglist', "$repo\tests\readinglist\readinglist_e2e.ps1", @{ ExePath = $exe; ShotsDir = "$out\readinglist" }),
  @('sharedgroups', "$repo\tests\sync\sharedgroups_e2e.ps1", @{ ExePath = $exe; Server = $server; ShotsDir = "$out\sharedgroups" }),
  @('sync_readinglist', "$repo\tests\sync\sync_readinglist_e2e.ps1", @{ ExePath = $exe; Server = $server }),
  @('settings', "$repo\tests\settings\settings_e2e.ps1", @{ ExePath = $exe }),
  @('memory', "$repo\tests\memory\memory_e2e.ps1", @{ ExePath = $exe }),
  @('syncpin', "$repo\tests\sync\syncpin_e2e.ps1", @{ ExePath = $exe; Server = $server }),
  @('sync_tabs', "$repo\tests\sync\sync_tabs_e2e.ps1", @{ ExePath = $exe; Server = $server; ShotsDir = "$out\synctabs" }),
  @('session', "$repo\tests\session\session_e2e.ps1", @{ ExePath = $exe; WorkDir = 'E:\veyra_wt\tmp\ses30' }),
  @('rename', "$repo\tests\tabs\rename_e2e.ps1", @{ ExePath = $exe; WorkDir = 'E:\veyra_wt\tmp\ren30' }),
  @('fullscreen', "$repo\tests\window\fullscreen_e2e.ps1", @{ ExePath = $exe; WorkDir = 'E:\veyra_wt\tmp\fs30' }),
  @('lasttab', "$repo\tests\window\lasttab_e2e.ps1", @{ ExePath = $exe }),
  @('reliability', "$repo\tests\reliability\reliability_e2e.ps1", @{ ExePath = $exe; WorkDir = 'E:\veyra_wt\tmp\rel30'; CrashReports = $true }),
  @('workspace', "$repo\tests\workspace\workspace_e2e.ps1", @{ ExePath = $exe; WorkDir = 'E:\veyra_wt\tmp\ws30' }),
  @('kanban', "$repo\tests\workspace\kanban_e2e.ps1", @{ ExePath = $exe; WorkDir = 'E:\veyra_wt\tmp\kb30' }),
  @('mindmap', "$repo\tests\workspace\mindmap_e2e.ps1", @{ ExePath = $exe; WorkDir = 'E:\veyra_wt\tmp\mm30' }),
  @('canvas', "$repo\tests\workspace\canvas_e2e.ps1", @{ ExePath = $exe; WorkDir = 'E:\veyra_wt\tmp\cv30' }),
  @('dashboard', "$repo\tests\workspace\dashboard_e2e.ps1", @{ ExePath = $exe; WorkDir = 'E:\veyra_wt\tmp\db30' }),
  @('keeptabs', "$repo\tests\session\keeptabs_e2e.ps1", @{ ExePath = $exe; WorkDir = 'E:\veyra_wt\tmp\kt32' }),
  @('fedcm', "$repo\tests\stability\fedcm_e2e.ps1", @{ ExePath = $exe }),
  @('sweep', "$repo\tests\stability\sweep_e2e.ps1", @{ ExePath = $exe; WorkDir = 'E:\veyra_wt\tmp\sw32' }),
  @('tabs3', "$repo\tests\tabs\tabs3_e2e.ps1", @{ ExePath = $exe; WorkDir = 'E:\veyra_wt\tmp\t332' }),
  @('wheel', "$repo\tests\wheel\wheel_e2e.ps1", @{ ExePath = $exe; WorkDir = 'E:\veyra_wt\tmp\wh32' }),
  @('wheel_sync', "$repo\tests\wheel\wheel_sync_e2e.ps1", @{ ExePath = $exe; Server = 'http://100.74.232.97:8788/'; WorkDir = 'E:\veyra_wt\tmp\ws32' }),
  @('agent', "$repo\tests\agent\agent_e2e.ps1", @{ ExePath = $exe }),
  @('agent_tools', "$repo\tests\agent\agent_tools_e2e.ps1", @{ ExePath = $exe; WorkDir = 'E:\veyra_wt\tmp\at34' }),
  @('livebg', "$repo\tests\newtab\livebg_e2e.ps1", @{ ExePath = $exe; OutDir = "$out\livebg"; WorkDir = 'E:\veyra_wt\livebg-e2e' }),
  @('vpn', "$repo\tests\vpn\vpn_e2e.ps1", @{ ExePath = $exe; Mode = 'both' }),
  @('fingerprint', "$repo\tests\privacy\fingerprint_e2e.ps1", @{ ExePath = $exe }),
  @('clear_data', "$repo\tests\privacy\clear_data_e2e.ps1", @{ ExePath = $exe }),
  @('dlrisk', "$repo\tests\downloads\dlrisk_e2e.ps1", @{ ExePath = $exe }),
  @('dlrisk_eicar', "$repo\tests\downloads\dlrisk_e2e.ps1", @{ ExePath = $exe; Phase = 'eicar'; DownloadDir = 'E:\veyra_wt\tmp\dl_eicar' }),
  @('agent_tools_srv', "$repo\tests\agent\agent_tools_e2e.ps1", @{ ExePath = $exe; WorkDir = 'E:\veyra_wt\tmp\at36'; Server = 'http://100.74.232.97:8791/' }),
  @('privacy', "$repo\tests\privacy\privacy_e2e.ps1", @{ ExePath = $exe; WorkDir = 'E:\veyra_wt\tmp\priv37' }),
  @('https_only', "$repo\tests\security\https_only_e2e.ps1", @{ ExePath = $exe }),
  @('safebrowsing', "$repo\tests\safebrowsing\safebrowsing_e2e.ps1", @{ ExePath = $exe }),
  @('clipguard', "$repo\tests\clipguard\clipguard_e2e.ps1", @{ ExePath = $exe }),
  @('certdata', "$repo\tests\update\certdata_e2e.ps1", @{ ExePath = $exe }),
  @('layouts', "$repo\tests\newtab\layouts_e2e.ps1", @{ ExePath = $exe; ShotsDir = "$out\layouts"; WorkDir = 'E:\veyra_wt\tmp\lay37' })
)
foreach ($r in $runs) {
  if ($Only.Count -and $Only -notcontains $r[0]) { continue }
  $log = Join-Path $out "$($r[0]).log"
  $a = $r[2]
  & powershell -NoProfile -ExecutionPolicy Bypass -Command "`$env:TMP='E:\veyra_wt\tmp'; `$env:TEMP='E:\veyra_wt\tmp'; & '$($r[1])' $(($a.GetEnumerator() | ForEach-Object { if ($_.Value -is [bool]) { "-$($_.Key)" } else { "-$($_.Key) '$($_.Value)'" } }) -join ' ')" *> $log
  $code = $LASTEXITCODE
  $pass = @(Select-String -Path $log -Pattern '^\s*\[?PASS' -ErrorAction SilentlyContinue).Count
  $fail = @(Select-String -Path $log -Pattern '^\s*\[?FAIL' -ErrorAction SilentlyContinue).Count
  "{0}: exit {1} pass={2} fail={3}" -f $r[0], $code, $pass, $fail
}
if (-not $Only.Count -or $Only -contains 'check') {
  & powershell -NoProfile -ExecutionPolicy Bypass -File "$repo\tests\security\check_test_code.ps1" *> (Join-Path $out 'check_test_code.log')
  "check_test_code: exit $LASTEXITCODE"
}
