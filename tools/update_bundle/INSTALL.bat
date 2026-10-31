@echo off
rem Double-click to update every MackoDash board (see README.txt).
powershell -NoProfile -ExecutionPolicy Bypass -File "%~dp0install.ps1"
echo.
pause
