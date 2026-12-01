<#
.SYNOPSIS
  Design screenshots of the list pages (history, bookmarks, downloads, profiles, error, sync-internals) with
  realistic content, from a test build on a fresh temp profile.

.DESCRIPTION
  Like shots.ps1 (same isolation: temp profile, test-only CDP port, only processes started here are stopped), but
  runs shots_lists.mjs, which first fills the temp profile through the bridge (visits, bookmarks, folders, profiles,
  downloads from its own loopback file server) and then captures light / dark, Matte / Aurora, hover, menus,
  dialogs, a narrow width and a private window. Downloads go to a temp folder (--veyra-download-dir, test builds
  only) that is deleted afterwards; the owner's Downloads folder is never used.

.EXAMPLE
  ./tools/design/shots_lists.ps1 -ExePath E:\veyra_wt\rd-lists\app\Release\veyra.exe -OutDir E:\veyra_wt\redesign-shots\lists -Tag after
#>
[CmdletBinding()]
param(
  [Parameter(Mandatory)] [string] $ExePath,
  [Parameter(Mandatory)] [string] $OutDir,
  [string] $Tag = 'lists',
  # history, bookmarks, downloads, profiles, error, sync, aurora, private, narrow (comma list).
  [string] $Sets = 'history,bookmarks,downloads,profiles,error,sync,aurora,private,narrow',
  [string[]] $Prefs = @(),
  [int] $Port = 9352
)

$ErrorActionPreference = 'Stop'
$repo = Split-Path -Parent (Split-Path -Parent $PSScriptRoot)
Import-Module (Join-Path $repo 'tests\security\VeyraTestCommon.psm1') -Force

$exe = Resolve-VeyraExe $ExePath
$root = New-VeyraTempDir -Prefix 'shots-lists'
$downloads = Join-Path $root 'downloads'
New-Item -ItemType Directory -Path $downloads -Force | Out-Null

$all = @('window.lastPlacement|2|0,0,1600,900,1') + $Prefs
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
  & node @nodeArgs --no-warnings (Join-Path $PSScriptRoot 'shots_lists.mjs') $Port $OutDir $Tag $Sets
  $code = $LASTEXITCODE
} finally {
  [void](Stop-VeyraIsolated -Launch $launch)
  [void](Remove-VeyraTempDir $root)
}
exit $code
