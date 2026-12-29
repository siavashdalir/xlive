import unittest
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
POPUP = (ROOT / "popup_bluetooth.hpp").read_text(encoding="utf-8")
RUNNER = (ROOT / "wm_types.hpp").read_text(encoding="utf-8")


class BluetoothPopupStreamingTests(unittest.TestCase):
    def test_async_runner_exposes_incremental_output_callback(self):
        self.assertIn("std::function<void(const std::string&)> on_chunk", RUNNER)
        self.assertIn("if (tasks[i].on_chunk) tasks[i].on_chunk(chunk)", RUNNER)

    def test_scan_adds_devices_from_live_output(self):
        self.assertIn("scan_stream_buffer_", POPUP)
        self.assertIn('wm().async.run("bluetoothctl --timeout 8 scan on 2>&1"', POPUP)
        self.assertIn("found_devs.push_back", POPUP)
        self.assertIn("Powered · Discovering nearby devices", POPUP)
        self.assertIn("Powered · " + " + std::to_string(connected_count)", POPUP)
        self.assertIn('d.connected ? "Connected" : "Paired · Disconnected"', POPUP)

    def test_scan_completion_refreshes_connection_metadata(self):
        self.assertIn("scanning = false;", POPUP)
        self.assertIn("if (open_) refresh_async();", POPUP)


if __name__ == "__main__":
    unittest.main()
