# testapp を起動してプライマリモニタ左上(レイヤードウィンドウ込み)をキャプチャする
param([string]$Api = 'dx', [int]$Fps = 90, [string]$Out, [int]$Wait = 4, [string]$Meas = "$env:TEMP\lfps_meas.txt")
Add-Type -AssemblyName System.Drawing
Add-Type @'
using System; using System.Text; using System.Runtime.InteropServices;
public class W {
  [DllImport("user32.dll")] public static extern bool SetProcessDPIAware();
  [DllImport("user32.dll")] public static extern IntPtr GetForegroundWindow();
  [DllImport("user32.dll")] public static extern int GetWindowText(IntPtr h, StringBuilder s, int n);
  [DllImport("user32.dll")] public static extern IntPtr GetDC(IntPtr h);
  [DllImport("user32.dll")] public static extern int ReleaseDC(IntPtr h, IntPtr dc);
  [DllImport("gdi32.dll")] public static extern bool BitBlt(IntPtr d, int x, int y, int w, int h, IntPtr s, int sx, int sy, int rop);
}
'@
[W]::SetProcessDPIAware() | Out-Null
$p = Start-Process (Join-Path $PSScriptRoot 'testapp.exe') -ArgumentList $Api, $Fps, "`"$Meas`"" -PassThru; Remove-Item $Meas -ErrorAction SilentlyContinue
Start-Sleep -Seconds $Wait
$sb = New-Object Text.StringBuilder 256; [W]::GetWindowText([W]::GetForegroundWindow(), $sb, 256) | Out-Null
"foreground: $sb"
$bmp = New-Object System.Drawing.Bitmap 420, 260
$g = [System.Drawing.Graphics]::FromImage($bmp); $hdc = $g.GetHdc(); $src = [W]::GetDC([IntPtr]::Zero)
[W]::BitBlt($hdc, 0, 0, 420, 260, $src, 0, 0, 0x00CC0020 -bor 0x40000000) | Out-Null  # SRCCOPY|CAPTUREBLT
[W]::ReleaseDC([IntPtr]::Zero, $src) | Out-Null; $g.ReleaseHdc($hdc); $g.Dispose()
$bmp.Save($Out); $bmp.Dispose()
Start-Sleep -Seconds ([math]::Max(0, 7 - $Wait))
Stop-Process -Id $p.Id -ErrorAction SilentlyContinue
"testapp measured fps: $(Get-Content $Meas -ErrorAction SilentlyContinue)"

