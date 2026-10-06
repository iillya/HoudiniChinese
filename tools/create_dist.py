"""Publish only installable package assets as a versioned ZIP in dist."""

import argparse
import json
from pathlib import Path
import re
import shutil
import tempfile
import zipfile


DICTIONARY_NAMES = (
    "dictionary_help_zh.json",
    "dictionary_menus_tools_zh.json",
    "dictionary_nodes_parameters_zh.json",
    "dictionary_pending_review_zh.json",
    "dictionary_supplement_zh.json",
)
STARTUP_SCRIPTS = ("pythonrc.py", "uiready.py", "houdini_chinese_startup.py")
LICENSE_FILES = {"LICENSE.txt": "LICENSE", "Detours.txt": "source/detours/LICENSE.md"}
RELEASE_ARCHIVE = re.compile(
    r"HoudiniChinese-(?:v\d+\.\d+\.\d+-)?"
    r"(?:Houdini-\d+\.\d+\.\d+(?:\.\d+)?|Qt6-x64)\.zip"
)


def unique_object(pairs):
    result = {}
    for key, value in pairs:
        if key in result:
            raise ValueError(f"Duplicate JSON key: {key}")
        result[key] = value
    return result


def stage_licenses(package: Path) -> None:
    root = Path(__file__).resolve().parents[1]
    target = package / "HoudiniChinese/licenses"
    target.mkdir(parents=True, exist_ok=True)
    for name, source in LICENSE_FILES.items():
        shutil.copyfile(root / source, target / name)


def stage_dictionaries(source: Path, package: Path) -> None:
    """Record only explicitly selected source dictionaries, never runtime captures."""
    files = [source / name for name in DICTIONARY_NAMES]
    if any(not file.is_file() or file.is_symlink() for file in files):
        raise ValueError("Required source dictionaries are missing")
    for file in files:
        document = json.loads(file.read_text(encoding="utf-8-sig"), object_pairs_hook=unique_object)
        if not isinstance(document, dict) or not any(
                isinstance(document.get(key), dict) for key in ("translations", "templates")):
            raise ValueError(f"Invalid dictionary document: {file.name}")
        for section in ("translations", "templates"):
            if section not in document:
                continue
            entries = document[section]
            if not isinstance(entries, dict) or any(
                    not isinstance(key, str) or not isinstance(value, str)
                    for key, value in entries.items()):
                raise ValueError(f"Invalid {section} map: {file.name}")
            for key, value in entries.items():
                key.encode("utf-8")
                value.encode("utf-8")
    target = package / "HoudiniChinese/translations"
    target.mkdir(parents=True, exist_ok=True)
    for file in files:
        shutil.copyfile(file, target / file.name)
    (package / "HoudiniChinese/dictionary_manifest.json").write_text(
        json.dumps([p.name for p in files], ensure_ascii=False, indent=2), encoding="utf-8")


def prune_previous_packages(destination: Path, current: Path) -> None:
    """Keep the completed release; preserve unrelated files and tagged experiments."""
    directory = destination.resolve()
    current = current.resolve()
    for candidate in directory.iterdir():
        if (RELEASE_ARCHIVE.fullmatch(candidate.name)
                and candidate.is_file() and not candidate.is_symlink()
                and candidate.resolve().parent == directory
                and candidate.resolve() != current):
            candidate.unlink()


def create_dist(package: Path, destination: Path, version: str, *, tag: str = "") -> Path:
    if not re.fullmatch(r"\d+\.\d+\.\d+(?:\.\d+)?", version):
        raise ValueError("Expected a full numeric Houdini build version")
    if tag and not re.fullmatch(r"[a-z0-9-]+", tag):
        raise ValueError("Invalid package tag")
    assets = [
        "HoudiniChinese.json",
        "HoudiniChinese/HoudiniChineseHook.dll",
        "HoudiniChinese/engine.json",
    ]
    assets.extend("HoudiniChinese/licenses/" + name for name in LICENSE_FILES)
    identity = json.loads((package / "HoudiniChinese/engine.json").read_text(encoding="utf-8"))
    plugin_version = identity.get("plugin_version", "")
    if not isinstance(plugin_version, str) or not re.fullmatch(r"\d+\.\d+\.\d+", plugin_version):
        raise ValueError("Missing or invalid plugin release version")
    if any(int(part) > 65535 for part in plugin_version.split(".")):
        raise ValueError("Plugin release version exceeds DLL version limits")
    engine = identity["engine"]
    if engine != "HoudiniChineseEngine.dll":
        raise ValueError("Invalid engine filename")
    # Keep this in sync with loader.cpp and hook.cpp::pluginFolder().
    assets.append(f"HoudiniChinese/bin/{engine}")
    manifest = package / "HoudiniChinese/dictionary_manifest.json"
    names = json.loads(manifest.read_text(encoding="utf-8"))
    if names != list(DICTIONARY_NAMES):
        raise ValueError("Invalid dictionary asset manifest")
    assets.append("HoudiniChinese/dictionary_manifest.json")
    assets.extend("HoudiniChinese/translations/" + name for name in names)
    # The explicit startup notification is required by opt-in recovery packages.
    # Do not recursively archive Python directories, caches or runtime reports.
    startup_dirs = sorted(directory for directory in (package / "HoudiniChinese").glob("python*libs")
                          if directory.is_dir() and re.fullmatch(r"python\d+\.\d+libs", directory.name))
    if not startup_dirs:
        raise ValueError("Missing Houdini Python startup directory")
    for directory in startup_dirs:
        assets.extend((directory / script).relative_to(package).as_posix()
                      for script in STARTUP_SCRIPTS)
    assets = list(dict.fromkeys(assets))
    for relative in assets:
        asset = package / relative
        if not asset.is_file() or asset.is_symlink() or not asset.resolve().is_relative_to(package.resolve()):
            raise FileNotFoundError(asset)
    destination.mkdir(parents=True, exist_ok=True)
    suffix = f"-{tag}" if tag else ""
    family = "Qt6-x64" if identity.get("compatibility_policy") == "adaptive-symbols-v2" else f"Houdini-{version}"
    target = destination / f"HoudiniChinese-v{plugin_version}-{family}{suffix}.zip"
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
    # A failed validation or ZIP write must leave every existing release intact.
    if not tag:
        prune_previous_packages(destination, target)
    return target


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("package", type=Path)
    parser.add_argument("destination", type=Path)
    parser.add_argument("version")
    parser.add_argument("--dictionary-source", type=Path)
    args = parser.parse_args()
    if args.dictionary_source:
        stage_dictionaries(args.dictionary_source, args.package)
    stage_licenses(args.package)
    print(create_dist(args.package, args.destination, args.version))
