#!/usr/bin/env python3
"""Build a lossless, auditable inventory of Houdini UI source strings.

Run this script with Houdini's ``hython`` so the same pass can inspect both
on-disk resources and the operator/parameter registry exposed by ``hou``::

    "%HFS%\\bin\\hython.exe" tools\\extract_houdini_inventory.py

The output is an inventory, not a production dictionary.  Extraction applies
only structural validation; likely identifiers/noise remain present and are
tagged instead of being discarded.  This is deliberate: review filters may be
changed later without rescanning Houdini and without silently losing strings.
"""

from __future__ import annotations

import argparse
import ast
from collections import Counter, defaultdict
from dataclasses import dataclass, field
from html.parser import HTMLParser
import json
import os
from pathlib import Path
import re
import sys
import tempfile
import time
from typing import Iterable, Iterator
import xml.etree.ElementTree as ET


ROOT = Path(__file__).resolve().parents[1]
DEFAULT_OUTPUT = (
    ROOT / "translations" / "inventory" / "houdini_ui_inventory_v2.json"
)
DEFAULT_PENDING = (
    ROOT / "translations" / "inventory" /
    "houdini_inventory_missing_zh.json"
)
SUPPORTED_HOUDINI_RELEASES = {(20, 5), (21, 0), (22, 0)}
HOUDINI_INSTALL_NAME = re.compile(
    r"^Houdini\s+(\d+)\.(\d+)(?:\.(\d+))?$", re.IGNORECASE
)

UI_TLV_TAG_TEXT = 0x02
UI_TLV_TAG_IDENTIFIER = 0x03
MAX_TLV_TEXT_BYTES = 65535
MAX_INVENTORY_TEXT = 16384

XML_SUFFIXES = {".xml", ".shelf"}
JSON_SUFFIXES = {".json"}
PYTHON_SUFFIXES = {".py"}
HTML_SUFFIXES = {".html", ".htm"}
QUOTED_TEXT_SUFFIXES = {".ds", ".js", ".qml", ".cmd"}

DISPLAY_XML_ATTRIBUTES = {
    "label", "text", "title", "tooltip", "toolTip", "statusTip",
    "whatsThis", "placeholder", "placeholderText", "description",
    "help", "shortlabel", "shortLabel", "alt", "aria-label",
}


def default_hfs() -> Path:
    env = os.environ.get("HFS")
    if env:
        return Path(env)
    install_root = Path(r"C:\Program Files\Side Effects Software")
    candidates: list[tuple[tuple[int, int, int], Path]] = []
    try:
        children = install_root.iterdir()
    except OSError:
        children = ()
    for path in children:
        match = HOUDINI_INSTALL_NAME.fullmatch(path.name)
        if not match:
            continue
        version = tuple(int(value or 0) for value in match.groups())
        if version[:2] not in SUPPORTED_HOUDINI_RELEASES:
            continue
        if (path / "houdini").is_dir():
            candidates.append((version, path))
    if candidates:
        return max(candidates, key=lambda item: item[0])[1]
    return install_root / "Houdini 22.0"


def houdini_release(hfs: Path) -> str:
    match = HOUDINI_INSTALL_NAME.fullmatch(hfs.name)
    if match:
        return f"{int(match.group(1))}.{int(match.group(2))}"
    version_header = hfs / "toolkit" / "include" / "SYS" / "SYS_Version.h"
    try:
        header = version_header.read_text(encoding="utf-8", errors="ignore")
    except OSError:
        return "22.0"
    match = re.search(
        r'^\s*#define\s+SYS_VERSION_RELEASE\s+"?(\d+\.\d+)',
        header,
        re.MULTILINE,
    )
    return match.group(1) if match else "22.0"


def default_runtime_capture(hfs: Path | None = None) -> Path:
    release = houdini_release(hfs or default_hfs())
    return (
        Path.home() / "Documents" / f"houdini{release}" / "packages" /
        "HoudiniChinese" / "translations" /
        "untranslated_captured.pending.json"
    )


