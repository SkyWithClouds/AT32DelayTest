@echo off
setlocal
cd /d "%~dp0"
where python >nul 2>&1 || (echo Python 3 is required. & pause & exit /b 1)
start "" /b powershell.exe -NoProfile -Command "Start-Sleep -Seconds 1; Start-Process 'http://localhost:8000'"
python -m http.server 8000 --bind 127.0.0.1
if errorlevel 1 pause
