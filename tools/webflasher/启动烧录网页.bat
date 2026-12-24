@echo off
cd /d "%~dp0"
start "" cmd /c "timeout /t 2 /nobreak >nul & start "" http://127.0.0.1:8765"
py -3 -m http.server 8765 --bind 127.0.0.1
if errorlevel 1 python -m http.server 8765 --bind 127.0.0.1
