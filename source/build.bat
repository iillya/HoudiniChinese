@echo off
setlocal
rem ===========================================================================
rem Houdini 中文汉化 - build script
rem Prereq: Visual Studio 2022 C++ build tools and a Qt 6 x64 MSVC SDK.
rem Output:
rem   build\out\*   intermediate binaries (hook DLL, launcher, runtime dict)
rem ===========================================================================

set "ROOT=%~dp0.."
set "CPP=%ROOT%\source"
set "OUT=%ROOT%\build\out"
set "OBJDIR=%ROOT%\build\obj"
set "ICONDIR=%ROOT%\icon"

rem Qt 6 SDK (shared) - must be ABI-compatible with the Houdini Qt build.
set "QT=%QT6_BASELINE%"
if not exist "%QT%\lib\Qt6Core.lib" set "QT=%ROOT%\..\_ThirdParty\qt6.8.3"
if not exist "%QT%\lib\Qt6Core.lib" set "QT=%ROOT%\..\_ThirdParty\qt6sdk"
if not exist "%QT%\lib\Qt6Core.lib" set "QT=%ROOT%\third_party\qt6sdk"
if not exist "%QT%\lib\Qt6Core.lib" (
    echo [ERROR] Qt 6 x64 MSVC SDK not found.
    echo Expected %ROOT%\..\_ThirdParty\qt6.8.3
    exit /b 1
)

if exist "%OUT%" rmdir /s /q "%OUT%"
if exist "%OBJDIR%" rmdir /s /q "%OBJDIR%"
if exist "%OUT%" (
    echo [ERROR] Cannot clean %OUT%. Close Houdini and try again.
    exit /b 1
)
if exist "%OBJDIR%" (
    echo [ERROR] Cannot clean %OBJDIR%. Close build tools and try again.
    exit /b 1
)
mkdir "%OUT%"
mkdir "%OBJDIR%"

set "VCVARS=C:\Program Files (x86)\Microsoft Visual Studio\2022\BuildTools\VC\Auxiliary\Build\vcvars64.bat"
if not exist "%VCVARS%" (
    echo [ERROR] vcvars64.bat not found. Install VS2022 Build Tools.
    exit /b 1
)
call "%VCVARS%" >nul

echo === Compiling hook DLL (Qt6) ===
cl /nologo /O2 /W4 /c /EHsc /std:c++17 /Zc:__cplusplus /permissive- /utf-8 ^
   /I"%QT%\include" ^
   /DHAVE_HDK ^
   "%CPP%\hook.cpp" ^
   /Fo"%OBJDIR%\hook.obj"
if errorlevel 1 exit /b 1

link /nologo /DLL "%OBJDIR%\hook.obj" ^
   /OUT:"%OUT%\HoudiniChineseHook.dll" ^
   /IMPLIB:"%OBJDIR%\HoudiniChineseHook.lib" ^
   "%QT%\lib\Qt6Core.lib" "%QT%\lib\Qt6Gui.lib" "%QT%\lib\Qt6Widgets.lib" ^
   user32.lib shell32.lib psapi.lib version.lib
if errorlevel 1 exit /b 1

echo === Compiling launcher ===
if exist "%ICONDIR%\app_icon.rc" (
    rc /nologo /fo "%OBJDIR%\app_icon.res" "%ICONDIR%\app_icon.rc"
    if errorlevel 1 exit /b 1
)
cl /nologo /O2 /W4 /EHsc /std:c++17 /permissive- /utf-8 ^
   "%CPP%\launcher.cpp" ^
   /Fo"%OBJDIR%\launcher.obj" ^
   "%OBJDIR%\app_icon.res" ^
   /Fe:"%OUT%\HoudiniChineseLauncher.exe" ^
   /link /SUBSYSTEM:WINDOWS user32.lib
if errorlevel 1 exit /b 1

echo === Staging runtime dictionary ===
if not exist "%OUT%\translations" mkdir "%OUT%\translations"
if exist "%ROOT%\translations\dictionary_zh.json" (
    copy /Y "%ROOT%\translations\dictionary_zh.json" "%OUT%\translations\dictionary_zh.json" >nul
)

echo Build complete:
echo   %OUT%\HoudiniChineseHook.dll
echo   %OUT%\HoudiniChineseLauncher.exe
endlocal
