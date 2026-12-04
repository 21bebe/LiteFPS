# 実行中の LiteFPS を止めて新しい exe に差し替える (管理者で実行)
param([string]$Src, [string]$Dest, [string]$Log)
Start-Transcript -Path $Log -Force | Out-Null
Get-Process LiteFPS -ErrorAction SilentlyContinue | Stop-Process -Force
Start-Sleep -Milliseconds 500
Copy-Item -Force $Src (Join-Path $Dest 'LiteFPS.exe')
Start-ScheduledTask -TaskName 'LiteFPS'
Start-Sleep -Seconds 2
Get-Process LiteFPS | Select-Object Id, Path | Format-List | Out-String
Stop-Transcript | Out-Null
