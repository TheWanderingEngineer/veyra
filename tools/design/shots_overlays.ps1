<#
.SYNOPSIS
  Design screenshots of the sidebar's overlays (menus, popovers, the suggestion list, toasts, inline editors) from a
  test build on a fresh temp profile, in the light and dark theme and at several sidebar widths.

.DESCRIPTION
  Starts veyra.exe on a new temp profile (downloads go to a folder inside it) with the test-only CDP port, then runs
  shots_overlays.mjs, which serves its own loopback pages and files and mocks sync and YouTube sources inside the
  sidebar page. Nothing is fetched from the network and nothing plays (null sinks, muted). The owner's Veyra and
  profile are never touched; only the processes started here are stopped.

.EXAMPLE
  ./tools/design/shots_overlays.ps1 -ExePath E:\veyra_wt\rd-overlays\app\Release\veyra.exe -OutDir E:\veyra_wt\redesign-shots\overlays -Tag after
  ./tools/design/shots_overlays.ps1 ... -Tag aurora -Prefs 'appearance.finish|2|aurora','appearance.aurora.glass|1|100'
#>
[CmdletBinding()]
param(
  [Parameter(Mandatory)] [string] $ExePath,
  [Parameter(Mandatory)] [string] $OutDir,
  [string] $Tag = 'ov',
  [string] $Themes = 'light,dark',
  [string] $Widths = '264',
  # menus, footer, nav, omnibox, toast, editors, synced, private (comma list).
  [string] $Sets = 'menus,footer,nav,omnibox,toast,editors,synced,private',
  # Prefs for the fresh profile, 'key|type|value' (type 0 bool, 1 int, 2 string).
  [string[]] $Prefs = @(),
  [int] $Port = 9355
)

$ErrorActionPreference = 'Stop'
$repo = Split-Path -Parent (Split-Path -Parent $PSScriptRoot)
Import-Module (Join-Path $repo 'tests\security\VeyraTestCommon.psm1') -Force

$exe = Resolve-VeyraExe $ExePath
$root = New-VeyraTempDir -Prefix 'shots-ov'
$downloads = Join-Path $root 'downloads'
New-Item -ItemType Directory -Path $downloads -Force | Out-Null

# Remote search suggestions off: typing in the address field must not reach a search engine (offline only).
$all = @('window.lastPlacement|2|0,0,1600,900,1', 'search.suggest|0|0', 'search.suggestPrivate|0|0') + $Prefs
$sqlite = 'E:\veyra_wt\tools\sqlite3.exe'
$dir = Join-Path $root 'Default\Veyra'
New-Item -ItemType Directory -Path $dir -Force | Out-Null
$sql = 'CREATE TABLE prefs (key TEXT PRIMARY KEY NOT NULL, type INTEGER NOT NULL, value TEXT NOT NULL) WITHOUT ROWID; PRAGMA user_version=1;'
foreach ($p in $all) {
  $k, $t, $v = $p.Split('|', 3)
  $sql += " INSERT INTO prefs VALUES('$($k -replace "'", "''")', $([int]$t), '$($v -replace "'", "''")');"
}
& $sqlite (Join-Path $dir 'prefs.db') $sql

$launch = Start-VeyraIsolated -ExePath $exe -ProfileRoot $root -ExtraArgs @(
    "--veyra-test-remote-debugging-port=$Port", "--veyra-download-dir=$downloads", '--disable-features=CalculateNativeWinOcclusion',
    '--disable-backgrounding-occluded-windows', '--mute-audio', '--veyra-sounds-null-sink', '--veyra-ambient-null-sink')
$code = 1
try {
  Assert-VeyraProfileIsolated -Launch $launch -ProfileRoot $root
  $major = [int]((& node --version).TrimStart('v').Split('.')[0])
  $nodeArgs = @()
  if ($major -lt 22) { $nodeArgs += '--experimental-websocket' }
  & node @nodeArgs --no-warnings (Join-Path $PSScriptRoot 'shots_overlays.mjs') $Port $OutDir $Tag $Themes $Widths $Sets
  $code = $LASTEXITCODE
} finally {
  [void](Stop-VeyraIsolated -Launch $launch)
  [void](Remove-VeyraTempDir $root)
}
exit $code
