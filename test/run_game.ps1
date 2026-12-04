# 実ゲームを起動 → しばらく待つ → 画面キャプチャ + LiteFPSのデバッグログ抽出 → ゲーム終了
param([string]$Url, [string]$Proc, [string]$Out, [int]$Settle = 20, [int]$Timeout = 90, [switch]$MoveToPrimary)
Add-Type -AssemblyName System.Drawing
Add-Type @'
using System; using System.Text; using System.Runtime.InteropServices;
public class G {
  [DllImport("user32.dll")] public static extern bool SetProcessDPIAware();
  [DllImport("user32.dll")] public static extern IntPtr GetForegroundWindow();
  [DllImport("user32.dll")] public static extern bool SetForegroundWindow(IntPtr h);
  [DllImport("user32.dll")] public static extern bool SetWindowPos(IntPtr h, IntPtr after, int x, int y, int cx, int cy, uint f);
  [DllImport("user32.dll")] public static extern void keybd_event(byte vk, byte scan, uint flags, UIntPtr extra);
  [DllImport("user32.dll")] public static extern int GetWindowText(IntPtr h, StringBuilder s, int n);
  [DllImport("user32.dll")] public static extern uint GetWindowThreadProcessId(IntPtr h, out uint pid);
  [DllImport("user32.dll")] public static extern IntPtr GetDC(IntPtr h);
  [DllImport("user32.dll")] public static extern int ReleaseDC(IntPtr h, IntPtr dc);
  [DllImport("gdi32.dll")] public static extern bool BitBlt(IntPtr d, int x, int y, int w, int h, IntPtr s, int sx, int sy, int rop);
}
'@
[G]::SetProcessDPIAware() | Out-Null
$log = Join-Path $env:LOCALAPPDATA 'Programs\LiteFPS\LiteFPS_debug.log'
Start-Process $Url
$sw = [Diagnostics.Stopwatch]::StartNew(); $p = $null
while (-not $p -and $sw.Elapsed.TotalSeconds -lt $Timeout) { Start-Sleep 1; $p = Get-Process $Proc -ErrorAction SilentlyContinue | Select-Object -First 1 }
if (-not $p) { "process $Proc not found"; return }
"started pid=$($p.Id) after $([int]$sw.Elapsed.TotalSeconds)s"
Start-Sleep ([math]::Max(0, $Settle - 8))
# 前面に戻す (Altを一瞬押すとフォアグラウンドロックを回避できる)
$p = Get-Process $Proc | Where-Object { $_.MainWindowHandle -ne [IntPtr]::Zero } | Select-Object -First 1
if (-not $p) { "no window for $Proc"; return }
$hw = $p.MainWindowHandle
if ($MoveToPrimary) { [G]::SetWindowPos($hw, [IntPtr]::Zero, 100, 100, 0, 0, 0x0001 -bor 0x0004) | Out-Null; "moved window to primary monitor" }
function Focus-Game { for ($i = 0; $i -lt 3; $i++) { [G]::keybd_event(0x12, 0, 0, [UIntPtr]::Zero); [G]::SetForegroundWindow($hw) | Out-Null; [G]::keybd_event(0x12, 0, 2, [UIntPtr]::Zero); Start-Sleep -Milliseconds 200 } }
Focus-Game; Start-Sleep 5; Focus-Game; Start-Sleep 2
$fgPid = 0; [G]::GetWindowThreadProcessId([G]::GetForegroundWindow(), [ref]$fgPid) | Out-Null
$sb = New-Object Text.StringBuilder 256; [G]::GetWindowText([G]::GetForegroundWindow(), $sb, 256) | Out-Null
"foreground: '$sb' pid=$fgPid (game is foreground: $($fgPid -eq $p.Id))"
$W = 1920; $H = 1080
$bmp = New-Object System.Drawing.Bitmap $W, $H
$g = [System.Drawing.Graphics]::FromImage($bmp); $hdc = $g.GetHdc(); $src = [G]::GetDC([IntPtr]::Zero)
[G]::BitBlt($hdc, 0, 0, $W, $H, $src, 0, 0, 0x00CC0020 -bor 0x40000000) | Out-Null
[G]::ReleaseDC([IntPtr]::Zero, $src) | Out-Null; $g.ReleaseHdc($hdc); $g.Dispose()
$bmp.Save($Out); $bmp.Dispose()
"--- LiteFPS log for pid $($p.Id)"
Get-Content $log -Encoding UTF8 | Select-String "pid=$($p.Id)\b" | Select-Object -Last 6 | ForEach-Object { $_.Line }
Get-Process $Proc -ErrorAction SilentlyContinue | Stop-Process -Force
