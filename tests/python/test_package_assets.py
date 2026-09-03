import json
import pathlib
import sys
import tempfile
import unittest
import xml.etree.ElementTree as ET


ROOT = pathlib.Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT / "tools"))
import generate_package_json as package_generator


class PackageAssetTests(unittest.TestCase):
    def test_package_preloads_only_the_display_hook(self):
        package = json.loads(
            (ROOT / "package" / "HoudiniChinese.json").read_text(
                encoding="utf-8"
            )
        )
        self.assertEqual(package.get("enable"), "houdini_version == '22.0'")
        self.assertIs(package.get("load_package_once"), True)
        self.assertEqual(
            package.get("hpath"), "$HOUDINI_PACKAGE_PATH/HoudiniChinese"
        )
        self.assertEqual(
            package.get("preload_libraries"),
            [
                "$HOUDINI_PACKAGE_PATH/HoudiniChinese/"
                "HoudiniChineseHook.dll"
            ],
        )

    def test_package_template_is_release_scoped(self):
        template = (ROOT / "package" / "HoudiniChinese.template.json").read_text(
            encoding="utf-8"
        )
        self.assertEqual(template.count("@HOUDINI_VERSION@"), 1)
        self.assertIn("houdini_version == '@HOUDINI_VERSION@'", template)
        generated = json.loads(template.replace("@HOUDINI_VERSION@", "21.0"))
        self.assertEqual(generated["enable"], "houdini_version == '21.0'")

    def test_package_generator_writes_complete_scoped_manifest(self):
        with tempfile.TemporaryDirectory() as folder:
            output = pathlib.Path(folder) / "nested" / "HoudiniChinese.json"
            package_generator.generate(
                ROOT / "package" / "HoudiniChinese.template.json",
                output,
                "20.5",
            )
            generated = json.loads(output.read_text(encoding="utf-8"))
            self.assertEqual(generated["enable"], "houdini_version == '20.5'")
            self.assertFalse(output.with_suffix(".json.tmp").exists())

    def test_legacy_split_config_files_are_not_packaged(self):
        plugin = ROOT / "package" / "HoudiniChinese"
        self.assertFalse((plugin / "hotkeys.json").exists())
        self.assertFalse((plugin / "capture.enabled").exists())

    def test_menu_contains_the_two_expected_sentinels_in_order(self):
        root = ET.parse(
            ROOT / "package" / "HoudiniChinese" / "MainMenuCommon.xml"
        ).getroot()
        menus = root.findall("./menuBar/subMenu")
        self.assertEqual(
            [menu.attrib.get("id") for menu in menus],
            ["houdini_chinese_language_action", "houdini_chinese_author_action"],
        )
        self.assertEqual(
            [menu.findtext("label") for menu in menus],
            ["HoudiniChineseLanguageMenu", "HoudiniChineseAuthorLink"],
        )
        self.assertEqual(
            menus[1].findtext("insertAfter"),
            "houdini_chinese_language_action",
        )


if __name__ == "__main__":
    unittest.main()
