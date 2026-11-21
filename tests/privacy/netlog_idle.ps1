<#
.SYNOPSIS
  Idle outbound-traffic check using Chromium's NetLog.
  Covers: PRIV-003 (partial: idle phase only), PRIV-001/PRIV-004 (evidence), PRIV-002 (allow-list).

.DESCRIPTION
  Launches veyra.exe with a fresh isolated profile and
      --log-net-log=<tempdir>\netlog.json --net-log-capture-mode=Default
  idles for -IdleSec seconds, closes Veyra gracefully (so the NetLog JSON is finalized;
  a truncated file is repaired best-effort by closing the events array), then parses the
  NetLog and lists every distinct remote host/address that appears in network events:
    * URL_REQUEST / HTTP_STREAM_* / HTTP_TRANSACTION_* params.url (and other *url* params)
    * HOST_RESOLVER_* params.host (DNS lookups)
    * socket / connect-job events: group_name, host, address, address_list (TCP/UDP/QUIC)
  Event type names come from the file's own "constants.logEventTypes" map.
  veyra:// (and other internal schemes), localhost and loopback addresses are excluded.

  Hostnames are compared against tests/privacy/allowed_hosts.txt (exact match).
  IP addresses are reported when they come from a connect/socket event; they are also
  flagged unless listed (DNS answers alone are not flagged, the host name already is).
  Exit 1 on any unexpected host/address unless -ReportOnly.

  Limitations: NetLog only sees traffic that goes through Chromium's network stack
  (that is all Veyra-originated HTTP per ARC-007, but not e.g. OS-level DNS done by
  other components, WinHTTP, or crashpad uploads). The full PRIV-003 test (10 min idle,
  open NTP and settings) and a packet-level capture are still to do.

.EXAMPLE
  ./tests/privacy/netlog_idle.ps1 -ExePath D:\VeyraCache\test-build\veyra.exe -IdleSec 120 -ReportOnly
#>
[CmdletBinding()]
param(
  # Default: out\win-x64-release\app\Release\veyra.exe relative to the repo root.
  [string] $ExePath = '',
  [int] $IdleSec = 120,
  # Veyra currently always opens about:blank and ignores URLs on the command line;
  # any other value is passed as a trailing argument for when that is supported.
  [string] $StartUrl = 'about:blank',
  [string] $AllowListPath = '',
  [switch] $ReportOnly,
  # Keep the NetLog file: copy it here before the temp dir is deleted.
  [string] $KeepNetLogAs = '',
  [int] $WindowTimeoutSec = 60,
  # Analyze an existing NetLog file instead of launching Veyra (debugging / re-analysis).
  [string] $AnalyzeNetLog = ''
)

$ErrorActionPreference = 'Stop'
Import-Module (Join-Path (Split-Path -Parent $PSScriptRoot) 'security\VeyraTestCommon.psm1') -Force
if (-not $AllowListPath) { $AllowListPath = Join-Path $PSScriptRoot 'allowed_hosts.txt' }

$internalSchemes = @('veyra', 'chrome', 'chrome-extension', 'about', 'data', 'blob', 'devtools', 'file', 'javascript', 'filesystem', 'chrome-untrusted')

function Read-JsonFile([string] $path) {
  $text = [System.IO.File]::ReadAllText($path)
  try {
    Add-Type -AssemblyName System.Web.Extensions -ErrorAction Stop
    $ser = New-Object System.Web.Script.Serialization.JavaScriptSerializer
    $ser.MaxJsonLength = [int]::MaxValue
    $ser.RecursionLimit = 1000
    return $ser.DeserializeObject($text)
  } catch [System.IO.FileNotFoundException] {
    return ($text | ConvertFrom-Json -AsHashtable)   # PowerShell 7 fallback
  }
}

# Closes a NetLog that was not finalized (browser killed). Best effort.
function Repair-NetLog([string] $path) {
  $text = [System.IO.File]::ReadAllText($path).TrimEnd()
  if ($text.EndsWith('}') -and $text -match '"polledData"|\]\s*\}\s*$') { return $false }
  $text = $text.TrimEnd(',', "`r", "`n", ' ')
  # Drop a partially written last event.
  $lastClose = $text.LastIndexOf('},')
  if (-not $text.EndsWith('}') -and $lastClose -gt 0) { $text = $text.Substring(0, $lastClose + 1) }
  [System.IO.File]::WriteAllText($path, $text + "]}")
  return $true
}

function Test-IsLoopbackOrLocal([string] $h) {
  if (-not $h) { return $true }
  $h = $h.ToLower().Trim('[', ']')
  if ($h -eq 'localhost' -or $h.EndsWith('.localhost')) { return $true }
  if ($h -match '^127\.' -or $h -eq '::1' -or $h -eq '0.0.0.0' -or $h -eq '::') { return $true }
  return $false
}

