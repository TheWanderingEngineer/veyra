<#
.SYNOPSIS
  Turns a video into a Veyra live background (NTP-003): a seamless WebM loop without sound, its poster, and the
  catalog line to paste into app/features/newtab/core/live_catalog_entries.inc.

.DESCRIPTION
  - Loop: the last -Crossfade seconds fade into the clip's own start, so the end meets the beginning without a cut
    (output length = -Duration minus -Crossfade). -Crossfade 0 keeps a source that already loops as it is.
  - Size: at most 2560x1440 (a 1080p source stays 1080p; nothing is upscaled), even dimensions, at most -Fps
    frames per second (30 by default: a background does not need more).
  - Video: VP9 (default, decoded in hardware on most GPUs) or AV1, two-pass, constant quality (-Crf), no audio
    track. Aim: about 10 to 25 MB; the script warns outside that range (raise -Crf to shrink, lower it to improve,
    or give -TargetMB for a fixed size).
  - Poster: the loop's first frame as WebP, at most 1920 px wide (shown at once, before the video plays, and as the
    still frame with "Still" motion or reduced motion). Must stay under 1 MiB.
  - Tone: measured from the poster (average luma), unless -Tone is given: 'light' clips get dark text.
  - Prints each file's size and SHA-256, the .inc line and the same entry as JSON (for a test catalog,
    --veyra-livebg-catalog-test).

  Files are named <id>-v<version>.webm/.webp. A changed clip gets a new -Version (a new file name), never the same
  name with new bytes: clients pin size and SHA-256 per name, and old files leave their caches on their own.

  Needs ffmpeg and ffprobe on PATH (built with libvpx, libaom and libwebp). Downloads nothing.

.EXAMPLE
  ./tools/design/encode_background.ps1 -Source D:\clips\rain.mp4 -Id rainy-window -Name 'Rainy window' -Category rain -Start 4 -Duration 21
#>
param(
  [Parameter(Mandatory = $true)] [string] $Source,
  [Parameter(Mandatory = $true)] [string] $Id,
  [Parameter(Mandatory = $true)] [string] $Name,
  [Parameter(Mandatory = $true)] [ValidateSet('anime', 'cozy', 'rain', 'nature', 'pixel', 'city', 'space')] [string] $Category,
  [int] $Version = 1,
  [double] $Start = 0,
  [double] $Duration = 0,          # seconds of the source to use (0 = all of it from -Start)
  [double] $Crossfade = 1.5,       # seconds; 0 = the source already loops
  [ValidateSet('vp9', 'av1')] [string] $Codec = 'vp9',
  [int] $Crf = 0,                  # 0 = codec default (VP9 33, AV1 36); higher = smaller
  [double] $TargetMB = 0,          # > 0: average bitrate for this size instead of constant quality
  [int] $Fps = 30,
  [ValidateSet('', 'dark', 'light')] [string] $Tone = '',
  [string] $OutDir = 'E:\veyra_wt\backgrounds'
)

$ErrorActionPreference = 'Stop'

# Same rules as the browser's catalog check (live_catalog.cc).
if ($Id -notmatch '^[a-z0-9][a-z0-9-]{0,31}$') { throw "Id must be 1-32 of a-z, 0-9 and '-', not starting with '-'" }
if ($Name.Length -lt 1 -or $Name.Length -gt 40 -or $Name -match '["\\\p{Cc}]') { throw 'Name: 1-40 characters, no quotes, backslashes or control characters' }
if ($Version -lt 1 -or $Version -gt 999) { throw 'Version must be 1..999' }
if (-not (Test-Path -LiteralPath $Source)) { throw "No such file: $Source" }
foreach ($tool in 'ffmpeg', 'ffprobe') {
  if (-not (Get-Command $tool -ErrorAction SilentlyContinue)) { throw "$tool is not on PATH" }
}

$base = "$Id-v$Version"
$null = New-Item -ItemType Directory -Force $OutDir
$webm = Join-Path $OutDir "$base.webm"
$webp = Join-Path $OutDir "$base.webp"
$passlog = Join-Path $OutDir "$base-pass"

