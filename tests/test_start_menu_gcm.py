import unittest
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
START_MENU = (ROOT / "start_menu.hpp").read_text(encoding="utf-8")


class StartMenuGraphicsTests(unittest.TestCase):
    def test_reopened_menu_ignores_stale_gpu_probe_results(self):
        self.assertIn("const auto probe_generation = ++gpu_probe_generation;", START_MENU)
        self.assertIn("[this, alive, probe_generation]", START_MENU)
        self.assertIn("probe_generation != gpu_probe_generation", START_MENU)

    def test_saved_switcheroo_preference_waits_for_async_probe(self):
        self.assertIn("pref.method == xlight::graphics::OffloadMethod::SwitcherooControl", START_MENU)
        self.assertIn("switcheroo_status.state == xlight::graphics::CapabilityState::Unknown", START_MENU)
        self.assertIn("!switcheroo_status.service_queried && !switcheroo_status.query_failed", START_MENU)
        self.assertIn("GPU availability is still being checked", START_MENU)


if __name__ == "__main__":
    unittest.main()
