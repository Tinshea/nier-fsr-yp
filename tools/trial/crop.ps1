Add-Type -AssemblyName System.Drawing
$S = $PSScriptRoot
$out = New-Object Drawing.Bitmap 1600, 1000
$g = [Drawing.Graphics]::FromImage($out)
$g.InterpolationMode = 'NearestNeighbor'; $g.PixelOffsetMode = 'Half'
$col = 0
foreach ($n in 'n00', 'n50') {
  $b = New-Object Drawing.Bitmap "$S\$n.png"
  $row = 0
  foreach ($r in @((New-Object Drawing.Rectangle 1000,380,400,250), (New-Object Drawing.Rectangle 150,300,400,250))) {
    $g.DrawImage($b, (New-Object Drawing.Rectangle ($col * 800), ($row * 500), 800, 500), $r, [Drawing.GraphicsUnit]::Pixel); $row++
  }
  $g.DrawString($n, (New-Object Drawing.Font 'Arial', 20), [Drawing.Brushes]::Yellow, ($col * 800 + 5), 5)
  $b.Dispose(); $col++
}
$g.FillRectangle([Drawing.Brushes]::Yellow, 798, 0, 4, 1000)
$out.Save("$S\compare.png", [Drawing.Imaging.ImageFormat]::Png)