function Invoke-Tool([string] $exe, [string[]] $arguments) {
  & $exe @arguments
  if ($LASTEXITCODE) { throw "$exe failed ($LASTEXITCODE): $($arguments -join ' ')" }
}

$inv = [Globalization.CultureInfo]::InvariantCulture
function Num([double] $v) { $v.ToString('0.###', $inv) }

# Source length and the part to use.
$srcLength = [double]::Parse((& ffprobe -v error -show_entries format=duration -of csv=p=0 -- $Source).Trim(), $inv)
if ($Duration -le 0) { $Duration = $srcLength - $Start }
if ($Start + $Duration -gt $srcLength + 0.01) { throw "The source is only $(Num $srcLength) s long" }
if ($Crossfade -lt 0) { throw 'Crossfade must be >= 0' }
if ($Crossfade -gt 0 -and $Duration -le 2 * $Crossfade) { throw 'Duration must be more than twice the crossfade' }
$loopLength = $Duration - $Crossfade

# Picture: cap the frame rate and the size (never upscale), even dimensions, 8-bit 4:2:0.
$picture = "fps=$Fps,scale='min(2560,iw)':'min(1440,ih)':force_original_aspect_ratio=decrease:force_divisible_by=2:flags=lanczos,setsar=1,format=yuv420p"
$cut = "trim=start=$(Num $Start):duration=$(Num $Duration),setpts=PTS-STARTPTS"
if ($Crossfade -gt 0) {
  # [a] = the clip without its first X seconds; [b] = those first X seconds, faded in over [a]'s last X seconds.
  $x = Num $Crossfade
  $graph = "[0:v]$cut,$picture,split[v1][v2];" +
    "[v1]trim=start=$x,setpts=PTS-STARTPTS,fps=$Fps[a];" +
    "[v2]trim=duration=$x,setpts=PTS-STARTPTS,fps=$Fps[b];" +
    "[a][b]xfade=transition=fade:duration=${x}:offset=$(Num ($Duration - 2 * $Crossfade))[out]"
} else {
  $graph = "[0:v]$cut,$picture[out]"
}

if ($Codec -eq 'vp9') {
  if (-not $Crf) { $Crf = 33 }
  $codecArgs = @('-c:v', 'libvpx-vp9', '-row-mt', '1', '-tile-columns', '2', '-deadline', 'good', '-cpu-used', '2', '-auto-alt-ref', '1', '-lag-in-frames', '25')
} else {
  if (-not $Crf) { $Crf = 36 }
  $codecArgs = @('-c:v', 'libaom-av1', '-row-mt', '1', '-tiles', '2x1', '-cpu-used', '4')
}
if ($TargetMB -gt 0) {
  $kbps = [int]($TargetMB * 8 * 1024 / $loopLength)
  $rateArgs = @('-b:v', "${kbps}k", '-maxrate', "$([int]($kbps * 1.5))k", '-bufsize', "$($kbps * 2)k")
} else {
  $rateArgs = @('-crf', "$Crf", '-b:v', '0')
}
$common = @('-hide_banner', '-loglevel', 'error', '-y', '-i', $Source, '-filter_complex', $graph, '-map', '[out]', '-an', '-sn', '-dn') +
  $codecArgs + $rateArgs + @('-g', "$($Fps * 8)", '-pix_fmt', 'yuv420p', '-passlogfile', $passlog)

Write-Host "Encoding $base ($Codec, $(Num $loopLength) s loop)..."
Invoke-Tool ffmpeg ($common + @('-pass', '1', '-f', 'webm', 'NUL'))
Invoke-Tool ffmpeg ($common + @('-pass', '2', '-map_metadata', '-1', '-metadata', "title=$Name", $webm))
Remove-Item "$passlog*" -ErrorAction SilentlyContinue

