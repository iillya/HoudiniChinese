#!/usr/bin/env python3

import tempfile
import unittest
from pathlib import Path
import json
import sys

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT / "tools"))
import extract_houdini_inventory as extractor


class CompiledUiDecoderTests(unittest.TestCase):
    def test_reads_display_and_identifier_records(self):
        display = b"Display point trails"
        identifier = b"pointtrails.gad"
        payload = (
            b"\x7e\x00"
            + b"\x01\x02" + len(display).to_bytes(2, "big") + display
            + b"\x00\xff"
            + b"\x01\x03" + len(identifier).to_bytes(2, "big") + identifier
        )
        records = list(extractor.iter_houdini_tlv_strings(payload))
        self.assertEqual(
            [(record[0], record[1]) for record in records],
            [(2, "Display point trails"), (3, "pointtrails.gad")],
        )

    def test_invalid_length_does_not_hide_later_valid_record(self):
        text = b"Valid label"
        payload = b"\x01\x02\xff\xffbad" + b"\x01\x02" + len(text).to_bytes(2, "big") + text
        records = list(extractor.iter_houdini_tlv_strings(payload))
        self.assertEqual([record[1] for record in records], ["Valid label"])


class InventoryTests(unittest.TestCase):
    def test_exact_whitespace_is_preserved_inside_text(self):
        with tempfile.TemporaryDirectory() as folder:
            inventory = extractor.Inventory(Path(folder))
            inventory.add("  First\n  Second  ", "test", "source")
            self.assertIn("First\n  Second", inventory.entries)

    def test_serialization_keeps_identifiers_but_marks_them(self):
        with tempfile.TemporaryDirectory() as folder:
            inventory = extractor.Inventory(Path(folder))
            inventory.add("displaypointtrails", "test", "source")
            document = extractor.serialize_inventory(inventory, set())
            item = document["candidates"][0]
            self.assertTrue(item["likely_identifier"])
            self.assertTrue(item["has_ascii_letter"])

    def test_common_escape_decoder_preserves_regex_escapes(self):
        self.assertEqual(
            extractor.decode_common_escapes(r"Line 1\nLine 2\d+"),
            "Line 1\nLine 2\\d+",
        )

    def test_linear_quoted_string_scanner_handles_escapes(self):
        self.assertEqual(
            list(extractor.iter_quoted_strings(r'''x "a\"b" y 'c\\d' ''')),
            [(2, r'a\"b'), (11, r'c\\d')],
        )

    def test_runtime_capture_merges_exact_keys(self):
        with tempfile.TemporaryDirectory() as folder:
            root = Path(folder)
            capture = root / "capture.json"
            capture.write_text(json.dumps({
                "translations": {"Runtime Label": "", "case": "", "Case": ""}
            }), encoding="utf-8")
            inventory = extractor.Inventory(root)
            self.assertEqual(extractor.scan_runtime_captures([capture], inventory), 1)
            self.assertEqual(set(inventory.entries), {"Runtime Label", "case", "Case"})

    def test_atomic_text_write_replaces_complete_file(self):
        with tempfile.TemporaryDirectory() as folder:
            output = Path(folder) / "nested" / "inventory.json"
            extractor.atomic_write_text(output, "first\n")
            extractor.atomic_write_text(output, "second\n")
            self.assertEqual(output.read_text(encoding="utf-8"), "second\n")
            self.assertFalse(output.with_suffix(".json.tmp").exists())

    def test_runtime_capture_path_follows_target_houdini_release(self):
        capture = extractor.default_runtime_capture(
            Path(r"C:\Program Files\Side Effects Software\Houdini 21.0.999"))
        self.assertIn("houdini21.0", capture.parts)


if __name__ == "__main__":
    unittest.main()
