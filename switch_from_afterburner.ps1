# Afterburner の自動起動を止めて LiteFPS に切り替える (管理者で実行)
param([string]$Src, [string]$Dest, [string]$Log)
$ErrorActionPreference = 'Continue'
Start-Transcript -Path $Log -Force | Out-Null

New-Item -ItemType Directory -Force $Dest | Out-Null
Copy-Item -Force (Join-Path $Src 'LiteFPS.exe') $Dest
"copied: $(Test-Path (Join-Path $Dest 'LiteFPS.exe'))"

Disable-ScheduledTask -TaskName 'MSIAfterburner' | Select-Object TaskName, State | Format-Table | Out-String

foreach ($n in 'MSIAfterburner','RTSS','RTSSHooksLoader64','RTSSHooksLoader','EncoderServer','EncoderServer64') {
    Get-Process $n -ErrorAction SilentlyContinue | Stop-Process -Force -ErrorAction Continue
}
Start-Sleep -Seconds 1
"remaining: " + ((Get-Process MSIAfterburner,RTSS,RTSSHooksLoader64,EncoderServer -ErrorAction SilentlyContinue).Name -join ',')

Start-Process (Join-Path $Dest 'LiteFPS.exe')
Start-Sleep -Seconds 4
Get-Process LiteFPS -ErrorAction SilentlyContinue | Select-Object Id, @{n='WorkingSetMB';e={[math]::Round($_.WorkingSet64/1MB,1)}}, @{n='PrivateMB';e={[math]::Round($_.PrivateMemorySize64/1MB,1)}} | Format-Table | Out-String
Get-ScheduledTask -TaskName 'LiteFPS','MSIAfterburner' -ErrorAction SilentlyContinue | Select-Object TaskName, State | Format-Table | Out-String
logman query LiteFPS_Session -ets
Stop-Transcript | Out-Null