# Poster: the loop's first frame (what the video starts on, so the fade-in is invisible), at most 1920 px wide.
Invoke-Tool ffmpeg @('-hide_banner', '-loglevel', 'error', '-y', '-i', $webm, '-frames:v', '1',
  '-vf', "scale='min(1920,iw)':-2:flags=lanczos", '-c:v', 'libwebp', '-quality', '80', '-compression_level', '6', $webp)

# Facts for the catalog.
$dims = (& ffprobe -v error -select_streams v:0 -show_entries stream=width,height -of csv=p=0 -- $webm).Trim().Split(',')
$width = [int]$dims[0]; $height = [int]$dims[1]
$audio = (& ffprobe -v error -select_streams a -show_entries stream=index -of csv=p=0 -- $webm)
if ($audio) { throw 'The output has an audio track (it must not)' }
if (-not $Tone) {
  # ffmpeg prints the filter's metadata on stderr (read here as text, not as errors).
  $ErrorActionPreference = 'Continue'
  $stats = & ffmpeg -hide_banner -loglevel info -i $webp -vf 'signalstats,metadata=print:key=lavfi.signalstats.YAVG' -f null NUL 2>&1 |
    ForEach-Object { "$_" }
  $ErrorActionPreference = 'Stop'
  $luma = ($stats | Select-String 'YAVG=([\d.]+)' | Select-Object -First 1).Matches.Groups[1].Value
  $Tone = if ($luma -and [double]::Parse($luma, $inv) -gt 140) { 'light' } else { 'dark' }
  Write-Host "Tone: $Tone (average luma $luma of 255)"
}
$video = Get-Item $webm
$poster = Get-Item $webp
$videoSha = (Get-FileHash -Algorithm SHA256 $webm).Hash.ToLowerInvariant()
$posterSha = (Get-FileHash -Algorithm SHA256 $webp).Hash.ToLowerInvariant()
$mb = $video.Length / 1MB

if ($video.Length -gt 64MB) { throw "The video is $([math]::Round($mb, 1)) MB: over the 64 MB limit of the catalog" }
if ($poster.Length -gt 1MB) { throw "The poster is $([math]::Round($poster.Length / 1KB)) KB: over the 1 MB limit" }
if ($width -lt 320 -or $width -gt 3840 -or $height -lt 180 -or $height -gt 2160) { throw "Unexpected size ${width}x$height" }

Write-Host ''
Write-Host ("Video : {0}  {1:N0} bytes ({2:N1} MB), {3}x{4}, {5} s" -f $video.FullName, $video.Length, $mb, $width, $height, (Num $loopLength))
Write-Host "        sha256 $videoSha"
Write-Host ("Poster: {0}  {1:N0} bytes" -f $poster.FullName, $poster.Length)
Write-Host "        sha256 $posterSha"
if ($mb -lt 10 -or $mb -gt 25) {
  Write-Warning ("{0:N1} MB is outside the 10-25 MB aim: {1}" -f $mb, $(if ($mb -gt 25) { 'raise -Crf (or shorten the clip)' } else { 'fine if it looks good; lower -Crf for more detail' }))
}
Write-Host ''
Write-Host 'Catalog line (app/features/newtab/core/live_catalog_entries.inc):'
Write-Host ("{{""{0}"", ""{1}"", ""{2}"", ""{3}"", {4}, ""{5}"", ""{6}"", {7}, ""{8}"", {9}, {10}, ""{11}""}}," -f `
    $Id, $Name, $Category, $video.Name, $video.Length, $videoSha, $poster.Name, $poster.Length, $posterSha, $width, $height, $Tone)
Write-Host ''
Write-Host 'Test catalog item (JSON, for --veyra-livebg-catalog-test):'
[ordered]@{
  id = $Id; name = $Name; category = $Category; file = $video.Name; bytes = $video.Length; sha256 = $videoSha
  poster = $poster.Name; posterBytes = $poster.Length; posterSha256 = $posterSha; width = $width; height = $height; tone = $Tone
} | ConvertTo-Json -Compress | Write-Host