function Test-IsIp([string] $h) {
  $ip = $null
  return [System.Net.IPAddress]::TryParse($h.Trim('[', ']'), [ref]$ip)
}

# Extracts a host from values such as "https://a.b/c", "a.b:443", "ssl/a.b:443",
# "pm/ssl/a.b:443", "1.2.3.4:443", "[2001:db8::1]:443".
function Get-HostFromValue([string] $v) {
  if (-not $v) { return $null }
  $v = $v.Trim()
  if ($v -match '^([a-zA-Z][a-zA-Z0-9+.-]*):') {
    $scheme = $Matches[1].ToLower()
    if ($internalSchemes -contains $scheme) { return $null }
    if ($v -match '^[a-zA-Z][a-zA-Z0-9+.-]*://') {
      try { $u = [Uri]$v; if ($u.Host) { return $u.Host.ToLower().Trim('[', ']') } } catch { }
      return $null
    }
  }
  $last = ($v -split '/')[-1]
  if ($last -match '^\[([0-9a-fA-F:.]+)\](?::\d+)?$') { return $Matches[1].ToLower() }
  if ($last -match '^([0-9a-fA-F]*:[0-9a-fA-F:.]+)$' -and (Test-IsIp $last)) { return $last.ToLower() }
  $hostPart = ($last -replace ':\d+$', '').ToLower()
  if ($hostPart -match '^(?:\d{1,3}\.){3}\d{1,3}$') { return $hostPart }
  if ($hostPart -match '^[a-z0-9_-]+(\.[a-z0-9_-]+)+$' -and $hostPart -notmatch '\.(mojom|json|js|cc|h)$') { return $hostPart }
  if ($hostPart -eq 'localhost') { return $hostPart }
  return $null
}

$hostKeyRegex = '(?i)(url|host|origin|server|address|group_name|domain|endpoint|proxy|destination|spdy_session|quic_session)'

$exe = if ($AnalyzeNetLog) { $null } else { Resolve-VeyraExe $ExePath }
$workDir = New-VeyraTempDir 'netlog'
$profileRoot = Join-Path $workDir 'profile'
$netlog = Join-Path $workDir 'netlog.json'
New-Item -ItemType Directory -Path $profileRoot -Force | Out-Null
$launch = $null
$exitCode = 1

