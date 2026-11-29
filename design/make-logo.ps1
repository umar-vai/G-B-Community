<#
Draws the GB logo: "G&B" in Bahnschrift SemiBold, white G and B, signal-red
ampersand, and a small white paper rocket with a red fold and a dotted red
trail rising from the ampersand. Writes into this folder:
  gb-mark-<size>.png   transparent (for the app's rail, dark backgrounds)
  gb-icon-<size>.png   app icon: near-black square with corner ticks
Run: powershell -ExecutionPolicy Bypass -File make-logo.ps1
#>
Add-Type -AssemblyName System.Drawing
$ErrorActionPreference = 'Stop'
$out = Split-Path -Parent $MyInvocation.MyCommand.Path

$script:ink = [System.Drawing.Color]::FromArgb(255, 0xE4, 0xEC, 0xF1)
$script:red = [System.Drawing.Color]::FromArgb(255, 0xFF, 0x33, 0x44)
$void = [System.Drawing.Color]::FromArgb(255, 0x0A, 0x0D, 0x0F)
$tickColor = [System.Drawing.Color]::FromArgb(255, 0x56, 0x64, 0x6C)

function New-TextPath([string]$text, [float]$em) {
  $family = New-Object System.Drawing.FontFamily 'Bahnschrift SemiBold'
  $path = New-Object System.Drawing.Drawing2D.GraphicsPath ([System.Drawing.Drawing2D.FillMode]::Winding)
  $fmt = [System.Drawing.StringFormat]::GenericTypographic
  $path.AddString($text, $family, [int][System.Drawing.FontStyle]::Regular, $em, (New-Object System.Drawing.PointF 0, 0), $fmt)
  return $path
}

function Draw-Mark($g, [float]$x, [float]$y, [float]$w) {
  # Letters measured at a reference size, then scaled to the box width $w.
  $em = 100
  $pg = New-TextPath 'G' $em; $pa = New-TextPath '&' $em; $pb = New-TextPath 'B' $em
  $bg = $pg.GetBounds(); $ba = $pa.GetBounds(); $bb = $pb.GetBounds()
  $gap = 11
  $total = $bg.Width + $gap + $ba.Width + $gap + $bb.Width
  $s = $w / $total
  $top = [Math]::Min($bg.Top, [Math]::Min($ba.Top, $bb.Top))
  $height = [Math]::Max($bg.Bottom, [Math]::Max($ba.Bottom, $bb.Bottom)) - $top
  $baseY = $y - $top * $s
  $place = {
    param($path, $bounds, $left, $color)
    $m = New-Object System.Drawing.Drawing2D.Matrix
    $m.Translate($left - $bounds.Left * $s, $baseY)
    $m.Scale($s, $s)
    $p = $path.Clone(); $p.Transform($m)
    $brush = New-Object System.Drawing.SolidBrush $color
    $g.FillPath($brush, $p)
  }
  $xg = $x
  $xa = $xg + ($bg.Width + $gap) * $s
  $xb = $xa + ($ba.Width + $gap) * $s
  & $place $pg $bg $xg $script:ink
  & $place $pa $ba $xa $script:red
  & $place $pb $bb $xb $script:ink
  return @{ Height = $height * $s; AmpX = $xa; AmpW = $ba.Width * $s; BX = $xb; BW = $bb.Width * $s }
}

function Draw-Rocket($g, [float]$cx, [float]$cy, [float]$size, [float]$angle) {
  # Paper rocket: a dart with a fold line, nose pointing up-right.
  $state = $g.Save()
  $g.TranslateTransform($cx, $cy)
  $g.RotateTransform($angle)
  $u = $size / 10
  $wing = [System.Drawing.PointF[]]@(
    (New-Object System.Drawing.PointF (5*$u), 0),
    (New-Object System.Drawing.PointF (-5*$u), (-3.6*$u)),
    (New-Object System.Drawing.PointF (-2.6*$u), 0),
    (New-Object System.Drawing.PointF (-5*$u), (3.6*$u)))
  $g.FillPolygon((New-Object System.Drawing.SolidBrush $script:ink), $wing)
  $fold = New-Object System.Drawing.Pen $script:red, ([Math]::Max(1, 0.9*$u))
  $g.DrawLine($fold, (5*$u), 0, (-2.6*$u), 0)
  $keel = [System.Drawing.PointF[]]@(
    (New-Object System.Drawing.PointF (5*$u), 0),
    (New-Object System.Drawing.PointF (-2.6*$u), 0),
    (New-Object System.Drawing.PointF (-3.6*$u), (1.6*$u)))
  $g.FillPolygon((New-Object System.Drawing.SolidBrush $script:red), $keel)
  $g.Restore($state)
}

function Draw-Trail($g, [float]$x0, [float]$y0, [float]$x1, [float]$y1, [float]$dot) {
  # Dotted arc from the ampersand up to the rocket, fading in.
  $n = 7
  for ($i = 0; $i -lt $n; $i++) {
    $t = $i / ($n - 1)
    $x = $x0 + ($x1 - $x0) * $t
    $y = $y0 + ($y1 - $y0) * $t - [Math]::Sin([Math]::PI * $t) * ($dot * 3)
    $a = [int](60 + 160 * $t)
    $b = New-Object System.Drawing.SolidBrush ([System.Drawing.Color]::FromArgb([int]($a * $script:red.A / 255), $script:red))
    $r = $dot * (0.6 + 0.4 * $t)
    $g.FillEllipse($b, $x - $r, $y - $r, 2*$r, 2*$r)
  }
}

function Render([int]$size, [bool]$icon) {
  $bmp = New-Object System.Drawing.Bitmap $size, $size, ([System.Drawing.Imaging.PixelFormat]::Format32bppArgb)
  $g = [System.Drawing.Graphics]::FromImage($bmp)
  $g.SmoothingMode = 'AntiAlias'
  $g.TextRenderingHint = 'AntiAliasGridFit'
  $g.PixelOffsetMode = 'HighQuality'
  $g.Clear([System.Drawing.Color]::Transparent)
  if ($icon) {
    $g.Clear($void)
    if ($size -ge 32) {
      $t = [Math]::Max(2, $size * 0.12); $lw = [Math]::Max(1, [int]($size / 64))
      $pen = New-Object System.Drawing.SolidBrush $tickColor
      $m = [Math]::Max(1, [int]($size * 0.06))
      $far = $size - $m
      foreach ($c in @(@($m, $m, 1, 1), @($far, $m, -1, 1), @($m, $far, 1, -1), @($far, $far, -1, -1))) {
        $cx = $c[0]; $cy = $c[1]; $dx = $c[2]; $dy = $c[3]
        $g.FillRectangle($pen, [Math]::Min($cx, $cx + $dx * $t), [Math]::Min($cy, $cy + $dy * $lw), $t, $lw)
        $g.FillRectangle($pen, [Math]::Min($cx, $cx + $dx * $lw), [Math]::Min($cy, $cy + $dy * $t), $lw, $t)
      }
    }
  }
  $w = $size * ($(if ($icon) { 0.78 } else { 0.92 }))
  $x = ($size - $w) / 2
  # place the letters a little below centre so the rocket has room above
  $probe = Draw-Mark ([System.Drawing.Graphics]::FromImage((New-Object System.Drawing.Bitmap 1, 1))) 0 0 $w
  $y = ($size - $probe.Height) / 2
  $mark = Draw-Mark $g $x $y $w
  if ($false) {
    $rocket = $size * 0.20
    $rx = $mark.BX + $mark.BW - $rocket * 0.25
    $ry = $y - $rocket * 0.55
    Draw-Trail $g ($mark.AmpX + $mark.AmpW * 0.6) ($y - $size * 0.02) ($rx - $rocket * 0.45) ($ry + $rocket * 0.18) ([Math]::Max(0.8, $size * 0.012))
    Draw-Rocket $g $rx $ry $rocket -28
  }
  $g.Dispose()
  $name = $(if ($icon) { "gb-icon-$size.png" } else { "gb-mark-$size.png" })
  $bmp.Save((Join-Path $out $name), [System.Drawing.Imaging.ImageFormat]::Png)
  $bmp.Dispose()
}

function Render-RailLayer([string]$layer, [int]$scale) {
  # 56x40 logical, white mask of one colour layer for the app's rail button.
  $W = 56 * $scale; $H = 40 * $scale
  $saveInk = $script:ink; $saveRed = $script:red
  $none = [System.Drawing.Color]::FromArgb(0, 0, 0, 0)
  $white = [System.Drawing.Color]::FromArgb(255, 255, 255, 255)
  $script:ink = $(if ($layer -eq 'ink') { $white } else { $none })
  $script:red = $(if ($layer -eq 'red') { $white } else { $none })
  $bmp = New-Object System.Drawing.Bitmap $W, $H, ([System.Drawing.Imaging.PixelFormat]::Format32bppArgb)
  $g = [System.Drawing.Graphics]::FromImage($bmp)
  $g.SmoothingMode = 'AntiAlias'; $g.PixelOffsetMode = 'HighQuality'
  $g.Clear($none)
  $w = 34 * $scale; $x = ($W - $w) / 2
  $probe = Draw-Mark ([System.Drawing.Graphics]::FromImage((New-Object System.Drawing.Bitmap 1, 1))) 0 0 $w
  $y = ($H - $probe.Height) / 2
  $mark = Draw-Mark $g $x $y $w
  if ($layer -eq 'ticks') {
    $g.Clear($none)
    $t = 8 * $scale; $lw = $scale; $b = New-Object System.Drawing.SolidBrush $white
    $x0 = ($W - 46 * $scale) / 2; $y0 = ($H - 36 * $scale) / 2; $x1 = $x0 + 46 * $scale; $y1 = $y0 + 36 * $scale
    $g.FillRectangle($b, $x0, $y0, $t, $lw); $g.FillRectangle($b, $x0, $y0, $lw, $t)
    $g.FillRectangle($b, $x1 - $t, $y0, $t, $lw); $g.FillRectangle($b, $x1 - $lw, $y0, $lw, $t)
    $g.FillRectangle($b, $x0, $y1 - $lw, $t, $lw); $g.FillRectangle($b, $x0, $y1 - $t, $lw, $t)
    $g.FillRectangle($b, $x1 - $t, $y1 - $lw, $t, $lw); $g.FillRectangle($b, $x1 - $lw, $y1 - $t, $lw, $t)
  }
  if ($layer -eq 'dot') {
    $g.Clear($none)
    $d = 8 * $scale
    $g.FillEllipse((New-Object System.Drawing.SolidBrush $white), $W - $d - 2 * $scale, 2 * $scale, $d, $d)
  }
  $g.Dispose()
  $suffix = $(if ($scale -eq 1) { '' } else { "@${scale}x" })
  $bmp.Save((Join-Path $out "gb_logo_$layer$suffix.png"), [System.Drawing.Imaging.ImageFormat]::Png)
  $bmp.Dispose()
  $script:ink = $saveInk; $script:red = $saveRed
}

foreach ($s in 16, 24, 32, 48, 64, 128, 256, 512) { Render $s $true }
foreach ($layer in 'ink', 'red', 'dot', 'ticks') { foreach ($k in 1, 2, 3) { Render-RailLayer $layer $k } }
foreach ($s in 36, 72, 108, 256, 512) { Render $s $false }
Get-ChildItem $out -Filter *.png | Select-Object Name, Length | Format-Table -AutoSize
