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
if not exist "%QT%\lib\Qt6Core.lib" set "QT=%ROOT%\..\_ThirdParty\Qt\6.8.3\msvc2022_64"
if not exist "%QT%\lib\Qt6Core.lib" set "QT=%ROOT%\third_party\qt6sdk"
if not exist "%QT%\lib\Qt6Core.lib" (
    echo [ERROR] Qt 6 x64 MSVC SDK not found.
    echo Expected %ROOT%\..\_ThirdParty\Qt\6.8.3\msvc2022_64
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
mkdir "%OBJDIR%\detours"

set "VCVARS=C:\Program Files (x86)\Microsoft Visual Studio\2022\BuildTools\VC\Auxiliary\Build\vcvars64.bat"
if not exist "%VCVARS%" (
    echo [ERROR] vcvars64.bat not found. Install VS2022 Build Tools.
    exit /b 1
)
call "%VCVARS%" >nul

echo === Compiling Detours ===
cl /nologo /O2 /W3 /c /EHsc /std:c++17 /Zc:gotoScope- ^
   /DWIN32_LEAN_AND_MEAN /DNOMINMAX /D_CRT_SECURE_NO_WARNINGS ^
   /I"%CPP%\detours" /Fo"%OBJDIR%\detours\\" ^
   "%CPP%\detours\creatwth.cpp" "%CPP%\detours\detours.cpp" ^
   "%CPP%\detours\disasm.cpp" "%CPP%\detours\disolarm.cpp" ^
   "%CPP%\detours\disolarm64.cpp" "%CPP%\detours\disolia64.cpp" ^
   "%CPP%\detours\disolx64.cpp" "%CPP%\detours\disolx86.cpp" ^
   "%CPP%\detours\image.cpp" "%CPP%\detours\modules.cpp"
if errorlevel 1 exit /b 1
lib /nologo /OUT:"%OBJDIR%\detours.lib" "%OBJDIR%\detours\*.obj"
if errorlevel 1 exit /b 1

echo === Compiling hook DLL (Qt6) ===
cl /nologo /O2 /W4 /c /EHsc /std:c++17 /Zc:__cplusplus /permissive- /utf-8 /DHOUDINI_CHINESE_DIAGNOSTICS ^
   /I"%QT%\include" ^
   /I"%CPP%\detours" ^
   /DHAVE_HDK ^
   "%CPP%\hook.cpp" ^
   /Fo"%OBJDIR%\hook.obj"
if errorlevel 1 exit /b 1

link /nologo /DLL "%OBJDIR%\hook.obj" ^
   /OUT:"%OUT%\HoudiniChineseHook.dll" ^
   /IMPLIB:"%OBJDIR%\HoudiniChineseHook.lib" ^
   "%OBJDIR%\detours.lib" ^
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
