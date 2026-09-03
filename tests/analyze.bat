@echo off
setlocal
set "ROOT=%~dp0.."
set "CPP=%ROOT%\source"
set "HFS=C:\Program Files\Side Effects Software\Houdini 22.0.368"
set "QT=%QT6_BASELINE%"
if not exist "%QT%\lib\Qt6Core.lib" set "QT=%ROOT%\..\_ThirdParty\Qt\6.8.3\msvc2022_64"
if not exist "%QT%\lib\Qt6Core.lib" set "QT=%ROOT%\third_party\qt6sdk"
set "VCVARS=C:\Program Files (x86)\Microsoft Visual Studio\2022\BuildTools\VC\Auxiliary\Build\vcvars64.bat"

if not exist "%VCVARS%" exit /b 1
if not exist "%QT%\lib\Qt6Core.lib" exit /b 1
if not exist "%HFS%\toolkit\include\UI\UI_Event.h" exit /b 1
call "%VCVARS%" >nul
if not exist "%ROOT%\build" mkdir "%ROOT%\build"

cl /nologo /analyze /analyze:only ^
   /analyze:log "%ROOT%\build\hook.nativecodeanalysis.xml" ^
   /W4 /EHsc /std:c++17 ^
   /Zc:__cplusplus /permissive- /utf-8 ^
   /DAMD64 /DSIZEOF_VOID_P=8 /DSESI_LITTLE_ENDIAN /DSWAP_BITFIELDS ^
   /DWIN32 /D_WIN32_WINNT=0x0600 /DNOMINMAX /DSTRICT /DWIN32_LEAN_AND_MEAN ^
   /DQT_NO_KEYWORDS /D_CRT_SECURE_NO_DEPRECATE /D_CRT_NONSTDC_NO_DEPRECATE ^
   /D_SCL_SECURE_NO_WARNINGS /DHBOOST_ALL_NO_LIB /DUSE_QT6=1 ^
   /I"%QT%\include" ^
   /external:I"%HFS%\toolkit\include" /external:W0 ^
   /I"%CPP%\detours" ^
   "%CPP%\hook.cpp"
exit /b %errorlevel%
