"""Package layout and allowlist regressions; no host installation is changed."""
import importlib.util
import json
from pathlib import Path
import tempfile
import unittest
import zipfile

ROOT = Path(__file__).resolve().parents[1]
spec = importlib.util.spec_from_file_location("create_dist", ROOT / "tools/create_dist.py")
packaging = importlib.util.module_from_spec(spec)
spec.loader.exec_module(packaging)


class PackageTest(unittest.TestCase):
    def setUp(self):
        self.temporary = tempfile.TemporaryDirectory()
        self.addCleanup(self.temporary.cleanup)
        self.base = Path(self.temporary.name)
        self.package = self.base / "package"
        self.plugin = self.package / "HoudiniChinese"
        self.plugin.mkdir(parents=True)
        (self.package / "HoudiniChinese.json").write_text("{}")
        (self.plugin / "HoudiniChineseHook.dll").write_bytes(b"loader fixture")
        (self.plugin / "bin").mkdir()
        (self.plugin / "bin/HoudiniChineseEngine.dll").write_bytes(b"engine fixture")
        (self.plugin / "engine.json").write_text(json.dumps({
            "engine": "HoudiniChineseEngine.dll", "plugin_version": "1.0.0"}))
        startup = self.plugin / "python3.11libs"
        startup.mkdir()
        for name in packaging.STARTUP_SCRIPTS:
            (startup / name).write_text("# fixture")
        self.source = self.base / "source"
        self.source.mkdir()
        for name in packaging.DICTIONARY_NAMES:
            (self.source / name).write_text('{"translations":{"File":"文件"}}', encoding="utf-8")
        packaging.stage_dictionaries(self.source, self.package)
        packaging.stage_licenses(self.package)

    def publish(self):
        return packaging.create_dist(self.package, self.base / "dist", "22.0.368")

    def test_allowlist_and_runtime_layout(self):
        (self.source / "captured_zh.json").write_text('{"translations":{"Personal Path":"private"}}')
        (self.plugin / "HoudiniChinese.ini").write_text("personal settings")
        packaging.stage_dictionaries(self.source, self.package)
        self.assertEqual(self.publish().name, "HoudiniChinese-v1.0.0-Houdini-22.0.368.zip")
        with zipfile.ZipFile(self.publish()) as archive:
            names = set(archive.namelist())
            self.assertIn("HoudiniChinese/bin/HoudiniChineseEngine.dll", names)
            self.assertEqual(len(names), 15)
            self.assertIn("HoudiniChinese/licenses/Detours.txt", names)
            self.assertIn("HoudiniChinese/licenses/LICENSE.txt", names)
            self.assertNotIn("HoudiniChinese/translations/captured_zh.json", names)
            self.assertNotIn("HoudiniChinese/HoudiniChinese.ini", names)

    def test_wrong_engine_location_rejected(self):
        (self.plugin / "bin/HoudiniChineseEngine.dll").rename(self.plugin / "HoudiniChineseEngine.dll")
        with self.assertRaises(FileNotFoundError):
            self.publish()

    def test_partial_startup_rejected(self):
        (self.plugin / "python3.11libs/uiready.py").unlink()
        with self.assertRaises(FileNotFoundError):
            self.publish()

    def test_missing_dictionary_does_not_replace_last_good_package(self):
        target = self.publish()
        previous = target.read_bytes()
        (self.plugin / "translations" / packaging.DICTIONARY_NAMES[0]).unlink()
        with self.assertRaises(FileNotFoundError):
            self.publish()
        self.assertEqual(previous, target.read_bytes())

    def test_unversioned_engine_is_not_a_release(self):
        (self.plugin / "engine.json").write_text(json.dumps({"engine": "HoudiniChineseEngine.dll"}))
        with self.assertRaises(ValueError):
            self.publish()

    def test_invalid_dictionary_is_rejected_before_staging(self):
        target = self.plugin / "translations" / packaging.DICTIONARY_NAMES[0]
        previous = target.read_bytes()
        for invalid in ('{"translations":{"File":"文件","File":"档案"}}',
                        '{"translations":{"File":7}}',
                        '{"translations":{},"templates":[]}'):
            (self.source / target.name).write_text(invalid, encoding="utf-8")
            with self.assertRaises(ValueError):
                packaging.stage_dictionaries(self.source, self.package)
            self.assertEqual(previous, target.read_bytes())


if __name__ == "__main__":
    unittest.main()
