"""Publish only installable package assets as a versioned ZIP in dist."""

import argparse
import json
from pathlib import Path
import re
import tempfile
import zipfile


def create_dist(package: Path, destination: Path, version: str) -> Path:
    if not re.fullmatch(r"\d+\.\d+\.\d+(?:\.\d+)?", version):
        raise ValueError("Expected a full numeric Houdini build version")
    assets = [
        "HoudiniChinese.json",
        "HoudiniChinese/HoudiniChineseHook.dll",
        "HoudiniChinese/MainMenuCommon.xml",
        "HoudiniChinese/translations/dictionary_zh.json",
        "HoudiniChinese/translations/templates_zh.json",
        "HoudiniChinese/engine.json",
    ]
    identity = json.loads((package / "HoudiniChinese/engine.json").read_text(encoding="utf-8"))
    engine = identity["engine"]
    if not re.fullmatch(r"HoudiniChineseEngine-hdk\d+-qt[56]\.\d+\.\d+-x64(?:-build\d+\.\d+)?\.dll", engine):
        raise ValueError("Invalid engine filename")
    assets.append(f"HoudiniChinese/{engine}")
    draft = "HoudiniChinese/translations/dictionary_rough_zh.json"
    if (package / draft).is_file():
        assets.append(draft)
    for relative in assets:
        if not (package / relative).is_file():
            raise FileNotFoundError(package / relative)
    destination.mkdir(parents=True, exist_ok=True)
    target = destination / f"HoudiniChinese-Houdini-{version}.zip"
    # Finish the archive before replacing a previous package. Never include
    # runtime INI files, capture output, build intermediates or personal data.
    with tempfile.NamedTemporaryFile(dir=destination, suffix=".zip", delete=False) as file:
        temporary = Path(file.name)
    try:
        with zipfile.ZipFile(temporary, "w", compression=zipfile.ZIP_DEFLATED) as archive:
            for relative in assets:
                archive.write(package / relative, relative)
        temporary.replace(target)
    finally:
        temporary.unlink(missing_ok=True)
    return target


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("package", type=Path)
    parser.add_argument("destination", type=Path)
    parser.add_argument("version")
    args = parser.parse_args()
    print(create_dist(args.package, args.destination, args.version))
