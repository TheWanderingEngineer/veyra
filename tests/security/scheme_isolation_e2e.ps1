<#
.SYNOPSIS
  Web content cannot use veyra:// (SEC-006, ARC-004). Covers the 2026-11-25 audit finding F2.

.DESCRIPTION
  Serves a page on 127.0.0.1 (node, tests/security/scheme_isolation_server.js) that tries to load
  veyra://newtab/glossy.css, the sidebar bundle's CSS and JS and veyra://ui/index.html as subresources, and
  checks that window.cefQuery does not exist. Veyra opens it with a fresh profile
  (--veyra-start-url); the page writes its results into its title, which the test reads from the window
  title (no input is sent to any window). Expected: every veyra:// load fails (refused for any
  initiator outside veyra://, BlockForeignInternalLoad), cefQuery is undefined, the page's own stylesheet
  loads (control). Navigations to veyra:// from web content are covered by the self-test (OnBeforeBrowse).

.EXAMPLE
  ./tests/security/scheme_isolation_e2e.ps1 -ExePath E:\veyra_wt\security\app\Release\veyra.exe
#>
[CmdletBinding()]
param(
  [string] $ExePath = '',
  [int] $Port = 18931,
  [int] $TimeoutSec = 45
)

$ErrorActionPreference = 'Stop'
Import-Module (Join-Path $PSScriptRoot 'VeyraTestCommon.psm1') -Force

$exe = Resolve-VeyraExe $ExePath
$assets = Join-Path (Split-Path -Parent $exe) 'resources\ui\assets'
$css = Get-ChildItem -LiteralPath $assets -Filter 'index-*.css' | Select-Object -First 1
$js = Get-ChildItem -LiteralPath $assets -Filter 'index-*.js' | Select-Object -First 1
if (-not $css -or -not $js) { throw "No index-*.css / index-*.js in $assets" }

$workDir = New-VeyraTempDir 'scheme'
$profileRoot = Join-Path $workDir 'profile'
New-Item -ItemType Directory -Path $profileRoot -Force | Out-Null
$server = $null
$launch = $null
$exitCode = 1
try {
  $server = Start-Process node -ArgumentList ('"{0}" {1} {2} {3}' -f (Join-Path $PSScriptRoot 'scheme_isolation_server.js'), $Port, $css.Name, $js.Name) -PassThru -WindowStyle Hidden
  Start-Sleep -Milliseconds 800
  $launch = Start-VeyraIsolated -ExePath $exe -ProfileRoot $profileRoot -ExtraArgs @("--veyra-start-url=http://127.0.0.1:$Port/")
  if ($null -eq (Wait-VeyraWindow -Launch $launch -TimeoutSec 30)) { throw 'No window' }
  Assert-VeyraProfileIsolated -Launch $launch -ProfileRoot $profileRoot
  $title = ''
  $deadline = [DateTime]::UtcNow.AddSeconds($TimeoutSec)
  while ([DateTime]::UtcNow -lt $deadline) {
    $launch.Process.Refresh()
    $title = $launch.Process.MainWindowTitle
    if ($title -like 'PROBE-DONE *') { break }
    Start-Sleep -Milliseconds 250
  }
  Write-Host "title: $title"
  if ($title -notlike 'PROBE-DONE *') { throw 'The probe page did not finish' }
  $expected = @('cefquery=undefined', 'fetch=err', 'glossy=err', 'img=err', 'own=load', 'uicss=err', 'uijs=err')
  $missing = @($expected | Where-Object { $title -notmatch ('(^| )' + [regex]::Escape($_) + '( |$)') })
  # The page then tries location.href = 'veyra://settings/': it must stay on the probe page.
  Start-Sleep -Seconds 4
  $launch.Process.Refresh()
  $after = $launch.Process.MainWindowTitle
  Write-Host "title after the navigation attempt: $after"
  if ($after -notlike 'PROBE-DONE *') { $missing += 'navigation to veyra://settings/ refused' }
  if ($missing.Count -eq 0) {
    Write-Host 'RESULT: PASS (web content cannot load or detect veyra://)' -ForegroundColor Green
    $exitCode = 0
  } else {
    Write-Host ("RESULT: FAIL (expected {0})" -f ($missing -join ', ')) -ForegroundColor Red
  }
} catch {
  Write-Host "ERROR: $($_.Exception.Message)" -ForegroundColor Red
} finally {
  if ($launch) { [void](Stop-VeyraIsolated -Launch $launch) }
  if ($server -and -not $server.HasExited) { Stop-Process -Id $server.Id -Force -ErrorAction SilentlyContinue }
  [void](Remove-VeyraTempDir $workDir)
}
exit $exitCode
