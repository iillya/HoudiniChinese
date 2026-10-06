"""Bind a built engine to its HDK/Qt ABI without executing the DLL."""
import argparse
import json
from pathlib import Path
import re


def release_version() -> str:
    header = Path(__file__).resolve().parents[1] / "source/version.h"
    match = re.search(r'kVersion\[\]\s*=\s*"(\d+\.\d+\.\d+)"',
                      header.read_text(encoding="utf-8"))
    if not match or any(int(part) > 65535 for part in match.group(1).split(".")):
        raise ValueError("Invalid plugin release version")
    return match.group(1)


def version_resource(version: str, filename: str, description: str) -> str:
    numbers = ",".join(version.split(".") + ["0"])
    return f'''#include <winver.h>
1 VERSIONINFO
FILEVERSION {numbers}
PRODUCTVERSION {numbers}
FILEFLAGSMASK VS_FFI_FILEFLAGSMASK
FILEFLAGS 0
FILEOS VOS_NT_WINDOWS32
FILETYPE VFT_DLL
BEGIN
    BLOCK "StringFileInfo"
    BEGIN
        BLOCK "040904b0"
        BEGIN
            VALUE "FileDescription", "{description}\\0"
            VALUE "FileVersion", "{version}\\0"
            VALUE "InternalName", "{filename}\\0"
            VALUE "OriginalFilename", "{filename}\\0"
            VALUE "ProductName", "HoudiniChinese\\0"
            VALUE "ProductVersion", "{version}\\0"
        END
    END
    BLOCK "VarFileInfo"
    BEGIN
        VALUE "Translation", 0x0409, 1200
    END
END
'''


def define(path: Path, name: str) -> str:
    match = re.search(rf'^#define\s+{re.escape(name)}\s+"?([0-9.]+)"?\s*$',
                      path.read_text(encoding="utf-8"), re.MULTILINE)
    if not match:
        raise ValueError(f"Missing numeric {name} in {path}")
    return match.group(1)


def generate(hfs: Path, qt: str, output: Path) -> dict:
    if not re.fullmatch(r"6\.\d+\.\d+", qt):
        raise ValueError("Expected a full Qt 6 version")
    include = hfs / "toolkit/include"
    sys = include / "SYS/SYS_Version.h"
    hdk = int(define(include / "UT/UT_HDKVersion.h", "HDK_API_VERSION"))
    version = [int(define(sys, f"SYS_VERSION_{part}_INT"))
               for part in ("MAJOR", "MINOR", "BUILD", "PATCH")]
    qversion = list(map(int, qt.split(".")))
    if not hdk or any(value > 65535 for value in version + qversion):
        raise ValueError("Invalid build identity")
    # Each release ZIP contains one engine; the loader validates its embedded
    # identity before execution rather than encoding the ABI into its filename.
    name = "HoudiniChineseEngine.dll"
    plugin_version = release_version()
    identity = dict(schema="houdini-chinese-engine-v2", protocol=2, machine="x64",
                    hdk_api=hdk, qt=qt, built_with_houdini=".".join(map(str, version)),
                    engine=name, plugin_version=plugin_version,
                    compatibility_policy="adaptive-symbols-v2",
                    minimum_qt=qt, hdk_object_policy="matching-hdk-series-stub",
                    python_startup=["3.11", "3.13"],
                    coverage="requires_runtime_scenario_validation")
    output.mkdir(parents=True, exist_ok=True)
    values = [0x48434331, 2, 0x8664, hdk, *qversion, *version]
    (output / "engine.rc").write_text(
        '101 RCDATA\nBEGIN\n    ' + ', '.join(f'{value}L' for value in values) +
        '\nEND\n' + version_resource(plugin_version, name, "HoudiniChinese display translation engine"),
        encoding="ascii")
    (output / "loader_version.rc").write_text(
        version_resource(plugin_version, "HoudiniChineseHook.dll", "HoudiniChinese bootstrap loader"),
        encoding="ascii")
    # Compile-time assertions bind the resource to the actual engine includes.
    (output / "engine_build_identity.h").write_text(
        '#include <UT/UT_HDKVersion.h>\n#include <SYS/SYS_Version.h>\n'
        '#include <QtCore/qglobal.h>\n'
        f'static_assert(HDK_API_VERSION == {hdk});\n'
        f'static_assert(QT_VERSION == QT_VERSION_CHECK({qversion[0]}, {qversion[1]}, {qversion[2]}));\n'
        f'static_assert(SYS_VERSION_FULL_INT == {int(define(sys, "SYS_VERSION_MAJOR_INT")) << 24 | version[1] << 16 | version[2]});\n'
        f'static_assert(SYS_VERSION_PATCH_INT == {version[3]});\n', encoding="ascii")
    (output / "engine_name.txt").write_text(name, encoding="ascii")
    (output / "engine.json").write_text(json.dumps(identity, indent=2) + "\n", encoding="utf-8")
    return identity


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("hfs", type=Path)
    parser.add_argument("qt")
    parser.add_argument("output", type=Path)
    args = parser.parse_args()
    generate(args.hfs, args.qt, args.output)
