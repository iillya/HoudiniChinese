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
manifest_spec = importlib.util.spec_from_file_location("generate_package_json", ROOT / "tools/generate_package_json.py")
manifest_generator = importlib.util.module_from_spec(manifest_spec)
manifest_spec.loader.exec_module(manifest_generator)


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

    def test_adaptive_package_is_version_neutral_and_python_portable(self):
        metadata = {"engine": "HoudiniChineseEngine.dll", "plugin_version": "1.0.1",
                    "compatibility_policy": "adaptive-symbols-v2"}
        (self.plugin / "engine.json").write_text(json.dumps(metadata))
        second = self.plugin / "python3.13libs"
        second.mkdir()
        for name in packaging.STARTUP_SCRIPTS:
            (second / name).write_text("# same process-local entry")
        target = self.publish()
        self.assertEqual(target.name, "HoudiniChinese-v1.0.1-Qt6-x64.zip")
        with zipfile.ZipFile(target) as archive:
            self.assertEqual(len(archive.namelist()), 18)
            self.assertIn("HoudiniChinese/python3.11libs/uiready.py", archive.namelist())
            self.assertIn("HoudiniChinese/python3.13libs/uiready.py", archive.namelist())

    def test_generated_manifest_has_no_houdini_version_gate(self):
        target = self.base / "generated.json"
        manifest_generator.generate(ROOT / "source/package/HoudiniChinese.template.json", target)
        manifest = json.loads(target.read_text(encoding="utf-8"))
        self.assertIs(manifest["enable"], True)
        self.assertTrue(manifest["preload_libraries"])
        valid_output = target.read_bytes()
        template = self.base / "invalid.json"
        for document in ({"enable": False}, {"enable": "houdini_version == '22.0'"}, []):
            template.write_text(json.dumps(document), encoding="utf-8")
            with self.assertRaises(ValueError):
                manifest_generator.generate(template, target)
            self.assertEqual(target.read_bytes(), valid_output)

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

    def test_successful_release_removes_only_previous_release_archives(self):
        previous = self.publish()
        destination = previous.parent
        legacy = destination / "HoudiniChinese-Houdini-22.0.368.zip"
        legacy.write_bytes(b"legacy release")
        retained = ("update-link.txt", "other-plugin.zip", "HoudiniChinese-custom.zip",
                    "HoudiniChinese-v1.0.0-Qt6-x64-probe.zip")
        for name in retained:
            (destination / name).write_bytes(b"keep")
        nested = destination / "archive"
        nested.mkdir()
        (nested / previous.name).write_bytes(b"keep nested")
        (self.plugin / "engine.json").write_text(json.dumps({
            "engine": "HoudiniChineseEngine.dll", "plugin_version": "1.0.1",
            "compatibility_policy": "adaptive-symbols-v2"}))
        current = self.publish()
        self.assertFalse(previous.exists())
        self.assertFalse(legacy.exists())
        with zipfile.ZipFile(current) as archive:
            self.assertIsNone(archive.testzip())
        for name in retained:
            self.assertEqual((destination / name).read_bytes(), b"keep")
        self.assertEqual((nested / previous.name).read_bytes(), b"keep nested")

    def test_failed_release_preserves_all_previous_archives(self):
        previous = self.publish()
        original = previous.read_bytes()
        legacy = previous.parent / "HoudiniChinese-Houdini-22.0.368.zip"
        legacy.write_bytes(b"legacy release")
        (self.plugin / "engine.json").write_text(json.dumps({
            "engine": "HoudiniChineseEngine.dll", "plugin_version": "1.0.1",
            "compatibility_policy": "adaptive-symbols-v2"}))
        (self.plugin / "bin/HoudiniChineseEngine.dll").unlink()
        with self.assertRaises(FileNotFoundError):
            self.publish()
        self.assertEqual(previous.read_bytes(), original)
        self.assertEqual(legacy.read_bytes(), b"legacy release")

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
