$ErrorActionPreference = 'Stop'
$root = Split-Path -Parent $PSScriptRoot
$originalPath = [Environment]::GetEnvironmentVariable('HOUDINI_PATH', 'Process')
try {
    # Reproduce the launch regression without opening a Houdini window.
    [Environment]::SetEnvironmentVariable('HOUDINI_PATH', $null, 'Process')
    $start = & (Join-Path $root 'tools\launch_houdini.ps1') -ValidateOnly
    if ($start.EnvironmentVariables.ContainsKey('HOUDINI_PATH')) {
        throw 'Empty HOUDINI_PATH was inherited by the GUI process.'
    }
    foreach ($name in @('QT_QPA_PLATFORM', 'HOUDINI_PACKAGE_SKIP')) {
        if ($start.EnvironmentVariables.ContainsKey($name)) {
            throw ('Unexpected test-only environment variable: ' + $name)
        }
    }
    $env:HOUDINI_PATH = 'C:/custom_plugin;&'
    $start = & (Join-Path $root 'tools\launch_houdini.ps1') -ValidateOnly
    if ($start.EnvironmentVariables['HOUDINI_PATH'] -ne 'C:/custom_plugin;&') {
        throw 'A nonempty custom Houdini search path was changed.'
    }
    Write-Output 'GUI launch environment regression passed.'
} finally {
    if ($null -eq $originalPath) {
        Remove-Item -LiteralPath Env:HOUDINI_PATH -ErrorAction SilentlyContinue
    } else {
        $env:HOUDINI_PATH = $originalPath
    }
}
