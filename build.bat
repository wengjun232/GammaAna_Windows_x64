@echo off
setlocal
cd /d "%~dp0"

rem WSL bash has no /e mount; pick an MSYS/Git bash that can run the MinGW toolchain.
set "RUNBASH="
if defined MCA_BASH set "RUNBASH=%MCA_BASH%"
if not defined RUNBASH call :trybash "%ProgramFiles%\Git\bin\bash.exe"
if not defined RUNBASH call :trybash "%ProgramFiles(x86)%\Git\bin\bash.exe"
if not defined RUNBASH call :trybash "%LOCALAPPDATA%\Programs\Git\bin\bash.exe"
if not defined RUNBASH call :trybash "%LOCALAPPDATA%\Programs\WorkBuddy\resources\vendor\PortableGit\bin\bash.exe"
if not defined RUNBASH for /f "delims=" %%i in ('dir /s /b "%USERPROFILE%\.workbuddy\binaries\PortableGit\bash.exe" 2^>nul') do if not defined RUNBASH call :trybash "%%i"
if not defined RUNBASH for /f "delims=" %%i in ('where bash.exe 2^>nul') do if not defined RUNBASH call :trybash "%%i"
if not defined RUNBASH (
    echo No usable Git Bash found.
    echo Install Git for Windows, or set MCA_BASH to the full path of bash.exe.
    pause
    exit /b 1
)

rem The Microsoft Store python.exe is only a stub; verify the interpreter really runs.
if not defined MCA_PYTHON (
    call :trypy "python"
    call :trypy "python3"
    for /f "delims=" %%i in ('dir /s /b "%USERPROFILE%\.workbuddy\binaries\python\python.exe" 2^>nul') do if not defined MCA_PYTHON call :trypy "%%i"
    for /f "delims=" %%i in ('dir /s /b "%LOCALAPPDATA%\Programs\Python\python.exe" 2^>nul') do if not defined MCA_PYTHON call :trypy "%%i"
)
if not defined MCA_PYTHON (
    echo No working Python 3 found.
    echo Install Python 3, or set MCA_PYTHON to the full path of python.exe.
    pause
    exit /b 1
)

"%RUNBASH%" ./build_windows_portable.sh
if errorlevel 1 (
    echo Build failed. See messages above.
    pause
    exit /b 1
)
echo Done. Output: dist\GammaSense_Windows_x64
pause
exit /b 0

:trybash
if not exist %1 exit /b 0
%1 -c "test -d /e && command -v cygpath >/dev/null 2>&1" >nul 2>&1
if errorlevel 1 exit /b 0
set "RUNBASH=%~1"
exit /b 0

:trypy
if defined MCA_PYTHON exit /b 0
%1 -c "import sys, zipfile" >nul 2>&1
if errorlevel 1 exit /b 0
set "MCA_PYTHON=%~1"
exit /b 0
