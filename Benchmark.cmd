@echo off
setlocal
cd /d "%~dp0"
echo FrameSender transport benchmark
echo Runs locally. No settings will be changed.
choice /C 123 /M "Link speed: 1 = 1 GbE, 2 = 2.5 GbE, 3 = 10 GbE"
if errorlevel 255 exit /b 1
if errorlevel 1 set "speed=1000"
if errorlevel 2 set "speed=2500"
if errorlevel 3 set "speed=10000"
choice /C 12 /M "Square crop: 1 = 320, 2 = 640"
if errorlevel 255 exit /b 1
if errorlevel 1 set "side=320"
if errorlevel 2 set "side=640"
choice /C 123 /M "Target FPS: 1 = 60, 2 = 120, 3 = 240"
if errorlevel 255 exit /b 1
if errorlevel 1 set "rate=60"
if errorlevel 2 set "rate=120"
if errorlevel 3 set "rate=240"
choice /C SD /M "S = synthetic, D = sample center of primary desktop locally in memory"
if errorlevel 255 exit /b 1
set "source="
if errorlevel 2 set "source=--desktop"
if defined source (
 echo Switch to your representative scene now.
 timeout /t 5 /nobreak >nul
)
transport_benchmark.exe --size %side% --mbps %speed% --fps %rate% --frames 200 %source%
pause
