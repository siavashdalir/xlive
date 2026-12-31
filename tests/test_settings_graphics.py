import unittest
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
DRIVERS = (ROOT / "settings_drivers.hpp").read_text(encoding="utf-8")
PROBE_SCRIPT = (ROOT / "scripts/graphics_probe_check.sh").read_text(encoding="utf-8")


class SettingsGraphicsProbeTests(unittest.TestCase):
    def test_rescan_invalidates_every_prior_async_probe_result(self):
        self.assertIn("++graphics_probe_generation;", DRIVERS)
        self.assertEqual(DRIVERS.count("[this, generation](const std::string& out)"), 5)
        self.assertEqual(DRIVERS.count("if (generation != graphics_probe_generation) return;"), 5)

    def test_graphics_status_scopes_picom_to_current_user_and_display(self):
        self.assertIn('pgrep -u "$uid" -x picom', PROBE_SCRIPT)
        self.assertIn("grep -Fxq", PROBE_SCRIPT)
        self.assertIn("DISPLAY=", PROBE_SCRIPT)
        self.assertNotIn("pgrep -x picom", PROBE_SCRIPT)


if __name__ == "__main__":
    unittest.main()
