@echo off
chcp 65001 >nul 2>&1
cd /d "%~dp0"
echo Starting GammaSense in WSL. The window will open on the WSLg desktop.
echo First run only downloads two Qt modules into the user cache; nothing is installed system-wide.
wsl.exe -e bash -lc "bash run_mca.sh %*"
if errorlevel 1 (
    echo.
    echo Build or launch failed. Run this in WSL for details: bash run_mca.sh --build
    pause
)
