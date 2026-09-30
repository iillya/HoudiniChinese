@echo off
setlocal EnableExtensions
for %%I in ("%~dp0..") do set "ROOT=%%~fI"
if not defined HOUDINI_CHINESE_TEST_BUILD set "HOUDINI_CHINESE_TEST_BUILD=%ROOT%\build\out"
if not exist "%ROOT%\build\tests" mkdir "%ROOT%\build\tests"
python "%~dp0test_package.py"
if errorlevel 1 exit /b 1
call "C:\Program Files (x86)\Microsoft Visual Studio\2022\BuildTools\VC\Auxiliary\Build\vcvars64.bat" >nul
if errorlevel 1 exit /b 1
cl /nologo /O2 /MT /W4 /WX /EHsc /std:c++17 /utf-8 "%~dp0package_layout.cpp" /Fo"%ROOT%\build\tests\package_layout.obj" /Fe:"%ROOT%\build\tests\package_layout.exe"
if errorlevel 1 exit /b 1
"%ROOT%\build\tests\package_layout.exe" "%HOUDINI_CHINESE_TEST_BUILD%\package\HoudiniChinese"
exit /b %ERRORLEVEL%