def clean_text(value: str) -> str:
    """Preserve exact internal whitespace; remove only NUL and outer padding."""
    return value.replace("\r\n", "\n").replace("\r", "\n").strip(" \t\n\0")


def structurally_valid(value: str) -> bool:
    if not value or len(value) > MAX_INVENTORY_TEXT or "\0" in value:
        return False
    return all(ch.isprintable() or ch in "\n\t" for ch in value)


def has_ascii_letter(value: str) -> bool:
    return any("A" <= ch <= "Z" or "a" <= ch <= "z" for ch in value)


def looks_like_identifier(value: str) -> bool:
    if re.fullmatch(r"[A-Za-z_][A-Za-z0-9_.:/-]*", value):
        return not any(ch.isspace() for ch in value) and value.lower() == value
    return False


@dataclass
class InventoryEntry:
    text: str
    kinds: set[str] = field(default_factory=set)
    source_count: int = 0
    sources: set[str] = field(default_factory=set)
    fields: set[str] = field(default_factory=set)


class Inventory:
    def __init__(self, hfs: Path, source_sample_limit: int = 32,
                 include_internal_identifiers: bool = False):
        self.hfs = hfs.resolve()
        self.source_sample_limit = source_sample_limit
        self.include_internal_identifiers = include_internal_identifiers
        self.entries: dict[str, InventoryEntry] = {}
        self.records_by_kind: Counter[str] = Counter()
        self.files_by_kind: Counter[str] = Counter()

    def relative(self, path: Path) -> str:
        try:
            return path.resolve().relative_to(self.hfs).as_posix()
        except ValueError:
            return path.resolve().as_posix()

    def add(self, text: str, kind: str, source: str, field_name: str = "") -> None:
        text = clean_text(text)
        if not structurally_valid(text):
            return
        entry = self.entries.get(text)
        if entry is None:
            entry = self.entries[text] = InventoryEntry(text=text)
        entry.kinds.add(kind)
        entry.source_count += 1
        if len(entry.sources) < self.source_sample_limit:
            entry.sources.add(source)
        if field_name and len(entry.fields) < self.source_sample_limit:
            entry.fields.add(field_name)
        self.records_by_kind[kind] += 1

    def mark_file(self, kind: str) -> None:
        self.files_by_kind[kind] += 1


def iter_houdini_tlv_strings(data: bytes) -> Iterator[tuple[int, str, int]]:
    """Yield Houdini compiled-UI UTF-8 records without guessing raw strings.

    Houdini 22 compiled UI resources store strings as ``01 <tag> <u16be len>``.
    Tag 02 contains display/help text; tag 03 contains internal identifiers.
    Advancing by the declared record size prevents false nested matches.
    """
    index = 0
    size = len(data)
    while index + 4 <= size:
        if data[index] != 0x01 or data[index + 1] not in (
            UI_TLV_TAG_TEXT, UI_TLV_TAG_IDENTIFIER
        ):
            index += 1
            continue
        tag = data[index + 1]
        length = int.from_bytes(data[index + 2:index + 4], "big")
        end = index + 4 + length
        if length <= 0 or length > MAX_TLV_TEXT_BYTES or end > size:
            index += 1
            continue
        payload = data[index + 4:end]
        try:
            text = payload.decode("utf-8")
        except UnicodeDecodeError:
            index += 1
            continue
        if structurally_valid(clean_text(text)):
            yield tag, text, index
            index = end
        else:
            index += 1


