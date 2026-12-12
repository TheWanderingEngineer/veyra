<#
.SYNOPSIS
  Turns a video into a Veyra live background (NTP-003): a seamless WebM loop without sound, its poster, a tiny hover
  preview, and the catalog line to paste into app/features/newtab/core/live_catalog_entries.inc.

.DESCRIPTION
  - Loop: the last -Crossfade seconds fade into the clip's own start, so the end meets the beginning without a cut
    (loop length = -Duration minus -Crossfade). -Crossfade 0 keeps a source that already loops as it is (cut it at
    exactly one period with -Start/-Duration). -LoopOffset rotates the finished loop so it begins that many seconds
    later: the poster (the loop's first frame) can then be the best-looking moment without a jump when it starts.
  - Size: at most 2560x1440 (ultrawide sources, 2.1:1 and wider: up to 3440x1440), even dimensions, nothing
    upscaled. -Crop w:h:x:y (source pixels) removes a watermark or a black border first.
  - Frame rate: the source's own, capped at -Fps (30 by default: a background does not need more). A 24 or 25 fps
    source stays 24/25 (no duplicated frames, no judder).
  - Video: VP9 (default, decoded in hardware on most GPUs) or AV1, two-pass, constant quality (-Crf), no audio
    track. Aim: 5 to 25 MB; the script warns outside that range and refuses more than 40 MB (raise -Crf to shrink,
    lower it to improve, or give -TargetMB for a fixed size). A clip under 5 MB at the default quality is encoded
    again 6 CRF steps finer (smooth scenes otherwise lose their snow, grain and thin lines).
  - Poster: the loop's first frame as WebP, at most 1920 px wide (shown at once, before the video plays, and as the
    still frame with "Still" motion or reduced motion). Must stay under 1 MiB.
  - Preview: the loop's first -PreviewSeconds (+0.5 s faded into its own start, so it loops too) at most 640x360,
    VP9, no audio, about 300 KB (hard cap 1 MiB). Shown muted on a library card on hover.
  - Tone: measured from the poster (average luma), unless -Tone is given: 'light' clips get dark text.
  - Prints each file's size and SHA-256, the .inc line and the same entry as JSON (for a test catalog,
    --veyra-livebg-catalog-test).

  -PreviewOnly: -Source is an already published loop (<id>-v<version>.webm in -OutDir, with its poster next to it).
  Only the preview is made; the line is printed with the existing video and poster (their bytes are not changed).

  Files are named <id>-v<version>.webm/.webp and <id>-v<version>-preview.webm. A changed clip gets a new -Version (a
  new file name), never the same name with new bytes: clients pin size and SHA-256 per name, and old files leave
  their caches on their own.

  Needs ffmpeg and ffprobe on PATH (built with libvpx, libaom and libwebp). Downloads nothing.

