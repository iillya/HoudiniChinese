@echo off
setlocal
set "ROOT=%~dp0.."
set "TESTOUT=%ROOT%\build\tests"
set "VCVARS=C:\Program Files (x86)\Microsoft Visual Studio\2022\BuildTools\VC\Auxiliary\Build\vcvars64.bat"
set "QT=%QT6_BASELINE%"
if not exist "%QT%\lib\Qt6Core.lib" set "QT=%ROOT%\..\_ThirdParty\Qt\6.8.3\msvc2022_64"
if not exist "%QT%\lib\Qt6Core.lib" set "QT=%ROOT%\third_party\qt6sdk"

if not exist "%VCVARS%" (
    echo [ERROR] vcvars64.bat not found.
    exit /b 1
)
if not exist "%QT%\lib\Qt6Core.lib" (
    echo [ERROR] Qt 6 x64 MSVC SDK not found.
    exit /b 1
)
if not exist "%TESTOUT%" mkdir "%TESTOUT%"
call "%VCVARS%" >nul
set "PATH=%QT%\bin;%PATH%"
set "PYTHONDONTWRITEBYTECODE=1"

cl /nologo /O2 /W4 /WX /EHsc /std:c++17 /utf-8 ^
   "%ROOT%\tests\cpp\translation_json_test.cpp" ^
   /Fo:"%TESTOUT%\translation_json_test.obj" ^
   /Fe:"%TESTOUT%\translation_json_test.exe"
if errorlevel 1 exit /b 1

set "ROUGH_DICTIONARY_ARG="
if exist "%ROOT%\translations\drafts\dictionary_rough_zh.json" set ROUGH_DICTIONARY_ARG="%ROOT%\translations\drafts\dictionary_rough_zh.json"
"%TESTOUT%\translation_json_test.exe" ^
   "%ROOT%\translations\dictionary_zh.json" ^
   %ROUGH_DICTIONARY_ARG% ^
   "%ROOT%\translations\templates_zh.json"
if errorlevel 1 exit /b 1

cl /nologo /O2 /W4 /WX /EHsc /std:c++17 /Zc:__cplusplus /permissive- /utf-8 ^
   /DQT_NO_KEYWORDS ^
   /I"%QT%\include" ^
   "%ROOT%\tests\cpp\placeholder_templates_test.cpp" ^
   /Fo:"%TESTOUT%\placeholder_templates_test.obj" ^
   /Fe:"%TESTOUT%\placeholder_templates_test.exe" ^
   /link /LIBPATH:"%QT%\lib" Qt6Core.lib
if errorlevel 1 exit /b 1

"%TESTOUT%\placeholder_templates_test.exe" ^
   "%ROOT%\translations\templates_zh.json"
if errorlevel 1 exit /b 1

cl /nologo /O2 /W4 /WX /EHsc /std:c++17 /Zc:__cplusplus /permissive- /utf-8 ^
   /DQT_NO_KEYWORDS ^
   /I"%QT%\include" ^
   "%ROOT%\tests\cpp\display_text_test.cpp" ^
   /Fo:"%TESTOUT%\display_text_test.obj" ^
   /Fe:"%TESTOUT%\display_text_test.exe" ^
   /link /LIBPATH:"%QT%\lib" Qt6Core.lib
if errorlevel 1 exit /b 1

"%TESTOUT%\display_text_test.exe"
if errorlevel 1 exit /b 1

cl /nologo /O2 /W4 /WX /EHsc /std:c++17 /Zc:__cplusplus /permissive- /utf-8 ^
   /DQT_NO_KEYWORDS ^
   /I"%QT%\include" ^
   "%ROOT%\tests\cpp\translation_lookup_cache_test.cpp" ^
   /Fo:"%TESTOUT%\translation_lookup_cache_test.obj" ^
   /Fe:"%TESTOUT%\translation_lookup_cache_test.exe" ^
   /link /LIBPATH:"%QT%\lib" Qt6Core.lib
if errorlevel 1 exit /b 1

"%TESTOUT%\translation_lookup_cache_test.exe"
if errorlevel 1 exit /b 1

cl /nologo /O2 /W4 /WX /EHsc /std:c++17 /utf-8 ^
   "%ROOT%\tests\cpp\runtime_compatibility_test.cpp" ^
   /Fo:"%TESTOUT%\runtime_compatibility_test.obj" ^
   /Fe:"%TESTOUT%\runtime_compatibility_test.exe"
if errorlevel 1 exit /b 1

"%TESTOUT%\runtime_compatibility_test.exe"
if errorlevel 1 exit /b 1

cl /nologo /O2 /W4 /WX /EHsc /std:c++17 /Zc:__cplusplus /permissive- /utf-8 ^
   /DQT_NO_KEYWORDS ^
   /I"%QT%\include" ^
   "%ROOT%\tests\cpp\plugin_config_test.cpp" ^
   /Fo:"%TESTOUT%\plugin_config_test.obj" ^
   /Fe:"%TESTOUT%\plugin_config_test.exe" ^
   /link /LIBPATH:"%QT%\lib" Qt6Core.lib Qt6Gui.lib
if errorlevel 1 exit /b 1

"%TESTOUT%\plugin_config_test.exe"
if errorlevel 1 exit /b 1

cl /nologo /O2 /W4 /WX /EHsc /std:c++17 /Zc:__cplusplus /permissive- /utf-8 ^
   /DWIN32 /D_WIN32_WINNT=0x0600 /DNOMINMAX /DSTRICT /DWIN32_LEAN_AND_MEAN ^
   /DQT_NO_KEYWORDS ^
   /I"%QT%\include" ^
   "%ROOT%\tests\cpp\utf8_text_test.cpp" ^
   /Fo:"%TESTOUT%\utf8_text_test.obj" ^
   /Fe:"%TESTOUT%\utf8_text_test.exe" ^
   /link /LIBPATH:"%QT%\lib" Qt6Core.lib ^
   user32.lib
if errorlevel 1 exit /b 1

"%TESTOUT%\utf8_text_test.exe"
if errorlevel 1 exit /b 1

python -c "import ast,pathlib; [ast.parse(pathlib.Path(p).read_text(encoding='utf-8')) for p in (r'%ROOT%\tools\extract_houdini_inventory.py', r'%ROOT%\tools\filter_ui_inventory.py', r'%ROOT%\tools\rough_translate_pending.py', r'%ROOT%\tools\generate_package_json.py', r'%ROOT%\tests\python\test_extract_houdini_inventory.py', r'%ROOT%\tests\python\test_filter_ui_inventory.py', r'%ROOT%\tests\python\test_package_assets.py', r'%ROOT%\tests\python\test_rough_translate_pending.py', r'%ROOT%\examples\create_dna_example.py', r'%ROOT%\examples\create_complex_example.py')]"
if errorlevel 1 exit /b 1

python "%ROOT%\tests\python\test_extract_houdini_inventory.py"
if errorlevel 1 exit /b 1

python "%ROOT%\tests\python\test_filter_ui_inventory.py"
if errorlevel 1 exit /b 1

python "%ROOT%\tests\python\test_rough_translate_pending.py"
if errorlevel 1 exit /b 1

python "%ROOT%\tests\python\test_package_assets.py"
exit /b %errorlevel%
