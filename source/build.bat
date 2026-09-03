@echo off
setlocal EnableExtensions
rem ===========================================================================
rem Houdini 中文汉化 - version-aware Windows build
rem
rem Optional environment variables:
rem   HFS                       Target Houdini installation.
rem   QT6_BASELINE              Matching Qt 6 x64 MSVC SDK.
rem   HOUDINI_CHINESE_OUT       Output directory (default: build\out).
rem   HOUDINI_CHINESE_INCLUDE_DRAFTS=1   Stage the rough dictionary.
rem ===========================================================================

for %%I in ("%~dp0..") do set "ROOT=%%~fI"
set "CPP=%ROOT%\source"
if defined HOUDINI_CHINESE_OUT (
    set "OUT=%HOUDINI_CHINESE_OUT%"
) else (
    set "OUT=%ROOT%\build\out"
)
for %%I in ("%OUT%") do set "OUT=%%~fI"
set "OBJDIR=%OUT%\obj"

rem Prefer an explicitly selected HDK. Otherwise use an installed Houdini that
rem contains the required headers. The matrix script performs ordered discovery
rem when more than one version is installed.
if not defined HFS (
    for /d %%D in ("C:\Program Files\Side Effects Software\Houdini *") do (
        if exist "%%~fD\toolkit\include\SYS\SYS_Version.h" (
            for /f "tokens=3" %%V in ('findstr /b /c:"#define SYS_VERSION_RELEASE " "%%~fD\toolkit\include\SYS\SYS_Version.h"') do (
                if /I "%%~V"=="20.5" set "HFS=%%~fD"
                if /I "%%~V"=="21.0" set "HFS=%%~fD"
                if /I "%%~V"=="22.0" set "HFS=%%~fD"
            )
        )
    )
)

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
if not defined HMAJOR (
    echo [ERROR] Could not determine the Houdini major version from SYS_Version.h.
    exit /b 1
)
if /I not "%HVER%"=="20.5" if /I not "%HVER%"=="21.0" if /I not "%HVER%"=="22.0" (
    echo [ERROR] Unsupported Houdini release %HVER%. Supported Qt 6 targets: 20.5, 21.0, 22.0.
    exit /b 1
)

set "QTVERSION="
for /f "usebackq delims=" %%V in (`powershell -NoProfile -Command "$v = [version](Get-Item -LiteralPath '%HFS%\bin\Qt6Core.dll').VersionInfo.FileVersion; '{0}.{1}.{2}' -f $v.Major,$v.Minor,$v.Build"`) do set "QTVERSION=%%V"
if not defined QTVERSION (
    echo [ERROR] Could not determine the Houdini Qt runtime version.
    exit /b 1
)
set "QT=%QT6_BASELINE%"
if not exist "%QT%\lib\Qt6Core.lib" if exist "%ROOT%\..\_ThirdParty\Qt\%QTVERSION%\msvc2022_64\lib\Qt6Core.lib" set "QT=%ROOT%\..\_ThirdParty\Qt\%QTVERSION%\msvc2022_64"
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

if not exist "%ROOT%\package\HoudiniChinese.template.json" (
    echo [ERROR] Missing package template.
    exit /b 1
)
if not exist "%ROOT%\package\HoudiniChinese\MainMenuCommon.xml" (
    echo [ERROR] Missing MainMenuCommon.xml.
    exit /b 1
)
if not exist "%ROOT%\translations\dictionary_zh.json" (
    echo [ERROR] Missing formal dictionary_zh.json.
    exit /b 1
)
if not exist "%ROOT%\translations\templates_zh.json" (
    echo [ERROR] Missing templates_zh.json.
    exit /b 1
)

