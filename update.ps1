# 実行中の LiteFPS を、UACなしで新しい exe に差し替える
# (実行中のexeはリネームだけはできる → 新exeを置いて自動起動タスクで起動 → 新しい方が古い方に終了を通知)
param([string]$NewExe = (Join-Path $PSScriptRoot 'LiteFPS.exe'))
$dest = Join-Path $env:LOCALAPPDATA 'Programs\LiteFPS'
$exe = Join-Path $dest 'LiteFPS.exe'
Get-ChildItem $dest -Filter 'LiteFPS.old*.exe' -ErrorAction SilentlyContinue | Remove-Item -ErrorAction SilentlyContinue
if (Test-Path $exe) { Rename-Item $exe ("LiteFPS.old{0}.exe" -f (Get-Date -Format 'HHmmss')) }
Copy-Item $NewExe $exe
schtasks.exe /Run /TN LiteFPS | Out-Null
Start-Sleep -Seconds 3
Get-Process LiteFPS -ErrorAction SilentlyContinue | Select-Object Id, Path, StartTime | Format-Table -AutoSize | Out-String
