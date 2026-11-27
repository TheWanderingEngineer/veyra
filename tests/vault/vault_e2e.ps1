<#
.SYNOPSIS
  End-to-end check of Veyra Vault and Stash with two Veyra instances = two devices of one veyratest account
  (VLT-001..VLT-025, STH-001..STH-011; docs/VAULT_SPEC.md §15).

.DESCRIPTION
  Starts the build's veyra.exe twice (A and B) on fresh profiles under -DataRoot (default D:\) with
  --veyra-start-url=veyra://settings/, --veyra-vault-test (test-only bridge commands: upload from a path, download
  to a folder, no dialogs) and a test-only loopback CDP port each. tests/vault/vault_cdp.mjs registers a
  veyratest-<random> account on -Server (a THROWAWAY veyra-sync 0.3.0 with the Vault on and VEYRA_STASH_MIN_TTL=5;
  never the live server), then: uploads 0 B, 1 B, 4 MiB, 9 MiB and -BigMB MB random files into a folder on A, sees
  them on B, downloads them on B and compares SHA-256; concurrent renames (one name wins, no duplicates); a
  concurrent note edit (both kept); trash and restore; Stash text and file on A appear on B; B moves the file to
  the Vault (no upload); the Stash lifetime set to seconds expires items on both devices; the vault page loads with
  its CSP and draws a vault-file image; a video tab gets 206 answers (Range); a PDF tab (D-8); then deletes the
  account. Two windows appear for a few minutes (the owner allowed test windows).

.EXAMPLE
  powershell -File tests/vault/vault_e2e.ps1 -ExePath E:\veyra_wt\vaultclient\app\Release\veyra.exe -Server http://100.74.232.97:8795/
#>
[CmdletBinding()]
param(
  [string] $ExePath = '',
  [Parameter(Mandatory)] [string] $Server,
  [int] $BigMB = 300,
  [string] $DataRoot = 'D:\'
)

$ErrorActionPreference = 'Stop'
Import-Module (Join-Path $PSScriptRoot '..\security\VeyraTestCommon.psm1') -Force
$exe = Resolve-VeyraExe $ExePath

function Get-FreePort {
  $l = [System.Net.Sockets.TcpListener]::new([System.Net.IPAddress]::Loopback, 0)
  $l.Start(); $p = $l.LocalEndpoint.Port; $l.Stop(); return $p
}
$portA = Get-FreePort
$portB = Get-FreePort
$user = 'veyratest-' + -join ((1..8) | ForEach-Object { [char[]]'abcdefghijkmnpqrstuvwxyz23456789' | Get-Random })

# Test files and download folders on D: (C: is nearly full).
$work = Join-Path $DataRoot ('veyra_vault_e2e_' + [guid]::NewGuid().ToString('N').Substring(0, 8))
$files = Join-Path $work 'files'
$dlA = Join-Path $work 'dlA'
$dlB = Join-Path $work 'dlB'
New-Item -ItemType Directory -Force $files, $dlA, $dlB | Out-Null
$rng = [System.Security.Cryptography.RandomNumberGenerator]::Create()
function New-RandomFile([string] $name, [long] $size) {
  $path = Join-Path $files $name
  $fs = [System.IO.File]::Create($path)
  try {
    $buf = New-Object byte[] (4MB)
    $left = $size
    while ($left -gt 0) {
      $n = [int][Math]::Min($buf.Length, $left)
      $rng.GetBytes($buf)
      $fs.Write($buf, 0, $n)
      $left -= $n
    }
  } finally { $fs.Close() }
}
New-RandomFile 'empty.bin' 0
New-RandomFile 'one.bin' 1
New-RandomFile 'four-mib.bin' (4MB)
New-RandomFile 'nine-mib.bin' (9MB)
New-RandomFile 'big.bin' ([long]$BigMB * 1MB)
New-RandomFile 'clip.mp4' (6MB)

$rootA = New-VeyraTempDir -Prefix 'vaultA'
$rootB = New-VeyraTempDir -Prefix 'vaultB'
$common = @('--disable-backgrounding-occluded-windows', '--veyra-start-url=veyra://settings/', '--veyra-vault-test')
$a = Start-VeyraIsolated -ExePath $exe -ProfileRoot $rootA -ExtraArgs (@("--veyra-test-remote-debugging-port=$portA", "--veyra-download-dir=$dlA") + $common)
$b = $null
$code = 1
try {
  Assert-VeyraProfileIsolated -Launch $a -ProfileRoot $rootA
  $b = Start-VeyraIsolated -ExePath $exe -ProfileRoot $rootB -ExtraArgs (@("--veyra-test-remote-debugging-port=$portB", "--veyra-download-dir=$dlB") + $common)
  Assert-VeyraProfileIsolated -Launch $b -ProfileRoot $rootB
  if (-not (Wait-VeyraWindow -Launch $a -TimeoutSec 60)) { throw 'A: no window' }
  if (-not (Wait-VeyraWindow -Launch $b -TimeoutSec 60)) { throw 'B: no window' }
  $major = [int]((& node --version).TrimStart('v').Split('.')[0])
  $nodeArgs = @()
  if ($major -lt 22) { $nodeArgs += '--experimental-websocket' }
  Write-Host "== vault e2e: $user on $Server (files in $work)"
  & node @nodeArgs --no-warnings (Join-Path $PSScriptRoot 'vault_cdp.mjs') $portA $portB $Server $user $files $dlB
  $code = $LASTEXITCODE
  if ($code -ne 0) { Write-Host "FAILED: the test account $user may be left on the server (veyra-sync admin delete-account $user)" }
} finally {
  if ($b) { [void](Stop-VeyraIsolated -Launch $b) }
  [void](Stop-VeyraIsolated -Launch $a)
  [void](Remove-VeyraTempDir $rootA)
  [void](Remove-VeyraTempDir $rootB)
  Remove-Item -Recurse -Force $work -ErrorAction SilentlyContinue
}
exit $code
