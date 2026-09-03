@echo off
setlocal EnableExtensions
rem ===========================================================================
rem Houdini 中文汉化 - version-aware Windows build
rem
rem Optional environment variables:
rem   HFS                       Target Houdini installation.
rem   QT6_BASELINE              Matching Qt 6 x64 MSVC SDK.
rem   HOUDINI_CHINESE_OUT       Output directory (default: build\out).
rem   HOUDINI_CHINESE_INCLUDE_CAPTURE=1  Stage the development capture flag.
rem   HOUDINI_CHINESE_INCLUDE_DRAFTS=1   Stage the rough dictionary.
rem ===========================================================================

set "ROOT=%~dp0.."
set "CPP=%ROOT%\source"
if defined HOUDINI_CHINESE_OUT (
    set "OUT=%HOUDINI_CHINESE_OUT%"
) else (
    set "OUT=%ROOT%\build\out"
)
set "OBJDIR=%OUT%\obj"

rem Prefer an explicitly selected HDK. Otherwise use an installed Houdini that
rem contains the required headers. The matrix script performs ordered discovery
rem when more than one version is installed.
if not defined HFS for /d %%D in ("C:\Program Files\Side Effects Software\Houdini *") do if exist "%%~fD\toolkit\include\SYS\SYS_Version.h" set "HFS=%%~fD"

if not defined HFS (
    echo [ERROR] No Houdini HDK installation was found. Set HFS explicitly.
    exit /b 1
)
if not exist "%HFS%\toolkit\include\SYS\SYS_Version.h" (
    echo [ERROR] Invalid HFS: %HFS%
    exit /b 1
)
if not exist "%HFS%\custom\houdini\dsolib\libUT.lib" (
    echo [ERROR] libUT.lib was not found under the selected HFS.
    exit /b 1
)
if not exist "%HFS%\bin\Qt6Core.dll" (
    echo [ERROR] The selected Houdini is not a Qt 6 build: %HFS%
    exit /b 1
)

set "HVER="
set "HMAJOR="
for /f "tokens=3" %%V in ('findstr /b /c:"#define SYS_VERSION_RELEASE " "%HFS%\toolkit\include\SYS\SYS_Version.h"') do set "HVER=%%~V"
for /f "tokens=3" %%V in ('findstr /b /c:"#define SYS_VERSION_MAJOR_INT " "%HFS%\toolkit\include\SYS\SYS_Version.h"') do set "HMAJOR=%%~V"
if not defined HVER (
    echo [ERROR] Could not determine the Houdini release from SYS_Version.h.
    exit /b 1
)
if /I not "%HVER%"=="20.5" if /I not "%HVER%"=="21.0" if /I not "%HVER%"=="22.0" (
    echo [ERROR] Unsupported Houdini release %HVER%. Supported Qt 6 targets: 20.5, 21.0, 22.0.
    exit /b 1
)

set "QTVERSION="
for /f "usebackq delims=" %%V in (`powershell -NoProfile -Command "$v = [version](Get-Item -LiteralPath '%HFS%\bin\Qt6Core.dll').VersionInfo.FileVersion; '{0}.{1}.{2}' -f $v.Major,$v.Minor,$v.Build"`) do set "QTVERSION=%%V"
set "QT=%QT6_BASELINE%"
if not exist "%QT%\lib\Qt6Core.lib" for /d %%Q in ("%ROOT%\..\_ThirdParty\Qt\%QTVERSION%\msvc*_64") do if exist "%%~fQ\lib\Qt6Core.lib" set "QT=%%~fQ"
if not exist "%QT%\lib\Qt6Core.lib" if exist "%ROOT%\third_party\qt6sdk\lib\Qt6Core.lib" set "QT=%ROOT%\third_party\qt6sdk"
if not exist "%QT%\lib\Qt6Core.lib" (
    echo [ERROR] Matching Qt %QTVERSION% x64 MSVC SDK not found.
    echo Set QT6_BASELINE to the SDK used by Houdini %HVER%.
    exit /b 1
)

set "QTSDKVERSION="
for /f "usebackq delims=" %%V in (`powershell -NoProfile -Command "$v = [version](Get-Item -LiteralPath '%QT%\bin\Qt6Core.dll').VersionInfo.FileVersion; '{0}.{1}.{2}' -f $v.Major,$v.Minor,$v.Build"`) do set "QTSDKVERSION=%%V"
if /I not "%QTSDKVERSION%"=="%QTVERSION%" (
    echo [ERROR] Qt SDK %QTSDKVERSION% does not match Houdini Qt runtime %QTVERSION%.
    exit /b 1
)

