param(
    [string]$Out = "$PSScriptRoot\..\build\window.png",
    [string]$ProcessName = "Raster2Vector_v1.0",
    [switch]$NoFocus
)

# Saves a picture of the app's client area, for checking the UI from a machine
# where nobody is looking at the screen.
#
# WebView2 composites its page in a separate surface, so PrintWindow renders it
# blank with PW_CLIENTONLY and offset with PW_RENDERFULLCONTENT. A screen grab of
# the client rect is the only faithful option, so the window is brought forward
# first unless -NoFocus is given.
Add-Type -AssemblyName System.Drawing
Add-Type @"
using System;
using System.Text;
using System.Runtime.InteropServices;
public class Cap {
  [DllImport("user32.dll")] public static extern bool GetClientRect(IntPtr h, out RECT r);
  [DllImport("user32.dll")] public static extern bool GetWindowRect(IntPtr h, out RECT r);
  [DllImport("user32.dll")] public static extern bool ClientToScreen(IntPtr h, ref POINT p);
  [DllImport("user32.dll")] public static extern bool PrintWindow(IntPtr h, IntPtr hdc, uint flags);
  [DllImport("user32.dll")] public static extern bool SetForegroundWindow(IntPtr h);
  [DllImport("user32.dll")] public static extern bool ShowWindow(IntPtr h, int c);
  [DllImport("user32.dll", CharSet=CharSet.Unicode)] public static extern int GetClassName(IntPtr h, StringBuilder s, int n);
  [StructLayout(LayoutKind.Sequential)] public struct RECT { public int L, T, R, B; }
  [StructLayout(LayoutKind.Sequential)] public struct POINT { public int X, Y; }
}
"@

$proc = Get-Process -Name $ProcessName -ErrorAction SilentlyContinue |
        Where-Object { $_.MainWindowHandle -ne 0 } |
        Select-Object -First 1
if (-not $proc) { Write-Host "no window for $ProcessName"; exit 1 }

$h = $proc.MainWindowHandle
$rc = New-Object Cap+RECT
if (-not [Cap]::GetClientRect($h, [ref]$rc)) { Write-Host "no client rect"; exit 1 }
$w = $rc.R - $rc.L
$hh = $rc.B - $rc.T
if ($w -le 0 -or $hh -le 0) { Write-Host "empty client"; exit 1 }

if ($NoFocus) {
    $bmp = New-Object System.Drawing.Bitmap($w, $hh)
    $g = [System.Drawing.Graphics]::FromImage($bmp)
    $hdc = $g.GetHdc()
    [void][Cap]::PrintWindow($h, $hdc, 2)   # best effort, may be offset
    $g.ReleaseHdc($hdc)
    $g.Dispose()
    $bmp.Save($Out, [System.Drawing.Imaging.ImageFormat]::Png)
    $bmp.Dispose()
    Write-Host "wrote $Out (printwindow, ${w}x${hh})"
    exit 0
}

[void][Cap]::ShowWindow($h, 9)   # restore
[void][Cap]::SetForegroundWindow($h)
Start-Sleep -Milliseconds 600

$origin = New-Object Cap+POINT
[void][Cap]::ClientToScreen($h, [ref]$origin)

$bmp = New-Object System.Drawing.Bitmap($w, $hh)
$g = [System.Drawing.Graphics]::FromImage($bmp)
$g.CopyFromScreen($origin.X, $origin.Y, 0, 0, (New-Object System.Drawing.Size($w, $hh)))
$g.Dispose()
$bmp.Save($Out, [System.Drawing.Imaging.ImageFormat]::Png)
$bmp.Dispose()

Write-Host "wrote $Out (${w}x${hh}) at $($origin.X),$($origin.Y)"