def extract_compiled_resource(path: Path, inventory: Inventory, kind_prefix: str) -> None:
    try:
        data = path.read_bytes()
    except OSError:
        return
    source = inventory.relative(path)
    found = False
    for tag, text, offset in iter_houdini_tlv_strings(data):
        found = True
        if tag == UI_TLV_TAG_IDENTIFIER and not inventory.include_internal_identifiers:
            inventory.records_by_kind[f"{kind_prefix}_identifier_skipped"] += 1
            continue
        kind = f"{kind_prefix}_text" if tag == UI_TLV_TAG_TEXT else f"{kind_prefix}_identifier"
        inventory.add(text, kind, source, f"tag=0x01{tag:02x};offset={offset}")
    if found:
        inventory.mark_file(kind_prefix)


def extract_xml(path: Path, inventory: Inventory) -> None:
    try:
        root = ET.parse(path).getroot()
    except (ET.ParseError, OSError, UnicodeError):
        return
    source = inventory.relative(path)
    inventory.mark_file("xml")
    for element in root.iter():
        if element.text and element.text.strip():
            inventory.add(element.text, "xml_text", source, element.tag)
        if element.tail and element.tail.strip():
            inventory.add(element.tail, "xml_text", source, f"{element.tag}.tail")
        for key, value in element.attrib.items():
            kind = "xml_display_attribute" if key in DISPLAY_XML_ATTRIBUTES else "xml_attribute"
            inventory.add(value, kind, source, f"{element.tag}@{key}")


def walk_json_strings(value: object, path: str = "$") -> Iterator[tuple[str, str]]:
    if isinstance(value, str):
        yield path, value
    elif isinstance(value, list):
        for index, child in enumerate(value):
            yield from walk_json_strings(child, f"{path}[{index}]")
    elif isinstance(value, dict):
        for key, child in value.items():
            yield from walk_json_strings(child, f"{path}.{key}")


def extract_json(path: Path, inventory: Inventory) -> None:
    try:
        document = json.loads(path.read_text(encoding="utf-8-sig"))
    except (OSError, UnicodeError, ValueError):
        return
    source = inventory.relative(path)
    inventory.mark_file("json")
    for field_name, text in walk_json_strings(document):
        inventory.add(text, "json_value", source, field_name)


def extract_python(path: Path, inventory: Inventory) -> None:
    try:
        source_text = path.read_text(encoding="utf-8-sig")
        tree = ast.parse(source_text, filename=str(path))
    except (OSError, UnicodeError, SyntaxError):
        return
    source = inventory.relative(path)
    inventory.mark_file("python")
    for node in ast.walk(tree):
        if isinstance(node, ast.Constant) and isinstance(node.value, str):
            inventory.add(node.value, "python_string", source, f"line={node.lineno}")


class VisibleHTMLParser(HTMLParser):
    def __init__(self) -> None:
        super().__init__(convert_charrefs=True)
        self.records: list[tuple[str, str]] = []
        self.hidden_depth = 0

    def handle_starttag(self, tag: str, attrs: list[tuple[str, str | None]]) -> None:
        if tag in {"script", "style"}:
            self.hidden_depth += 1
        for key, value in attrs:
            if value and key in DISPLAY_XML_ATTRIBUTES:
                self.records.append((f"{tag}@{key}", value))

    def handle_endtag(self, tag: str) -> None:
        if tag in {"script", "style"} and self.hidden_depth:
            self.hidden_depth -= 1

    def handle_data(self, data: str) -> None:
        if not self.hidden_depth and data.strip():
            self.records.append(("text", data))


def extract_html(path: Path, inventory: Inventory) -> None:
    try:
        text = path.read_text(encoding="utf-8-sig")
    except (OSError, UnicodeError):
        return
    parser = VisibleHTMLParser()
    try:
        parser.feed(text)
    except Exception:
        return
    source = inventory.relative(path)
    inventory.mark_file("html")
    for field_name, value in parser.records:
        inventory.add(value, "html_visible", source, field_name)


COMMON_ESCAPE_RE = re.compile(r"\\([\\\"'nrt])")
COMMON_ESCAPES = {"\\": "\\", '"': '"', "'": "'", "n": "\n", "r": "\r", "t": "\t"}


