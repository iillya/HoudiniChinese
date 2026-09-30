param(
    [string]$Hfs = $env:HFS,
    [string]$DiagnosticDirectory = '',
    [switch]$ValidateOnly
)

$ErrorActionPreference = 'Stop'
if (-not $Hfs) {
    $Hfs = Get-ChildItem -LiteralPath 'C:\Program Files\Side Effects Software' -Directory |
        Where-Object { Test-Path -LiteralPath (Join-Path $_.FullName 'bin\houdini.exe') } |
        Sort-Object Name -Descending | Select-Object -First 1 -ExpandProperty FullName
}
if (-not $Hfs) { throw 'No Houdini installation found. Supply -Hfs.' }
$Hfs = (Resolve-Path -LiteralPath $Hfs).Path
$executable = Join-Path $Hfs 'bin\houdini.exe'
if (-not (Test-Path -LiteralPath $executable -PathType Leaf)) {
    throw 'The selected installation does not contain bin\houdini.exe.'
}

$start = New-Object System.Diagnostics.ProcessStartInfo
$start.FileName = $executable
$start.WorkingDirectory = Join-Path $Hfs 'bin'
$start.UseShellExecute = $false
# Change the child environment only. Remove actually deletes a variable;
# SetEnvironmentVariable(name, $null) can produce an empty value in PowerShell.
# An empty HOUDINI_PATH suppresses Houdini's built-in resources and fonts.
foreach ($name in @($start.EnvironmentVariables.Keys)) {
    if ($name -like 'HOUDINI_*' -and $start.EnvironmentVariables[$name] -eq '') {
        $start.EnvironmentVariables.Remove($name)
    }
}
foreach ($name in @('HFS', 'HH', 'HOUDINI_PACKAGE_SKIP', 'QT_PLUGIN_PATH',
        'QT_QPA_PLATFORM_PLUGIN_PATH', 'QT_QPA_PLATFORM', 'QML_IMPORT_PATH',
        'HOUDINI_CHINESE_EXPERIMENT_QT_INLINE', 'HOUDINI_CHINESE_EXPERIMENT_LATE_LOOK',
        'HOUDINI_CHINESE_LATE_LOOK_REPORT_DIR')) {
    $start.EnvironmentVariables.Remove($name)
}
if ($DiagnosticDirectory) {
    $start.EnvironmentVariables['HOUDINI_CHINESE_LATE_LOOK_REPORT_DIR'] =
        [System.IO.Path]::GetFullPath($DiagnosticDirectory)
}
if ($ValidateOnly) { return $start }
$process = [System.Diagnostics.Process]::Start($start)
Write-Output ('Houdini PID: {0}' -f $process.Id)
