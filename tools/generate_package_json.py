#!/usr/bin/env python3
"""Generate the version-neutral package; the loader selects capabilities."""

from __future__ import annotations

import argparse
import json
import os
import tempfile
from pathlib import Path


def generate(template: Path, output: Path) -> None:
    source = template.read_text(encoding="utf-8")
    document = json.loads(source)
    if not isinstance(document, dict) or document.get("enable") is not True:
        raise ValueError("package manifest must enable capability-based loading")
    rendered = json.dumps(document, ensure_ascii=False, indent=2) + "\n"
    output.parent.mkdir(parents=True, exist_ok=True)
    temporary: Path | None = None
    try:
        with tempfile.NamedTemporaryFile(
                mode="w", encoding="utf-8", newline="\n", delete=False,
                dir=output.parent, prefix=f".{output.name}.", suffix=".tmp") as stream:
            temporary = Path(stream.name)
            stream.write(rendered)
        os.replace(temporary, output)
    finally:
        if temporary:
            temporary.unlink(missing_ok=True)


def main() -> int:
    parser = argparse.ArgumentParser()
    parser.add_argument("template", type=Path)
    parser.add_argument("output", type=Path)
    args = parser.parse_args()
    generate(args.template, args.output)
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