def decode_common_escapes(value: str) -> str:
    """Decode presentation escapes while preserving regex/domain escapes."""
    return COMMON_ESCAPE_RE.sub(lambda match: COMMON_ESCAPES[match.group(1)], value)


def iter_quoted_strings(text: str) -> Iterator[tuple[int, str]]:
    """Linear quoted-string scanner for large generated JS/DS files."""
    index = 0
    size = len(text)
    while index < size:
        quote = text[index]
        if quote not in {'"', "'"}:
            index += 1
            continue
        start = index
        index += 1
        body_start = index
        while index < size:
            if text[index] == "\\":
                index += 2
                continue
            if text[index] == quote:
                yield start, text[body_start:index]
                index += 1
                break
            index += 1


def extract_quoted_text(path: Path, inventory: Inventory) -> None:
    try:
        text = path.read_text(encoding="utf-8-sig")
    except (OSError, UnicodeError):
        return
    source = inventory.relative(path)
    suffix = path.suffix.lower().lstrip(".") or "text"
    inventory.mark_file(suffix)
    for offset, body in iter_quoted_strings(text):
        value = decode_common_escapes(body)
        inventory.add(value, f"{suffix}_quoted", source, f"offset={offset}")


def scan_disk_resources(hfs: Path, inventory: Inventory) -> None:
    houdini = hfs / "houdini"
    applications = houdini / "config" / "Applications"
    dialogs = houdini / "config" / "Dialogs"

    for path in applications.rglob("*.ui") if applications.exists() else ():
        if path.is_file():
            extract_compiled_resource(path, inventory, "compiled_ui")
    print(f"compiled Applications complete: {len(inventory.entries)} unique", flush=True)

    # config/Dialogs uses extensionless and numeric-suffix compiled files.
    for path in dialogs.rglob("*") if dialogs.exists() else ():
        if path.is_file():
            extract_compiled_resource(path, inventory, "compiled_dialog")
    print(f"compiled Dialogs complete: {len(inventory.entries)} unique", flush=True)

    for path in houdini.rglob("*"):
        if not path.is_file():
            continue
        try:
            path.relative_to(dialogs)
            continue
        except ValueError:
            pass
        suffix = path.suffix.lower()
        if suffix == ".ui":
            # Already handled above when it belongs to Applications. Other UI
            # locations use the same decoder and are included here.
            try:
                path.relative_to(applications)
            except ValueError:
                extract_compiled_resource(path, inventory, "compiled_ui")
        elif suffix in XML_SUFFIXES:
            extract_xml(path, inventory)
        elif suffix in JSON_SUFFIXES:
            extract_json(path, inventory)
        elif suffix in PYTHON_SUFFIXES:
            extract_python(path, inventory)
        elif suffix in HTML_SUFFIXES:
            extract_html(path, inventory)
        elif suffix in QUOTED_TEXT_SUFFIXES:
            extract_quoted_text(path, inventory)
    print(f"text resources complete: {len(inventory.entries)} unique", flush=True)


def iter_parm_templates(templates: Iterable[object]) -> Iterator[object]:
    for template in templates:
        yield template
        parm_templates = getattr(template, "parmTemplates", None)
        if parm_templates is not None:
            try:
                yield from iter_parm_templates(parm_templates())
            except Exception:
                pass


def safe_call(obj: object, method: str, default: object = "") -> object:
    callback = getattr(obj, method, None)
    if callback is None:
        return default
    try:
        return callback()
    except Exception:
        return default


