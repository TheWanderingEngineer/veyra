<#
.SYNOPSIS
  Saves a PNG of a screen rectangle (pixels): the Quick Wheel over the page as it is composited on the screen (its
  overlay is a separate layered window, so a window capture would not show it). Reads the screen only: no input, no
  focus change. Used by tests/wheel/wheel_cdp.mjs.
#>
param(
  [Parameter(Mandatory)] [int] $X,
  [Parameter(Mandatory)] [int] $Y,
  [Parameter(Mandatory)] [int] $W,
  [Parameter(Mandatory)] [int] $H,
  [Parameter(Mandatory)] [string] $Out
)
$ErrorActionPreference = 'Stop'
Add-Type -AssemblyName System.Drawing
Add-Type @'
using System.Runtime.InteropServices;
public static class VeyraDpi { [DllImport("user32.dll")] public static extern bool SetProcessDPIAware(); }
'@
[void][VeyraDpi]::SetProcessDPIAware()
$bmp = New-Object System.Drawing.Bitmap $W, $H
$g = [System.Drawing.Graphics]::FromImage($bmp)
$g.CopyFromScreen($X, $Y, 0, 0, (New-Object System.Drawing.Size $W, $H))
$g.Dispose()
$bmp.Save($Out, [System.Drawing.Imaging.ImageFormat]::Png)
$bmp.Dispose()
