# Draws res/app.ico: a dark tile with the amber vector mark used in the UI.
# An .ico is a tiny container, so the PNG is written by .NET and wrapped here.
$ErrorActionPreference = 'Stop'
$root = Split-Path $PSScriptRoot -Parent
$out = Join-Path $root 'res/app.ico'
New-Item -ItemType Directory -Force -Path (Split-Path $out) | Out-Null

Add-Type -AssemblyName System.Drawing

$size = 256
$bmp = New-Object System.Drawing.Bitmap($size, $size)
$g = [System.Drawing.Graphics]::FromImage($bmp)
$g.SmoothingMode = 'AntiAlias'
$g.Clear([System.Drawing.Color]::Transparent)

$bg = New-Object System.Drawing.SolidBrush ([System.Drawing.Color]::FromArgb(255, 0x18, 0x1b, 0x21))
$path = New-Object System.Drawing.Drawing2D.GraphicsPath
$r = 52
$path.AddArc(0, 0, $r, $r, 180, 90)
$path.AddArc($size - $r, 0, $r, $r, 270, 90)
$path.AddArc($size - $r, $size - $r, $r, $r, 0, 90)
$path.AddArc(0, $size - $r, $r, $r, 90, 90)
$path.CloseFigure()
$g.FillPath($bg, $path)

$amber = [System.Drawing.Color]::FromArgb(255, 0xff, 0xb8, 0x6b)
$pen = New-Object System.Drawing.Pen($amber, 12)
$pen.LineJoin = 'Round'
$tri = [System.Drawing.Point[]]@(
    (New-Object System.Drawing.Point(66, 186)),
    (New-Object System.Drawing.Point(128, 62)),
    (New-Object System.Drawing.Point(190, 186))
)
$g.DrawLines($pen, $tri)

$dot = New-Object System.Drawing.SolidBrush $amber
$g.FillEllipse($dot, 114, 46, 28, 28)

$g.Dispose()

$ms = New-Object System.IO.MemoryStream
$bmp.Save($ms, [System.Drawing.Imaging.ImageFormat]::Png)
$png = $ms.ToArray()
$bmp.Dispose()

# ICONDIR (1 entry, 256x256, PNG payload) + ICONDIRENTRY + PNG bytes.
$ico = New-Object System.IO.MemoryStream
$bw = New-Object System.IO.BinaryWriter($ico)
$bw.Write([UInt16]0)            # reserved
$bw.Write([UInt16]1)            # type: icon
$bw.Write([UInt16]1)            # count
$bw.Write([Byte]0)              # width  (0 = 256)
$bw.Write([Byte]0)              # height (0 = 256)
$bw.Write([Byte]0)              # palette
$bw.Write([Byte]0)              # reserved
$bw.Write([UInt16]1)            # planes
$bw.Write([UInt16]32)           # bits per pixel
$bw.Write([UInt32]$png.Length)
$bw.Write([UInt32]22)           # offset of the image data
$bw.Write($png)
$bw.Flush()

[System.IO.File]::WriteAllBytes($out, $ico.ToArray())
Write-Host "wrote $out ($([math]::Round((Get-Item $out).Length / 1KB, 1)) KB)"
