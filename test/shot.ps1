# 画面の指定範囲を (レイヤードウィンドウ込みで) PNG に保存する。座標は仮想スクリーン座標 (サブモニタは負の値もあり)
param([int]$X, [int]$Y, [int]$W, [int]$H, [string]$Out)
Add-Type -AssemblyName System.Drawing
Add-Type -ReferencedAssemblies System.Drawing @'
using System; using System.Runtime.InteropServices;
public class Shot {
  [DllImport("user32.dll")] public static extern bool SetProcessDPIAware();
  [DllImport("user32.dll")] static extern IntPtr GetDC(IntPtr h);
  [DllImport("user32.dll")] static extern int ReleaseDC(IntPtr h, IntPtr dc);
  [DllImport("gdi32.dll")] static extern bool BitBlt(IntPtr d, int x, int y, int w, int h, IntPtr s, int sx, int sy, int rop);
  public static void Save(int x, int y, int w, int h, string path) {
    var b = new System.Drawing.Bitmap(w, h); var g = System.Drawing.Graphics.FromImage(b);
    IntPtr d = g.GetHdc(); IntPtr s = GetDC(IntPtr.Zero);
    BitBlt(d, 0, 0, w, h, s, x, y, 0x40CC0020);  // SRCCOPY | CAPTUREBLT
    ReleaseDC(IntPtr.Zero, s); g.ReleaseHdc(d); g.Dispose(); b.Save(path); b.Dispose();
  }
}
'@
[Shot]::SetProcessDPIAware() | Out-Null
[Shot]::Save($X, $Y, $W, $H, $Out)
