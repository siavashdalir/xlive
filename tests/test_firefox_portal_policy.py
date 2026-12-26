import importlib.util
import json
import tempfile
import unittest
from pathlib import Path

SCRIPT = Path(__file__).resolve().parents[1] / "scripts" / "configure-firefox-portal.py"
SPEC = importlib.util.spec_from_file_location("configure_firefox_portal", SCRIPT)
MODULE = importlib.util.module_from_spec(SPEC)
assert SPEC and SPEC.loader
SPEC.loader.exec_module(MODULE)


class FirefoxPortalPolicyTests(unittest.TestCase):
    def setUp(self):
        self.temp = tempfile.TemporaryDirectory()
        self.path = Path(self.temp.name) / "policies" / "policies.json"

    def tearDown(self):
        self.temp.cleanup()

    def read(self):
        return json.loads(self.path.read_text(encoding="utf-8"))

    def test_creates_policy_file_and_sets_default_preference(self):
        self.assertEqual(MODULE.configure(self.path), 0)
        policy = self.read()
        self.assertEqual(
            policy["policies"]["Preferences"][MODULE.PREFERENCE],
            {"Value": 1, "Status": "default", "Type": "number"},
        )
        self.assertTrue(MODULE.is_configured(self.path))

    def test_merges_and_backs_up_existing_policies(self):
        self.path.parent.mkdir(parents=True)
        original = {
            "policies": {
                "DisableAppUpdate": True,
                "Preferences": {"browser.tabs.warnOnClose": {"Value": False, "Status": "default"}},
            }
        }
        self.path.write_text(json.dumps(original), encoding="utf-8")
        self.assertEqual(MODULE.configure(self.path), 0)
        updated = self.read()["policies"]
        self.assertTrue(updated["DisableAppUpdate"])
        self.assertIn("browser.tabs.warnOnClose", updated["Preferences"])
        self.assertIn(MODULE.PREFERENCE, updated["Preferences"])
        backup = self.path.with_name(self.path.name + ".before-xlight")
        self.assertTrue(backup.exists())
        self.assertEqual(json.loads(backup.read_text(encoding="utf-8")), original)

    def test_is_idempotent(self):
        self.assertEqual(MODULE.configure(self.path), 0)
        before = self.path.read_bytes()
        self.assertEqual(MODULE.configure(self.path), 0)
        self.assertEqual(self.path.read_bytes(), before)
        self.assertFalse(self.path.with_name(self.path.name + ".before-xlight").exists())

    def test_preserves_an_existing_conflicting_preference(self):
        self.path.parent.mkdir(parents=True)
        original = {
            "policies": {
                "Preferences": {
                    MODULE.PREFERENCE: {"Value": 0, "Status": "locked", "Type": "number"}
                }
            }
        }
        self.path.write_text(json.dumps(original), encoding="utf-8")
        self.assertEqual(MODULE.configure(self.path), 2)
        self.assertEqual(self.read(), original)

    def test_refuses_to_overwrite_invalid_json(self):
        self.path.parent.mkdir(parents=True)
        self.path.write_text("{not valid json", encoding="utf-8")
        original = self.path.read_bytes()
        self.assertEqual(MODULE.configure(self.path), 2)
        self.assertEqual(self.path.read_bytes(), original)


if __name__ == "__main__":
    unittest.main()
