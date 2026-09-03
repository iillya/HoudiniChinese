#!/usr/bin/env python3
"""Split the complete Houdini string inventory into auditable review queues."""

from __future__ import annotations

import argparse
from collections import Counter
import csv
import json
import os
from pathlib import Path
import re
import tempfile
from typing import Iterable


ROOT = Path(__file__).resolve().parents[1]
DEFAULT_INPUT = (
    ROOT / "translations" / "inventory" / "houdini_ui_inventory_v2.json"
)
DEFAULT_OUTPUT = ROOT / "translations" / "review"

RUNTIME_KIND = "runtime_hook_miss"
CORE_UI_KINDS = {
    "compiled_ui_text",
    "compiled_dialog_text",
    "hou_node_description",
    "hou_parm_label",
    "hou_parm_menu_label",
    "hou_shelf_label",
    "hou_shelf_tool",
    "xml_display_attribute",
}
HELP_KINDS = {
    "hou_parm_help",
    "hou_shelf_help",
    "html_visible",
    "xml_text",
}

URL_RE = re.compile(r"(?:https?|ftp)://|\bwww\.", re.IGNORECASE)
PATH_RE = re.compile(
    r"(?:^[A-Za-z]:[\\/]|(?:^|\s)(?:\.\.?|~)[\\/]"
    r"|(?:^|\s)/(?:obj|stage|out|mat|shop|ch|img|tasks)(?:/|\s|$)"
    r"|\$[A-Z][A-Z0-9_]*(?:[\\/]|$)|%[A-Z][A-Z0-9_]*%)"
)
MARKUP_RE = re.compile(r"<[/!?]?[A-Za-z][^>]*>")
CODE_RE = re.compile(
    r"(?:!!?ch\s*\(|\b(?:def|class|import|from|return|constexpr|typedef)\s+"
    r"|\b(?:function|var|let|const)\s+[A-Za-z_$]"
    r"|(?:^|\s)(?:SELECT|INSERT|UPDATE|DELETE)\s+"
    r"|\w+\s*\([^)]*\)\s*(?:\{|;|->)|```|^#!)",
    re.IGNORECASE,
)
INTERNAL_IDENTIFIER_RE = re.compile(
    r"^(?:[A-Z][A-Z0-9_]{3,}|[A-Za-z_][A-Za-z0-9_]*(?:::[A-Za-z0-9_]+)+)$"
)


def load_translation_keys(paths: Iterable[Path]) -> set[str]:
    keys: set[str] = set()
    for path in paths:
        if not path.exists():
            continue
        try:
            document = json.loads(path.read_text(encoding="utf-8-sig"))
        except (OSError, UnicodeError, ValueError) as error:
            raise RuntimeError(f"cannot read dictionary: {path}") from error
        translations = document.get("translations")
        if not isinstance(translations, dict):
            raise RuntimeError(f"dictionary has no translations object: {path}")
        keys.update(key for key in translations if isinstance(key, str))
    return keys


def current_dictionary_paths() -> list[Path]:
    paths = [ROOT / "translations" / "dictionary_zh.json"]
    drafts = ROOT / "translations" / "drafts"
    if drafts.exists():
        paths.extend(sorted(drafts.glob("*.json")))
    return paths


def text_rejection_reason(text: str, item: dict[str, object],
                          maximum_length: int) -> str | None:
    if len(text) < 2:
        return "too_short"
    if len(text) > maximum_length:
        return "too_long"
    if "\n" in text or "\r" in text:
        return "multiline"
    if "\uFFFD" in text:
        return "invalid_unicode_replacement"
    if not any(character.isalpha() for character in text):
        return "no_letters"
    if URL_RE.search(text):
        return "url"
    if PATH_RE.search(text):
        return "path_or_environment_variable"
    if MARKUP_RE.search(text):
        return "markup"
    if CODE_RE.search(text) or text.count(";") >= 2:
        return "code_or_expression"
    if INTERNAL_IDENTIFIER_RE.fullmatch(text):
        return "internal_identifier"
    if bool(item.get("likely_identifier")) and any(
            marker in text for marker in ("_", ".", ":", "/", "\\")):
        return "likely_identifier"
    return None


def classify(item: dict[str, object], translated_keys: set[str],
             high_frequency: int) -> tuple[str, str | None]:
    text = item.get("text")
    if not isinstance(text, str):
        return "rejected", "invalid_text"
    if text in translated_keys or bool(item.get("already_in_dictionary")):
        return "rejected", "already_in_dictionary"
    if not bool(item.get("has_ascii_letter")):
        return "rejected", "not_english_candidate"

    kinds = {str(kind) for kind in item.get("kinds", [])}
    is_runtime = RUNTIME_KIND in kinds
    is_core_ui = bool(kinds & CORE_UI_KINDS)
    is_help = bool(kinds & HELP_KINDS)

    if is_core_ui or is_runtime:
        reason = text_rejection_reason(text, item, 160)
        if reason:
            return "rejected", reason
        if is_core_ui:
            occurrences = int(item.get("record_count", 0))
            if is_runtime or occurrences >= high_frequency:
                return "ui_high_priority", None
            return "ui_normal", None
        # Runtime-only strings include project-specific node names and values.
        # Preserve them for review, but never promote them automatically.
        return "runtime_only_review", None

    if is_help:
        reason = text_rejection_reason(text, item, 600)
        if reason:
            return "rejected", reason
        return "help_text_review", None

    return "rejected", "untrusted_source_only"


