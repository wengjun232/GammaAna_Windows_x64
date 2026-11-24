@echo off
cd /d "%~dp0"
if not exist "GammaAna.exe" goto missing
start "" "GammaAna.exe"
exit /b 0
:missing
echo ERROR: GammaAna.exe was not found in this folder.
pause
exit /b 1
