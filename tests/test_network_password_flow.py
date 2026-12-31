import unittest
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
POPUP = (ROOT / "popup_network.hpp").read_text(encoding="utf-8")
NETWORK = (ROOT / "network_manager.hpp").read_text(encoding="utf-8")
TASKBAR = (ROOT / "taskbar.hpp").read_text(encoding="utf-8")
WM = (ROOT / "xlight.cpp").read_text(encoding="utf-8")


class NetworkPasswordFlowTests(unittest.TestCase):
    def test_taskbar_popup_uses_the_networkmanager_secret_agent_provider(self):
        self.assertIn("NetworkManagerProvider network_manager_", POPUP)
        self.assertIn("network_manager_.initialize(", POPUP)
        self.assertIn("show_secret_prompt(request, std::move(completion))", POPUP)
        self.assertIn("pending_secret_completion_", POPUP)
        self.assertIn("completion(true, std::move(secret))", POPUP)
        self.assertIn("completion(false, {})", POPUP)

    def test_password_is_not_added_to_nmcli_or_iwctl_arguments(self):
        self.assertIn('network_manager_.connect_wifi(\n                ssid, ""', POPUP)
        self.assertNotIn('cmd += " password "', POPUP)
        self.assertNotIn("iwctl --passphrase", POPUP)

    def test_networkmanager_secret_agent_handles_wifi_secret_requests(self):
        self.assertIn('"GetSecrets"', NETWORK)
        self.assertIn("AllowInteraction", NETWORK)
        self.assertIn('setting != "802-11-wireless-security"', NETWORK)
        self.assertIn("send_secret_reply(pending->call, setting, secret_name, stored)", NETWORK)

    def test_secret_agent_and_process_fds_are_polled_by_the_x11_loop(self):
        self.assertIn("void append_pollfds(std::vector<pollfd>& pfds) const", POPUP)
        self.assertIn("void handle_poll()", POPUP)
        self.assertIn("void append_pollfds(std::vector<pollfd>& pfds) const", TASKBAR)
        self.assertIn("taskbar.append_pollfds(pfds)", WM)
        self.assertIn("taskbar.handle_async_poll()", WM)
        self.assertIn("taskbar.async_timeout_ms()", WM)

    def test_secured_iwd_is_reported_instead_of_exposing_its_passphrase(self):
        self.assertIn("Password-protected iwd connections are not supported", POPUP)
        self.assertNotIn("iwctl --passphrase", POPUP)


if __name__ == "__main__":
    unittest.main()