try {
 if ($AnalyzeNetLog) {
  Copy-Item -LiteralPath $AnalyzeNetLog -Destination $netlog
  Write-Host "netlog    : analyzing existing file $AnalyzeNetLog"
 } else {
  $extra = @("--log-net-log=$netlog", '--net-log-capture-mode=Default')
  if ($StartUrl -and $StartUrl -ne 'about:blank') {
    Write-Warning "Veyra currently ignores command-line URLs (it always opens about:blank); passing '$StartUrl' anyway."
    $extra += $StartUrl
  }
  Write-Host "veyra.exe : $exe"
  Write-Host "work dir  : $workDir"
  $launch = Start-VeyraIsolated -ExePath $exe -ProfileRoot $profileRoot -ExtraArgs $extra
  $t = Wait-VeyraWindow -Launch $launch -TimeoutSec $WindowTimeoutSec
  if ($null -eq $t) { throw "Main window did not appear within $WindowTimeoutSec s (or the process exited)." }
  Assert-VeyraProfileIsolated -Launch $launch -ProfileRoot $profileRoot
  Write-Host ("window    : visible after {0:N2} s; idling {1} s ..." -f $t, $IdleSec)
  Start-Sleep -Seconds $IdleSec
  $how = Stop-VeyraIsolated -Launch $launch
  $launch = $null
  Write-Host "shutdown  : $how"
  if ($how -eq 'forced') { Write-Warning 'Graceful close failed; the NetLog may be truncated.' }
 }

  if (-not (Test-Path -LiteralPath $netlog)) { throw "NetLog file was not written: $netlog" }
  $repaired = Repair-NetLog $netlog
  if ($repaired) { Write-Warning 'NetLog was not finalized; repaired by closing the events array (best effort).' }
  $size = (Get-Item -LiteralPath $netlog).Length
  if ($KeepNetLogAs) { Copy-Item -LiteralPath $netlog -Destination $KeepNetLogAs -Force; Write-Host "netlog    : kept as $KeepNetLogAs" }

  $log = Read-JsonFile $netlog
  $typeNames = @{}
  foreach ($k in $log['constants']['logEventTypes'].Keys) { $typeNames[[int]$log['constants']['logEventTypes'][$k]] = $k }
  $events = @($log['events'])
  Write-Host ("netlog    : {0:N0} bytes, {1:N0} events" -f $size, $events.Count)

  # Pre-pass: which sources actually sent bytes (to tell the UDP IPv6 probe from traffic).
  $sentSources = @{}
  $typeCounts = @{}
  foreach ($e in $events) {
    $tn = $typeNames[[int]$e['type']]
    if (-not $tn) { $tn = "type$($e['type'])" }
    if ($typeCounts.ContainsKey($tn)) { $typeCounts[$tn]++ } else { $typeCounts[$tn] = 1 }
    if ($tn -match '_BYTES_SENT$' -and $e['source']) { $sentSources[[string]$e['source']['id']] = $true }
  }

  # Event types whose host-like params are NOT contacts: DNS answers/aliases, our own local
  # addresses, server-advertised origins, cached properties, cookie store keys.
  $answerTypes  = '^(HOST_RESOLVER_DNS_TASK.*|HOST_RESOLVER_MANAGER_CACHE_HIT|HOST_RESOLVER_.*RESULTS?|DNS_TRANSACTION_RESPONSE)$'
  $mentionTypes = '^(UDP_LOCAL_ADDRESS|COOKIE_.*|HTTP_SERVER_PROPERTIES_.*|QUIC_SESSION_ORIGIN_FRAME_RECEIVED|.*ACCEPT_CH.*|NETWORK_.*CHANGED|SSL_CERTIFICATES_RECEIVED|CERT_CT_COMPLIANCE_CHECKED|SIGNED_CERTIFICATE_TIMESTAMPS_.*)$'
  $localKeys    = '(?i)(local|source_address|self)'

  $contacts = @{}      # host -> @{ Types; Sources; Events }
  $mentions = @{}      # host -> set of event types
  $dnsAnswers = @{}    # ip -> $true
  $dnsServers = @{}    # ip -> $true
  $probeSources = @{}  # ip -> set of source ids (UDP connects)
  $requests = @{}      # host -> set of "METHOD scheme://host/path"

  foreach ($e in $events) {
    $tn = $typeNames[[int]$e['type']]
    if (-not $tn) { $tn = "type$($e['type'])" }
    if (-not $e.ContainsKey('params') -or $null -eq $e['params']) { continue }
    $params = $e['params']
    $src = if ($e['source']) { [string]$e['source']['id'] } else { '' }

    if ($tn -eq 'DNS_CONFIG_CHANGED') {
      foreach ($ns in @($params['nameservers'])) { $h = Get-HostFromValue ([string]$ns); if ($h) { $dnsServers[$h] = $true } }
      continue
    }
    if ($tn -eq 'URL_REQUEST_START_JOB' -and $params['url']) {
      $h = Get-HostFromValue ([string]$params['url'])
      if ($h -and -not (Test-IsLoopbackOrLocal $h)) {
        $u = [string]$params['url']; $q = $u.IndexOf('?'); if ($q -ge 0) { $u = $u.Substring(0, $q) + '?...' }
        if (-not $requests.ContainsKey($h)) { $requests[$h] = @{} }
        $requests[$h]["$($params['method']) $u"] = $true
      }
    }

    $stack = New-Object System.Collections.Stack
    $stack.Push(@('', $params))
    while ($stack.Count -gt 0) {
      $item = $stack.Pop(); $key = $item[0]; $val = $item[1]
      if ($val -is [System.Collections.IDictionary]) {
        foreach ($k in $val.Keys) { if ([string]$k -notmatch $localKeys) { $stack.Push(@([string]$k, $val[$k])) } }
      } elseif ($val -is [System.Array] -or ($val -is [System.Collections.IList] -and $val -isnot [string])) {
        foreach ($x in $val) { $stack.Push(@($key, $x)) }
      } elseif ($val -is [string] -and $key -match $hostKeyRegex) {
        $h = Get-HostFromValue $val
        if (-not $h -or (Test-IsLoopbackOrLocal $h)) { continue }
        $isIp = Test-IsIp $h
        if ($tn -match $answerTypes) {
          if ($isIp) { $dnsAnswers[$h] = $true } else { if (-not $mentions.ContainsKey($h)) { $mentions[$h] = @{} }; $mentions[$h]["$tn(dns-alias)"] = $true }
          continue
        }
        if ($tn -match $mentionTypes) {
          if (-not $mentions.ContainsKey($h)) { $mentions[$h] = @{} }
          $mentions[$h][$tn] = $true
          continue
        }
        if (-not $contacts.ContainsKey($h)) { $contacts[$h] = @{ Types = @{}; Sources = @{}; Events = 0 } }
        $contacts[$h].Events++
        $contacts[$h].Types[$tn] = $true
        if ($src) { $contacts[$h].Sources[$src] = $true }
        if ($isIp -and $tn -eq 'UDP_CONNECT' -and $src) {
          if (-not $probeSources.ContainsKey($h)) { $probeSources[$h] = @{} }
          $probeSources[$h][$src] = $true
        }
      }
    }
  }

  $allowed = @()
  if (Test-Path -LiteralPath $AllowListPath) {
    $allowed = @(Get-Content -LiteralPath $AllowListPath | ForEach-Object { $_.Trim().ToLower() } | Where-Object { $_ -and -not $_.StartsWith('#') })
  }

  $rows = foreach ($h in $contacts.Keys) {
    $r = $contacts[$h]
    $isIp = Test-IsIp $h
    $status = 'UNEXPECTED'
    if ($allowed -contains $h) { $status = 'allowed' }
    elseif ($isIp -and $dnsServers.ContainsKey($h)) { $status = 'dns-server (OS config)' }
    elseif ($isIp -and $dnsAnswers.ContainsKey($h)) { $status = 'resolved (see host names)' }
    elseif ($isIp -and $probeSources.ContainsKey($h) -and @($r.Types.Keys | Where-Object { $_ -notmatch '^(UDP_CONNECT|SOCKET_CONNECT)$' }).Count -eq 0 -and
            @($probeSources[$h].Keys | Where-Object { $sentSources.ContainsKey($_) }).Count -eq 0) {
      $status = 'udp-connect-no-data (IPv6 reachability probe)'
    }
    [pscustomobject]@{
      Host       = $h
      Kind       = $(if ($isIp) { 'ip' } else { 'name' })
      Events     = $r.Events
      Sources    = $r.Sources.Count
      Status     = $status
      EventTypes = (($r.Types.Keys | Sort-Object) -join ',')
    }
  }
  $rows = @($rows | Sort-Object @{ Expression = 'Kind'; Descending = $true }, @{ Expression = 'Events'; Descending = $true }, 'Host')

  Write-Host ''
  Write-Host 'Event types seen (top 25 by count):'
  $typeCounts.GetEnumerator() | Sort-Object Value -Descending | Select-Object -First 25 |
    ForEach-Object { Write-Host ("  {0,6}  {1}" -f $_.Value, $_.Key) }
  Write-Host ''
  if ($rows.Count -eq 0) {
    Write-Host 'Contacted hosts/addresses: none'
  } else {
    Write-Host 'Contacted hosts/addresses (Events = netlog events naming it, Sources = distinct netlog sources):'
    $rows | Format-Table Host, Kind, Events, Sources, Status -AutoSize | Out-String -Width 250 | Write-Host
    foreach ($r in $rows) { Write-Host ("  {0}: {1}" -f $r.Host, $r.EventTypes) }
    Write-Host ''
  }
  if ($requests.Count -gt 0) {
    Write-Host 'URL requests (URL_REQUEST_START_JOB, query strings elided):'
    foreach ($h in ($requests.Keys | Sort-Object)) { foreach ($u in ($requests[$h].Keys | Sort-Object)) { Write-Host "  $u" } }
    Write-Host ''
  }
  $mentionOnly = @($mentions.Keys | Where-Object { -not $contacts.ContainsKey($_) } | Sort-Object)
  if ($mentionOnly.Count -gt 0) {
    Write-Host 'Mentioned only (DNS aliases / server-advertised origins; not contacts, not flagged):'
    foreach ($h in $mentionOnly) { Write-Host ("  {0}  [{1}]" -f $h, (($mentions[$h].Keys | Sort-Object) -join ',')) }
    Write-Host ''
  }
  $unexpected = @($rows | Where-Object { $_.Status -eq 'UNEXPECTED' })
  if ($unexpected.Count -eq 0) {
    Write-Host "RESULT: PASS (no unexpected hosts in $IdleSec s idle)" -ForegroundColor Green
    $exitCode = 0
  } elseif ($ReportOnly) {
    Write-Host ("RESULT: REPORT-ONLY ({0} unexpected: {1})" -f $unexpected.Count, (($unexpected | ForEach-Object { $_.Host }) -join ', ')) -ForegroundColor Yellow
    $exitCode = 0
  } else {
    Write-Host ("RESULT: FAIL ({0} unexpected: {1})" -f $unexpected.Count, (($unexpected | ForEach-Object { $_.Host }) -join ', ')) -ForegroundColor Red
  }
} catch {
  Write-Host "ERROR: $($_.Exception.Message)" -ForegroundColor Red
  $exitCode = 1
} finally {
  if ($launch) { [void](Stop-VeyraIsolated -Launch $launch) }
  [void](Remove-VeyraTempDir $workDir)
}
exit $exitCode
