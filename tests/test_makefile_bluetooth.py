import re
import subprocess
import unittest
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
MAKEFILE = (ROOT / "Makefile").read_text(encoding="utf-8")


def bluetooth_target():
    declaration = re.search(r"(?m)^ensure-bluetooth:[^\n]*\n", MAKEFILE)
    if declaration is None:
        raise ValueError("Makefile target not found: ensure-bluetooth")
    body_start = declaration.end()
    following = re.search(r"(?m)^[A-Za-z0-9_.-]+:", MAKEFILE[body_start:])
    end = body_start + following.start() if following else len(MAKEFILE)
    return MAKEFILE[body_start:end]


class BluetoothBootstrapTests(unittest.TestCase):
    def test_detects_both_bluez_client_and_daemon(self):
        target = bluetooth_target()
        self.assertIn('command -v bluetoothctl', target)
        self.assertIn('bluetoothd_bin="$$(command -v bluetoothd 2>/dev/null || true)"', target)
        for candidate in ("/usr/libexec/bluetooth/bluetoothd", "/usr/lib/bluetooth/bluetoothd",
                          "/usr/sbin/bluetoothd", "/sbin/bluetoothd"):
            with self.subTest(candidate=candidate):
                self.assertIn(candidate, target)
        self.assertIn('if [ -z "$$bluetoothd_bin" ]; then', target)
        self.assertIn('if [ -x "$$candidate" ]; then bluetoothd_bin="$$candidate";', target)
        self.assertIn('[ -n "$$bluetoothd_bin" ] && [ -x "$$bluetoothd_bin" ]', target)
        self.assertIn("|| missing=1", target)
        self.assertNotIn("|| $missing=1", target)
        self.assertIn("bluetoothd was also checked in standard library and sbin locations", target)
    def test_uses_supported_distribution_package_names(self):
        target = bluetooth_target()
        self.assertIn("apt-get install -y bluez", target)
        self.assertIn('apt-get update || echo "WARNING: apt metadata refresh failed; attempting BlueZ installation with available package indexes."', target)
        self.assertIn('apt-get install -y bluez || { echo "ERROR: failed to install the required BlueZ package."', target)
        self.assertIn("pacman -S --needed --noconfirm bluez bluez-utils", target)
        self.assertIn("dnf install -y bluez", target)
        self.assertIn("zypper install -y bluez", target)
        self.assertIn("apk add bluez bluez-openrc", target)

    def test_configures_available_service_managers(self):
        target = bluetooth_target()
        self.assertIn("systemctl enable bluetooth.service", target)
        self.assertIn("systemctl start bluetooth.service", target)
        self.assertIn("rc-update add bluetooth default", target)
        self.assertIn("rc-service bluetooth start", target)
        self.assertIn("service bluetooth start", target)

    def test_missing_physical_controller_is_reported_without_failing_bootstrap(self):
        target = bluetooth_target()
        self.assertIn("bluetoothctl list", target)
        self.assertIn("no Bluetooth controller is currently visible", target)
        self.assertNotIn("exit 1", target[target.index("controllers="):])

    def test_bootstrap_is_used_by_default_and_direct_xlight_builds(self):
        all_build = next(line for line in MAKEFILE.splitlines() if line.startswith("all-build:"))
        xlight = next(line for line in MAKEFILE.splitlines() if line.startswith("xlight:"))
        phony_entries = []
        collecting_phony = False
        for line in MAKEFILE.splitlines():
            stripped = line.strip()
            if stripped.startswith(".PHONY:") or collecting_phony:
                phony_entries.append(
                    stripped.split(":", 1)[1].rstrip("\\").strip()
                    if stripped.startswith(".PHONY:")
                    else stripped.rstrip("\\").strip()
                )
                collecting_phony = stripped.endswith("\\")
        phony = " ".join(phony_entries)
        self.assertIn("ensure-bluetooth", all_build)
        self.assertIn("ensure-bluetooth", xlight)
        self.assertIn("ensure-bluetooth", phony)

    def test_makefile_parses_and_dry_run_expands_bluetooth_target(self):
        result = subprocess.run(
            ["make", "-n", "ensure-bluetooth"],
            cwd=ROOT,
            text=True,
            stdout=subprocess.PIPE,
            stderr=subprocess.STDOUT,
            check=False,
        )
        self.assertEqual(result.returncode, 0, result.stdout)
        self.assertIn("bluetoothctl", result.stdout)
        self.assertIn("bluetoothd", result.stdout)
        self.assertIn('bluetoothd_bin="$(command -v bluetoothd 2>/dev/null || true)"', result.stdout)
        self.assertIn('[ -n "$bluetoothd_bin" ] && [ -x "$bluetoothd_bin" ]', result.stdout)
        shell_check = subprocess.run(["sh", "-n"], input=result.stdout, text=True, check=False)
        self.assertEqual(shell_check.returncode, 0, result.stdout)


if __name__ == "__main__":
    unittest.main()