for %%I in ("%OUT%\..") do set "OUTPARENT=%%~fI"
if /I "%OUT%"=="%OUTPARENT%" (
    echo [ERROR] Refusing to use a drive root as the build output: %OUT%
    exit /b 1
)
if /I "%OUT%"=="%ROOT%" (
    echo [ERROR] Refusing to use the project root as the build output.
    exit /b 1
)
set "MANAGED_OUTPUT=0"
if /I "%OUT%"=="%ROOT%\build\out" set "MANAGED_OUTPUT=1"
if /I "%HOUDINI_CHINESE_MANAGED_OUTPUT%"=="1" set "MANAGED_OUTPUT=1"
if exist "%OUT%" if not exist "%OUT%\.houdini_chinese_build_output" if "%MANAGED_OUTPUT%"=="0" (
    echo [ERROR] Existing output is not owned by this build: %OUT%
    echo Remove it manually or choose an empty HOUDINI_CHINESE_OUT directory.
    exit /b 1
)
if not exist "%OUT%" mkdir "%OUT%"
if errorlevel 1 exit /b 1
>"%OUT%\.houdini_chinese_build_output" echo HoudiniChinese generated build output. Safe to regenerate.
if exist "%OBJDIR%" rmdir /s /q "%OBJDIR%"
if exist "%OUT%\package" rmdir /s /q "%OUT%\package"
if exist "%OUT%\HoudiniChineseHook.dll" del /q "%OUT%\HoudiniChineseHook.dll"
if exist "%OUT%\HoudiniChineseHook.exp" del /q "%OUT%\HoudiniChineseHook.exp"
if exist "%OUT%\HoudiniChineseHook.lib" del /q "%OUT%\HoudiniChineseHook.lib"
if exist "%OBJDIR%" (
    echo [ERROR] Cannot clean generated object directory. Close applications using its files.
    exit /b 1
)
if exist "%OUT%\package" (
    echo [ERROR] Cannot clean generated package directory. Close applications using its files.
    exit /b 1
)
if exist "%OUT%\HoudiniChineseHook.dll" (
    echo [ERROR] Cannot replace generated DLL. Close applications using it.
    exit /b 1
)
mkdir "%OBJDIR%"
if errorlevel 1 exit /b 1
mkdir "%OBJDIR%\detours"
if errorlevel 1 exit /b 1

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
if errorlevel 1 exit /b 1
python "%ROOT%\tools\generate_package_json.py" ^
   "%ROOT%\package\HoudiniChinese.template.json" ^
   "%OUT%\package\HoudiniChinese.json" "%HVER%"
if errorlevel 1 exit /b 1
copy /Y "%OUT%\HoudiniChineseHook.dll" "%OUT%\package\HoudiniChinese\HoudiniChineseHook.dll" >nul
if errorlevel 1 exit /b 1
copy /Y "%ROOT%\package\HoudiniChinese\MainMenuCommon.xml" "%OUT%\package\HoudiniChinese\MainMenuCommon.xml" >nul
if errorlevel 1 exit /b 1
copy /Y "%ROOT%\translations\dictionary_zh.json" "%OUT%\package\HoudiniChinese\translations\dictionary_zh.json" >nul
if errorlevel 1 exit /b 1
if /I "%HOUDINI_CHINESE_INCLUDE_DRAFTS%"=="1" if not exist "%ROOT%\translations\drafts\dictionary_rough_zh.json" (
    echo [ERROR] Draft inclusion was requested, but dictionary_rough_zh.json is missing.
    exit /b 1
)
if /I "%HOUDINI_CHINESE_INCLUDE_DRAFTS%"=="1" if exist "%ROOT%\translations\drafts\dictionary_rough_zh.json" (
    copy /Y "%ROOT%\translations\drafts\dictionary_rough_zh.json" "%OUT%\package\HoudiniChinese\translations\dictionary_rough_zh.json" >nul
    if errorlevel 1 exit /b 1
)
copy /Y "%ROOT%\translations\templates_zh.json" "%OUT%\package\HoudiniChinese\translations\templates_zh.json" >nul
if errorlevel 1 exit /b 1

echo Build complete for Houdini %HVER%:
echo   %OUT%\HoudiniChineseHook.dll
echo   %OUT%\package\HoudiniChinese.json
endlocal
