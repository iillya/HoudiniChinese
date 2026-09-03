#!/usr/bin/env python3

import json
from pathlib import Path
import sys
import tempfile
import unittest


ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT / "tools"))
import rough_translate_pending as rough


class FakeTranslator:
    def translate(self, text):
        return f"[{text}]"


class RoughTranslationTests(unittest.TestCase):
    def test_glossary_and_preserved_terms_are_not_sent_to_translator(self):
        self.assertEqual(
            rough.rough_translate("Render Node and API", FakeTranslator()),
            "渲染节点 [and] API",
        )

    def test_atomic_save_creates_parent_and_replaces_file(self):
        with tempfile.TemporaryDirectory() as folder:
            output = Path(folder) / "nested" / "draft.json"
            rough.atomic_save(output, {"translations": {"Save": "保存"}})
            document = json.loads(output.read_text(encoding="utf-8"))
            self.assertEqual(document["translations"]["Save"], "保存")
            self.assertFalse(output.with_suffix(".json.tmp").exists())


if __name__ == "__main__":
    unittest.main()
