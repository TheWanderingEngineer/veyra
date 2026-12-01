<#
.SYNOPSIS
  Design screenshots of veyra://settings/: every section, the search, the dialogs, the narrow layout and a private
  window, in the light and the dark theme, with the default finish (Matte) and with Aurora at glass 100.

.DESCRIPTION
  Starts veyra.exe from a test build on a new temp profile (under E:\veyra_wt\rd-settings\tmp, never C:) with the
  test-only CDP port and a maximized window, then runs shots_settings.mjs. The owner's Veyra and profile are never
  touched; only the process started here is stopped.

.EXAMPLE
  ./tools/design/shots_settings.ps1 -ExePath E:\veyra_wt\rd-settings\app\Release\veyra.exe -OutDir E:\veyra_wt\redesign-shots\settings -Tag after
#>
[CmdletBinding()]
param(
  [Parameter(Mandatory)] [string] $ExePath,
  [Parameter(Mandatory)] [string] $OutDir,
  [string] $Tag = 'shot',
  # sections, states, dialogs, narrow, aurora, private (comma list).
  [string] $Sets = 'sections,states,dialogs,narrow,aurora,private',
  # Only these section ids (comma list; empty = all).
  [string] $Only = '',
  [string] $Themes = 'light,dark',
  [string] $TempRoot = 'E:\veyra_wt\rd-settings\tmp',
  [int] $Port = 9351
)

$ErrorActionPreference = 'Stop'
$repo = Split-Path -Parent (Split-Path -Parent $PSScriptRoot)
Import-Module (Join-Path $repo 'tests\security\VeyraTestCommon.psm1') -Force

New-Item -ItemType Directory -Path $TempRoot -Force | Out-Null
$env:TMP = $TempRoot
$env:TEMP = $TempRoot
$exe = Resolve-VeyraExe $ExePath
$root = New-VeyraTempDir -Prefix 'stshots'

# A maximized window (1920x1080 on the owner's display).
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
  & node @nodeArgs --no-warnings (Join-Path $PSScriptRoot 'shots_settings.mjs') $Port $OutDir $Tag $Sets $Themes $Only
  $code = $LASTEXITCODE
} finally {
  [void](Stop-VeyraIsolated -Launch $launch)
  [void](Remove-VeyraTempDir $root)
}
exit $code
