<#
.SYNOPSIS
  Design screenshots of the new tab page (veyra://newtab/): the three styles, backgrounds, tile counts, hover and
  focus states, the tile menu, the Customize panel, the shortcut dialog, the widgets, a small window, a private
  window, light and dark, Matte and Aurora (glass 100).

.DESCRIPTION
  Starts tools/design/demo_server.mjs (loopback pages, for the recently closed list), starts veyra.exe from a test
  build on a new temp profile (under E:\veyra_wt\rd-newtab\tmp, never C:) with the test-only CDP port and a maximized
  window, then runs shots_newtab.mjs. The owner's Veyra and profile are never touched; only the processes started
  here are stopped.

.EXAMPLE
  ./tools/design/shots_newtab.ps1 -ExePath E:\veyra_wt\rd-newtab\app\Release\veyra.exe -OutDir E:\veyra_wt\redesign-shots\newtab -Tag after
#>
[CmdletBinding()]
param(
  [Parameter(Mandatory)] [string] $ExePath,
  [Parameter(Mandatory)] [string] $OutDir,
  [string] $Tag = 'shot',
  # default, tiles, styles, bgs, states, customize, dialog, widgets, small, aurora, private, mock (comma list).
  [string] $Sets = 'default,tiles,styles,bgs,states,customize,dialog,widgets,small,aurora,private',
  [string] $Themes = 'light,dark',
  [string] $TempRoot = 'E:\veyra_wt\rd-newtab\tmp',
  [int] $Port = 9354,
  # Base URL of a running Vite dev server (`npx vite --port 5184` in ui/) for the 'mock' set: the restore offers.
  [string] $MockBase = ''
)

$ErrorActionPreference = 'Stop'
$repo = Split-Path -Parent (Split-Path -Parent $PSScriptRoot)
Import-Module (Join-Path $repo 'tests\security\VeyraTestCommon.psm1') -Force

New-Item -ItemType Directory -Path $TempRoot -Force | Out-Null
$env:TMP = $TempRoot
$env:TEMP = $TempRoot
$exe = Resolve-VeyraExe $ExePath
$root = New-VeyraTempDir -Prefix 'ntshots'

$portFile = Join-Path $root 'demo-port.txt'
$server = Start-Process -FilePath 'node' -PassThru -WindowStyle Hidden -ArgumentList @(
    "`"$(Join-Path $PSScriptRoot 'demo_server.mjs')`"", "`"$portFile`"")
for ($i = 0; $i -lt 50 -and -not (Test-Path $portFile); $i++) { Start-Sleep -Milliseconds 100 }
$base = "http://127.0.0.1:$((Get-Content $portFile).Trim())/"

# A maximized window (1920x1080 on the owner's display: the page is about 1656x1000).
$sqlite = 'E:\veyra_wt\tools\sqlite3.exe'
$dir = Join-Path $root 'Default\Veyra'
New-Item -ItemType Directory -Path $dir -Force | Out-Null
$sql = "CREATE TABLE prefs (key TEXT PRIMARY KEY NOT NULL, type INTEGER NOT NULL, value TEXT NOT NULL) WITHOUT ROWID; PRAGMA user_version=1; INSERT INTO prefs VALUES('window.lastPlacement', 2, '0,0,1600,900,1');"
& $sqlite (Join-Path $dir 'prefs.db') $sql

$launch = Start-VeyraIsolated -ExePath $exe -ProfileRoot $root -ExtraArgs @(
    "--veyra-test-remote-debugging-port=$Port", '--disable-features=CalculateNativeWinOcclusion',
    '--disable-backgrounding-occluded-windows', '--mute-audio', '--veyra-sounds-null-sink', '--veyra-ambient-null-sink')
$code = 1
try {
  Assert-VeyraProfileIsolated -Launch $launch -ProfileRoot $root
  $major = [int]((& node --version).TrimStart('v').Split('.')[0])
  $nodeArgs = @()
  if ($major -lt 22) { $nodeArgs += '--experimental-websocket' }
  & node @nodeArgs --no-warnings (Join-Path $PSScriptRoot 'shots_newtab.mjs') $Port $base $OutDir $Tag $Sets $Themes $MockBase
  $code = $LASTEXITCODE
} finally {
  [void](Stop-VeyraIsolated -Launch $launch)
  Stop-Process -Id $server.Id -Force -ErrorAction SilentlyContinue
  [void](Remove-VeyraTempDir $root)
}
exit $code
