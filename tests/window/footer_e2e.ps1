<#
.SYNOPSIS
  Sidebar footer layout end to end, fully offline. Covers: UI-042 (the "Offline" pill never overlaps the logo, the
  profile button or the footer buttons: the full pill where it fits, the round icon pill where it does not, the Fold
  mark giving way at the narrowest widths, the icon pill in the collapsed rail).

.DESCRIPTION
  Starts veyra.exe twice on fresh, isolated profiles with the test-only CDP port and runs footer_cdp.mjs against the
  sidebar page: once with --veyra-test-network-offline (the network feature reports offline whatever the OS says;
  the machine's network is never touched) and once online. Each run checks at 264 px (default), 250 px, 200 px
  (minimum) and in the rail that the footer's visible parts do not overlap and stay inside the footer.
  -ShotsDir saves a screenshot of the sidebar and a 3x zoom of its footer for each case.

.EXAMPLE
  ./tests/window/footer_e2e.ps1 -ExePath E:\veyra_wt\sidebarfix\app\Release\veyra.exe -ShotsDir E:\veyra_wt\sidebarfix-shots
#>
[CmdletBinding()]
param(
  [string] $ExePath = '',
  [string] $ShotsDir = '',
  [int] $Port = 9341,
  [switch] $KeepProfile
)

$ErrorActionPreference = 'Stop'
Import-Module (Join-Path $PSScriptRoot '..\security\VeyraTestCommon.psm1') -Force

$exe = Resolve-VeyraExe $ExePath
$major = [int]((& node --version).TrimStart('v').Split('.')[0])
$nodeArgs = @()
if ($major -lt 22) { $nodeArgs += '--experimental-websocket' }
$allOk = $true
foreach ($mode in @('offline', 'online')) {
  $profileRoot = New-VeyraTempDir -Prefix 'footer'
  Write-Host "Profile ($mode): $profileRoot"
  # A window behind others must still count as visible (layout and screenshots), whatever the desktop shows.
  $extra = @("--veyra-test-remote-debugging-port=$Port", '--disable-features=CalculateNativeWinOcclusion')
  if ($mode -eq 'offline') { $extra += '--veyra-test-network-offline' }
  $launch = Start-VeyraIsolated -ExePath $exe -ProfileRoot $profileRoot -ExtraArgs $extra
  $code = 1
  try {
    Assert-VeyraProfileIsolated -Launch $launch -ProfileRoot $profileRoot
    # The mode before the (optional) shots folder: Windows PowerShell drops an empty argument to a native command.
    & node @nodeArgs --no-warnings (Join-Path $PSScriptRoot 'footer_cdp.mjs') $Port $mode $ShotsDir
    $code = $LASTEXITCODE
  } finally {
    [void](Stop-VeyraIsolated -Launch $launch)
    if (-not $KeepProfile) { [void](Remove-VeyraTempDir $profileRoot) }
  }
  Write-Host ("Footer ({0}): {1}" -f $mode, $(if ($code -eq 0) { 'PASS' } else { 'FAIL' }))
  if ($code -ne 0) { $allOk = $false }
}
Write-Host ("Footer end-to-end check: " + $(if ($allOk) { 'PASS' } else { 'FAIL' }))
exit $(if ($allOk) { 0 } else { 1 })
