<#
.SYNOPSIS
  Universal clipboard (SYNC-019) between this PC and the Mac, on both real system clipboards, with latency.

.DESCRIPTION
  Starts the build's veyra.exe here (fresh profile, test-only CDP port) and Veyra.app on the Mac over ssh (fresh
  profile under /tmp with --use-mock-keychain --veyra-test-file-keystore, test-only CDP port on the Mac's loopback,
  reached through an ssh tunnel), plus a loopback page server on the Mac (node) for the image copy.
  tests/sync/clipboard_cross_cdp.mjs registers a throwaway account (veyratest-clipx-<random>, deleted at the end of
  a passing run), copies text, a link and images in web pages of each (copies made in Veyra, by script with a CDP
  user gesture; no desktop input) and checks the other machine's system clipboard. Prints LATENCY lines.
  NOTE: this overwrites the clipboard of both machines; run it only when they are free. Both Veyra instances are
  stopped by their own PID / profile at the end.

.EXAMPLE
  powershell -File tests/sync/clipboard_cross_e2e.ps1 -ExePath E:/veyra_wt/syncsys/app/Release/veyra.exe `
    -Server http://100.74.232.97:8793/ -MacApp /Users/me/veyra-syncsys/out/mac-arm64-dev/app/Release/Veyra.app
#>
[CmdletBinding()]
param(
  [string] $ExePath = '',
  [Parameter(Mandatory)] [string] $Server,
  [Parameter(Mandatory)] [string] $MacApp,
  [string] $MacSsh = 'thelostengineer@100.111.185.32',
  [int] $MacPort = 9471,
  [int] $MacPagePort = 9472,
  [int] $TunnelPort = 19471
)

$ErrorActionPreference = 'Stop'
Import-Module (Join-Path $PSScriptRoot '..\security\VeyraTestCommon.psm1') -Force
$exe = Resolve-VeyraExe $ExePath
$l = [System.Net.Sockets.TcpListener]::new([System.Net.IPAddress]::Loopback, 0)
$l.Start(); $portP = $l.LocalEndpoint.Port; $l.Stop()
$user = 'veyratest-clipx-' + -join ((1..6) | ForEach-Object { [char[]]'abcdefghijkmnpqrstuvwxyz23456789' | Get-Random })

$macStart = @"
set -e
profile=`$(mktemp -d /tmp/veyra-clipx.XXXXXX)
open -n '$MacApp' --args "--veyra-user-data-dir=`$profile" --use-mock-keychain --veyra-test-file-keystore \
  --veyra-test-remote-debugging-port=$MacPort --disable-backgrounding-occluded-windows --veyra-start-url=veyra://settings/
eval "`$(/opt/homebrew/bin/brew shellenv)"
nohup node -e 'require("http").createServer((q,s)=>{s.writeHead(200,{"content-type":"text/html"});s.end("<!doctype html><title>clip</title><canvas id=c width=240 height=160></canvas><script>const g=document.getElementById(\"c\").getContext(\"2d\");for(let i=0;i<20;i++){g.fillStyle=\"hsl(\"+i*18+\" 60% 45%)\";g.fillRect(i*12,0,12,160)}</script>")}).listen($MacPagePort,"127.0.0.1")' >/dev/null 2>&1 &
echo "`$profile `$!"
"@
$root = New-VeyraTempDir -Prefix 'clipx'
$run = Start-VeyraIsolated -ExePath $exe -ProfileRoot $root -ExtraArgs @("--veyra-test-remote-debugging-port=$portP",
  '--disable-backgrounding-occluded-windows', '--veyra-start-url=veyra://settings/')
$macProfile = ''
$macServer = ''
$tunnel = $null
$code = 1
try {
  Assert-VeyraProfileIsolated -Launch $run -ProfileRoot $root
  if (-not (Wait-VeyraWindow -Launch $run -TimeoutSec 60)) { throw 'PC: no window' }
  # Windows PowerShell starts piped text with a UTF-8 BOM: the Mac drops it before bash reads the script.
  $out = ($macStart -replace "`r", '') | & ssh -o BatchMode=yes $MacSsh "tr -d '\357\273\277' | bash -s"
  $macProfile, $macServer = ("$out".Trim() -split ' ')
  if (-not $macProfile.StartsWith('/tmp/veyra-clipx.')) { throw "Mac start failed: $out" }
  $tunnel = Start-Process -FilePath 'ssh' -PassThru -WindowStyle Hidden -ArgumentList @('-N', '-o', 'BatchMode=yes',
    '-o', 'ExitOnForwardFailure=yes', '-L', "${TunnelPort}:127.0.0.1:$MacPort", $MacSsh)
  Start-Sleep -Seconds 3
  $major = [int]((& node --version).TrimStart('v').Split('.')[0])
  $nodeArgs = @()
  if ($major -lt 22) { $nodeArgs += '--experimental-websocket' }
  Write-Host "== universal clipboard PC <-> Mac: $user on $Server"
  & node @nodeArgs --no-warnings (Join-Path $PSScriptRoot 'clipboard_cross_cdp.mjs') $portP $TunnelPort $Server $user $MacSsh $MacPagePort $MacApp
  $code = $LASTEXITCODE
  if ($code -ne 0) { Write-Host "FAILED: the test account $user may be left on the server (veyra-sync admin delete-account $user)" }
} finally {
  if ($tunnel -and -not $tunnel.HasExited) { Stop-Process -Id $tunnel.Id -Force }
  if ($macProfile.StartsWith('/tmp/veyra-clipx.')) {
    # Only this run's processes: the page server by its PID, Veyra by its own profile path.
    & ssh -o BatchMode=yes $MacSsh "kill $macServer 2>/dev/null; pkill -TERM -f -- '--veyra-user-data-dir=$macProfile'; sleep 5; pkill -KILL -f -- '--veyra-user-data-dir=$macProfile'; rm -rf '$macProfile'; echo mac stopped"
  }
  [void](Stop-VeyraIsolated -Launch $run)
  [void](Remove-VeyraTempDir $root)
}
exit $code
