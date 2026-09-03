@echo off
setlocal
rem ===========================================================================
rem Houdini 中文汉化 - build script
rem Prereq: Visual Studio 2022 C++ build tools and a Qt 6 x64 MSVC SDK.
rem Output:
rem   build\out\package\*   Houdini package payload
rem ===========================================================================

set "ROOT=%~dp0.."
set "CPP=%ROOT%\source"
set "OUT=%ROOT%\build\out"
set "OBJDIR=%ROOT%\build\obj"
set "HFS=C:\Program Files\Side Effects Software\Houdini 22.0.368"

rem Qt 6 SDK (shared) - must be ABI-compatible with the Houdini Qt build.
set "QT=%QT6_BASELINE%"
if not exist "%QT%\lib\Qt6Core.lib" set "QT=%ROOT%\..\_ThirdParty\Qt\6.8.3\msvc2022_64"
if not exist "%QT%\lib\Qt6Core.lib" set "QT=%ROOT%\third_party\qt6sdk"
if not exist "%QT%\lib\Qt6Core.lib" (
    echo [ERROR] Qt 6 x64 MSVC SDK not found.
    echo Expected %ROOT%\..\_ThirdParty\Qt\6.8.3\msvc2022_64
    exit /b 1
)
if not exist "%HFS%\toolkit\include\UI\UI_Event.h" (
    echo [ERROR] Houdini 22.0.368 HDK headers not found.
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
cl /nologo /O2 /W4 /WX /c /EHsc /std:c++17 /Zc:__cplusplus /permissive- /utf-8 ^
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

echo === Staging Houdini plugin ===
if not exist "%OUT%\package\HoudiniChinese\translations" mkdir "%OUT%\package\HoudiniChinese\translations"
copy /Y "%ROOT%\package\HoudiniChinese.json" "%OUT%\package\HoudiniChinese.json" >nul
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

echo Build complete:
echo   %OUT%\HoudiniChineseHook.dll
echo   %OUT%\package\HoudiniChinese.json
endlocal