def scan_hou_registry(inventory: Inventory) -> bool:
    try:
        import hou  # type: ignore
    except ImportError:
        return False

    for category_name, category in sorted(hou.nodeTypeCategories().items()):
        for type_name, node_type in sorted(category.nodeTypes().items()):
            source = f"hou://nodeType/{category_name}/{type_name}"
            inventory.add(str(safe_call(node_type, "description")),
                          "hou_node_description", source, "description")
            templates = safe_call(node_type, "parmTemplates", ())
            for template in iter_parm_templates(templates):
                parm_name = str(safe_call(template, "name"))
                field_prefix = parm_name or type(template).__name__
                inventory.add(str(safe_call(template, "label")),
                              "hou_parm_label", source, f"{field_prefix}.label")
                inventory.add(str(safe_call(template, "help")),
                              "hou_parm_help", source, f"{field_prefix}.help")
                labels = safe_call(template, "menuLabels", ())
                for index, label in enumerate(labels or ()):
                    inventory.add(str(label), "hou_parm_menu_label", source,
                                  f"{field_prefix}.menuLabels[{index}]")

    shelves = getattr(hou, "shelves", None)
    if shelves is not None:
        for shelf_name, shelf in sorted(shelves.shelves().items()):
            source = f"hou://shelf/{shelf_name}"
            inventory.add(str(safe_call(shelf, "label")), "hou_shelf_label", source, "label")
            inventory.add(str(safe_call(shelf, "shortLabel")), "hou_shelf_label", source, "shortLabel")
        for tool_name, tool in sorted(shelves.tools().items()):
            source = f"hou://shelfTool/{tool_name}"
            inventory.add(str(safe_call(tool, "label")), "hou_shelf_tool", source, "label")
            inventory.add(str(safe_call(tool, "shortLabel")), "hou_shelf_tool", source, "shortLabel")
            inventory.add(str(safe_call(tool, "help")), "hou_shelf_help", source, "help")
    return True


def scan_runtime_captures(paths: Iterable[Path], inventory: Inventory) -> int:
    loaded = 0
    for path in paths:
        try:
            document = json.loads(path.read_text(encoding="utf-8-sig"))
        except (OSError, UnicodeError, ValueError):
            continue
        translations = document.get("translations")
        if not isinstance(translations, dict):
            continue
        source = path.resolve().as_posix()
        inventory.mark_file("runtime_capture")
        for text in translations:
            if isinstance(text, str):
                inventory.add(text, "runtime_hook_miss", source, "translations")
        loaded += 1
    return loaded


def load_translation_keys(paths: Iterable[Path]) -> set[str]:
    keys: set[str] = set()
    for path in paths:
        try:
            document = json.loads(path.read_text(encoding="utf-8-sig"))
        except (OSError, UnicodeError, ValueError):
            continue
        translations = document.get("translations", {})
        if isinstance(translations, dict):
            keys.update(key for key in translations if isinstance(key, str))
    return keys


def serialize_inventory(inventory: Inventory, dictionary_keys: set[str]) -> dict[str, object]:
    candidates = []
    for text, entry in inventory.entries.items():
        candidates.append({
            "text": text,
            "has_ascii_letter": has_ascii_letter(text),
            "likely_identifier": looks_like_identifier(text),
            "already_in_dictionary": text in dictionary_keys,
            "record_count": entry.source_count,
            "kinds": sorted(entry.kinds),
            "sources": sorted(entry.sources),
            "fields": sorted(entry.fields)[:32],
        })
    candidates.sort(key=lambda item: (str(item["text"]).casefold(), str(item["text"])))
    return {
        "$schema": "houdini-ui-inventory-v2",
        "root": str(inventory.hfs),
        "stats": {
            "unique_strings": len(candidates),
            "english_candidates": sum(bool(item["has_ascii_letter"]) for item in candidates),
            "missing_english_candidates": sum(
                bool(item["has_ascii_letter"]) and not bool(item["already_in_dictionary"])
                for item in candidates
            ),
            "records_by_kind": dict(sorted(inventory.records_by_kind.items())),
            "files_by_kind": dict(sorted(inventory.files_by_kind.items())),
        },
        "candidates": candidates,
    }


