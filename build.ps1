# LiteFPS をビルドする (MinGW-w64 の g++ / windres が必要)
Set-Location $PSScriptRoot
windres app.rc -O coff -o app.res
if (-not $?) { exit 1 }
g++ -std=c++17 -O2 -s -static -municode -mwindows -Wall -o LiteFPS.exe main.cpp app.res -ladvapi32 -lshell32 -lgdi32 -luser32
if (-not $?) { exit 1 }
g++ -O2 -s -static -o test\testapp.exe test\testapp.cpp -ld3d11 -ldxgi -lopengl32 -lgdi32 -luser32 -lwinmm
Get-Item LiteFPS.exe | Select-Object Name, Length
