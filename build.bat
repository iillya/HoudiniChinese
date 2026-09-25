@echo off
setlocal EnableExtensions
rem Double-click to compile and package. Use --no-pause for automation.
cd /d "%~dp0"
if exist "%USERPROFILE%\.cache\codex-runtimes\codex-primary-runtime\dependencies\python\python.exe" (
    set "PATH=%USERPROFILE%\.cache\codex-runtimes\codex-primary-runtime\dependencies\python;%PATH%"
)
python -c "import sys; assert sys.version_info >= (3, 9)" >nul 2>&1
if errorlevel 1 (
    echo [ERROR] Python 3.9 or newer is required. Install Python and add it to PATH.
    set "RESULT=1"
    goto done
)
call "%~dp0tools\build.bat"
set "RESULT=%ERRORLEVEL%"
if not "%RESULT%"=="0" goto done
echo.
echo [OK] Package saved in "%~dp0dist"
:done
if not "%RESULT%"=="0" echo [ERROR] Build failed. See the message above.
if /I not "%~1"=="--no-pause" pause
exit /b %RESULT%
