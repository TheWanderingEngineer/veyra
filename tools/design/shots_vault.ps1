<#
.SYNOPSIS
  Design screenshots of the command palette, the find bar and the Vault page, from a test build on a fresh temp
  profile.

.DESCRIPTION
  Same isolation as shots.ps1 (temp profile, test-only CDP port, only processes started here are stopped). The
  palette is the real overlay window (palette.open through the sidebar's bridge). The Vault page and the find bar
  need a signed-in sync account or Alloy tabs, so they are captured from the Vite dev server of this checkout
  (`npx vite --port 5183 --strictPort` in ui/, started by this script unless -NoDevServer) opened as ordinary tabs:
  their dev mocks answer (devMock.ts presets). No network, no sync server.

.EXAMPLE
  ./tools/design/shots_vault.ps1 -ExePath E:\veyra_wt\rd-vault\app\Release\veyra.exe -OutDir E:\veyra_wt\redesign-shots\vault -Tag after
#>
[CmdletBinding()]
param(
  [Parameter(Mandatory)] [string] $ExePath,
  [Parameter(Mandatory)] [string] $OutDir,
  [string] $Tag = 'shot',
  # palette, vault, states, dialogs, aurora, narrow, findbar (comma list).
  [string] $Sets = 'palette,vault,states,dialogs,aurora,narrow,findbar',
  [string] $Themes = 'light,dark',
  [string] $TempRoot = 'E:\veyra_wt\rd-vault\tmp',
  [switch] $NoDevServer,
  [int] $Port = 9353
)

$ErrorActionPreference = 'Stop'
$repo = Split-Path -Parent (Split-Path -Parent $PSScriptRoot)
Import-Module (Join-Path $repo 'tests\security\VeyraTestCommon.psm1') -Force

New-Item -ItemType Directory -Path $TempRoot -Force | Out-Null
$env:TMP = $TempRoot
$env:TEMP = $TempRoot
$exe = Resolve-VeyraExe $ExePath
$root = New-VeyraTempDir -Prefix 'vshots'

$sqlite = 'E:\veyra_wt\tools\sqlite3.exe'
$dir = Join-Path $root 'Default\Veyra'
New-Item -ItemType Directory -Path $dir -Force | Out-Null
$sql = 'CREATE TABLE prefs (key TEXT PRIMARY KEY NOT NULL, type INTEGER NOT NULL, value TEXT NOT NULL) WITHOUT ROWID; PRAGMA user_version=1;'
$sql += " INSERT INTO prefs VALUES('window.lastPlacement', 2, '0,0,1600,900,1');"
& $sqlite (Join-Path $dir 'prefs.db') $sql

$vite = $null
if (-not $NoDevServer) {
  $ui = Join-Path $repo 'ui'
  $vite = Start-Process -FilePath 'node' -ArgumentList @((Join-Path $ui 'node_modules\vite\bin\vite.js'), '--port', '5183', '--strictPort', '--host', '127.0.0.1') `
    -WorkingDirectory $ui -PassThru -WindowStyle Hidden
  for ($i = 0; $i -lt 60; $i++) {
    try { Invoke-WebRequest -UseBasicParsing -Uri 'http://127.0.0.1:5183/vault.html' -TimeoutSec 2 | Out-Null; break } catch { Start-Sleep -Milliseconds 500 }
  }
}

$launch = Start-VeyraIsolated -ExePath $exe -ProfileRoot $root -ExtraArgs @(
    "--veyra-test-remote-debugging-port=$Port", '--disable-features=CalculateNativeWinOcclusion',
    '--disable-backgrounding-occluded-windows', '--mute-audio', '--veyra-sounds-null-sink', '--veyra-ambient-null-sink')
$code = 1
try {
  Assert-VeyraProfileIsolated -Launch $launch -ProfileRoot $root
  $major = [int]((& node --version).TrimStart('v').Split('.')[0])
  $nodeArgs = @()
  if ($major -lt 22) { $nodeArgs += '--experimental-websocket' }
  & node @nodeArgs --no-warnings (Join-Path $PSScriptRoot 'shots_vault.mjs') $Port $OutDir $Tag $Sets $Themes
  $code = $LASTEXITCODE
} finally {
  [void](Stop-VeyraIsolated -Launch $launch)
  [void](Remove-VeyraTempDir $root)
  if ($vite) { Stop-Process -Id $vite.Id -Force -ErrorAction SilentlyContinue }
}
exit $code
