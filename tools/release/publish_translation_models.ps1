<#
.SYNOPSIS
  Copies the on-device translation files (TRN-002, TRN-009: the Bergamot engine and Mozilla's language models) to
  the update feed host, where browsers download them from <feed>/translation/<file>. Changes nothing until -Yes.

.DESCRIPTION
  The files to publish are the "FILE" lines of the compiled-in catalog
  (app/features/translate/core/model_catalog_entries.inc): name on the feed, exact size, SHA-256. -Dir holds the
  files as downloaded from Mozilla (any names: each is matched to its catalog line by its SHA-256; Mozilla's
  Remote Settings CDN locations are in the .inc's header). Only files the catalog names, with its exact size and
  hash, are copied; browsers refuse anything else anyway.

  Each file goes to a temporary name first and is renamed on the host once complete and checked. A file already on
  the host with the same SHA-256 is skipped; one with other bytes is never overwritten (a changed file gets a new
  name in the catalog). Files no longer listed stay on the host for older browsers.

  Order: put the FILE lines in the catalog, publish the files (this script), then ship the build that lists them.

.EXAMPLE
  ./tools/release/publish_translation_models.ps1
  ./tools/release/publish_translation_models.ps1 -Yes
#>
param(
  [string] $Dir = 'E:\veyra_wt\translate_files',
  [string] $Target = 'root@192.168.100.98:/mnt/data/veyra/feed/translation',   # user@host:/path
  [switch] $Yes
)

$ErrorActionPreference = 'Stop'
$root = Split-Path -Parent (Split-Path -Parent $PSScriptRoot)
if ($Target -notmatch '^([^:]+):(/.+)$') { throw 'Target must look like user@host:/absolute/path' }
$sshHost = $Matches[1]
$remote = $Matches[2].TrimEnd('/')

# /* FILE */ {"name", bytes, "sha256", "kind"}
$inc = Get-Content -Raw (Join-Path $root 'app/features/translate/core/model_catalog_entries.inc')
$catalog = @()
foreach ($m in [regex]::Matches($inc, '/\* FILE \*/\s*\{"([a-z0-9.-]+)",\s*(\d+),\s*"([0-9a-f]{64})"')) {
  $catalog += @{ Name = $m.Groups[1].Value; Bytes = [long]$m.Groups[2].Value; Sha = $m.Groups[3].Value }
}
if (-not $catalog.Count) { throw 'No FILE lines found in model_catalog_entries.inc' }

# The local files by SHA-256.
$bySha = @{}
foreach ($f in Get-ChildItem -LiteralPath $Dir -File) {
  $sha = (Get-FileHash -Algorithm SHA256 -LiteralPath $f.FullName).Hash.ToLowerInvariant()
  $bySha[$sha] = $f
}

$files = @()
foreach ($c in $catalog) {
  $f = $bySha[$c.Sha]
  if (-not $f) { throw "No file in $Dir has the SHA-256 of $($c.Name) ($($c.Sha))" }
  if ($f.Length -ne $c.Bytes) { throw "$($f.Name): size $($f.Length), the catalog says $($c.Bytes)" }
  $files += @{ Path = $f.FullName; Name = $c.Name; Sha = $c.Sha; Bytes = $c.Bytes; From = $f.Name }
}

Write-Host "Target: ${sshHost}:$remote/"
foreach ($f in $files) { Write-Host ("  {0,-40} {1,12:N0} bytes  {2}  (from {3})" -f $f.Name, $f.Bytes, $f.Sha, $f.From) }
if (-not $Yes) {
  Write-Host 'Dry run: nothing copied. Add -Yes to publish.'
  return
}

& ssh $sshHost "mkdir -p '$remote' && chmod 755 '$remote'"
if ($LASTEXITCODE) { throw 'ssh mkdir failed' }
foreach ($f in $files) {
  $dest = "$remote/$($f.Name)"
  $existing = (& ssh $sshHost "if [ -f '$dest' ]; then sha256sum '$dest' | cut -d' ' -f1; fi")
  if ($LASTEXITCODE) { throw "ssh check of $dest failed" }
  if ($existing) {
    if ($existing.Trim() -eq $f.Sha) { Write-Host "  $($f.Name): already there"; continue }
    throw "$dest exists on the host with other bytes: give the file a new name in the catalog instead"
  }
  & scp -q $f.Path "${sshHost}:$dest.tmp"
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
Write-Host 'Done. Browsers with this catalog download the files from <feed>/translation/.'
