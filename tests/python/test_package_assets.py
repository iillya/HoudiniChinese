import json
import pathlib
import unittest
import xml.etree.ElementTree as ET


ROOT = pathlib.Path(__file__).resolve().parents[2]


class PackageAssetTests(unittest.TestCase):
    def test_package_preloads_only_the_display_hook(self):
        package = json.loads(
            (ROOT / "package" / "HoudiniChinese.json").read_text(
                encoding="utf-8"
            )
        )
        self.assertIs(package.get("enable"), True)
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
