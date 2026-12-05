param(
    [string]$Exe = "$PSScriptRoot\..\build\Raster2Vector_v1.0.exe",
    [string]$Out = "$PSScriptRoot\..\build\shot.png",
    [string]$AppArgs = "",
    [int]$WaitMs = 7000
)

# Launches the app, waits for it to settle and saves a picture of the screen.
# Used to check the UI on a machine where nobody is looking at it.
Add-Type -AssemblyName System.Drawing
Add-Type @"
using System;
using System.Runtime.InteropServices;
public class Win {
  [DllImport("user32.dll")] public static extern bool SetForegroundWindow(IntPtr h);
  [DllImport("user32.dll")] public static extern bool ShowWindow(IntPtr h, int c);
  [DllImport("user32.dll")] public static extern bool GetWindowRect(IntPtr h, out RECT r);
  [StructLayout(LayoutKind.Sequential)] public struct RECT { public int L, T, R, B; }
}
"@

$start = @{ FilePath = $Exe; PassThru = $true }
if ($AppArgs -ne "") { $start.ArgumentList = $AppArgs -split ' ' }
$proc = Start-Process @start
Start-Sleep -Milliseconds $WaitMs
$proc.Refresh()

$h = $proc.MainWindowHandle
for ($i = 0; $i -lt 20 -and $h -eq [IntPtr]::Zero; $i++) {
    Start-Sleep -Milliseconds 500
    $proc.Refresh()
    $h = $proc.MainWindowHandle
}
if ($h -ne [IntPtr]::Zero) {
    [void][Win]::ShowWindow($h, 9)
    [void][Win]::SetForegroundWindow($h)
}
Start-Sleep -Milliseconds 700

# Capture the whole primary screen: it always works, and the window is in front.
$b = [System.Windows.Forms.Screen]::PrimaryScreen.Bounds
Add-Type -AssemblyName System.Windows.Forms
$b = [System.Windows.Forms.Screen]::PrimaryScreen.Bounds

$bmp = New-Object System.Drawing.Bitmap($b.Width, $b.Height)
$g = [System.Drawing.Graphics]::FromImage($bmp)
$g.CopyFromScreen($b.X, $b.Y, 0, 0, (New-Object System.Drawing.Size($b.Width, $b.Height)))
$bmp.Save($Out, [System.Drawing.Imaging.ImageFormat]::Png)
$g.Dispose()
$bmp.Dispose()

Write-Host "wrote $Out ($($b.Width) x $($b.Height)), pid $($proc.Id)"
