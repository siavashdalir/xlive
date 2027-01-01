import re
import subprocess
import unittest
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
MAKEFILE = (ROOT / "Makefile").read_text(encoding="utf-8")
HANDOUT = (ROOT / "handout.md").read_text(encoding="utf-8")


def make_target(name):
    # Bootstrap targets may declare prerequisites on the same line.
    declaration = re.search(rf"(?m)^{re.escape(name)}:[^\n]*\n", MAKEFILE)
    if declaration is None:
        raise ValueError(f"Makefile target not found: {name}")
    body_start = declaration.end()
    following = re.search(r"(?m)^[A-Za-z0-9_.-]+:", MAKEFILE[body_start:])
    end = body_start + following.start() if following else len(MAKEFILE)
    return MAKEFILE[body_start:end]


def connectivity_target():
    return make_target("ensure-connectivity")


class ConnectivityBootstrapTests(unittest.TestCase):
    def test_bootstrap_is_used_by_default_and_direct_xlight_builds(self):
        all_build = next(line for line in MAKEFILE.splitlines() if line.startswith("all-build:"))
        xlight = next(line for line in MAKEFILE.splitlines() if line.startswith("xlight:"))
        phony = "\n".join(line for line in MAKEFILE.splitlines() if line.startswith(".PHONY:"))
        self.assertIn("ensure-connectivity", all_build)
        self.assertIn("ensure-connectivity", xlight)
        self.assertIn("ensure-connectivity", phony)

    def test_standalone_vpn_and_remote_desktop_packages_are_declared(self):
        dependencies = MAKEFILE.split("CONNECTIVITY_DEB_DEPENDS :=", 1)[1].split("\n\n", 1)[0]
        for package in ("openvpn", "wireguard-tools", "strongswan", "charon-systemd",
                        "strongswan-swanctl", "xl2tpd", "pkexec", "polkitd",
                        "lxqt-policykit", "openconnect", "remmina", "remmina-plugin-rdp",
                        "remmina-plugin-vnc", "tigervnc-viewer"):
            with self.subTest(package=package):
                self.assertIn(package, dependencies)

    def test_debian_connectivity_dependencies_are_centralized_and_required(self):
        target = connectivity_target()
        dependency_block = MAKEFILE.split("CONNECTIVITY_DEB_DEPENDS :=", 1)[1].split("\n\n", 1)[0]
        for package in ("network-manager", "network-manager-l2tp",
                        "network-manager-openvpn", "network-manager-openconnect",
                        "network-manager-strongswan", "openvpn", "wireguard-tools",
                        "xl2tpd", "ppp", "openconnect", "strongswan", "remmina",
                        "remmina-plugin-rdp", "remmina-plugin-vnc",
                        "tigervnc-viewer"):
            with self.subTest(package=package):
                self.assertIn(package, dependency_block)
        self.assertIn('apt-get install -y $(CONNECTIVITY_DEB_DEPENDS)', target)
        self.assertIn('command -v nmcli', target)
        self.assertIn('apt-get update || echo "WARNING:', target)
        self.assertIn('continuing to install the declared Xlive connectivity dependencies', target)

    def test_remote_desktop_protocol_plugins_are_declared(self):
        dependencies = MAKEFILE.split("CONNECTIVITY_DEB_DEPENDS :=", 1)[1].split("\n\n", 1)[0]
        for package in ("remmina-plugin-rdp", "remmina-plugin-vnc", "tigervnc-viewer"):
            with self.subTest(package=package):
                self.assertIn(package, dependencies)
        target = connectivity_target()
        self.assertIn("apt-cache show remmina-plugin-spice", target)
        self.assertIn("optional Remmina SPICE plugin", target)

    def test_nmcli_is_installed_as_a_required_networkmanager_dependency(self):
        target = connectivity_target()
        dependencies = MAKEFILE.split("CONNECTIVITY_DEB_DEPENDS :=", 1)[1].split("\n\n", 1)[0]
        self.assertIn("network-manager", dependencies)
        self.assertIn('apt-get install -y $(CONNECTIVITY_DEB_DEPENDS)', target)
        self.assertIn('command -v nmcli', target)
        self.assertIn('apt-get update || echo "WARNING:', target)
        self.assertIn('continuing to install the declared Xlive connectivity dependencies', target)

    def test_bootstrap_can_be_skipped_without_mutating_host(self):
        self.assertIn("XLIVE_SKIP_CONNECTIVITY_BOOTSTRAP", connectivity_target())

    def test_handout_documents_provider_preservation_and_security(self):
        self.assertIn("CONNECTIVITY_DEB_DEPENDS", HANDOUT)
        self.assertIn("must not be placed in command-line arguments", HANDOUT)
        self.assertIn("Remmina", HANDOUT)

    def test_networking_recipe_escapes_shell_variables_for_make(self):
        declaration = re.search(r"(?m)^ensure-networking:[^\n]*\n", MAKEFILE)
        self.assertIsNotNone(declaration, "ensure-networking target must exist")
        following = re.search(r"(?m)^[A-Za-z0-9_.-]+:", MAKEFILE[declaration.end():])
        end = declaration.end() + following.start() if following else len(MAKEFILE)
        target = MAKEFILE[declaration.start():end]
        self.assertIn('$$wifi_active', target)
        self.assertIn('$$active', target)
        self.assertNotRegex(target, r'(?<!\\$)\\$(?:wifi_active|active)\\b')

    def test_makefile_recipe_parses_and_shell_syntax_is_valid(self):
        result = subprocess.run(
            ["make", "-n", "ensure-connectivity"],
            cwd=ROOT, text=True, stdout=subprocess.PIPE,
            stderr=subprocess.STDOUT, check=False,
        )
        self.assertEqual(result.returncode, 0, result.stdout)
        self.assertIn("openvpn", result.stdout)
        shell_check = subprocess.run(
            ["sh", "-n"], input=result.stdout, text=True, check=False
        )
        self.assertEqual(shell_check.returncode, 0, result.stdout)


    def test_sbin_is_in_path_before_validating_installed_connectivity_commands(self):
        target = connectivity_target()
        path_setup = 'PATH="/usr/sbin:/sbin:$PATH"; export PATH;'
        self.assertIn(path_setup, target)
        self.assertLess(target.index(path_setup), target.index('for tool in nmcli openvpn wg-quick openconnect remmina swanctl xl2tpd xl2tpd-control pkexec; do'))
        self.assertIn('checked PATH: $PATH', target)



if __name__ == "__main__":
    unittest.main()
