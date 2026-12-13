<#
.SYNOPSIS
  "Clear browsing data" also clears Chromium's hidden lists of visited sites (PRIV-022, privacy audit P4; HIS-003).

.DESCRIPTION
  Five runs of the build's veyra.exe on one fresh profile under %TEMP%, each with the test-only loopback CDP port
  (TST-003, test builds); tests/privacy/clear_data_cdp.mjs drives the first tab with CDP events (no desktop input):
    1 browse   loopback pages on two sites (a cookie) and the -RealSites (https: HTTP/2+3 hints, HSTS, NEL), quit.
               Survey: which of Chromium's candidate files exist and which name a visited host (INFO lines).
    2 clear    Settings > Privacy > "Clear data…" (cookies + cache) through the real dialog; it tells about the next
               start; the cookie is gone. After quitting: the marker <profile>\Default\Veyra\clear-host-lists.pending.
    3 verify   the start removed the lists before Chromium opened them: marker gone, no real-site host in any list
               (after quitting too: only loopback pages were loaded), cookie still gone, pages and cookies work.
    4 history  the real sites again, then veyra://history "Delete browsing history…" (Last hour): marker written.
    5 start    start and quit: marker gone, the real-site hosts gone from the lists again.
  PRIV-022 follow-up ("Cookies" also clears site storage): after the first browse a "store" run writes
  localStorage, IndexedDB, Cache Storage and a service worker on both loopback sites, a setting of Veyra's own
  downloads page, a bookmark and a password. The clear run keeps a page of one site open in a second tab; right after
  the clear both sites' storage is gone (live) and the open page still runs. The clear also leaves
  <profile>\Default\Veyra\clear-site-data.pending; the next start carries it out (no website IndexedDB folder left)
  and Veyra's setting, the bookmark, the password and the history stay. The history delete empties Chromium's site
  engagement lists in Preferences (checked when browsing created some).
  The window appears on screen for about a minute in all. -RealSites '' skips the outside sites (then only the
  marker and the loopback checks run: the lists hold hosts only after https visits).

.EXAMPLE
  powershell -File tests/privacy/clear_data_e2e.ps1 -ExePath E:\veyra_wt\cleardata\app\Release\veyra.exe
#>
[CmdletBinding()]
param(
  [string] $ExePath = '',
  [string] $RealSites = 'https://en.wikipedia.org/wiki/Main_Page,https://www.cloudflare.com/',
  [switch] $KeepProfile
)

$ErrorActionPreference = 'Stop'
Import-Module (Join-Path $PSScriptRoot '..\security\VeyraTestCommon.psm1') -Force
$exe = Resolve-VeyraExe $ExePath

function Get-FreePort {
  $l = [System.Net.Sockets.TcpListener]::new([System.Net.IPAddress]::Loopback, 0)
  $l.Start(); $p = $l.LocalEndpoint.Port; $l.Stop(); return $p
}
$major = [int]((& node --version).TrimStart('v').Split('.')[0])
$nodeArgs = @('--no-warnings')
if ($major -lt 22) { $nodeArgs += '--experimental-websocket' }

$root = New-VeyraTempDir -Prefix 'cleardata'
$profileDir = Join-Path $root 'Default'
$marker = Join-Path $profileDir 'Veyra\clear-host-lists.pending'
$siteMarker = Join-Path $profileDir 'Veyra\clear-site-data.pending'
$sites = @($RealSites -split ',' | Where-Object { $_ })
$siteArg = if ($sites.Count) { $sites -join ',' } else { '-' }
# Registrable names of the real sites as they appear in Chromium's files ("en.wikipedia.org" -> "wikipedia.org").
$hostNeedles = @($sites | ForEach-Object { $h = ([uri]$_).Host; $p = $h.Split('.'); ($p[-2..-1] -join '.') } | Select-Object -Unique)

$script:fails = 0
function Check([bool] $ok, [string] $what, [string] $detail = '') {
  if ($ok) { Write-Host "PASS  $what" } else { Write-Host "FAIL  $what $(if ($detail) { "($detail)" })"; $script:fails++ }
}

# Chromium's candidate files (relative to the profile) that may list visited sites.
$candidates = @('Network\Network Persistent State', 'Network\Reporting and NEL', 'Network\TransportSecurity',
  'Network\SCT Auditing Pending Reports', 'Network\Trust Tokens', 'Network\Device Bound Sessions',
  'Shared Dictionary', 'DIPS', 'Trust Tokens', 'SharedStorage', 'Conversions', 'Attribution Reporting',
  'PersistentOriginTrials', 'Site Characteristics Database', 'heavy_ad_intervention_opt_out.db', 'BudgetDatabase',
  'Download Service', 'Segmentation Platform', 'Feature Engagement Tracker', 'commerce_subscription_db',
  'optimization_guide_hint_cache_store', 'optimization_guide_model_store', 'Network Persistent State',
  'TransportSecurity', 'Reporting and NEL', 'Favicons', 'History', 'Web Data', 'Login Data', 'Preferences')

