@echo off
rem Launch the portable Windows build. The WSL development entry stays in run_mca.bat.
cd /d "%~dp0dist\GammaSense_Windows_x64"
if not exist "Run_GammaSense.bat" goto missing
call "Run_GammaSense.bat"
exit /b 0
:missing
echo ERROR: dist\GammaSense_Windows_x64\Run_GammaSense.bat was not found.
echo Run bash build_windows_portable.sh first, or extract the whole zip package.
pause
exit /b 1
