<#
.SYNOPSIS
  Profile pictures end to end (PRF-003): pick, crop, save, see in the footer and Settings, remove.

.DESCRIPTION
  Starts veyra.exe from a test build on a fresh, isolated temp profile with the test-only CDP port and runs
  picture_cdp.mjs against the sidebar and a veyra://settings tab: refused files, loading a PNG, moving and zooming
  (pointer, wheel, keys, slider), Save (a 256 x 256 WebP data URL), the footer / profile menu / Settings showing it,
  a private window showing the letters, drag and drop onto the editor, Remove. -ShotsDir saves screenshots of the
  editor (light and dark) and the footer. The owner's Veyra and profile are never touched; only the process started
  here is stopped. Sync of the picture is covered by unit tests (SyncProfiles.Picture*).

.EXAMPLE
  ./tests/profiles/picture_e2e.ps1 -ExePath E:\veyra_wt\profilepic\app\Release\veyra.exe -ShotsDir E:\veyra_wt\redesign-shots\profilepic
#>
[CmdletBinding()]
param(
  [string] $ExePath = '',
  [string] $ShotsDir = '',
  [int] $Port = 9361,
  # Temp profiles go here (C: is nearly full on the owner's PC).
  [string] $TempRoot = 'E:\veyra_wt\tmp',
  [switch] $KeepProfile
)

$ErrorActionPreference = 'Stop'
Import-Module (Join-Path $PSScriptRoot '..\security\VeyraTestCommon.psm1') -Force
if ($TempRoot -and (Test-Path (Split-Path -Qualifier $TempRoot))) {
  New-Item -ItemType Directory -Path $TempRoot -Force | Out-Null
  $env:TMP = $TempRoot
  $env:TEMP = $TempRoot
}

$exe = Resolve-VeyraExe $ExePath
$major = [int]((& node --version).TrimStart('v').Split('.')[0])
$nodeArgs = @()
if ($major -lt 22) { $nodeArgs += '--experimental-websocket' }
$profileRoot = New-VeyraTempDir -Prefix 'picture'
$work = Join-Path $profileRoot 'test-images'
Write-Host "Profile: $profileRoot"
$extra = @("--veyra-test-remote-debugging-port=$Port", '--disable-features=CalculateNativeWinOcclusion',
  '--disable-backgrounding-occluded-windows', '--mute-audio', '--veyra-sounds-null-sink', '--veyra-ambient-null-sink')
$launch = Start-VeyraIsolated -ExePath $exe -ProfileRoot $profileRoot -ExtraArgs $extra
$code = 1
try {
  Assert-VeyraProfileIsolated -Launch $launch -ProfileRoot $profileRoot
  if ($ShotsDir) {
    & node @nodeArgs --no-warnings (Join-Path $PSScriptRoot 'picture_cdp.mjs') $Port $work $ShotsDir
  } else {
    & node @nodeArgs --no-warnings (Join-Path $PSScriptRoot 'picture_cdp.mjs') $Port $work
  }
  $code = $LASTEXITCODE
} finally {
  [void](Stop-VeyraIsolated -Launch $launch)
  if (-not $KeepProfile) { [void](Remove-VeyraTempDir $profileRoot) }
}
Write-Host ("Profile picture end-to-end check: " + $(if ($code -eq 0) { 'PASS' } else { 'FAIL' }))
exit $code