# Text of every file under |path| (file or folder), bytes as Latin-1 so binary SQLite/LevelDB pages can be searched.
function Get-Bytes([string] $path) {
  if (-not (Test-Path -LiteralPath $path)) { return '' }
  $files = if (Test-Path -LiteralPath $path -PathType Container) { @(Get-ChildItem -LiteralPath $path -Recurse -File) } else { @(Get-Item -LiteralPath $path) }
  $sb = New-Object System.Text.StringBuilder
  foreach ($f in $files) {
    try {
      $b = [System.IO.File]::ReadAllBytes($f.FullName)
      [void]$sb.Append([System.Text.Encoding]::GetEncoding(28591).GetString($b))
    } catch { }
  }
  return $sb.ToString()
}
# Which real-site hosts a file names (TransportSecurity hashes hosts: its entry count is reported instead).
function Get-HostsIn([string] $rel) {
  $text = Get-Bytes (Join-Path $profileDir $rel)
  return @($hostNeedles | Where-Object { $text.Contains($_) })
}
function Get-HstsCount {
  $p = Join-Path $profileDir 'Network\TransportSecurity'
  if (-not (Test-Path -LiteralPath $p)) { return 0 }
  try { $j = Get-Content -LiteralPath $p -Raw | ConvertFrom-Json } catch { return -1 }
  if ($j.PSObject.Properties.Name -contains 'sts') { return @($j.sts).Count }
  return @($j.PSObject.Properties).Count
}
function Write-Survey([string] $label) {
  foreach ($rel in $candidates) {
    $p = Join-Path $profileDir $rel
    if (-not (Test-Path -LiteralPath $p)) { continue }
    $size = if (Test-Path -LiteralPath $p -PathType Container) { (Get-ChildItem -LiteralPath $p -Recurse -File | Measure-Object Length -Sum).Sum } else { (Get-Item -LiteralPath $p).Length }
    $hosts = Get-HostsIn $rel
    Write-Host ("INFO  {0}: {1} ({2} bytes){3}" -f $label, $rel, [int64]$size, $(if ($hosts.Count) { ' names ' + ($hosts -join ', ') } else { '' }))
  }
  Write-Host ("INFO  {0}: HSTS entries {1}" -f $label, (Get-HstsCount))
}
# The lists Veyra clears (app/core/profile_files.cc ChromiumHostListFiles) must not name a real site.
$lists = @('Network\Network Persistent State', 'Network\Reporting and NEL', 'Network\SCT Auditing Pending Reports',
  'Network\Trust Tokens', 'Network Persistent State', 'Reporting and NEL', 'Trust Tokens', 'Shared Dictionary', 'DIPS',
  'PersistentOriginTrials', 'Site Characteristics Database', 'heavy_ad_intervention_opt_out.db', 'BudgetDatabase')
function Get-ListedHosts { return @($lists | ForEach-Object { $h = Get-HostsIn $_; if ($h.Count) { "$_ -> $($h -join ',')" } }) }

# Entries of Chromium's per-site visit records in Preferences (site and media engagement); -1: unreadable.
function Get-EngagementCount {
  $p = Join-Path $profileDir 'Preferences'
  if (-not (Test-Path -LiteralPath $p)) { return 0 }
  try { $j = Get-Content -LiteralPath $p -Raw | ConvertFrom-Json } catch { return -1 }
  $n = 0
  foreach ($name in 'site_engagement', 'media_engagement') {
    $e = $j.profile.content_settings.exceptions.$name
    if ($e) { $n += @($e.PSObject.Properties).Count }
  }
  return $n
}
# Website IndexedDB folders (http_/https_) left in the profile.
function Get-WebIndexedDb {
  $d = Join-Path $profileDir 'IndexedDB'
  if (-not (Test-Path -LiteralPath $d)) { return @() }
  return @(Get-ChildItem -LiteralPath $d | Where-Object { $_.Name -match '^https?_' } | ForEach-Object { $_.Name })
}
function Write-StoreSurvey([string] $label) {
  $have = @('Local Storage', 'Session Storage', 'IndexedDB', 'Service Worker', 'File System', 'WebStorage') |
    Where-Object { Test-Path -LiteralPath (Join-Path $profileDir $_) }
  Write-Host ("INFO  {0}: site storage folders: {1}" -f $label, ($have -join ', '))
}

