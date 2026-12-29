import unittest
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
POPUP = (ROOT / "popup_network.hpp").read_text(encoding="utf-8")


class NetworkPopupProviderTests(unittest.TestCase):
    def test_wired_and_wifi_providers_are_independent(self):
        self.assertIn("enum class WifiType { Unavailable, NetworkManager, Iwd, ConnMan }", POPUP)
        self.assertIn("WifiType wifi_manager", POPUP)
        self.assertIn("const bool has_networkd", POPUP)
        self.assertIn("const bool has_iwd", POPUP)
        self.assertIn("if (has_networkd) nm = NMType::SystemdNetworkd", POPUP)
        self.assertIn("else if (has_iwd) wifi_manager = WifiType::Iwd", POPUP)
        self.assertIn("systemd-networkd may own Ethernet while iwd owns Wi-Fi", POPUP)

    def test_systemd_networkd_uses_networkctl_for_status_and_link_actions(self):
        self.assertIn("networkctl --no-pager --no-legend list", POPUP)
        self.assertIn('case NMType::SystemdNetworkd:', POPUP)
        self.assertIn('std::string("networkctl ") + (w.connected ? "down " : "up ")', POPUP)
        self.assertIn('"systemd-networkd: " + operational + " / " + setup', POPUP)

    def test_wicked_and_ifupdown_use_ifup_and_ifdown(self):
        self.assertIn("const bool has_wicked", POPUP)
        self.assertIn("const bool has_ifupdown", POPUP)
        self.assertIn("case NMType::Wicked:", POPUP)
        self.assertIn('command -v wicked >/dev/null 2>&1', POPUP)
        self.assertIn('std::string("wicked ") + (w.connected ? "ifdown " : "ifup ")', POPUP)
        self.assertIn("case NMType::Ifupdown:", POPUP)
        self.assertIn('std::string(w.connected ? "ifdown " : "ifup ")', POPUP)

    def test_connman_services_can_be_scanned_connected_and_disconnected(self):
        for marker in (
            "connmanctl scan wifi",
            "connmanctl services",
            "connmanctl connect ",
            "connmanctl disconnect ",
            "parse_connman_service_line",
        ):
            with self.subTest(marker=marker):
                self.assertIn(marker, POPUP)
        self.assertIn("ConnMan network requires an interactive ConnMan agent", POPUP)

    def test_iwd_scanning_is_independent_of_wired_provider(self):
        self.assertIn("iwctl station", POPUP)
        self.assertIn("parse_iwd_network_line", POPUP)
        self.assertIn("wifi_manager == WifiType::Iwd", POPUP)
        self.assertIn("Password-protected iwd connections are not supported", POPUP)

    def test_provider_label_does_not_overlap_scan_button(self):
        self.assertIn('c.text(14, 17, "Network"', POPUP)
        self.assertIn("nm_label.substr(0, 34)", POPUP)

    def test_live_status_is_streamed(self):
        self.assertIn("refresh_stream_buffer_", POPUP)
        self.assertIn("parse_refresh(refresh_stream_buffer_)", POPUP)
        self.assertIn("connection_state", POPUP)
        self.assertIn("Refreshing connection status...", POPUP)
        self.assertIn("nmcli device wifi rescan", POPUP)
        self.assertIn("for pass in 1 2 3 4 5 6 7 8", POPUP)

    def test_no_stale_single_iwd_network_manager_enum_remains(self):
        self.assertNotIn("NMType::Iwd", POPUP)


if __name__ == "__main__":
    unittest.main()
