# Finesse de captures PNG : écart moyen entre pixels voisins, rapporté à la luminosité moyenne (bords exclus
# comme dans motion.ps1). Ne se compare qu'entre captures du même point de vue.
# Usage : detail.ps1 a.png b.png ...
Add-Type -AssemblyName System.Drawing
Add-Type -ReferencedAssemblies System.Drawing -TypeDefinition @'
using System; using System.Drawing; using System.Drawing.Imaging; using System.Runtime.InteropServices;
public static class Fine {
  public static double Detail(Bitmap b) {
    int w = b.Width, h = b.Height;
    var d = b.LockBits(new Rectangle(0, 0, w, h), ImageLockMode.ReadOnly, PixelFormat.Format24bppRgb);
    var a = new byte[w * h]; var line = new byte[w * 3];
    for (int y = 0; y < h; y++) {
      Marshal.Copy(new IntPtr(d.Scan0.ToInt64() + (long)y * d.Stride), line, 0, line.Length);
      for (int x = 0; x < w; x++) a[y * w + x] = (byte)((line[3*x] + 6 * line[3*x+1] + 3 * line[3*x+2]) / 10);
    }
    b.UnlockBits(d);
    long s = 0, m = 0;
    for (int y = h / 8; y < h - 1; y++) for (int x = w / 16; x < w - w / 16; x++) {
      int p = a[y*w+x]; s += Math.Abs(p - a[y*w+x+1]) + Math.Abs(p - a[(y+1)*w+x]); m += p; }
    return 100.0 * s / Math.Max(1, m);
  }
}
'@
foreach ($path in $args) {
    $b = New-Object Drawing.Bitmap (Resolve-Path -LiteralPath $path).Path
    "{0} {1}x{2} finesse {3:N2}" -f (Split-Path $path -Leaf), $b.Width, $b.Height, [Fine]::Detail($b)
    $b.Dispose()
}
