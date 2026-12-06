Add-Type -AssemblyName System.Drawing
Add-Type -ReferencedAssemblies System.Drawing -TypeDefinition @'
using System; using System.Drawing; using System.Drawing.Imaging; using System.Runtime.InteropServices;
public static class Pix {
  public static byte[] Luma(Bitmap b, Rectangle r) {
    var d = b.LockBits(r, ImageLockMode.ReadOnly, PixelFormat.Format24bppRgb);
    var o = new byte[r.Width * r.Height]; var line = new byte[r.Width * 3];
    for (int y = 0; y < r.Height; y++) {
      Marshal.Copy(new IntPtr(d.Scan0.ToInt64() + (long)y * d.Stride), line, 0, line.Length);
      for (int x = 0; x < r.Width; x++) o[y * r.Width + x] = (byte)((line[3*x] + 6 * line[3*x+1] + 3 * line[3*x+2]) / 10);
    }
    b.UnlockBits(d); return o;
  }
  public static double Dark(byte[] a) { int n = 0; foreach (var v in a) if (v < 9) n++; return 100.0 * n / a.Length; }
  public static double Diff(byte[] a, byte[] b) { long s = 0; for (int i = 0; i < a.Length; i++) s += Math.Abs(a[i] - b[i]); return (double)s / a.Length; }
}
'@
$S = Join-Path $PSScriptRoot "out"; New-Item -ItemType Directory -Force $S | Out-Null
foreach ($series in $args) {
  foreach ($k in @(@{n='entree'; r=(New-Object Drawing.Rectangle 730,450,250,480)}, @{n='sortie'; r=(New-Object Drawing.Rectangle 1095,675,375,720)})) {
    $sheet = New-Object Drawing.Bitmap 1500, 960
    $g = [Drawing.Graphics]::FromImage($sheet)
    $prev = $null; $out = @()
    for ($i = 0; $i -lt 12; $i++) {
      $b = New-Object Drawing.Bitmap ("$S\$series\nier_fsr_dump_{0:D2}_{1}.bmp" -f $i, $k.n)
      $full = New-Object Drawing.Rectangle 0,0,$b.Width,$b.Height
      $l = [Pix]::Luma($b, $full)
      $d = if ($prev) { [Pix]::Diff($l, $prev) } else { 0 }
      $out += "{0}: noir {1:N2}% écart {2:N2}" -f $i, [Pix]::Dark($l), $d
      $prev = $l
      $g.DrawImage($b, (New-Object Drawing.Rectangle (($i % 6) * 250), ([math]::Floor($i / 6) * 480), 250, 480), $k.r, [Drawing.GraphicsUnit]::Pixel)
      $g.DrawString("$i", (New-Object Drawing.Font 'Arial', 14), [Drawing.Brushes]::Yellow, (($i % 6) * 250 + 4), ([math]::Floor($i / 6) * 480 + 4))
      $b.Dispose()
    }
    $sheet.Save("$S\${series}_$($k.n).png", [Drawing.Imaging.ImageFormat]::Png); $g.Dispose(); $sheet.Dispose()
    "$series $($k.n) -> $($out -join ' | ')"
  }
}
