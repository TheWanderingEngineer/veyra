<#
.SYNOPSIS
  Publishes a packaged release to the update feed host (UPD-005, UPD-009; docs/RELEASE.md): the mini PC over
  Tailscale, a static-file folder such as /srv/veyra-feed. Uses scp (OpenSSH, part of Windows).

.DESCRIPTION
  Copies every package (*.zip) first and the signed manifests (*.json) last, each manifest through a temporary
  name renamed on the host, so a client never sees a manifest whose package is missing. Verifies every manifest
  with veyra_release_tool before uploading (with the embedded key of -BuildDir, or -PublicKey).
  Tested 2026-11-25 against the mini PC (server/veyra-feed/README.md).

.EXAMPLE
  ./tools/release/publish.ps1 -FeedDir dist\feed -Target user@veyra-mini:/srv/veyra-feed
#>
param(
  [Parameter(Mandatory = $true)] [string] $FeedDir,
  [Parameter(Mandatory = $true)] [string] $Target,   # user@host:/path
  [string] $BuildDir = '',
  [string] $PublicKey = ''
)

$ErrorActionPreference = 'Stop'
$root = Split-Path -Parent (Split-Path -Parent $PSScriptRoot)
if (-not $BuildDir) { $BuildDir = Join-Path $root 'out/win-x64-release/app/Release' }
$tool = Join-Path $BuildDir 'veyra_release_tool.exe'
if ($Target -notmatch '^([^:]+):(/.+)$') { throw 'Target must look like user@host:/absolute/path' }
$sshHost = $Matches[1]
$remote = $Matches[2].TrimEnd('/')

foreach ($platform in Get-ChildItem $FeedDir -Directory) {
  $manifests = @(Get-ChildItem $platform.FullName -Filter '*.json')
  foreach ($m in $manifests) {
    $channel = [IO.Path]::GetFileNameWithoutExtension($m.Name)
    $vargs = @('verify', "--manifest=$($m.FullName)", "--channel=$channel", "--platform=$($platform.Name)")
    if ($PublicKey) { $vargs += "--public=$PublicKey" }
    & $tool @vargs
    if ($LASTEXITCODE) { throw "Manifest $($m.FullName) does not verify; not publishing." }
  }
  & ssh $sshHost "mkdir -p '$remote/$($platform.Name)'"
  if ($LASTEXITCODE) { throw 'ssh mkdir failed' }
  foreach ($zip in Get-ChildItem $platform.FullName -Filter '*.zip') {
    & scp $zip.FullName "${sshHost}:$remote/$($platform.Name)/$($zip.Name)"
    if ($LASTEXITCODE) { throw "Upload of $($zip.Name) failed" }
  }
  foreach ($m in $manifests) {
    $dest = "$remote/$($platform.Name)/$($m.Name)"
    & scp $m.FullName "${sshHost}:$dest.tmp"
    if ($LASTEXITCODE) { throw "Upload of $($m.Name) failed" }
    & ssh $sshHost "mv -f '$dest.tmp' '$dest'"
    if ($LASTEXITCODE) { throw "Publishing $($m.Name) failed" }
  }
}
Write-Host "Published $FeedDir to $Target"
