#!/usr/bin/env python3

import sys
import unittest
from pathlib import Path


ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT / "tools"))
import filter_ui_inventory as filtering


def candidate(text, kinds, count=1, likely_identifier=False):
    return {
        "text": text,
        "has_ascii_letter": True,
        "likely_identifier": likely_identifier,
        "already_in_dictionary": False,
        "record_count": count,
        "kinds": kinds,
        "sources": ["test"],
    }


class ClassificationTests(unittest.TestCase):
    def classify(self, item, translated=None):
        return filtering.classify(item, translated or set(), 10)

    def test_high_frequency_core_ui_is_high_priority(self):
        self.assertEqual(
            self.classify(candidate("Display Normals", ["compiled_ui_text"], 10))[0],
            "ui_high_priority",
        )

    def test_low_frequency_core_ui_is_normal(self):
        self.assertEqual(
            self.classify(candidate("Display Normals", ["hou_parm_label"], 2))[0],
            "ui_normal",
        )

    def test_runtime_and_static_match_is_high_priority(self):
        self.assertEqual(
            self.classify(candidate(
                "Display Normals", ["runtime_hook_miss", "hou_parm_label"]))[0],
            "ui_high_priority",
        )

    def test_runtime_only_node_name_is_preserved_for_manual_review(self):
        self.assertEqual(
            self.classify(candidate("Blue_Key_Light", ["runtime_hook_miss"]))[0],
            "runtime_only_review",
        )

    def test_help_text_is_separate(self):
        self.assertEqual(
            self.classify(candidate("Controls the display mode.", ["hou_parm_help"]))[0],
            "help_text_review",
        )
        self.assertEqual(
            self.classify(candidate("Viewer navigation", ["html_visible"]))[0],
            "help_text_review",
        )

    def test_code_and_paths_are_rejected(self):
        self.assertEqual(
            self.classify(candidate("/obj/geo1", ["runtime_hook_miss"]))[1],
            "path_or_environment_variable",
        )
        self.assertEqual(
            self.classify(candidate("def build_node():", ["python_string"]))[1],
            "untrusted_source_only",
        )

    def test_only_structural_identifiers_are_rejected(self):
        self.assertEqual(
            self.classify(candidate(
                "constraintptattributes", ["compiled_dialog_text"],
                likely_identifier=True))[0],
            "ui_normal",
        )
        self.assertEqual(
            self.classify(candidate(
                "constraint_pt_attributes", ["compiled_dialog_text"],
                likely_identifier=True))[1],
            "likely_identifier",
        )

    def test_letter_placeholder_is_kept_but_corrupt_text_is_rejected(self):
        self.assertEqual(
            self.classify(candidate("%s", ["compiled_ui_text"]))[0],
            "ui_normal",
        )
        self.assertEqual(
            self.classify(candidate("Name\uFFFD", ["runtime_hook_miss"]))[1],
            "invalid_unicode_replacement",
        )

    def test_short_label_and_relative_node_path_are_kept_for_review(self):
        self.assertEqual(
            self.classify(candidate("X:", ["compiled_ui_text"]))[0],
            "ui_normal",
        )
        self.assertEqual(
            self.classify(candidate("obj/geo1", ["runtime_hook_miss"]))[0],
            "runtime_only_review",
        )

    def test_existing_dictionary_key_is_rejected(self):
        self.assertEqual(
            self.classify(candidate("File", ["compiled_ui_text"]), {"File"})[1],
            "already_in_dictionary",
        )


if __name__ == "__main__":
    unittest.main()
