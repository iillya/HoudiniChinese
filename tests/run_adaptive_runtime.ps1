param(
    [Parameter(Mandatory = $true)][string]$QtSdk,
    [Parameter(Mandatory = $true)][string]$TestBuild,
    [Parameter(Mandatory = $true)][ValidateSet('qt65-text-node', 'scene-graph-internal')][string]$Variant,
    [ValidateRange(0,1)][int]$HostStub = 0
)
$ErrorActionPreference = 'Stop'
$root = Split-Path $PSScriptRoot -Parent
$QtSdk = (Resolve-Path -LiteralPath $QtSdk).Path
$TestBuild = (Resolve-Path -LiteralPath $TestBuild).Path
$version = (Get-Item -LiteralPath (Join-Path $QtSdk 'bin\Qt6Core.dll')).VersionInfo.FileVersion
$taskRoot = Join-Path $root ('build\tests\adaptive-' + $version)
if ($HostStub) { $taskRoot += '-stub' }
$bin = Join-Path $taskRoot 'host'
$package = Join-Path $taskRoot 'package'
$output = Join-Path $taskRoot 'output'
New-Item -ItemType Directory -Path $bin,$package,$output,(Join-Path $package 'bin'),(Join-Path $package 'translations') -Force | Out-Null
# This fake host is local to build/tests, never installed in Houdini or dist.
Copy-Item -LiteralPath (Join-Path $TestBuild 'package\HoudiniChinese\HoudiniChineseHook.dll') -Destination $package -Force
Copy-Item -LiteralPath (Join-Path $TestBuild 'package\HoudiniChinese\bin\HoudiniChineseEngine.dll') -Destination (Join-Path $package 'bin') -Force
'{"translations":{"File":"\u6587\u4ef6\u4e0e\u9879\u76ee\u8bbe\u7f6e"}}' |
    Set-Content -LiteralPath (Join-Path $package 'translations\fixture_zh.json') -Encoding utf8
Get-ChildItem -LiteralPath (Join-Path $QtSdk 'bin') -Filter 'Qt6*.dll' -File |
    Where-Object { $_.Name -notlike '*d.dll' } |
    Copy-Item -Destination $bin -Force
@'
#include <windows.h>
1 VERSIONINFO
 FILEVERSION 21,0,0,435
 PRODUCTVERSION 21,0,0,435
 FILEOS 0x40004L
 FILETYPE 1
BEGIN
 BLOCK "VarFileInfo"
 BEGIN
  VALUE "Translation", 0x409, 1200
 END
END
'@ -replace '21,0,0,435', ('21,0,' + $HostStub + ',435') |
    Set-Content -LiteralPath (Join-Path $taskRoot 'host.rc') -Encoding ascii
$vcvars = 'C:\Program Files (x86)\Microsoft Visual Studio\2022\BuildTools\VC\Auxiliary\Build\vcvars64.bat'
$source = Join-Path $PSScriptRoot 'adaptive_runtime.cpp'
$compile = Join-Path $taskRoot 'compile.bat'
@"
@echo off
call "$vcvars" >nul
if errorlevel 1 exit /b 1
rc /nologo /fo "$taskRoot\host.res" "$taskRoot\host.rc"
if errorlevel 1 exit /b 1
cl /nologo /LD /O2 /MD /W4 /WX /EHsc /DHC_FAKE_UT /Fo:"$taskRoot\ut.obj" "$source" /link /OUT:"$bin\libUT.dll" /IMPLIB:"$taskRoot\ut.lib"
if errorlevel 1 exit /b 1
cl /nologo /O2 /MD /W4 /WX /EHsc /std:c++20 /Zc:__cplusplus /permissive- /utf-8 /DNOMINMAX /DQT_NO_KEYWORDS /I"$QtSdk\include" /Fo:"$taskRoot\host.obj" /Fe:"$bin\houdini.exe" "$source" /link "$taskRoot\host.res" /LIBPATH:"$QtSdk\lib" Qt6Core.lib Qt6Gui.lib Qt6Widgets.lib Qt6Qml.lib Qt6Quick.lib user32.lib
exit /b %ERRORLEVEL%
"@ | Set-Content -LiteralPath $compile -Encoding ascii
& cmd.exe /d /c $compile
if ($LASTEXITCODE -ne 0) { throw 'Adaptive runtime fixture compilation failed.' }
$start = New-Object System.Diagnostics.ProcessStartInfo
$start.FileName = Join-Path $bin 'houdini.exe'
$start.WorkingDirectory = $taskRoot
$start.UseShellExecute = $false
$start.Arguments = '"' + $package + '" "' + $output + '" "' + $Variant + '"'
if ($HostStub) { $start.Arguments += ' --expect-direct-rejection' }
$start.EnvironmentVariables['PATH'] = (Join-Path $QtSdk 'bin') + ';' + $start.EnvironmentVariables['PATH']
$start.EnvironmentVariables['QT_PLUGIN_PATH'] = Join-Path $QtSdk 'plugins'
$start.EnvironmentVariables['QT_QPA_PLATFORM_PLUGIN_PATH'] = Join-Path $QtSdk 'plugins\platforms'
$start.EnvironmentVariables['QT_QPA_PLATFORM'] = 'offscreen'
$start.EnvironmentVariables['QML_IMPORT_PATH'] = Join-Path $QtSdk 'qml'
$start.EnvironmentVariables['QT_QUICK_BACKEND'] = 'software'
$start.EnvironmentVariables['HOUDINI_CHINESE_QT_INLINE'] = '1'
$process = [Diagnostics.Process]::Start($start)
if (-not $process.WaitForExit(45000)) {
    $process.Kill() # Owned, isolated fixture only; no Houdini user project.
    throw 'Adaptive runtime fixture timed out.'
}
if ($process.ExitCode -ne 0) { throw ('Adaptive runtime fixture failed: ' + $process.ExitCode) }
Write-Output ('Reports: ' + $output)