set "CPPSTD=c++17"
if %HMAJOR% GEQ 22 set "CPPSTD=c++20"

if exist "%OUT%" rmdir /s /q "%OUT%"
if exist "%OUT%" (
    echo [ERROR] Cannot clean %OUT%. Close applications using its files.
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

echo === Target: Houdini %HVER%, Qt %QTVERSION%, %CPPSTD% ===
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

echo === Compiling hook DLL (Qt 6) ===
cl /nologo /O2 /W4 /WX /c /EHsc /std:%CPPSTD% /Zc:__cplusplus /permissive- /utf-8 ^
   /DAMD64 /DSIZEOF_VOID_P=8 /DSESI_LITTLE_ENDIAN /DSWAP_BITFIELDS ^
   /DWIN32 /D_WIN32_WINNT=0x0600 /DNOMINMAX /DSTRICT /DWIN32_LEAN_AND_MEAN ^
   /DQT_NO_KEYWORDS /D_CRT_SECURE_NO_DEPRECATE /D_CRT_NONSTDC_NO_DEPRECATE ^
   /D_SCL_SECURE_NO_WARNINGS /DHBOOST_ALL_NO_LIB /DUSE_QT6=1 ^
   /I"%QT%\include" ^
   /external:I"%HFS%\toolkit\include" /external:W0 ^
   /I"%CPP%\detours" ^
   "%CPP%\hook.cpp" ^
   /Fo"%OBJDIR%\hook.obj"
if errorlevel 1 exit /b 1

link /nologo /DLL "%OBJDIR%\hook.obj" ^
   /OUT:"%OUT%\HoudiniChineseHook.dll" ^
   /IMPLIB:"%OBJDIR%\HoudiniChineseHook.lib" ^
   /LIBPATH:"%HFS%\custom\houdini\dsolib" ^
   "%OBJDIR%\detours.lib" ^
   libUT.lib ^
   "%QT%\lib\Qt6Core.lib" "%QT%\lib\Qt6Gui.lib" "%QT%\lib\Qt6Widgets.lib" ^
   user32.lib psapi.lib version.lib
if errorlevel 1 exit /b 1

echo === Staging Houdini %HVER% package ===
if not exist "%OUT%\package\HoudiniChinese\translations" mkdir "%OUT%\package\HoudiniChinese\translations"
python "%ROOT%\tools\generate_package_json.py" ^
   "%ROOT%\package\HoudiniChinese.template.json" ^
   "%OUT%\package\HoudiniChinese.json" "%HVER%"
if errorlevel 1 exit /b 1
copy /Y "%OUT%\HoudiniChineseHook.dll" "%OUT%\package\HoudiniChinese\HoudiniChineseHook.dll" >nul
copy /Y "%ROOT%\package\HoudiniChinese\MainMenuCommon.xml" "%OUT%\package\HoudiniChinese\MainMenuCommon.xml" >nul
if /I "%HOUDINI_CHINESE_INCLUDE_CAPTURE%"=="1" if exist "%ROOT%\package\HoudiniChinese\capture.enabled" (
    copy /Y "%ROOT%\package\HoudiniChinese\capture.enabled" "%OUT%\package\HoudiniChinese\capture.enabled" >nul
)
if exist "%ROOT%\translations\dictionary_zh.json" (
    copy /Y "%ROOT%\translations\dictionary_zh.json" "%OUT%\package\HoudiniChinese\translations\dictionary_zh.json" >nul
)
if /I "%HOUDINI_CHINESE_INCLUDE_DRAFTS%"=="1" if exist "%ROOT%\translations\drafts\dictionary_rough_zh.json" (
    copy /Y "%ROOT%\translations\drafts\dictionary_rough_zh.json" "%OUT%\package\HoudiniChinese\translations\dictionary_rough_zh.json" >nul
)
if exist "%ROOT%\translations\templates_zh.json" (
    copy /Y "%ROOT%\translations\templates_zh.json" "%OUT%\package\HoudiniChinese\translations\templates_zh.json" >nul
)

echo Build complete for Houdini %HVER%:
echo   %OUT%\HoudiniChineseHook.dll
echo   %OUT%\package\HoudiniChinese.json
endlocal
