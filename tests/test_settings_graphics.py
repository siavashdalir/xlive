import unittest
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
DRIVERS = (ROOT / "settings_drivers.hpp").read_text(encoding="utf-8")


class SettingsGraphicsProbeTests(unittest.TestCase):
    def test_rescan_invalidates_every_prior_async_probe_result(self):
        self.assertIn("++graphics_probe_generation;", DRIVERS)
        self.assertEqual(DRIVERS.count("[this, generation](const std::string& out)"), 5)
        self.assertEqual(DRIVERS.count("if (generation != graphics_probe_generation) return;"), 5)


if __name__ == "__main__":
    unittest.main()