def atomic_write_text(path: Path, text: str) -> None:
    path.parent.mkdir(parents=True, exist_ok=True)
    temporary: Path | None = None
    try:
        with tempfile.NamedTemporaryFile(
                mode="w", encoding="utf-8", newline="\n", delete=False,
                dir=path.parent, prefix=f".{path.name}.", suffix=".tmp") as stream:
            temporary = Path(stream.name)
            stream.write(text)
        os.replace(temporary, path)
    finally:
        if temporary:
            temporary.unlink(missing_ok=True)


def write_pending(path: Path, document: dict[str, object]) -> None:
    translations = {
        str(item["text"]): ""
        for item in document["candidates"]  # type: ignore[index]
        if item["has_ascii_letter"] and not item["already_in_dictionary"]  # type: ignore[index]
    }
    output = {
        "$schema": "sp-translation-v1",
        "id": "houdini-ui-inventory-missing",
        "language": "zh-CN",
        "description": "统一无损库存中的英文未命中词条；需审核翻译后再合并正式词典",
        "translations": translations,
    }
    atomic_write_text(
        path, json.dumps(output, ensure_ascii=False, indent=2) + "\n")


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--hfs", type=Path, default=default_hfs())
    parser.add_argument("--output", type=Path, default=DEFAULT_OUTPUT)
    parser.add_argument("--pending-output", type=Path, default=DEFAULT_PENDING)
    parser.add_argument(
        "--runtime-capture", type=Path, action="append", default=None,
        help="Runtime capture JSON to merge; may be specified more than once",
    )
    parser.add_argument("--no-hou", action="store_true", help="Skip the hou registry pass")
    parser.add_argument("--source-sample-limit", type=int, default=32)
    parser.add_argument(
        "--include-internal-identifiers", action="store_true",
        help="Include compiled-UI tag 03 internal names (not visible UI text)",
    )
    args = parser.parse_args()

    hfs = args.hfs.resolve()
    if not (hfs / "houdini").is_dir():
        print(f"ERROR: invalid HFS directory: {hfs}", file=sys.stderr)
        return 2

    inventory = Inventory(
        hfs, max(1, args.source_sample_limit), args.include_internal_identifiers)
    started = time.perf_counter()
    scan_disk_resources(hfs, inventory)
    print(f"disk scan seconds: {time.perf_counter() - started:.2f}", flush=True)
    registry_started = time.perf_counter()
    hou_loaded = False if args.no_hou else scan_hou_registry(inventory)
    print(f"hou registry seconds: {time.perf_counter() - registry_started:.2f}", flush=True)
    runtime_paths = args.runtime_capture or [default_runtime_capture(hfs)]
    runtime_files_loaded = scan_runtime_captures(runtime_paths, inventory)
    print(f"runtime captures loaded: {runtime_files_loaded}", flush=True)

    dictionary_paths = [ROOT / "translations" / "dictionary_zh.json"]
    pending_dictionary = (
        ROOT / "translations" / "drafts" / "dictionary_rough_zh.json"
    )
    if pending_dictionary.exists():
        dictionary_paths.append(pending_dictionary)
    dictionary_keys = load_translation_keys(dictionary_paths)
    document = serialize_inventory(inventory, dictionary_keys)
    document["hou_registry_loaded"] = hou_loaded
    document["runtime_capture_files_loaded"] = runtime_files_loaded

    atomic_write_text(
        args.output, json.dumps(document, ensure_ascii=False, indent=2) + "\n")
    write_pending(args.pending_output, document)

    stats = document["stats"]
    print(f"HFS: {hfs}")
    print(f"hou registry loaded: {hou_loaded}")
    print(f"unique strings: {stats['unique_strings']}")
    print(f"English candidates: {stats['english_candidates']}")
    print(f"missing English candidates: {stats['missing_english_candidates']}")
    print(f"inventory: {args.output}")
    print(f"pending: {args.pending_output}")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
