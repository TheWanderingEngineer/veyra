<#
.SYNOPSIS
  End-to-end check of the import from other browsers. Covers: IMP-001 (bookmarks), IMP-002 (history), IMP-003
  (search engines; passwords through the CSV guide) from Settings → Import.

.DESCRIPTION
  Starts the build's veyra.exe on a fresh profile with --veyra-start-url=veyra://settings/#import, the test-only
  loopback CDP port and --veyra-import-roots-test=<temp folder>: Veyra looks for browsers only there, where
  tests/import/import_cdp.mjs writes fixture Chrome / Edge / Brave profiles (it never reads the computer's real
  browsers). The History / Web Data fixtures need SQLite: node:sqlite (Node 22.5+) or a sqlite3 tool (-Sqlite, or
  sqlite3 on PATH). The window appears on screen while it runs (about 20 s).

.EXAMPLE
  powershell -File tests/import/import_e2e.ps1 -ExePath E:\veyra_wt\tools_out\app\Release\veyra.exe -Sqlite E:\veyra_wt\tools\sqlite3.exe
#>
[CmdletBinding()]
param(
  [string] $ExePath = '',
  [string] $Sqlite = '',
  [string] $ShotsDir = ''
)

$ErrorActionPreference = 'Stop'
Import-Module (Join-Path $PSScriptRoot '..\security\VeyraTestCommon.psm1') -Force
$exe = Resolve-VeyraExe $ExePath
if (-not $Sqlite) { $c = Get-Command sqlite3 -ErrorAction SilentlyContinue; if ($c) { $Sqlite = $c.Source } }

$l = [System.Net.Sockets.TcpListener]::new([System.Net.IPAddress]::Loopback, 0)
$l.Start(); $port = $l.LocalEndpoint.Port; $l.Stop()

$root = New-VeyraTempDir -Prefix 'import'
$browsers = Join-Path $root 'browsers'
New-Item -ItemType Directory -Force $browsers | Out-Null
$launch = Start-VeyraIsolated -ExePath $exe -ProfileRoot $root -ExtraArgs @(
  "--veyra-test-remote-debugging-port=$port", '--disable-backgrounding-occluded-windows',
  "--veyra-import-roots-test=$browsers", '--veyra-start-url=veyra://settings/#import')
$code = 1
try {
  Assert-VeyraProfileIsolated -Launch $launch -ProfileRoot $root -TimeoutSec 40
  if (-not (Wait-VeyraWindow -Launch $launch -TimeoutSec 60)) { throw 'no window' }
  $major = [int]((& node --version).TrimStart('v').Split('.')[0])
  $nodeArgs = @()
  if ($major -lt 22) { $nodeArgs += '--experimental-websocket' }
  & node @nodeArgs --no-warnings (Join-Path $PSScriptRoot 'import_cdp.mjs') $port win $browsers "$Sqlite" $ShotsDir
  $code = $LASTEXITCODE
} finally {
  [void](Stop-VeyraIsolated -Launch $launch)
  [void](Remove-VeyraTempDir $root)
}
exit $code