def sort_key(item: dict[str, object]) -> tuple[str, str]:
    text = str(item["text"])
    return text.casefold(), text


def atomic_write(path: Path, text: str) -> None:
    path.parent.mkdir(parents=True, exist_ok=True)
    temporary: Path | None = None
    try:
        with tempfile.NamedTemporaryFile(
                mode="w", encoding="utf-8", newline="", delete=False,
                dir=path.parent, prefix=f".{path.name}.", suffix=".tmp") as stream:
            temporary = Path(stream.name)
            stream.write(text)
        os.replace(temporary, path)
    finally:
        if temporary:
            temporary.unlink(missing_ok=True)


def write_translation_file(path: Path, identifier: str, description: str,
                           items: list[dict[str, object]]) -> None:
    document = {
        "$schema": "sp-translation-v1",
        "id": identifier,
        "language": "zh-CN",
        "description": description,
        "translations": {str(item["text"]): "" for item in items},
    }
    atomic_write(
        path, json.dumps(document, ensure_ascii=False, indent=2) + "\n")


def write_review_index(path: Path,
                       buckets: dict[str, list[dict[str, object]]]) -> None:
    path.parent.mkdir(parents=True, exist_ok=True)
    temporary: Path | None = None
    try:
        with tempfile.NamedTemporaryFile(
                mode="w", encoding="utf-8", newline="", delete=False,
                dir=path.parent, prefix=f".{path.name}.", suffix=".tmp") as stream:
            temporary = Path(stream.name)
            writer = csv.writer(stream, delimiter="\t")
            writer.writerow(("bucket", "record_count", "text", "kinds", "sources"))
            for bucket, items in buckets.items():
                for item in items:
                    writer.writerow((
                        bucket,
                        int(item.get("record_count", 0)),
                        str(item["text"]),
                        "|".join(str(value) for value in item.get("kinds", [])),
                        "|".join(str(value) for value in item.get("sources", [])),
                    ))
        os.replace(temporary, path)
    finally:
        if temporary:
            temporary.unlink(missing_ok=True)


def filter_inventory(document: dict[str, object], translated_keys: set[str],
                     high_frequency: int
                     ) -> tuple[dict[str, list[dict[str, object]]], Counter[str]]:
    buckets: dict[str, list[dict[str, object]]] = {
        "ui_high_priority": [],
        "ui_normal": [],
        "runtime_only_review": [],
        "help_text_review": [],
    }
    rejected: Counter[str] = Counter()
    for candidate in document.get("candidates", []):
        if not isinstance(candidate, dict):
            rejected["invalid_candidate"] += 1
            continue
        bucket, reason = classify(candidate, translated_keys, high_frequency)
        if bucket == "rejected":
            rejected[reason or "unknown"] += 1
            continue
        buckets[bucket].append(candidate)
    for items in buckets.values():
        items.sort(key=sort_key)
    return buckets, rejected


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--input", type=Path, default=DEFAULT_INPUT)
    parser.add_argument("--output-dir", type=Path, default=DEFAULT_OUTPUT)
    parser.add_argument("--high-frequency", type=int, default=10)
    args = parser.parse_args()
    if args.high_frequency < 1:
        parser.error("--high-frequency must be at least 1")

    document = json.loads(args.input.read_text(encoding="utf-8-sig"))
    translated_keys = load_translation_keys(current_dictionary_paths())
    buckets, rejected = filter_inventory(
        document, translated_keys, args.high_frequency)

    outputs = {
        "ui_high_priority": (
            "ui_high_priority_zh.review.json",
            "houdini-ui-high-priority-review",
            "运行时命中或高频可信来源的 Houdini UI 待审词条",
        ),
        "ui_normal": (
            "ui_normal_zh.review.json",
            "houdini-ui-normal-review",
            "可信静态来源的普通 Houdini UI 待审词条",
        ),
        "runtime_only_review": (
            "runtime_only_zh.review.json",
            "houdini-runtime-only-review",
            "仅在运行时捕获，可能包含节点实例名或用户数据，必须人工确认",
        ),
        "help_text_review": (
            "help_text_zh.review.json",
            "houdini-help-text-review",
            "Houdini 帮助、提示与说明文本待审词条",
        ),
    }
    for bucket, (filename, identifier, description) in outputs.items():
        write_translation_file(
            args.output_dir / filename, identifier, description,
            buckets[bucket])

    all_items = [
        item
        for bucket in (
            "ui_high_priority",
            "ui_normal",
            "runtime_only_review",
            "help_text_review",
        )
        for item in buckets[bucket]
    ]
    write_translation_file(
        args.output_dir / "houdini_ui_all_zh.review.json",
        "houdini-ui-all-review",
        "Houdini 完整 UI 候选审核词典；按优先级、普通 UI、运行时、帮助文本排序",
        all_items,
    )
    write_review_index(args.output_dir / "ui_review_index.tsv", buckets)

    report = {
        "$schema": "houdini-ui-filter-report-v1",
        "source": str(args.input.resolve()),
        "high_frequency": args.high_frequency,
        "current_dictionary_keys": len(translated_keys),
        "selected": {name: len(items) for name, items in buckets.items()},
        "selected_total": len(all_items),
        "rejected": dict(sorted(rejected.items())),
    }
    atomic_write(
        args.output_dir / "filter_report.json",
        json.dumps(report, ensure_ascii=False, indent=2) + "\n")

    for name, items in buckets.items():
        print(f"{name}: {len(items)}")
    print(f"rejected: {sum(rejected.values())}")
    print(f"output: {args.output_dir.resolve()}")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
