<#
.SYNOPSIS
  Copies live background files (NTP-003, NTP-006) to the update feed host, where browsers download them from
  <feed>/backgrounds/<file>. The owner runs this; it changes nothing until -Yes is given.

.DESCRIPTION
  For every clip id given (or -All): its video (.webm), its poster (.webp) and its library hover preview (.webm,
  when the clip has one) from -Dir (the output of tools/design/encode_background.ps1), checked against the
  compiled-in catalog (app/features/newtab/core/live_catalog_entries.inc): only files the catalog names, with its
  exact size and SHA-256, are copied. Browsers refuse anything else anyway; this catches a wrong file before it is
  published. A catalog line this script does not understand stops it (a changed line format must be taught here).

  Each file goes to a temporary name first and is renamed on the host once complete, so a client never downloads
  half a file. A file already on the host with the same SHA-256 is skipped; one with different bytes is never
  overwritten (a changed clip gets a new version and file name). Files no longer in the catalog stay on the host:
  old browsers may still use them (remove them by hand once every device has updated).

  The catalog entries must be in the build that users run, so: encode, paste the catalog line, commit, publish
  the files (this script), then ship the release. Publishing first is harmless: nothing names the files yet.

  Without -Yes it only prints what it would do.

.EXAMPLE
  ./tools/release/publish_backgrounds.ps1 -Id rainy-window,night-city
  ./tools/release/publish_backgrounds.ps1 -Id rainy-window,night-city -Yes
  ./tools/release/publish_backgrounds.ps1 -All -Yes
#>
param(
  [string[]] $Id = @(),
  # Every clip of the catalog (what is already on the host with the same SHA-256 is skipped).
  [switch] $All,
  [string] $Dir = 'E:\veyra_wt\backgrounds',
  [string] $Target = 'root@192.168.100.98:/mnt/data/veyra-feed/backgrounds',   # user@host:/path
  # Another catalog file (tests).
  [string] $CatalogFile = '',
  [switch] $Yes
)

$ErrorActionPreference = 'Stop'
$root = Split-Path -Parent (Split-Path -Parent $PSScriptRoot)
if ($Target -notmatch '^([^:]+):(/.+)$') { throw 'Target must look like user@host:/absolute/path' }
$sshHost = $Matches[1]
$remote = $Matches[2].TrimEnd('/')

# The compiled-in catalog, one clip per line:
#   {"id", "Name", "collection", "tags", "file.webm", bytes, "sha", "poster.webp", bytes, "sha",
#    "preview.webm", bytes, "sha", width, height, "tone", seconds},          (no preview: "", 0, "")
if (-not $CatalogFile) { $CatalogFile = Join-Path $root 'app/features/newtab/core/live_catalog_entries.inc' }
$inc = Get-Content -Raw $CatalogFile
$entry = '^\s*\{\s*"([a-z0-9-]+)",\s*"[^"]*",\s*"[a-z0-9-]+",\s*"[a-z0-9 -]*",' +
  '\s*"([a-z0-9-]+\.webm)",\s*(\d+),\s*"([0-9a-f]{64})",' +
  '\s*"([a-z0-9-]+\.webp)",\s*(\d+),\s*"([0-9a-f]{64})",' +
  '\s*"((?:[a-z0-9-]+\.webm)?)",\s*(\d+),\s*"((?:[0-9a-f]{64})?)",' +
  '\s*\d+,\s*\d+,\s*"(?:dark|light)",\s*\d+\s*\},\s*$'
$catalog = [ordered]@{}
foreach ($line in $inc -split "`n") {
  if ($line -notmatch '^\s*\{"') { continue }
  if ($line -notmatch $entry) { throw "Catalog line not understood (a new format?):`n$line" }
  $clip = @(
    @{ Name = $Matches[2]; Bytes = [long]$Matches[3]; Sha = $Matches[4] },
    @{ Name = $Matches[5]; Bytes = [long]$Matches[6]; Sha = $Matches[7] }
  )
  if ($Matches[8]) { $clip += @{ Name = $Matches[8]; Bytes = [long]$Matches[9]; Sha = $Matches[10] } }
  $catalog[$Matches[1]] = $clip
}
if (-not $catalog.Count) { throw "No catalog lines in $CatalogFile" }
if ($All) { $Id = @($catalog.Keys) }
if (-not $Id.Count) { throw 'Give -Id <clip ids> or -All' }
Write-Host ("Catalog: {0} clips, {1} with a preview" -f $catalog.Count, @($catalog.Values | Where-Object { $_.Count -eq 3 }).Count)

$files = @()
foreach ($i in $Id) {
  if (-not $catalog.Contains($i)) { throw "'$i' is not in live_catalog_entries.inc (paste its catalog line first)" }
  foreach ($f in $catalog[$i]) {
    $path = Join-Path $Dir $f.Name
    if (-not (Test-Path -LiteralPath $path)) { throw "Missing $path" }
    $size = (Get-Item -LiteralPath $path).Length
    $sha = (Get-FileHash -Algorithm SHA256 -LiteralPath $path).Hash.ToLowerInvariant()
    if ($size -ne $f.Bytes -or $sha -ne $f.Sha) {
      throw "$($f.Name) does not match the catalog (size $size vs $($f.Bytes), sha256 $sha vs $($f.Sha))"
    }
    $files += @{ Path = $path; Name = $f.Name; Sha = $f.Sha; Bytes = $size }
  }
}

Write-Host "Target: ${sshHost}:$remote/"
foreach ($f in $files) { Write-Host ("  {0}  {1:N0} bytes  {2}" -f $f.Name, $f.Bytes, $f.Sha) }
if (-not $Yes) {
  Write-Host 'Dry run: nothing copied. Add -Yes to publish.'
  return
}

& ssh $sshHost "mkdir -p '$remote'"
if ($LASTEXITCODE) { throw 'ssh mkdir failed' }
foreach ($f in $files) {
  $dest = "$remote/$($f.Name)"
  $existing = (& ssh $sshHost "if [ -f '$dest' ]; then sha256sum '$dest' | cut -d' ' -f1; fi")
  if ($LASTEXITCODE) { throw "ssh check of $dest failed" }
  if ($existing) {
    if ($existing.Trim() -eq $f.Sha) { Write-Host "  $($f.Name): already there"; continue }
    throw "$dest exists on the host with other bytes: give the clip a new -Version instead of replacing it"
  }
  & scp $f.Path "${sshHost}:$dest.tmp"
  if ($LASTEXITCODE) { throw "scp $($f.Name) failed" }
  $copied = (& ssh $sshHost "sha256sum '$dest.tmp' | cut -d' ' -f1").Trim()
  if ($copied -ne $f.Sha) {
    & ssh $sshHost "rm -f '$dest.tmp'"
    throw "$($f.Name) arrived damaged (sha256 $copied)"
  }
  & ssh $sshHost "chmod 644 '$dest.tmp' && mv -f '$dest.tmp' '$dest'"
  if ($LASTEXITCODE) { throw "rename of $($f.Name) failed" }
  Write-Host "  $($f.Name): published"
}
Write-Host 'Done. Browsers with these catalog entries download the files from <feed>/backgrounds/.'