.EXAMPLE
  ./tools/design/encode_background.ps1 -Source D:\clips\rain.mp4 -Id rainy-window -Name 'Rainy window' `
    -Collection rainy-days -Tags 'rain window night city lights blue anime' -Start 4 -Duration 21
#>
param(
  [Parameter(Mandatory = $true)] [string] $Source,
  [Parameter(Mandatory = $true)] [string] $Id,
  [Parameter(Mandatory = $true)] [string] $Name,
  # The library collection (app/features/newtab/core/live_collections.inc). -Category is the old name: its old
  # values (anime cozy rain nature pixel city space) are mapped to a collection with a warning.
  [Parameter(Mandatory = $true)] [Alias('Category')] [string] $Collection,
  [string] $Tags = '',             # lowercase search words: a-z 0-9 '-', single spaces, at most 160 characters
  [int] $Version = 1,
  [double] $Start = 0,
  [double] $Duration = 0,          # seconds of the source to use (0 = all of it from -Start)
  [double] $Crossfade = 1.5,       # seconds; 0 = the source already loops
  [double] $LoopOffset = 0,        # seconds: the loop (and its poster) begins this far in
  [string] $Crop = '',             # w:h:x:y in source pixels
  [ValidateSet('vp9', 'av1')] [string] $Codec = 'vp9',
  [int] $Crf = 0,                  # 0 = codec default (VP9 33, AV1 36); higher = smaller
  [double] $TargetMB = 0,          # > 0: average bitrate for this size instead of constant quality
  [int] $Fps = 30,
  [ValidateSet('', 'dark', 'light')] [string] $Tone = '',
  [double] $PreviewSeconds = 4,
  [switch] $PreviewOnly,
  [string] $OutDir = 'E:\veyra_wt\backgrounds'
)

$ErrorActionPreference = 'Stop'

$collections = 'cozy-rooms', 'rainy-days', 'snow-winter', 'night-lights', 'nature-water', 'sky-stars', 'characters', 'pixel-art'
$oldCategories = @{ anime = 'characters'; cozy = 'cozy-rooms'; rain = 'rainy-days'; nature = 'nature-water'; pixel = 'pixel-art'; city = 'night-lights'; space = 'sky-stars' }
if ($oldCategories.ContainsKey($Collection)) {
  Write-Warning "'$Collection' is an old category: using the collection '$($oldCategories[$Collection])'"
  $Collection = $oldCategories[$Collection]
}
if ($collections -notcontains $Collection) { throw "Collection must be one of: $($collections -join ', ')" }
$Tags = ($Tags.Trim() -replace '\s+', ' ')
if ($Tags.Length -gt 160 -or $Tags -cnotmatch '^[a-z0-9 -]*$') { throw 'Tags: lowercase a-z, 0-9, - and single spaces, at most 160 characters' }

# Same rules as the browser's catalog check (live_catalog.cc).
if ($Id -notmatch '^[a-z0-9][a-z0-9-]{0,31}$') { throw "Id must be 1-32 of a-z, 0-9 and '-', not starting with '-'" }
if ($Name.Length -lt 1 -or $Name.Length -gt 40 -or $Name -match '["\\\p{Cc}]') { throw 'Name: 1-40 characters, no quotes, backslashes or control characters' }
if ($Version -lt 1 -or $Version -gt 999) { throw 'Version must be 1..999' }
if ($PreviewSeconds -lt 2 -or $PreviewSeconds -gt 6) { throw 'PreviewSeconds must be 2..6' }
if ($Crop -and $Crop -notmatch '^\d+:\d+:\d+:\d+$') { throw 'Crop must be w:h:x:y (source pixels)' }
if (-not (Test-Path -LiteralPath $Source)) { throw "No such file: $Source" }
foreach ($tool in 'ffmpeg', 'ffprobe') {
  if (-not (Get-Command $tool -ErrorAction SilentlyContinue)) { throw "$tool is not on PATH" }
}

$base = "$Id-v$Version"
$null = New-Item -ItemType Directory -Force $OutDir
$webm = Join-Path $OutDir "$base.webm"
$webp = Join-Path $OutDir "$base.webp"
$preview = Join-Path $OutDir "$base-preview.webm"
$passlog = Join-Path $OutDir "$base-pass"

function Invoke-Tool([string] $exe, [string[]] $arguments) {
  & $exe @arguments
  if ($LASTEXITCODE) { throw "$exe failed ($LASTEXITCODE): $($arguments -join ' ')" }
}

$inv = [Globalization.CultureInfo]::InvariantCulture
function Num([double] $v) { $v.ToString('0.###', $inv) }
function Get-Length([string] $file) { [double]::Parse((& ffprobe -v error -show_entries format=duration -of csv=p=0 -- $file).Trim(), $inv) }

# Cross-fades the last $x seconds of [in] into its first $x seconds: output length = $length - $x.
function Get-LoopGraph([string] $in, [double] $length, [double] $x, [string] $rate, [string] $out) {
  $xs = Num $x
  return "[$in]split[${out}l1][${out}l2];" +
    "[${out}l1]trim=start=$xs,setpts=PTS-STARTPTS,fps=$rate[${out}a];" +
    "[${out}l2]trim=duration=$xs,setpts=PTS-STARTPTS,fps=$rate[${out}b];" +
    "[${out}a][${out}b]xfade=transition=fade:duration=${xs}:offset=$(Num ($length - 2 * $x))[$out]"
}

if ($PreviewOnly) {
  if ([IO.Path]::GetFullPath($Source) -ne [IO.Path]::GetFullPath($webm)) { throw "-PreviewOnly: -Source must be $webm" }
  if (-not (Test-Path -LiteralPath $webp)) { throw "-PreviewOnly: no poster $webp" }
  $loopLength = Get-Length $webm
} else {
  # Source length, frame rate and the part to use.
  $srcLength = Get-Length $Source
  if ($Duration -le 0) { $Duration = $srcLength - $Start }
  if ($Start + $Duration -gt $srcLength + 0.01) { throw "The source is only $(Num $srcLength) s long" }
  if ($Crossfade -lt 0) { throw 'Crossfade must be >= 0' }
  if ($Crossfade -gt 0 -and $Duration -le 2 * $Crossfade) { throw 'Duration must be more than twice the crossfade' }
  $loopLength = $Duration - $Crossfade
  if ($LoopOffset -lt 0 -or $LoopOffset -ge $loopLength) { throw "LoopOffset must be 0..$(Num $loopLength) s" }

  $probe = (& ffprobe -v error -select_streams v:0 -show_entries stream=width,height,r_frame_rate -of csv=p=0 -- $Source).Trim().Split(',')
  $srcW = [int]$probe[0]; $srcH = [int]$probe[1]
  $fr = $probe[2].Split('/'); $srcFps = [double]::Parse($fr[0], $inv) / $(if ($fr.Count -gt 1) { [double]::Parse($fr[1], $inv) } else { 1 })
  # A rate at or under the cap is kept exactly (as the source's own fraction): no duplicated frames.
  $rate = if ($srcFps -le $Fps + 0.01) { $probe[2] } else { "$Fps" }
  $rateNum = [math]::Min($srcFps, $Fps)
  if ($Crop) {
    $c = $Crop.Split(':'); $srcW = [int]$c[0]; $srcH = [int]$c[1]
  }
  $maxW = if ($srcW / $srcH -ge 2.1) { 3440 } else { 2560 }

  # Picture: crop, cap the frame rate and the size (never upscale), even dimensions, 8-bit 4:2:0.
  $picture = $(if ($Crop) { "crop=$Crop," } else { '' }) +
    "fps=$rate,scale='min($maxW,iw)':'min(1440,ih)':force_original_aspect_ratio=decrease:force_divisible_by=2:flags=lanczos,setsar=1,format=yuv420p"
  $cut = "trim=start=$(Num $Start):duration=$(Num $Duration),setpts=PTS-STARTPTS"
  if ($Crossfade -gt 0) {
    $graph = "[0:v]$cut,$picture[src];" + (Get-LoopGraph 'src' $Duration $Crossfade $rate 'loop')
  } else {
    $graph = "[0:v]$cut,$picture[loop]"
  }
  if ($LoopOffset -gt 0) {
    # Rotate: [offset, end) then [0, offset). Seamless because the loop is.
    $o = Num $LoopOffset
    $graph += ";[loop]split[r1][r2];[r1]trim=start=$o,setpts=PTS-STARTPTS[t1];[r2]trim=duration=$o,setpts=PTS-STARTPTS[t2];[t1][t2]concat=n=2:v=1:a=0[out]"
  } else {
    $graph += ';[loop]null[out]'
  }

  if ($Codec -eq 'vp9') {
    if (-not $Crf) { $Crf = 33 }
    $codecArgs = @('-c:v', 'libvpx-vp9', '-row-mt', '1', '-tile-columns', '2', '-deadline', 'good', '-cpu-used', '2', '-auto-alt-ref', '1', '-lag-in-frames', '25')
  } else {
    if (-not $Crf) { $Crf = 36 }
    $codecArgs = @('-c:v', 'libaom-av1', '-row-mt', '1', '-tiles', '2x1', '-cpu-used', '4')
  }
  function Get-Common([int] $crf) {
    if ($TargetMB -gt 0) {
      $kbps = [int]($TargetMB * 8 * 1024 / $loopLength)
      $rateArgs = @('-b:v', "${kbps}k", '-maxrate', "$([int]($kbps * 1.5))k", '-bufsize', "$($kbps * 2)k")
    } else {
      $rateArgs = @('-crf', "$crf", '-b:v', '0')
    }
    return @('-hide_banner', '-loglevel', 'error', '-y', '-i', $Source, '-filter_complex', $graph, '-map', '[out]', '-an', '-sn', '-dn') +
      $codecArgs + $rateArgs + @('-g', "$([int]($rateNum * 8))", '-pix_fmt', 'yuv420p', '-passlogfile', $passlog)
  }

  Write-Host "Encoding $base ($Codec, CRF $Crf, $(Num $loopLength) s loop at $(Num $rateNum) fps)..."
  Invoke-Tool ffmpeg ((Get-Common $Crf) + @('-pass', '1', '-f', 'webm', 'NUL'))
  Invoke-Tool ffmpeg ((Get-Common $Crf) + @('-pass', '2', '-map_metadata', '-1', '-metadata', "title=$Name", $webm))
  # Smooth scenes come out very small at the default quality, and their fine detail (snow, grain, thin lines) goes
  # soft. Under 5 MB there is room: encode again with more detail (the first pass's statistics are reused).
  if (-not $PSBoundParameters.ContainsKey('Crf') -and $TargetMB -le 0 -and (Get-Item $webm).Length -lt 5MB) {
    $Crf -= 6
    Write-Host ("Only {0:N1} MB: encoding again at CRF $Crf for more detail..." -f ((Get-Item $webm).Length / 1MB))
    Invoke-Tool ffmpeg ((Get-Common $Crf) + @('-pass', '2', '-map_metadata', '-1', '-metadata', "title=$Name", $webm))
  }
  Remove-Item "$passlog*" -ErrorAction SilentlyContinue

  # Poster: the loop's first frame (what the video starts on, so the fade-in is invisible), at most 1920 px wide.
  Invoke-Tool ffmpeg @('-hide_banner', '-loglevel', 'error', '-y', '-i', $webm, '-frames:v', '1',
    '-vf', "scale='min(1920,iw)':-2:flags=lanczos", '-c:v', 'libwebp', '-quality', '80', '-compression_level', '6', $webp)
}

# Preview: the loop's first seconds, looping on their own (0.5 s cross-fade), <= 640x360, about 300 KB.
$pLen = [math]::Min($PreviewSeconds + 0.5, $loopLength)
$pX = [math]::Min(0.5, $pLen / 4)
$pRate = 24
$pGraph = "[0:v]trim=duration=$(Num $pLen),setpts=PTS-STARTPTS,fps=$pRate,scale='min(640,iw)':'min(360,ih)':force_original_aspect_ratio=decrease:force_divisible_by=2:flags=lanczos,setsar=1,format=yuv420p[ps];" +
  (Get-LoopGraph 'ps' $pLen $pX "$pRate" 'pout')
$pSeconds = $pLen - $pX
$pPass = Join-Path $OutDir "$base-ppass"
foreach ($kbps in 560, 420, 300) {
  $pArgs = @('-hide_banner', '-loglevel', 'error', '-y', '-i', $webm, '-filter_complex', $pGraph, '-map', '[pout]', '-an', '-sn', '-dn',
    '-c:v', 'libvpx-vp9', '-row-mt', '1', '-deadline', 'good', '-cpu-used', '2', '-b:v', "${kbps}k", '-maxrate', "$([int]($kbps * 1.3))k",
    '-bufsize', "$($kbps * 2)k", '-g', "$($pRate * 4)", '-pix_fmt', 'yuv420p', '-passlogfile', $pPass)
  Invoke-Tool ffmpeg ($pArgs + @('-pass', '1', '-f', 'webm', 'NUL'))
  Invoke-Tool ffmpeg ($pArgs + @('-pass', '2', '-map_metadata', '-1', $preview))
  if ((Get-Item $preview).Length -le 300KB) { break }
}
Remove-Item "$pPass*" -ErrorAction SilentlyContinue

# Facts for the catalog.
$dims = (& ffprobe -v error -select_streams v:0 -show_entries stream=width,height -of csv=p=0 -- $webm).Trim().Split(',')
$width = [int]$dims[0]; $height = [int]$dims[1]
foreach ($f in $webm, $preview) {
  $audio = (& ffprobe -v error -select_streams a -show_entries stream=index -of csv=p=0 -- $f)
  if ($audio) { throw "$f has an audio track (it must not)" }
}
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
$prev = Get-Item $preview
$videoSha = (Get-FileHash -Algorithm SHA256 $webm).Hash.ToLowerInvariant()
$posterSha = (Get-FileHash -Algorithm SHA256 $webp).Hash.ToLowerInvariant()
$previewSha = (Get-FileHash -Algorithm SHA256 $preview).Hash.ToLowerInvariant()
$mb = $video.Length / 1MB
$seconds = [int][math]::Round($loopLength)
if ($seconds -lt 1) { $seconds = 1 }

if ($video.Length -gt 64MB) { throw "The video is $([math]::Round($mb, 1)) MB: over the 64 MB limit of the catalog" }
if (-not $PreviewOnly -and $mb -gt 40) { throw "The video is $([math]::Round($mb, 1)) MB: over the 40 MB aim (raise -Crf or shorten the loop)" }
if ($poster.Length -gt 1MB) { throw "The poster is $([math]::Round($poster.Length / 1KB)) KB: over the 1 MB limit" }
if ($prev.Length -gt 1MB) { throw "The preview is $([math]::Round($prev.Length / 1KB)) KB: over the 1 MB limit" }
if ($width -lt 320 -or $width -gt 3840 -or $height -lt 180 -or $height -gt 2160) { throw "Unexpected size ${width}x$height" }

Write-Host ''
Write-Host ("Video  : {0}  {1:N0} bytes ({2:N1} MB), {3}x{4}, {5} s" -f $video.FullName, $video.Length, $mb, $width, $height, (Num $loopLength))
Write-Host "         sha256 $videoSha"
Write-Host ("Poster : {0}  {1:N0} bytes" -f $poster.FullName, $poster.Length)
Write-Host "         sha256 $posterSha"
Write-Host ("Preview: {0}  {1:N0} bytes, {2} s" -f $prev.FullName, $prev.Length, (Num $pSeconds))
Write-Host "         sha256 $previewSha"
if (-not $PreviewOnly -and ($mb -lt 5 -or $mb -gt 25)) {
  Write-Warning ("{0:N1} MB is outside the 5-25 MB aim: {1}" -f $mb, $(if ($mb -gt 25) { 'raise -Crf (or shorten the clip)' } else { 'fine if it looks good; lower -Crf for more detail' }))
}
if ($prev.Length -gt 300KB) { Write-Warning ("The preview is {0:N0} KB (aim: 300 KB)" -f ($prev.Length / 1KB)) }
Write-Host ''
Write-Host 'Catalog line (app/features/newtab/core/live_catalog_entries.inc):'
Write-Host ("{{""{0}"", ""{1}"", ""{2}"", ""{3}"", ""{4}"", {5}, ""{6}"", ""{7}"", {8}, ""{9}"", ""{10}"", {11}, ""{12}"", {13}, {14}, ""{15}"", {16}}}," -f `
    $Id, $Name, $Collection, $Tags, $video.Name, $video.Length, $videoSha, $poster.Name, $poster.Length, $posterSha,
    $prev.Name, $prev.Length, $previewSha, $width, $height, $Tone, $seconds)
Write-Host ''
Write-Host 'Test catalog item (JSON, for --veyra-livebg-catalog-test):'
[ordered]@{
  id = $Id; name = $Name; collection = $Collection; tags = $Tags; file = $video.Name; bytes = $video.Length; sha256 = $videoSha
  poster = $poster.Name; posterBytes = $poster.Length; posterSha256 = $posterSha
  preview = $prev.Name; previewBytes = $prev.Length; previewSha256 = $previewSha
  width = $width; height = $height; tone = $Tone; seconds = $seconds
} | ConvertTo-Json -Compress | Write-Host
