param([string]$Series)
Add-Type -AssemblyName System.Drawing
Add-Type -ReferencedAssemblies System.Drawing -TypeDefinition @'
using System; using System.Drawing; using System.Drawing.Imaging; using System.Runtime.InteropServices;
public static class Img {
  public static byte[] Luma(Bitmap b) {
    var d = b.LockBits(new Rectangle(0,0,b.Width,b.Height), ImageLockMode.ReadOnly, PixelFormat.Format24bppRgb);
    var o = new byte[b.Width*b.Height]; var line = new byte[b.Width*3];
    for (int y=0;y<b.Height;y++) { Marshal.Copy(new IntPtr(d.Scan0.ToInt64()+(long)y*d.Stride), line, 0, line.Length);
      for (int x=0;x<b.Width;x++) o[y*b.Width+x]=(byte)((line[3*x]+6*line[3*x+1]+3*line[3*x+2])/10); }
    b.UnlockBits(d); return o; }
  // Finesse : moyenne des écarts entre voisins, rapportée à la luminosité moyenne.
  public static double Detail(byte[] a, int w, int h) { long s=0, m=0;
    for (int y=h/8;y<h-1;y++) for (int x=w/16;x<w-w/16;x++) { int p=a[y*w+x]; s+=Math.Abs(p-a[y*w+x+1])+Math.Abs(p-a[(y+1)*w+x]); m+=p; }
    return 100.0*s/Math.Max(1,m); }
  public static double Diff(byte[] a, byte[] b) { long s=0; for (int i=0;i<a.Length;i++) s+=Math.Abs(a[i]-b[i]); return (double)s/a.Length; }
}
'@
$S = $PSScriptRoot
foreach ($k in 'entree','sortie') {
  $prev = $null; $out = @()
  foreach ($i in 0,2,4,6,8,10,11) {
    $b = New-Object Drawing.Bitmap ("$S\$Series\nier_fsr_dump_{0:D2}_{1}.bmp" -f $i, $k)
    $l = [Img]::Luma($b)
    $d = if ($prev) { [Img]::Diff($l,$prev) } else { 0 }
    $out += "{0}: finesse {1:N1} écart {2:N1}" -f $i, [Img]::Detail($l,$b.Width,$b.Height), $d
    $prev = $l
    if ($i -eq 8) {
      $w = if ($k -eq 'entree') { 600 } else { 800 }
      $h = [int]($w * 9 / 16)
      $crop = New-Object Drawing.Bitmap 800, 450
      $g = [Drawing.Graphics]::FromImage($crop); $g.InterpolationMode = 'NearestNeighbor'
      $g.DrawImage($b, (New-Object Drawing.Rectangle 0,0,800,450), (New-Object Drawing.Rectangle ([int]($b.Width/2 - $w/2)), ([int]($b.Height/2 - $h/2)), $w, $h), [Drawing.GraphicsUnit]::Pixel)
      $crop.Save("$S\${Series}_$k.png"); $g.Dispose(); $crop.Dispose()
    }
    $b.Dispose()
  }
  "$k -> " + ($out -join ' | ')
}
