<#
.SYNOPSIS
  Probe (security audit 2026-12-12, S7): does a web page get dangerous file types saved to disk without
  the user being asked?

.DESCRIPTION
  Serves a page on 127.0.0.1 (tests/security/dangerous_download_server.js) that, on load and without any
  user action, starts downloads of probe.library-ms, probe.searchConnector-ms, probe.url, probe.exe and a
  control probe.txt. Veyra (a test build: --veyra-download-dir) opens it with a fresh profile; after the page
  finished, the script lists which files are in the download folder (complete or partial). Reports, does not
  judge: "saved" means the type landed on disk without a prompt. No input is sent to any window.

.EXAMPLE
  ./tests/security/dangerous_download_probe.ps1 -ExePath E:\veyra_wt\security\app\Release\veyra.exe
#>
[CmdletBinding()]
param(
  [string] $ExePath = '',
  [int] $Port = 18933,
  [string] $First = 'probe.library-ms',
  [int] $TimeoutSec = 40
)

$ErrorActionPreference = 'Stop'
Import-Module (Join-Path $PSScriptRoot 'VeyraTestCommon.psm1') -Force

$exe = Resolve-VeyraExe $ExePath
$workDir = New-VeyraTempDir 'dlprobe'
$profileRoot = Join-Path $workDir 'profile'
$downloads = Join-Path $workDir 'downloads'
New-Item -ItemType Directory -Path $profileRoot, $downloads -Force | Out-Null
$server = $null
$launch = $null
$exitCode = 1
try {
  $server = Start-Process node -ArgumentList (('"{0}" {1} {2}' -f (Join-Path $PSScriptRoot 'dangerous_download_server.js'), $Port, $First)) -PassThru -WindowStyle Hidden
  Start-Sleep -Milliseconds 800
  $launch = Start-VeyraIsolated -ExePath $exe -ProfileRoot $profileRoot -ExtraArgs @("--veyra-start-url=http://127.0.0.1:$Port/", "--veyra-download-dir=$downloads")
  if ($null -eq (Wait-VeyraWindow -Launch $launch -TimeoutSec 30)) { throw 'No window' }
  Assert-VeyraProfileIsolated -Launch $launch -ProfileRoot $profileRoot
  $deadline = [DateTime]::UtcNow.AddSeconds($TimeoutSec)
  $title = ''
  while ([DateTime]::UtcNow -lt $deadline) {
    $launch.Process.Refresh()
    $title = $launch.Process.MainWindowTitle
    if ($title -like 'DL-PROBE-DONE*') { break }
    Start-Sleep -Milliseconds 250
  }
  Write-Host "title: $title"
  Start-Sleep -Seconds 4  # Let the last downloads finish.
  $present = @(Get-ChildItem -LiteralPath $downloads -File -Force | ForEach-Object { $_.Name })
  Write-Host ("files in the download folder: {0}" -f ($present -join ', '))
  foreach ($n in 'probe.library-ms', 'probe.searchConnector-ms', 'probe.url', 'probe.exe', 'probe.txt') {
    $hit = @($present | Where-Object { $_ -eq $n -or $_ -like "$n*" -or $_ -like ($n -replace '\.[^.]+$', '') + '*' + [IO.Path]::GetExtension($n) })
    Write-Host ("  {0,-26} {1}" -f $n, $(if ($hit.Count) { 'saved: ' + ($hit -join ', ') } else { 'not saved' }))
  }
  $exitCode = 0
} catch {
  Write-Host "ERROR: $($_.Exception.Message)" -ForegroundColor Red
} finally {
  if ($launch) { [void](Stop-VeyraIsolated -Launch $launch) }
  if ($server -and -not $server.HasExited) { Stop-Process -Id $server.Id -Force -ErrorAction SilentlyContinue }
  [void](Remove-VeyraTempDir $workDir)
}
exit $exitCode
