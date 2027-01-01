import importlib.util
import pathlib
import unittest

ROOT = pathlib.Path(__file__).resolve().parents[1]
SPEC = importlib.util.spec_from_file_location("xlight_vpn_helper", ROOT / "scripts/xlight-vpn-helper.py")
HELPER = importlib.util.module_from_spec(SPEC)
SPEC.loader.exec_module(HELPER)


class StandaloneVpnHelperTests(unittest.TestCase):
    def payload(self):
        return {
            "operation": "start",
            "gateway": "vpn.example.net",
            "username": "alice",
            "password": "user secret",
            "psk": 'ike "secret"\\value',
        }

    def test_validation_accepts_credentials_without_command_line_arguments(self):
        result = HELPER.validate(self.payload())
        self.assertEqual(result["gateway"], "vpn.example.net")

    def test_rejects_control_characters_and_invalid_gateway(self):
        for key in ("username", "password", "psk"):
            payload = self.payload()
            payload[key] = "secret\nInjected = yes"
            with self.subTest(key=key), self.assertRaises(ValueError):
                HELPER.validate(payload)
        payload = self.payload()
        payload["gateway"] = "vpn.example.net;touch /tmp/pwned"
        with self.assertRaises(ValueError):
            HELPER.validate(payload)

    def test_generated_configs_use_transport_mode_and_session_credentials(self):
        swan, ppp, xl2tp = HELPER.config_text(self.payload())
        self.assertIn("version = 1", swan)
        self.assertIn("mode = transport", swan)
        self.assertIn("dynamic[udp/l2tp]", swan)
        self.assertIn("ike-xlight-host", swan)
        self.assertIn("id = @vpn.example.net", swan)
        self.assertNotIn("  ike-xlight {", swan)
        self.assertIn('secret = "ike \"secret\"\\\\value"', swan)
        self.assertIn('user "alice"', ppp)
        self.assertIn('password "user secret"', ppp)
        self.assertIn("replacedefaultroute", ppp)
        self.assertIn("lns = vpn.example.net", xl2tp)
        self.assertNotIn("password", xl2tp)

    def test_gateway_hostname_and_resolved_ip_are_the_only_psk_identities(self):
        payload = self.payload()
        payload["gateway_name"] = "vpn.example.net"
        payload["gateway"] = "198.51.100.8"
        swan, _, _ = HELPER.config_text(payload)
        self.assertIn("id = @vpn.example.net", swan)
        self.assertIn("id = 198.51.100.8", swan)
        host_section = swan[swan.index("ike-xlight-host"):swan.index("ike-xlight-ip")]
        ip_section = swan[swan.index("ike-xlight-ip"):]
        self.assertIn("secret = ", host_section)
        self.assertIn("secret = ", ip_section)

    def test_secrets_are_never_passed_to_process_arguments(self):
        source = (ROOT / "scripts/xlight-vpn-helper.py").read_text(encoding="utf-8")
        self.assertIn("json.loads(raw)", source)
        self.assertIn("stdin=subprocess.DEVNULL", source)
        self.assertIn("os.chmod(path, 0o600)", source)
        self.assertNotIn("payload[\"password\"]", source[source.index("def run("):source.index("def quote(")])

    def test_non_start_operations_need_no_credentials(self):
        self.assertEqual(HELPER.validate({"operation": "stop"})["operation"], "stop")
        self.assertEqual(HELPER.validate({"operation": "status"})["operation"], "status")


if __name__ == "__main__":
    unittest.main()
