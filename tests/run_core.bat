@echo off
setlocal EnableExtensions
for %%I in ("%~dp0..") do set "ROOT=%%~fI"
if not defined QT6_BASELINE set "QT6_BASELINE=%ROOT%\..\_ThirdParty\Qt\6.8.3\msvc2022_64"
if not exist "%QT6_BASELINE%\lib\Qt6Core.lib" exit /b 1
call "C:\Program Files (x86)\Microsoft Visual Studio\2022\BuildTools\VC\Auxiliary\Build\vcvars64.bat" >nul
if errorlevel 1 exit /b 1
set "PATH=%QT6_BASELINE%\bin;%PATH%"
set "QT_PLUGIN_PATH=%QT6_BASELINE%\plugins"
set "QT_QPA_PLATFORM_PLUGIN_PATH=%QT6_BASELINE%\plugins\platforms"
set "QT_QPA_PLATFORM=offscreen"
python "%~dp0run_core.py"
exit /b %ERRORLEVEL%