# One fixture port for every run: site storage belongs to an origin (port included), so the sites stay the same.
$fixture = Get-FreePort
function Invoke-Phase([string] $phase, [scriptblock] $whileRunning = $null, [string[]] $extra = @()) {
  $cdp = Get-FreePort
  $run = Start-VeyraIsolated -ExePath $exe -ProfileRoot $root -ExtraArgs (@("--veyra-test-remote-debugging-port=$cdp",
    '--disable-backgrounding-occluded-windows', '--veyra-shields-no-update', '--veyra-start-url=about:blank') + $extra)
  $code = 1
  try {
    Assert-VeyraProfileIsolated -Launch $run -ProfileRoot $root
    if (-not (Wait-VeyraWindow -Launch $run -TimeoutSec 60)) { throw "$phase`: no window" }
    if ($whileRunning) { & $whileRunning }
    if ($phase -ne 'start') {
      & node @nodeArgs (Join-Path $PSScriptRoot 'clear_data_cdp.mjs') $cdp $fixture $phase $siteArg
      $code = $LASTEXITCODE
    } else {
      Start-Sleep -Seconds 3
      $code = 0
    }
  } finally {
    $how = Stop-VeyraIsolated -Launch $run
    Write-Host "INFO  $phase`: browser stopped ($how)"
  }
  if ($code -ne 0) { $script:fails++ }
}

try {
  # 1: browse, then the survey of what Chromium kept.
  Invoke-Phase 'browse'
  Write-Survey 'after browsing'
  if ($sites.Count) {
    $listed = Get-ListedHosts
    Check ($listed.Count -gt 0) 'control: Chromium''s lists name the visited https sites before a clear' 'nothing found: the test would prove nothing'
  }
  Check (-not (Test-Path -LiteralPath $marker)) 'no clear requested yet: no marker'
  $engaged = Get-EngagementCount
  Write-Host "INFO  after browsing: $engaged site/media engagement entries in Preferences"

  # 1b: site storage, Veyra's own page setting, a bookmark, a password.
  Invoke-Phase 'store'
  Check ((Get-WebIndexedDb).Count -gt 0) 'control: website IndexedDB folders exist before the clear'
  Write-StoreSurvey 'before the clear'
  Check (-not (Test-Path -LiteralPath $siteMarker)) 'no site data clear requested yet'

  # 2: the lists survive a plain restart (no marker); clear through the dialog (a second tab stays open on a site).
  Invoke-Phase 'clear' {
    if ($sites.Count) { Check ((Get-ListedHosts).Count -gt 0) 'without a clear the lists survive a restart (control)' }
  } @("--veyra-start-urls=http://127.0.0.1:$fixture/keep.html")
  Check (Test-Path -LiteralPath $marker) 'the clear left the marker for the next start'
  Check (Test-Path -LiteralPath $siteMarker) 'the cookies clear left the site data marker for the next start'

  # 3: the start removes them before Chromium opens them.
  Invoke-Phase 'verify' {
    Check (-not (Test-Path -LiteralPath $marker)) 'the start carried out the marker (gone)'
    Check (-not (Test-Path -LiteralPath $siteMarker)) 'the start carried out the site data marker (gone)'
    $idb = Get-WebIndexedDb
    Check ($idb.Count -eq 0) 'no website IndexedDB folder after the restart' ($idb -join ', ')
    Write-StoreSurvey 'after the restart'
    $left = Get-ListedHosts
    Check ($left.Count -eq 0) 'no visited https site in Chromium''s lists after the restart' ($left -join '; ')
  }
  $left = Get-ListedHosts
  Check ($left.Count -eq 0) 'still none after a session with loopback pages only' ($left -join '; ')
  Write-Host ("INFO  after the clear: HSTS entries {0}" -f (Get-HstsCount))

  # 4 + 5: the same through the history page's time-range dialog.
  if ($sites.Count) { Invoke-Phase 'browse' }
  $engaged = Get-EngagementCount
  Invoke-Phase 'history'
  Check (Test-Path -LiteralPath $marker) 'the history time-range delete left the marker'
  $after = Get-EngagementCount
  if ($engaged -gt 0) {
    Check ($after -eq 0) "the history delete emptied the site engagement lists ($engaged entries before)" "$after left"
  } else {
    Write-Host "INFO  no engagement entries before the history delete ($engaged); $after after"
  }
  Check (-not (Test-Path -LiteralPath $siteMarker)) 'a history delete does not ask for a site data clear'
  Invoke-Phase 'start'
  Check (-not (Test-Path -LiteralPath $marker)) 'the next start carried it out'
  $left = Get-ListedHosts
  Check ($left.Count -eq 0) 'no visited https site in the lists after the history delete and a restart' ($left -join '; ')
  Write-Survey 'at the end'
} finally {
  if ($KeepProfile) { Write-Host "Profile kept: $root" } else { [void](Remove-VeyraTempDir $root) }
}

Write-Host ("Clear browsing data (host lists) end-to-end: {0}" -f $(if ($script:fails) { "FAIL ($($script:fails))" } else { 'PASS' }))
exit $(if ($script:fails) { 1 } else { 0 })
