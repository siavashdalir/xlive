import re
import subprocess
import unittest
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
MAKEFILE = (ROOT / "Makefile").read_text(encoding="utf-8")
POPUP = (ROOT / "popup_network.hpp").read_text(encoding="utf-8")


def networking_target():
    declaration = re.search(r"(?m)^ensure-networking:[^\\n]*\\n", MAKEFILE)
    if declaration is None:
        raise ValueError("Makefile target not found: ensure-networking")
    body_start = declaration.end()
    following = re.search(r"(?m)^[A-Za-z0-9_.-]+:", MAKEFILE[body_start:])
    end = body_start + following.start() if following else len(MAKEFILE)
    return MAKEFILE[body_start:end]


class NetworkingBootstrapTests(unittest.TestCase):
    def test_preserves_existing_supported_network_managers(self):
        target = networking_target()
        for marker in (
            "command -v nmcli",
            "command -v iwctl",
            "command -v connmanctl",
            "wickedd",
            "systemd-networkd.service",
            "ifquery --list",
        ):
            with self.subTest(marker=marker):
                self.assertIn(marker, target)
        self.assertIn('nm_label = "Wicked"', POPUP)
        self.assertIn('nm_label = "ifupdown"', POPUP)

    def test_installs_networkmanager_only_when_no_provider_is_found(self):
        target = networking_target()
        self.assertIn('[ "$$manager" != "none" ] || need_install=1', target)
        self.assertIn('if [ "$$manager" = "none" ]; then manager=NetworkManager', target)
        self.assertIn("network-manager iproute2 wpasupplicant", target)
        self.assertIn("networkmanager iproute2 wpa_supplicant", target)
        self.assertIn("NetworkManager NetworkManager-wifi iproute wpa_supplicant", target)
        self.assertIn("NetworkManager iproute2 wpa_supplicant", target)
        self.assertIn("networkmanager networkmanager-cli networkmanager-wifi networkmanager-openrc", target)

    def test_installed_inactive_wifi_manager_is_not_mistaken_for_no_provider(self):
        target = networking_target()
        self.assertIn('if [ "$$wifi_provider" = "none" ]; then', target)
        self.assertIn('NetworkManager) wifi_provider=NetworkManager; wifi_active=$$active ;;', target)
        self.assertIn('ConnMan) wifi_provider=ConnMan; wifi_active=$$active ;;', target)
        self.assertIn('elif pgrep -x wpa_supplicant >/dev/null 2>&1; then wifi_provider=wpa_supplicant; wifi_active=1;', target)
        self.assertLess(target.index('elif pgrep -x wpa_supplicant'), target.index('elif command -v iwctl >/dev/null 2>&1; then wifi_provider=iwd; wifi_active=0;'))

    def test_installs_iwd_when_wifi_hardware_has_no_wifi_provider(self):
        target = networking_target()
        for marker in (
            "/sys/class/net/*",
            "wifi_hw=0",
            '[ -d "$$d/wireless" ]',
            "wifi_provider=none",
            "need_iwd=0",
            '[ "$$need_iwd" -eq 0 ] || need_install=1',
            "$packages iwd",
            "systemctl enable iwd.service",
            "systemctl start iwd.service",
        ):
            with self.subTest(marker=marker):
                self.assertIn(marker, target)

    def test_ensures_iproute_utility_even_when_another_manager_exists(self):
        target = networking_target()
        self.assertIn('command -v ip >/dev/null 2>&1 || need_install=1', target)
        self.assertIn("command -v ip >/dev/null 2>&1 || { echo", target)
        self.assertIn("ip -o link show", target)

    def test_configures_the_selected_manager_service(self):
        target = networking_target()
        self.assertIn('[ -n "$$service_unit" ]', target)
        for marker in (
            "NetworkManager.service",
            "iwd.service",
            "connman.service",
            "wicked.service",
            "systemctl enable",
            "systemctl start",
            "rc-update add",
            "rc-service",
            "service",
        ):
            with self.subTest(marker=marker):
                self.assertIn(marker, target)

    def test_default_and_direct_builds_include_network_bootstrap(self):
        all_build = next(line for line in MAKEFILE.splitlines() if line.startswith("all-build:"))
        xlight = next(line for line in MAKEFILE.splitlines() if line.startswith("xlight:"))
        phony = " ".join(
            line.split(":", 1)[1]
            for line in MAKEFILE.splitlines()
            if line.startswith(".PHONY:")
        )
        self.assertIn("ensure-networking", all_build)
        self.assertIn("ensure-networking", xlight)
        self.assertIn("ensure-networking", phony)

    def test_ci_can_skip_host_network_mutations(self):
        self.assertIn("XLIVE_SKIP_NETWORK_BOOTSTRAP", networking_target())

    def test_make_escaped_shell_expansions_survive_make(self):
        target = networking_target()
        double = "$" * 2
        for marker in (
            double + "manager",
            double + "need_install",
            double + "{XLIVE_SKIP_NETWORK_BOOTSTRAP:-0}",
            double + "(ip -o link show",
            double + '2 != "lo"',
        ):
            with self.subTest(marker=marker):
                self.assertIn(marker, target)

    def test_makefile_recipe_parses_and_shell_syntax_is_valid(self):
        result = subprocess.run(
            ["make", "-n", "ensure-networking"],
            cwd=ROOT,
            text=True,
            stdout=subprocess.PIPE,
            stderr=subprocess.STDOUT,
            check=False,
        )
        self.assertEqual(result.returncode, 0, result.stdout)
        self.assertIn("NetworkManager", result.stdout)
        self.assertIn("wickedd", result.stdout)
        self.assertIn("$(ip -o link show", result.stdout)
        self.assertIn("$2 != \"lo\"", result.stdout)
        self.assertIn("${XLIVE_SKIP_NETWORK_BOOTSTRAP:-0}", result.stdout)
        shell_check = subprocess.run(["sh", "-n"], input=result.stdout, text=True, check=False)
        self.assertEqual(shell_check.returncode, 0, result.stdout)


if __name__ == "__main__":
    unittest.main()
